/*
 * EchoLink mode: see echolink.h and echolink/README.md.
 *
 * Receive:  EchoLink client -> loopback -> qloop (96 kHz, filled by loopback_loop() in
 *           sbitx_sound.c) -> SSB modulator here -> synthetic 24 kHz IF + band noise
 *           -> the radio's ordinary receive DSP -> waterfall, S-meter, speaker.
 * Transmit: hand mic (codec right channel) -> 48 kHz -> loopback -> EchoLink client.
 *           The mic is also put through the modulator so it shows on the waterfall.
 *
 * The modulator is the method tx_process() in sbitx.c uses for the real transmitter:
 * overlap-save FFT, band-pass in the frequency domain, drop the lower sideband, rotate
 * up to the IF. It has its own buffers and plans so the radio's are left alone.
 */
#include <arpa/inet.h>
#include <complex.h>
#include <errno.h>
#include <fcntl.h>
#include <fftw3.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "sdr.h"
#include "echolink.h"

int echolink_mode = 0;
double echolink_agc_max_gain = 2.0;

#define BLOCK (MAX_BINS / 2)   /* samples per sound block at 96 kHz */
#define IF_BIN 512             /* 24 kHz: where the dial frequency sits in the IF */

/* Voice passband of the synthetic signal, Hz above the dial (USB). */
#define EL_AUDIO_LOW 200
#define EL_AUDIO_HIGH 3400

/* Levels, in the units the receive DSP works in ("normalised" = sample / ADC_SCALE).
   NOISE_SIGMA puts the noise floor low on the default waterfall (black with blue
   speckle), as on a quiet band. A full-scale tone from EchoLink then stands 57 dB over
   one display bin of that floor (speech sits 20 to 30 dB lower than that) and comes out
   of the receiver 5 dB under the speaker output's full scale. */
#define EL_ADC_SCALE 200000000.0
#define EL_NOISE_SIGMA 0.0016
#define EL_SIGNAL_GAIN 0.12
/* The hand mic peaks at a few percent of the codec's range (tx_process() clips it at
   0.04 of full scale), so it needs lifting before it goes to EchoLink. */
#define EL_MIC_FULL_SCALE 1000000000.0
#define EL_MIC_GAIN_DB 22.0

/* Jitter buffer on qloop, in 96 kHz samples. The loopback and the codec run on
   different clocks, so the queue slowly fills or drains. */
#define EL_JITTER_TARGET (4 * BLOCK)
#define EL_JITTER_HIGH (12 * BLOCK)
#define EL_JITTER_SLACK (2 * BLOCK)

/* Speaker stays muted this many blocks (10.7 ms each) after the PTT is released, while
   the mic audio drains out of the receive chain. */
#define EL_MUTE_AFTER_TX 12

#define EL_PTT_PORT 47800
#define EL_HEARTBEAT_BLOCKS 23 /* about 250 ms */

#define DECIM_TAPS 47

extern struct Queue qloop; /* sbitx_sound.c */

static volatile int el_tx = 0;

static fftw_complex *mod_in, *mod_out, *mod_freq, *mod_time, *mod_m;
static fftw_plan mod_fwd, mod_rev;
static struct filter *mod_filter;

static double signal_gain = EL_SIGNAL_GAIN;
static double noise_int = EL_NOISE_SIGMA * EL_ADC_SCALE;
static double mic_gain = 1.0;

static int buffering = 1;
static int mute_blocks = 0;
static int heartbeat = 0;
static int ptt_socket = -1;

/* Optional second way of reporting the PTT: SvxLink's "PTY squelch" (SQL_DET=PTY in
   svxlink.conf), which takes the character O for open and Z for closed. Touched only by
   the audio thread. */
static const char *sql_pty_path = NULL;
static int sql_pty_fd = -1;
static int sql_pty_sent = -1;

static double mic_block[BLOCK];      /* latest mic block, -1..1 after gain */
static double decim_coeff[DECIM_TAPS];
static double decim_state[DECIM_TAPS];
static int decim_pos = 0;
static double dc_x1 = 0, dc_y1 = 0;

static uint32_t rng_state = 0x2545F491u;

