/* Real Raspberry Pi sBitx hardware bridge for headless sbitxd.
 *
 * Supplies the hardware-facing globals/callbacks expected by src/sbitx.c,
 * src/sbitx_sound.c, src/modems.c, and src/modem_cw.c WITHOUT pulling in GTK.
 * Linked into `sbitxd` (not into `sbitxd-mock`, which uses tests/c/mocks/mock_hal.c).
 */
#include "hw_bridge.h"
#include "radio_core.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wiringPi.h>

#include "hpsdr_p1.h"
#include "i2cbb.h"
#include "para_eq.h"
#include "sdr.h"
#include "sdr_ui.h"
#include "sound.h"
#include "swr_monitor.h"

/* sBitx Pi front-panel & keyer GPIO pins (wiringPi numbering, matching src/sbitx_gtk.c) */
#define SBITX_PIN_ENC1_A  13
#define SBITX_PIN_ENC1_B  12
#define SBITX_PIN_ENC1_SW 14
#define SBITX_PIN_ENC2_A  0
#define SBITX_PIN_ENC2_B  2
#define SBITX_PIN_ENC2_SW 3
#define SBITX_PIN_SW5     22
#define SBITX_PIN_PTT     7
#define SBITX_PIN_DASH    21

#define SBITX_ENC_FAST    4

static const int sbitx_panel_pins[15] = {
	0, 2, 3, 6, 7, 10, 11, 12, 13, 14, 21, 22, 23, 25, 27
};

/* Optional INA260 I2C voltage/current sensor (matching src/sbitx_gtk.c) */
#define INA260_ADDRESS   0x40
#define CURRENT_REGISTER 0x01
#define VOLTAGE_REGISTER 0x02

/* --- DSP / UI globals consumed directly by src/sbitx.c --- */
int input_volume = 60;
int noise_threshold = 50;
int noise_update_interval = 50;
int zero_beat_min_magnitude = 100;

int eq_is_enabled = 0;
int rx_eq_is_enabled = 0;
struct apf apf1 = { .ison = 0, .gain = 6.0f, .width = 60.0f };

extern char audio_card[32];

/* --- Headless VSWR safety monitor (mirrors src/swr_monitor.c without GTK) --- */
float max_vswr = 3.0f;
int vswr_tripped = 0;
int vswr_on = 1;
static time_t g_vswr_trip_time = 0;
#define SWR_ALERT_TIMEOUT_SECS 10

static volatile int g_tune_key = 0;
static bool g_hw_ready = false;
static bool g_ina260_probed = false;
static bool g_ina260_present = false;

/* --- Physical front-panel rotary encoders (ENC1 = MFK/AF, ENC2 = Main VFO) --- */
typedef struct {
	int pin_a;
	int pin_b;
	int speed;
	int prev_state;
	int history;
} hw_encoder_t;

static hw_encoder_t g_enc_a; /* MFK / Volume knob (ENC1_B, ENC1_A) */
static hw_encoder_t g_enc_b; /* Main VFO tuning knob (ENC2_A, ENC2_B) */
static atomic_int g_vfo_ticks = 0;
static atomic_int g_mfk_ticks = 0;

static bool g_enc1_sw_down = false;
static bool g_enc2_sw_down = false;
static bool g_enc2_long_fired = false;
static uint64_t g_enc2_down_ms = 0;

static int hw_enc_state(const hw_encoder_t *e)
{
	return (digitalRead(e->pin_a) ? 1 : 0) + (digitalRead(e->pin_b) ? 2 : 0);
}

static void hw_enc_init(hw_encoder_t *e, int speed, int pin_a, int pin_b)
{
	e->pin_a = pin_a;
	e->pin_b = pin_b;
	e->speed = speed;
	e->history = 0;
	e->prev_state = hw_enc_state(e) & 0x3;
}

