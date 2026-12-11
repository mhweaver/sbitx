/*
 * Fake libasound for running sBitx with no sound hardware.
 *
 * Implements only the snd_* functions that src/sbitx_sound.c and src/sbitx_gtk.c call,
 * compiled against the real ALSA headers and linked INSTEAD of -lasound.
 *
 * What the "sound cards" look like to the app:
 *
 *   main codec capture ("plughw:CARD=audioinjectorpi,DEV=0", 96 kHz, S32_LE stereo)
 *       LEFT  = receiver IF, read from the file named by $SBITX_SIM_IF
 *               (raw mono S32_LE at 96 kHz, tuned frequency at 24 kHz, looped)
 *       RIGHT = microphone = silence
 *       snd_pcm_readi() blocks until the requested frames are "due" on the wall clock,
 *       exactly as a blocking capture device paces the real sound thread.
 *       The position in the file is derived from the wall clock (time-of-day modulo the
 *       file length), so a file whose length is a multiple of 15 s keeps its FT8 slots
 *       aligned with the UTC slots the app's FT8 decoder expects.
 *   any other capture device (loopback from digital-mode apps): paced silence
 *   every playback device: samples are accepted and thrown away
 *   mixer: opens, but has no controls
 *   device enumeration: no devices (so no USB headset is found)
 *
 * Environment:
 *   SBITX_SIM_IF       path of the IF file. Unset or unreadable: the receiver hears silence.
 *   SBITX_SIM_GAIN_DB  gain applied to the file's samples (default 0)
 *   SBITX_SIM_SPEAKER  if set, everything the app plays on the main codec (the speaker
 *                      audio; S32_LE stereo at 96 kHz) is appended to this file, so the
 *                      receiver can be listened to or measured. The right channel is
 *                      what would drive the transmitter.
 *   SBITX_SIM_MIC      raw mono S32_LE at 96 kHz, looped: the microphone (right channel
 *                      of the main codec capture)
 *   SBITX_SIM_LOOP_IN  raw mono S32_LE at 48 kHz, looped: what an external program plays
 *                      to the "app -> sbitx" loopback (delivered on both channels)
 *   SBITX_SIM_LOOP_OUT if set, everything the app plays to the "sbitx -> app" loopback
 *                      (S32_LE stereo at 48 kHz) is appended to this file
 */
#include <alsa/asoundlib.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAIN_CARD "audioinjectorpi"

struct _snd_pcm {
	snd_pcm_stream_t stream;
	unsigned int rate;
	unsigned int channels;
	int is_if_source;       /* main codec capture: plays the IF file */
	int is_loop_source;     /* loopback capture: plays the SBITX_SIM_LOOP_IN file */
	uint64_t aux_pos;       /* next frame of the mic file / the loopback input file */
	FILE *speaker;          /* playback: optional dump (speaker audio, or loopback out) */
	int clock_started;
	struct timespec due;    /* wall-clock (monotonic) time at which the next frame is due */
	uint64_t pos;           /* next frame of the IF file */
};

/* opaque parameter blocks: the app only allocates them and passes them back */
struct _snd_pcm_hw_params { snd_pcm_t *pcm; char pad[56]; };
struct _snd_pcm_sw_params { char pad[64]; };
struct _snd_mixer { int dummy; };
struct _snd_mixer_selem_id { char name[60]; unsigned int index; };

static const int32_t *if_data;
static uint64_t if_frames;
static double if_gain = 1.0;
static int if_loaded;

/* optional extra inputs: the microphone and the incoming loopback */
struct aux_file { const int32_t *data; uint64_t frames; int loaded; };
static struct aux_file mic_file, loop_file;

static void load_aux(struct aux_file *a, const char *env)
{
	if (a->loaded)
		return;
	a->loaded = 1;
	const char *path = getenv(env);
	if (!path || !*path)
		return;
	int fd = open(path, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0 || st.st_size < 4) {
		fprintf(stderr, "[sim] cannot open %s file %s\n", env, path);
		if (fd >= 0)
			close(fd);
		return;
	}
	void *p = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return;
	a->data = p;
	a->frames = st.st_size / sizeof(int32_t);
	fprintf(stderr, "[sim] %s: %s, %llu frames\n", env, path, (unsigned long long)a->frames);
}