static inline uint32_t rng_next(void)
{
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return rng_state = x;
}

/* Roughly Gaussian, unit variance: sum of four uniform 16-bit values. */
static inline double gauss(void)
{
	uint32_t a = rng_next(), b = rng_next();
	double s = (double)(a & 0xffff) + (double)(a >> 16) + (double)(b & 0xffff) + (double)(b >> 16);
	/* each term: mean 32767.5, variance 65536^2/12 */
	return (s - 131070.0) / 37837.2;
}

static double env_db(const char *name, double def_db)
{
	const char *v = getenv(name);
	return (v && *v) ? atof(v) : def_db;
}

static void send_ptt(void)
{
	if (ptt_socket < 0)
		return;
	const char *msg = el_tx ? "PTT 1\n" : "PTT 0\n";
	/* localhost UDP: never blocks; nobody listening is not an error */
	(void)!send(ptt_socket, msg, 6, MSG_DONTWAIT);
}

/* Tell SvxLink the PTT state: on every change, and again at each heartbeat so that a
   SvxLink started (or restarted) after us picks it up. Never blocks. */
static void send_sql_pty(int force)
{
	if (!sql_pty_path)
		return;
	int tx = el_tx;
	if (!force && tx == sql_pty_sent)
		return;
	if (sql_pty_fd < 0)
		sql_pty_fd = open(sql_pty_path, O_WRONLY | O_NONBLOCK | O_NOCTTY);
	if (sql_pty_fd < 0)
		return; /* SvxLink is not running yet */
	if (write(sql_pty_fd, tx ? "O" : "Z", 1) == 1) {
		sql_pty_sent = tx;
	} else if (errno != EAGAIN) {
		/* SvxLink went away: its PTY is gone, look for the new one next time */
		close(sql_pty_fd);
		sql_pty_fd = -1;
		sql_pty_sent = -1;
	}
}

void echolink_init(void)
{
	if (!echolink_mode)
		return;

	mod_in = fftw_malloc(sizeof(fftw_complex) * MAX_BINS);
	mod_out = fftw_malloc(sizeof(fftw_complex) * MAX_BINS);
	mod_freq = fftw_malloc(sizeof(fftw_complex) * MAX_BINS);
	mod_time = fftw_malloc(sizeof(fftw_complex) * MAX_BINS);
	mod_m = fftw_malloc(sizeof(fftw_complex) * BLOCK);
	memset(mod_in, 0, sizeof(fftw_complex) * MAX_BINS);
	memset(mod_freq, 0, sizeof(fftw_complex) * MAX_BINS);
	memset(mod_m, 0, sizeof(fftw_complex) * BLOCK);
	/* the wisdom for this size is already loaded by fft_init() */
	mod_fwd = fftw_plan_dft_1d(MAX_BINS, mod_in, mod_out, FFTW_FORWARD, FFTW_MEASURE);
	mod_rev = fftw_plan_dft_1d(MAX_BINS, mod_freq, mod_time, FFTW_BACKWARD, FFTW_MEASURE);
	memset(mod_in, 0, sizeof(fftw_complex) * MAX_BINS);
	memset(mod_freq, 0, sizeof(fftw_complex) * MAX_BINS);

	mod_filter = filter_new(1024, 1025);
	filter_tune(mod_filter, EL_AUDIO_LOW / 96000.0, EL_AUDIO_HIGH / 96000.0, 5);

	/* half-band low-pass for the 96 -> 48 kHz mic decimator (windowed sinc, Blackman) */
	double sum = 0;
	for (int i = 0; i < DECIM_TAPS; i++) {
		double t = i - (DECIM_TAPS - 1) / 2.0;
		double sinc = (t == 0) ? 1.0 : sin(M_PI * t * 0.45) / (M_PI * t * 0.45);
		double w = 0.42 - 0.5 * cos(2 * M_PI * i / (DECIM_TAPS - 1)) +
				   0.08 * cos(4 * M_PI * i / (DECIM_TAPS - 1));
		decim_coeff[i] = sinc * w;
		sum += decim_coeff[i];
	}
	for (int i = 0; i < DECIM_TAPS; i++)
		decim_coeff[i] /= sum;

	signal_gain = EL_SIGNAL_GAIN * pow(10.0, env_db("SBITX_EL_SIG_DB", 0) / 20.0);
	noise_int = EL_NOISE_SIGMA * EL_ADC_SCALE * pow(10.0, env_db("SBITX_EL_NOISE_DB", 0) / 20.0);
	mic_gain = pow(10.0, env_db("SBITX_EL_MIC_DB", EL_MIC_GAIN_DB) / 20.0);
	echolink_agc_max_gain = pow(10.0, env_db("SBITX_EL_AGC_MAX_DB", 6.0) / 20.0);

	int port = EL_PTT_PORT;
	const char *p = getenv("SBITX_EL_PTT_PORT");
	if (p && atoi(p) > 0)
		port = atoi(p);
	ptt_socket = socket(AF_INET, SOCK_DGRAM, 0);
	if (ptt_socket >= 0) {
		struct sockaddr_in to;
		memset(&to, 0, sizeof(to));
		to.sin_family = AF_INET;
		to.sin_port = htons(port);
		to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		fcntl(ptt_socket, F_SETFL, fcntl(ptt_socket, F_GETFL, 0) | O_NONBLOCK);
		if (connect(ptt_socket, (struct sockaddr *)&to, sizeof(to)) < 0) {
			close(ptt_socket);
			ptt_socket = -1;
		}
	}
	p = getenv("SBITX_EL_SQL_PTY");
	if (p && *p)
		sql_pty_path = strdup(p);
	printf("EchoLink mode: RF transmit is disabled. PTT state goes to udp 127.0.0.1:%d\n", port);
	if (sql_pty_path)
		printf("EchoLink mode: PTT state also goes to the SvxLink squelch PTY %s\n", sql_pty_path);
	fflush(stdout);
}