static int hw_enc_read(hw_encoder_t *e)
{
	int new_state = hw_enc_state(e);
	if (new_state != e->prev_state)
		delay(1);
	if (hw_enc_state(e) != new_state || new_state == e->prev_state)
		return 0;

	/* Anti-clockwise transitions */
	if ((e->prev_state == 0 && new_state == 2) ||
	    (e->prev_state == 2 && new_state == 3) ||
	    (e->prev_state == 3 && new_state == 1) ||
	    (e->prev_state == 1 && new_state == 0)) {
		e->history--;
	}
	/* Clockwise transitions */
	if ((e->prev_state == 0 && new_state == 1) ||
	    (e->prev_state == 1 && new_state == 3) ||
	    (e->prev_state == 3 && new_state == 2) ||
	    (e->prev_state == 2 && new_state == 0)) {
		e->history++;
	}
	e->prev_state = new_state;
	if (e->history > e->speed) {
		e->history = 0;
		return 1;
	}
	if (e->history < -e->speed) {
		e->history = 0;
		return -1;
	}
	return 0;
}

static void vfo_tuning_isr(void)
{
	if (!g_hw_ready)
		return;
	int d = hw_enc_read(&g_enc_b);
	if (d < 0)
		atomic_fetch_add(&g_vfo_ticks, 1);
	else if (d > 0)
		atomic_fetch_sub(&g_vfo_ticks, 1);
}

static void mfk_knob_isr(void)
{
	if (!g_hw_ready)
		return;
	int d = hw_enc_read(&g_enc_a);
	if (d != 0)
		atomic_fetch_add(&g_mfk_ticks, d);
}

void hw_bridge_poll_encoders(int *out_vfo_ticks, int *out_mfk_ticks,
                             bool *out_enc1_short, bool *out_enc2_short,
                             bool *out_enc2_long)
{
	if (out_vfo_ticks) *out_vfo_ticks = 0;
	if (out_mfk_ticks) *out_mfk_ticks = 0;
	if (out_enc1_short) *out_enc1_short = false;
	if (out_enc2_short) *out_enc2_short = false;
	if (out_enc2_long) *out_enc2_long = false;
	if (!g_hw_ready)
		return;

	/* Also poll ENC1 in case ISR missed slow detents */
	int mfk_d = hw_enc_read(&g_enc_a);
	if (mfk_d != 0)
		atomic_fetch_add(&g_mfk_ticks, mfk_d);

	int vt = atomic_exchange(&g_vfo_ticks, 0);
	int mt = atomic_exchange(&g_mfk_ticks, 0);
	if (out_vfo_ticks) *out_vfo_ticks = vt;
	if (out_mfk_ticks) *out_mfk_ticks = mt;

	bool sw1 = (digitalRead(SBITX_PIN_ENC1_SW) == LOW);
	bool sw2 = (digitalRead(SBITX_PIN_ENC2_SW) == LOW);
	if (sw1 && sw2) {
		g_enc1_sw_down = false;
		g_enc2_sw_down = false;
		g_enc2_long_fired = false;
		return;
	}

	/* ENC1_SW short press -> toggle MUTE */
	if (sw1 && !g_enc1_sw_down) {
		g_enc1_sw_down = true;
	} else if (!sw1 && g_enc1_sw_down) {
		g_enc1_sw_down = false;
		if (out_enc1_short) *out_enc1_short = true;
	}

	/* ENC2_SW short press -> cycle band; long press (>= 1000 ms) -> toggle VFO Lock */
	uint64_t now_ms = ptt_wd_monotonic_ms();
	if (sw2) {
		if (!g_enc2_sw_down) {
			g_enc2_sw_down = true;
			g_enc2_long_fired = false;
			g_enc2_down_ms = now_ms;
		} else if (!g_enc2_long_fired && (now_ms - g_enc2_down_ms) >= 1000ULL) {
			g_enc2_long_fired = true;
			if (out_enc2_long) *out_enc2_long = true;
		}
	} else if (g_enc2_sw_down) {
		bool was_long = g_enc2_long_fired;
		g_enc2_sw_down = false;
		g_enc2_long_fired = false;
		if (!was_long && out_enc2_short)
			*out_enc2_short = true;
	}
}