static void load_if_file(void)
{
	if (if_loaded)
		return;
	if_loaded = 1;
	const char *path = getenv("SBITX_SIM_IF");
	const char *g = getenv("SBITX_SIM_GAIN_DB");
	if (g)
		if_gain = pow(10.0, atof(g) / 20.0);
	if (!path || !*path) {
		fprintf(stderr, "[sim] SBITX_SIM_IF not set: receiver input is silence\n");
		return;
	}
	int fd = open(path, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0 || st.st_size < 4) {
		fprintf(stderr, "[sim] cannot open IF file %s: receiver input is silence\n", path);
		if (fd >= 0)
			close(fd);
		return;
	}
	void *p = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (p == MAP_FAILED) {
		fprintf(stderr, "[sim] mmap of %s failed\n", path);
		return;
	}
	if_data = p;
	if_frames = st.st_size / sizeof(int32_t);
	fprintf(stderr, "[sim] IF file %s: %.1f s at 96 kHz, gain %+.1f dB\n",
		path, if_frames / 96000.0, 20 * log10(if_gain));
}

/* ---- PCM ---------------------------------------------------------------- */

int snd_pcm_open(snd_pcm_t **pcm, const char *name, snd_pcm_stream_t stream, int mode)
{
	(void)mode;
	snd_pcm_t *h = calloc(1, sizeof(*h));
	if (!h)
		return -ENOMEM;
	h->stream = stream;
	h->rate = 48000;
	h->channels = 2;
	h->is_if_source = stream == SND_PCM_STREAM_CAPTURE && name && strstr(name, MAIN_CARD);
	if (h->is_if_source) {
		load_if_file();
		load_aux(&mic_file, "SBITX_SIM_MIC");
	}
	/* the loopback cards are the only other devices the app opens by "CARD=<number>" */
	h->is_loop_source = stream == SND_PCM_STREAM_CAPTURE && name && strstr(name, "CARD=2");
	if (h->is_loop_source)
		load_aux(&loop_file, "SBITX_SIM_LOOP_IN");
	if (stream == SND_PCM_STREAM_PLAYBACK && name && strstr(name, MAIN_CARD) && getenv("SBITX_SIM_SPEAKER"))
		h->speaker = fopen(getenv("SBITX_SIM_SPEAKER"), "ab");
	if (stream == SND_PCM_STREAM_PLAYBACK && name && strstr(name, "CARD=1") && getenv("SBITX_SIM_LOOP_OUT"))
		h->speaker = fopen(getenv("SBITX_SIM_LOOP_OUT"), "ab");
	fprintf(stderr, "[sim] snd_pcm_open %s %s%s\n", name ? name : "(null)",
		stream == SND_PCM_STREAM_CAPTURE ? "capture" : "playback",
		h->is_if_source ? " <- IF file" : "");
	*pcm = h;
	return 0;
}

int snd_pcm_close(snd_pcm_t *pcm)
{
	if (pcm->speaker)
		fclose(pcm->speaker);
	free(pcm);
	return 0;
}
int snd_pcm_prepare(snd_pcm_t *pcm) { (void)pcm; return 0; }
int snd_pcm_drop(snd_pcm_t *pcm) { (void)pcm; return 0; }
int snd_pcm_drain(snd_pcm_t *pcm) { (void)pcm; return 0; }
int snd_pcm_reset(snd_pcm_t *pcm) { (void)pcm; return 0; }
int snd_pcm_recover(snd_pcm_t *pcm, int err, int silent) { (void)pcm; (void)err; (void)silent; return 0; }

size_t snd_pcm_hw_params_sizeof(void) { return sizeof(snd_pcm_hw_params_t); }
size_t snd_pcm_sw_params_sizeof(void) { return sizeof(snd_pcm_sw_params_t); }

int snd_pcm_hw_params_any(snd_pcm_t *pcm, snd_pcm_hw_params_t *params)
{
	params->pcm = pcm;
	return 0;
}
int snd_pcm_hw_params_set_access(snd_pcm_t *pcm, snd_pcm_hw_params_t *p, snd_pcm_access_t a)
{ (void)pcm; (void)p; (void)a; return 0; }
int snd_pcm_hw_params_set_format(snd_pcm_t *pcm, snd_pcm_hw_params_t *p, snd_pcm_format_t f)
{ (void)pcm; (void)p; (void)f; return 0; }
int snd_pcm_hw_params_set_channels(snd_pcm_t *pcm, snd_pcm_hw_params_t *p, unsigned int val)
{ (void)p; pcm->channels = val; return 0; }
int snd_pcm_hw_params_set_rate(snd_pcm_t *pcm, snd_pcm_hw_params_t *p, unsigned int val, int dir)
{ (void)p; (void)dir; pcm->rate = val; return 0; }
int snd_pcm_hw_params_set_rate_near(snd_pcm_t *pcm, snd_pcm_hw_params_t *p, unsigned int *val, int *dir)
{ (void)p; (void)dir; pcm->rate = *val; return 0; }
int snd_pcm_hw_params_set_periods(snd_pcm_t *pcm, snd_pcm_hw_params_t *p, unsigned int val, int dir)
{ (void)pcm; (void)p; (void)val; (void)dir; return 0; }
int snd_pcm_hw_params_set_period_size_near(snd_pcm_t *pcm, snd_pcm_hw_params_t *p, snd_pcm_uframes_t *val, int *dir)
{ (void)pcm; (void)p; (void)val; (void)dir; return 0; }
int snd_pcm_hw_params_set_buffer_size_near(snd_pcm_t *pcm, snd_pcm_hw_params_t *p, snd_pcm_uframes_t *val)
{ (void)pcm; (void)p; (void)val; return 0; }
int snd_pcm_hw_params(snd_pcm_t *pcm, snd_pcm_hw_params_t *p) { (void)pcm; (void)p; return 0; }