void echolink_set_tx(int on)
{
	on = on ? 1 : 0;
	if (on == el_tx)
		return;
	el_tx = on;
	send_ptt();
	printf("EchoLink %s\n", on ? "TX (mic -> loopback)" : "RX");
	fflush(stdout);
}

int echolink_in_tx(void)
{
	return el_tx;
}

/* Take one block of EchoLink audio from the loopback queue. Returns 0 and leaves the
   block silent when there is nothing to play. */
static int read_loopback(double *audio)
{
	int avail = q_length(&qloop);

	if (avail > EL_JITTER_HIGH) {
		/* far behind: throw away the backlog down to the target */
		for (int drop = avail - EL_JITTER_TARGET; drop > 0; drop--)
			q_read(&qloop);
		avail = q_length(&qloop);
	}
	if (buffering) {
		if (avail < EL_JITTER_TARGET)
			return 0;
		buffering = 0;
	}
	if (avail < BLOCK) {
		buffering = 1;
		return 0;
	}

	int silent = 1;
	for (int i = 0; i < BLOCK; i++) {
		int32_t s = q_read(&qloop);
		if (s)
			silent = 0;
		audio[i] = s / 2147483648.0;
	}
	/* Correct clock drift where nobody can hear it: during silence, drop or hold back
	   one block to steer the queue to its target. */
	if (silent) {
		avail -= BLOCK;
		if (avail > EL_JITTER_TARGET + EL_JITTER_SLACK) {
			for (int i = 0; i < BLOCK; i++)
				q_read(&qloop);
		} else if (avail < EL_JITTER_TARGET - EL_JITTER_SLACK) {
			buffering = 1;
		}
	}
	return 1;
}

static void discard_loopback(void)
{
	for (int n = q_length(&qloop); n > 0; n--)
		q_read(&qloop);
	buffering = 1;
}