void check_r1_volume(void)
{
	radio_state_snapshot_t st;
	radio_core_get_state(&st);
	input_volume = st.mute ? 0 : st.af_gain;
}

double scaleNoiseThreshold(int control)
{
	const double min_val = 0.001;
	const double max_val = 0.01;
	if (control < 0) control = 0;
	if (control > 100) control = 100;
	return min_val + ((double)control * (max_val - min_val)) / 100.0;
}

void hw_bridge_set_apf(bool on, float gain_db, float width_hz)
{
	if (gain_db < 0.0f) gain_db = 0.0f;
	if (gain_db > 15.0f) gain_db = 15.0f;
	if (width_hz < 10.0f) width_hz = 10.0f;
	if (width_hz > 500.0f) width_hz = 500.0f;

	apf1.gain = gain_db;
	apf1.width = width_hz;

	double binw = 96000.0 / (double)MAX_BINS; /* ~46.875 Hz per FFT bin */
	double q = 2.0 * (double)apf1.width * (double)apf1.width;
	apf1.coeff[0] = (float)pow(10.0, (double)apf1.gain * exp(-(16.0 * binw * binw) / q) / 10.0);
	apf1.coeff[1] = (float)pow(10.0, (double)apf1.gain * exp(-(9.0 * binw * binw) / q) / 10.0);
	apf1.coeff[2] = (float)pow(10.0, (double)apf1.gain * exp(-(4.0 * binw * binw) / q) / 10.0);
	apf1.coeff[3] = (float)pow(10.0, (double)apf1.gain * exp(-(binw * binw) / q) / 10.0);
	apf1.coeff[4] = (float)pow(10.0, (double)apf1.gain / 10.0);
	apf1.coeff[5] = apf1.coeff[3];
	apf1.coeff[6] = apf1.coeff[2];
	apf1.coeff[7] = apf1.coeff[1];
	apf1.coeff[8] = apf1.coeff[0];
	apf1.ison = on ? 1 : 0;
}

void hw_bridge_set_tune_key(bool down)
{
	g_tune_key = down ? 1 : 0;
}

void hw_bridge_sync_usb_mode(const char *mode)
{
	if (!usb_audio_play_device[0] || !mode)
		return;
	int voice = (!strcasecmp(mode, "LSB") || !strcasecmp(mode, "USB") ||
	             !strcasecmp(mode, "AM")  || !strcasecmp(mode, "FM"));
	sound_usb_enable_capture(usb_audio_play_device, voice);
}

/* --- Headless VSWR safety protection --- */
void init_vswr_monitor(void)
{
	vswr_tripped = 0;
	vswr_on = 1;
	g_vswr_trip_time = 0;
}

void reset_vswr_tripped(void)
{
	vswr_tripped = 0;
	g_vswr_trip_time = 0;
}

int poll_vswr_alert_timeout(void)
{
	if (!vswr_tripped)
		return 0;
	time_t now = time(NULL);
	if (g_vswr_trip_time == 0) {
		g_vswr_trip_time = now;
		return 0;
	}
	if (difftime(now, g_vswr_trip_time) >= SWR_ALERT_TIMEOUT_SECS) {
		vswr_tripped = 0;
		g_vswr_trip_time = 0;
		write_console(STYLE_LOG, " *SWR alert timed out\n");
		return 1;
	}
	return 0;
}

void check_and_handle_vswr(int vswr_x10)
{
	float swr = (float)vswr_x10 / 10.0f;
	poll_vswr_alert_timeout();

	if (vswr_on && max_vswr > 0.0f && swr > max_vswr && !vswr_tripped) {
		vswr_tripped = 1;
		g_vswr_trip_time = time(NULL);
		radio_core_set_drive(1);
		char msg[128];
		snprintf(msg, sizeof(msg),
		         " *VSWR WARNING: SWR %.1f exceeds %.1f — drive reduced to 1\n",
		         swr, max_vswr);
		write_console(STYLE_LOG, msg);
	} else if (vswr_tripped && swr > 0.0f && swr <= max_vswr) {
		vswr_tripped = 0;
		g_vswr_trip_time = 0;
		char msg[128];
		snprintf(msg, sizeof(msg),
		         " *VSWR: SWR %.1f back within %.1f\n", swr, max_vswr);
		write_console(STYLE_LOG, msg);
	}
}