int snd_pcm_sw_params_malloc(snd_pcm_sw_params_t **ptr)
{
	*ptr = calloc(1, sizeof(**ptr));
	return *ptr ? 0 : -ENOMEM;
}
int snd_pcm_sw_params_current(snd_pcm_t *pcm, snd_pcm_sw_params_t *p) { (void)pcm; (void)p; return 0; }
int snd_pcm_sw_params_set_start_threshold(snd_pcm_t *pcm, snd_pcm_sw_params_t *p, snd_pcm_uframes_t v)
{ (void)pcm; (void)p; (void)v; return 0; }
int snd_pcm_sw_params_set_stop_threshold(snd_pcm_t *pcm, snd_pcm_sw_params_t *p, snd_pcm_uframes_t v)
{ (void)pcm; (void)p; (void)v; return 0; }
int snd_pcm_sw_params(snd_pcm_t *pcm, snd_pcm_sw_params_t *p) { (void)pcm; (void)p; return 0; }

/* Playback always has room; capture reports nothing queued (the app only prints it). */
snd_pcm_sframes_t snd_pcm_avail(snd_pcm_t *pcm)
{
	return pcm->stream == SND_PCM_STREAM_PLAYBACK ? 8192 : 0;
}

snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t *pcm, const void *buffer, snd_pcm_uframes_t size)
{
	if (pcm->speaker)
		fwrite(buffer, sizeof(int32_t) * pcm->channels, size, pcm->speaker);
	return (snd_pcm_sframes_t)size;
}

static void start_clock(snd_pcm_t *pcm)
{
	clock_gettime(CLOCK_MONOTONIC, &pcm->due);
	pcm->clock_started = 1;
	if (pcm->is_if_source && if_frames) {
		/* line the file up with the time of day (UTC) */
		struct timespec rt;
		clock_gettime(CLOCK_REALTIME, &rt);
		double len = if_frames / (double)pcm->rate;
		double t = fmod((double)rt.tv_sec, len) + rt.tv_nsec * 1e-9;
		pcm->pos = (uint64_t)(fmod(t, len) * pcm->rate) % if_frames;
	}
}

snd_pcm_sframes_t snd_pcm_readi(snd_pcm_t *pcm, void *buffer, snd_pcm_uframes_t size)
{
	if (!pcm->clock_started)
		start_clock(pcm);

	/* block until the last of the requested frames has "arrived" */
	uint64_t ns = pcm->due.tv_nsec + (uint64_t)size * 1000000000ull / pcm->rate;
	pcm->due.tv_sec += ns / 1000000000ull;
	pcm->due.tv_nsec = ns % 1000000000ull;

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	double late = (now.tv_sec - pcm->due.tv_sec) + (now.tv_nsec - pcm->due.tv_nsec) * 1e-9;
	if (late > 0.25) {
		/* the reader fell far behind (an overrun on real hardware): drop the backlog */
		if (pcm->is_if_source && if_frames)
			pcm->pos = (pcm->pos + (uint64_t)(late * pcm->rate)) % if_frames;
		pcm->due = now;
	} else {
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &pcm->due, NULL);
	}

	int32_t *out = buffer;
	memset(out, 0, size * pcm->channels * sizeof(int32_t));
	if (pcm->is_if_source && if_frames) {
		for (snd_pcm_uframes_t i = 0; i < size; i++) {
			double v = if_data[pcm->pos] * if_gain;
			if (v > 2147483647.0)
				v = 2147483647.0;
			if (v < -2147483648.0)
				v = -2147483648.0;
			out[i * pcm->channels] = (int32_t)v;
			if (++pcm->pos >= if_frames)
				pcm->pos = 0;
		}
	}
	if (pcm->is_if_source && mic_file.frames && pcm->channels > 1) {
		for (snd_pcm_uframes_t i = 0; i < size; i++) {
			out[i * pcm->channels + 1] = mic_file.data[pcm->aux_pos];
			if (++pcm->aux_pos >= mic_file.frames)
				pcm->aux_pos = 0;
		}
	}
	if (pcm->is_loop_source && loop_file.frames) {
		for (snd_pcm_uframes_t i = 0; i < size; i++) {
			for (unsigned int c = 0; c < pcm->channels; c++)
				out[i * pcm->channels + c] = loop_file.data[pcm->aux_pos];
			if (++pcm->aux_pos >= loop_file.frames)
				pcm->aux_pos = 0;
		}
	}
	return (snd_pcm_sframes_t)size;
}