void echolink_inject(int32_t *input_rx, const int32_t *input_mic, int n_samples)
{
	double audio[BLOCK];
	(void)n_samples; /* the DSP always works on BLOCK samples */

	if (!mod_filter)
		return;

	if (++heartbeat >= EL_HEARTBEAT_BLOCKS) {
		heartbeat = 0;
		send_ptt();
		send_sql_pty(1);
	} else {
		send_sql_pty(0); /* a PTT change reaches SvxLink within one block (11 ms) */
	}

	/* the mic, with the hum and DC taken off, lifted to a sensible level */
	for (int i = 0; i < BLOCK; i++) {
		double x = input_mic[i] / EL_MIC_FULL_SCALE;
		double y = x - dc_x1 + 0.99 * dc_y1; /* high-pass, about 150 Hz */
		dc_x1 = x;
		dc_y1 = y;
		mic_block[i] = tanh(y * mic_gain);
	}

	if (el_tx) {
		/* half duplex: whatever EchoLink plays while we talk is thrown away */
		discard_loopback();
		memcpy(audio, mic_block, sizeof(audio));
	} else {
		memset(audio, 0, sizeof(audio));
		read_loopback(audio);
	}

	/* SSB modulator, as in tx_process(): previous block first, new block second */
	for (int i = 0; i < BLOCK; i++)
		mod_in[i] = mod_m[i];
	for (int i = 0; i < BLOCK; i++) {
		mod_m[i] = audio[i];
		mod_in[BLOCK + i] = audio[i];
	}
	fftw_execute(mod_fwd);
	/* band-pass, keep the upper sideband only, move it up to the 24 kHz IF */
	for (int i = 0; i < MAX_BINS / 2; i++)
		mod_freq[(i + IF_BIN) & (MAX_BINS - 1)] = mod_out[i] * mod_filter->fir_coeff[i];
	for (int i = MAX_BINS / 2; i < MAX_BINS; i++)
		mod_freq[(i + IF_BIN) & (MAX_BINS - 1)] = 0;
	fftw_execute(mod_rev);

	/* The FFT round trip multiplies by MAX_BINS (the filter itself has unity gain), and
	   a real tone of amplitude A comes out single-sideband at A/2. */
	double scale = 2.0 * signal_gain * EL_ADC_SCALE / MAX_BINS;
	for (int i = 0; i < BLOCK; i++) {
		double v = creal(mod_time[BLOCK + i]) * scale + gauss() * noise_int;
		if (v > 2000000000.0)
			v = 2000000000.0;
		else if (v < -2000000000.0)
			v = -2000000000.0;
		input_rx[i] = (int32_t)v;
	}
}

void echolink_finish(int32_t *output_speaker, int32_t *output_tx, int n_samples)
{
	if (n_samples < BLOCK)
		n_samples = BLOCK;
	/* the codec's right output feeds the transmitter: keep it at zero, always */
	memset(output_tx, 0, n_samples * sizeof(int32_t));

	if (el_tx)
		mute_blocks = EL_MUTE_AFTER_TX;
	if (mute_blocks > 0) {
		memset(output_speaker, 0, n_samples * sizeof(int32_t));
		if (!el_tx)
			mute_blocks--;
	}
}

void echolink_loopback_out(int32_t *line_out, int frames)
{
	if (frames > BLOCK / 2)
		frames = BLOCK / 2;

	/* run the decimator all the time so its state is settled when the PTT goes down */
	for (int f = 0; f < frames; f++) {
		double acc = 0;
		for (int k = 0; k < 2; k++) {
			decim_state[decim_pos] = mic_block[f * 2 + k];
			if (++decim_pos >= DECIM_TAPS)
				decim_pos = 0;
		}
		int idx = decim_pos;
		for (int t = 0; t < DECIM_TAPS; t++) {
			if (--idx < 0)
				idx = DECIM_TAPS - 1;
			acc += decim_coeff[t] * decim_state[idx];
		}
		int32_t s = el_tx ? (int32_t)(acc * 1900000000.0) : 0;
		line_out[f * 2] = s;
		line_out[f * 2 + 1] = s;
	}
}

int echolink_debounce_ptt(int pressed_now, unsigned int now_ms)
{
	static int stable = 0, candidate = 0;
	static unsigned int since = 0;

	pressed_now = pressed_now ? 1 : 0;
	if (pressed_now != candidate) {
		candidate = pressed_now;
		since = now_ms;
	}
	if (candidate != stable && (unsigned int)(now_ms - since) >= ECHOLINK_PTT_DEBOUNCE_MS)
		stable = candidate;
	return stable;
}