/* --- Physical GPIO keyer / PTT polling (matches src/sbitx_gtk.c verbatim) --- */
int key_poll(void)
{
	if (g_tune_key)
		return CW_DOWN;
	if (!g_hw_ready)
		return CW_IDLE;

	int key = CW_IDLE;
	int method = get_cw_input_method();
	if (method == CW_STRAIGHT) {
		if (digitalRead(SBITX_PIN_PTT) == LOW || digitalRead(SBITX_PIN_DASH) == LOW)
			key = CW_DOWN;
	} else {
		if (digitalRead(SBITX_PIN_PTT) == LOW)
			key |= CW_DASH;
		if (digitalRead(SBITX_PIN_DASH) == LOW)
			key |= CW_DOT;
		if (key == (CW_DASH | CW_DOT))
			key = CW_SQUEEZE;
	}
	return key;
}

int key_poll2(void)
{
	return key_poll();
}

/* --- Optional INA260 I2C voltage/current sensor --- */
bool hw_bridge_read_ina260(float *out_volts, float *out_amps)
{
	if (!g_hw_ready || !out_volts || !out_amps)
		return false;
	if (g_ina260_probed && !g_ina260_present)
		return false;

	uint8_t buf[2] = { 0, 0 };
	if (i2cbb_write_i2c_block_data(INA260_ADDRESS, VOLTAGE_REGISTER, 0, NULL) < 0 ||
	    i2cbb_read_i2c_block_data(INA260_ADDRESS, VOLTAGE_REGISTER, 2, buf) != 2) {
		g_ina260_probed = true;
		g_ina260_present = false;
		return false;
	}
	uint16_t raw_v = (uint16_t)((buf[0] << 8) | buf[1]);
	float volts = (float)raw_v * 1.25e-3f;

	if (i2cbb_write_i2c_block_data(INA260_ADDRESS, CURRENT_REGISTER, 0, NULL) < 0 ||
	    i2cbb_read_i2c_block_data(INA260_ADDRESS, CURRENT_REGISTER, 2, buf) != 2) {
		g_ina260_probed = true;
		g_ina260_present = false;
		return false;
	}
	uint16_t raw_i = (uint16_t)((buf[0] << 8) | buf[1]);
	float amps = (raw_i == 0xFFFF) ? 0.0f : (float)raw_i * 1.25e-3f;

	g_ina260_probed = true;
	g_ina260_present = true;
	*out_volts = volts;
	*out_amps = amps;
	return true;
}

/* --- TX modulation display hook called by src/sbitx.c --- */
void sdr_modulation_update(int32_t *samples, int count, double scale_up)
{
	(void)samples;
	(void)count;
	(void)scale_up;
}

/* --- Headless HPSDR Protocol 1 stubs (avoids GTK dependency of src/hpsdr_p1.c) --- */
int hpsdr_init(void) { return -1; }
void hpsdr_stop(void) {}
void hpsdr_poll(void) {}
int hpsdr_is_connected(void) { return 0; }
void hpsdr_send_iq(double *i_samples, double *q_samples, int n)
{
	(void)i_samples;
	(void)q_samples;
	(void)n;
}
int hpsdr_tx_iq_active(void) { return 0; }
int hpsdr_get_tx_iq(double *out_i, double *out_q, int max_samples)
{
	(void)out_i;
	(void)out_q;
	(void)max_samples;
	return 0;
}

/* --- Hardware lifecycle --- */
bool hw_bridge_is_real(void) { return true; }