const char *snd_strerror(int errnum) { return strerror(errnum < 0 ? -errnum : errnum); }

/* ---- device enumeration: nothing plugged in ------------------------------ */

int snd_device_name_hint(int card, const char *iface, void ***hints)
{
	(void)card; (void)iface;
	*hints = calloc(1, sizeof(void *));
	return *hints ? 0 : -ENOMEM;
}
char *snd_device_name_get_hint(const void *hint, const char *id) { (void)hint; (void)id; return NULL; }
int snd_device_name_free_hint(void **hints) { free(hints); return 0; }

/* ---- mixer: present but with no controls --------------------------------- */

int snd_mixer_open(snd_mixer_t **mixer, int mode)
{
	(void)mode;
	*mixer = calloc(1, sizeof(**mixer));
	return *mixer ? 0 : -ENOMEM;
}
int snd_mixer_close(snd_mixer_t *mixer) { free(mixer); return 0; }
int snd_mixer_attach(snd_mixer_t *mixer, const char *name) { (void)mixer; (void)name; return 0; }
int snd_mixer_selem_register(snd_mixer_t *mixer, struct snd_mixer_selem_regopt *o, snd_mixer_class_t **c)
{ (void)mixer; (void)o; (void)c; return 0; }
int snd_mixer_load(snd_mixer_t *mixer) { (void)mixer; return 0; }
snd_mixer_elem_t *snd_mixer_first_elem(snd_mixer_t *mixer) { (void)mixer; return NULL; }
snd_mixer_elem_t *snd_mixer_elem_next(snd_mixer_elem_t *elem) { (void)elem; return NULL; }
snd_mixer_elem_type_t snd_mixer_elem_get_type(const snd_mixer_elem_t *obj) { (void)obj; return SND_MIXER_ELEM_SIMPLE; }
snd_mixer_elem_t *snd_mixer_find_selem(snd_mixer_t *mixer, const snd_mixer_selem_id_t *id)
{ (void)mixer; (void)id; return NULL; }

size_t snd_mixer_selem_id_sizeof(void) { return sizeof(snd_mixer_selem_id_t); }
void snd_mixer_selem_id_set_index(snd_mixer_selem_id_t *obj, unsigned int val) { obj->index = val; }
void snd_mixer_selem_id_set_name(snd_mixer_selem_id_t *obj, const char *val)
{
	snprintf(obj->name, sizeof(obj->name), "%s", val ? val : "");
}
const char *snd_mixer_selem_id_get_name(const snd_mixer_selem_id_t *obj) { return obj->name; }
void snd_mixer_selem_get_id(snd_mixer_elem_t *element, snd_mixer_selem_id_t *id)
{ (void)element; memset(id, 0, sizeof(*id)); }

int snd_mixer_selem_has_playback_volume(snd_mixer_elem_t *e) { (void)e; return 0; }
int snd_mixer_selem_has_capture_volume(snd_mixer_elem_t *e) { (void)e; return 0; }
int snd_mixer_selem_has_playback_switch(snd_mixer_elem_t *e) { (void)e; return 0; }
int snd_mixer_selem_has_capture_switch(snd_mixer_elem_t *e) { (void)e; return 0; }
int snd_mixer_selem_is_enumerated(snd_mixer_elem_t *e) { (void)e; return 0; }
int snd_mixer_selem_get_playback_volume_range(snd_mixer_elem_t *e, long *min, long *max)
{ (void)e; *min = 0; *max = 100; return 0; }
int snd_mixer_selem_get_capture_volume_range(snd_mixer_elem_t *e, long *min, long *max)
{ (void)e; *min = 0; *max = 100; return 0; }
int snd_mixer_selem_set_playback_volume_all(snd_mixer_elem_t *e, long v) { (void)e; (void)v; return 0; }
int snd_mixer_selem_set_capture_volume_all(snd_mixer_elem_t *e, long v) { (void)e; (void)v; return 0; }
int snd_mixer_selem_set_playback_switch_all(snd_mixer_elem_t *e, int v) { (void)e; (void)v; return 0; }
int snd_mixer_selem_set_capture_switch_all(snd_mixer_elem_t *e, int v) { (void)e; (void)v; return 0; }
int snd_mixer_selem_set_enum_item(snd_mixer_elem_t *e, snd_mixer_selem_channel_id_t c, unsigned int i)
{ (void)e; (void)c; (void)i; return 0; }