int hw_bridge_init(void)
{
	for (size_t i = 0; i < sizeof(sbitx_panel_pins) / sizeof(sbitx_panel_pins[0]); i++) {
		pinMode(sbitx_panel_pins[i], INPUT);
		pullUpDnControl(sbitx_panel_pins[i], PUD_UP);
	}
	pinMode(SBITX_PIN_PTT, INPUT);
	pullUpDnControl(SBITX_PIN_PTT, PUD_UP);
	pinMode(SBITX_PIN_DASH, INPUT);
	pullUpDnControl(SBITX_PIN_DASH, PUD_UP);

	/* Initialize front-panel rotary encoders (ENC1 = MFK/Volume, ENC2 = VFO Tuning) */
	hw_enc_init(&g_enc_a, SBITX_ENC_FAST, SBITX_PIN_ENC1_B, SBITX_PIN_ENC1_A);
	hw_enc_init(&g_enc_b, SBITX_ENC_FAST, SBITX_PIN_ENC2_A, SBITX_PIN_ENC2_B);
	atomic_store(&g_vfo_ticks, 0);
	atomic_store(&g_mfk_ticks, 0);
	wiringPiISR(SBITX_PIN_ENC2_A, INT_EDGE_BOTH, vfo_tuning_isr);
	wiringPiISR(SBITX_PIN_ENC2_B, INT_EDGE_BOTH, vfo_tuning_isr);
	wiringPiISR(SBITX_PIN_ENC1_A, INT_EDGE_BOTH, mfk_knob_isr);
	wiringPiISR(SBITX_PIN_ENC1_B, INT_EDGE_BOTH, mfk_knob_isr);

	init_vswr_monitor();
	hw_bridge_set_apf(false, 6.0f, 60.0f);

	/* Auto-detect optional USB audio if not configured via INI */
	if (usb_audio_play_device[0] == '\0') {
		char play[64] = { 0 }, cap[64] = { 0 };
		if (sound_find_usb_audio(play, cap, (int)sizeof(play)) > 0) {
			snprintf(usb_audio_play_device, sizeof(usb_audio_play_device), "%s", play);
			snprintf(usb_audio_cap_device, sizeof(usb_audio_cap_device), "%s", cap);
		}
	}

	/* USB headset mixer init (mirrors sound_start_with_usb in src/sbitx_gtk.c):
	 * Mute WM8731 speaker, disable USB AGC, and apply initial USB vol/mic/capture switch. */
	if (usb_audio_play_device[0]) {
		radio_state_snapshot_t st;
		radio_core_get_state(&st);

		sound_mixer(audio_card, "Master", 0);

		char hw_card[64] = "";
		const char *p = usb_audio_play_device;
		if (!strncmp(p, "plughw:", 7)) p += 7;
		const char *comma = strchr(p, ',');
		if (comma)
			snprintf(hw_card, sizeof(hw_card), "hw:%.*s", (int)(comma - p), p);
		else
			snprintf(hw_card, sizeof(hw_card), "hw:%s", p);
		sound_mixer(hw_card, "Auto Gain Control", 0);

		int iv = st.mute ? 0 : st.af_gain;
		int rx_vol = (iv <= 0) ? 0
			: (int)(log10(1.0 + 9.0 * iv) * 100.0 / log10(1.0 + 900.0));
		sound_usb_set_volume(usb_audio_play_device, rx_vol);
		sound_usb_set_capture(usb_audio_play_device, st.mic_gain);
		hw_bridge_sync_usb_mode(st.mode);
	}

	/* Start the real ALSA audio thread (AudioInjector WM8731) */
	if (sound_thread_start("plughw:CARD=audioinjectorpi,DEV=0") != 0) {
		fprintf(stderr, "sbitxd: warning: sound_thread_start failed (check ALSA device)\n");
	}
	g_hw_ready = true;
	return 0;
}

void hw_bridge_shutdown(void)
{
	g_hw_ready = false;
	g_tune_key = 0;
	sound_thread_stop();
}
