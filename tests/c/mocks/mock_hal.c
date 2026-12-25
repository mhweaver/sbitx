#include "mock_hal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wiringPi.h>
#include <wiringSerial.h>

#include "hpsdr_p1.h"
#include "i2cbb.h"
#include "para_eq.h"
#include "sdr.h"
#include "si5351.h"
#include "sound.h"

/* --- Sound / DSP globals expected by src/sbitx.c (not defined inside sbitx.c) --- */
int input_volume = 60;
int noise_threshold = 0;
int noise_update_interval = 100;
int zero_beat_min_magnitude = 100;

char pcm_device_name[64] = "mock:pcm";
char loopback_play_device[64] = "mock:loop_play";
char loopback_capture_device[64] = "mock:loop_cap";
char usb_audio_play_device[64] = "";
char usb_audio_cap_device[64] = "";

int eq_is_enabled = 0;
int rx_eq_is_enabled = 0;
struct apf apf1 = { .ison = 0, .gain = 0.0f, .width = 0.0f };

/* --- Internal mock state --- */
static unsigned long g_mock_ms = 1000;
static int g_pin_val[MOCK_MAX_PINS];
static int g_pin_mode[MOCK_MAX_PINS];
static uint32_t g_si5351_freq[8];
static int g_si5351_resets = 0;

static int32_t g_i2c_ret = 4;
static uint8_t g_i2c_data[16] = { 0, 0, 0, 0 };
static uint8_t g_i2c_len = 4;

typedef struct {
	char element[48];
	int value;
} mock_mixer_entry_t;

static mock_mixer_entry_t g_mixers[32];
static int g_mixer_count = 0;

static mock_hal_event_t g_events[MOCK_MAX_EVENTS];
static int g_event_count = 0;

static void record_event(mock_event_kind_t kind, int pin_or_clk, int value,
                         uint32_t u32_value, const char *name)
{
	if (g_event_count >= MOCK_MAX_EVENTS)
		return;
	mock_hal_event_t *e = &g_events[g_event_count++];
	memset(e, 0, sizeof(*e));
	e->kind = kind;
	e->pin_or_clk = pin_or_clk;
	e->value = value;
	e->u32_value = u32_value;
	if (name)
		snprintf(e->name, sizeof(e->name), "%s", name);
}

void mock_hal_reset(void)
{
	g_mock_ms = 1000;
	memset(g_pin_val, 0, sizeof(g_pin_val));
	memset(g_pin_mode, 0, sizeof(g_pin_mode));
	memset(g_si5351_freq, 0, sizeof(g_si5351_freq));
	g_si5351_resets = 0;
	g_i2c_ret = 4;
	memset(g_i2c_data, 0, sizeof(g_i2c_data));
	g_i2c_len = 4;
	g_mixer_count = 0;
	g_event_count = 0;
	usb_audio_play_device[0] = '\0';
	usb_audio_cap_device[0] = '\0';
	input_volume = 60;
	eq_is_enabled = 0;
	rx_eq_is_enabled = 0;
	memset(&apf1, 0, sizeof(apf1));
}

static int copy_file_simple(const char *src, const char *dst)
{
	FILE *in = fopen(src, "rb");
	if (!in)
		return -1;
	FILE *out = fopen(dst, "wb");
	if (!out) {
		fclose(in);
		return -1;
	}
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			fclose(in);
			fclose(out);
			return -1;
		}
	}
	fclose(in);
	fclose(out);
	return 0;
}

int mock_hal_setup_sandbox_home(void)
{
	char cwd[512];
	if (!getcwd(cwd, sizeof(cwd)))
		return -1;

	static char tmp_home[128];
	snprintf(tmp_home, sizeof(tmp_home), "/tmp/sbitx-home-XXXXXX");
	if (!mkdtemp(tmp_home))
		return -1;

	char dir_sbitx[256], dir_data[256];
	snprintf(dir_sbitx, sizeof(dir_sbitx), "%s/sbitx", tmp_home);
	snprintf(dir_data, sizeof(dir_data), "%s/sbitx/data", tmp_home);
	if (mkdir(dir_sbitx, 0755) != 0 || mkdir(dir_data, 0755) != 0)
		return -1;

	const char *files[] = { "default_settings.ini", "default_hw_settings.ini" };
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		char src[768], dst[512];
		snprintf(src, sizeof(src), "%s/data/%s", cwd, files[i]);
		snprintf(dst, sizeof(dst), "%s/%s", dir_data, files[i]);
		if (copy_file_simple(src, dst) != 0)
			return -1;
	}

	if (setenv("HOME", tmp_home, 1) != 0)
		return -1;
	if (chdir(tmp_home) != 0)
		return -1;
	return 0;
}

void mock_hal_set_millis(unsigned long ms) { g_mock_ms = ms; }
void mock_hal_advance_millis(unsigned long delta_ms) { g_mock_ms += delta_ms; }

void mock_hal_set_pin_input(int pin, int value)
{
	if (pin >= 0 && pin < MOCK_MAX_PINS)
		g_pin_val[pin] = value;
}

int mock_hal_get_pin(int pin)
{
	return (pin >= 0 && pin < MOCK_MAX_PINS) ? g_pin_val[pin] : -1;
}

int mock_hal_get_pin_mode(int pin)
{
	return (pin >= 0 && pin < MOCK_MAX_PINS) ? g_pin_mode[pin] : -1;
}

uint32_t mock_hal_get_si5351_freq(uint8_t clknum)
{
	return clknum < 8 ? g_si5351_freq[clknum] : 0;
}

int mock_hal_si5351_reset_count(void) { return g_si5351_resets; }

void mock_hal_set_i2c_read_response(int32_t ret, const uint8_t *data, uint8_t len)
{
	g_i2c_ret = ret;
	g_i2c_len = len > sizeof(g_i2c_data) ? (uint8_t)sizeof(g_i2c_data) : len;
	if (data && g_i2c_len > 0)
		memcpy(g_i2c_data, data, g_i2c_len);
}

int mock_hal_get_mixer(const char *element, int *found)
{
	for (int i = 0; i < g_mixer_count; i++) {
		if (!strcmp(g_mixers[i].element, element)) {
			if (found)
				*found = 1;
			return g_mixers[i].value;
		}
	}
	if (found)
		*found = 0;
	return 0;
}

int mock_hal_event_count(void) { return g_event_count; }

const mock_hal_event_t *mock_hal_event_at(int index)
{
	if (index < 0 || index >= g_event_count)
		return NULL;
	return &g_events[index];
}

int mock_hal_find_event(int start_index, mock_event_kind_t kind, int pin_or_clk,
                        const char *name, int value)
{
	if (start_index < 0)
		start_index = 0;
	for (int i = start_index; i < g_event_count; i++) {
		const mock_hal_event_t *e = &g_events[i];
		if (e->kind != kind)
			continue;
		if (pin_or_clk >= 0 && e->pin_or_clk != pin_or_clk)
			continue;
		if (name && strcmp(e->name, name) != 0)
			continue;
		if (value >= 0 && e->value != value)
			continue;
		return i;
	}
	return -1;
}

/* --- wiringPi mocks --- */
int wiringPiSetup(void) { return 0; }

void pinMode(int pin, int mode)
{
	if (pin >= 0 && pin < MOCK_MAX_PINS)
		g_pin_mode[pin] = mode;
}

void pullUpDnControl(int pin, int pud)
{
	(void)pin;
	(void)pud;
}

void digitalWrite(int pin, int value)
{
	if (pin >= 0 && pin < MOCK_MAX_PINS)
		g_pin_val[pin] = value;
	record_event(MOCK_EVT_GPIO_WRITE, pin, value, 0, NULL);
}

int digitalRead(int pin)
{
	return (pin >= 0 && pin < MOCK_MAX_PINS) ? g_pin_val[pin] : LOW;
}

void delay(unsigned int howLong)
{
	g_mock_ms += howLong;
	record_event(MOCK_EVT_DELAY, -1, (int)howLong, howLong, NULL);
}

void delayMicroseconds(unsigned int howLong) { (void)howLong; }

unsigned int millis(void) { return (unsigned int)g_mock_ms; }

unsigned long sbitx_millis(void) { return g_mock_ms; }

int serialOpen(const char *device, int baud)
{
	(void)device;
	(void)baud;
	return -1;
}

void serialClose(int fd) { (void)fd; }

/* --- Si5351 & I2C mocks --- */
void si5351_set_calibration(int32_t cal) { (void)cal; }
void si5351bx_init(void) {}

void si5351bx_setfreq(uint8_t clknum, uint32_t fout)
{
	if (clknum < 8)
		g_si5351_freq[clknum] = fout;
	record_event(MOCK_EVT_SI5351_FREQ, clknum, 0, fout, NULL);
}

void si5351_reset(void) { g_si5351_resets++; }
void si5351a_clkoff(uint8_t clk) { (void)clk; }

void i2cbb_init(uint8_t sda, uint8_t scl)
{
	(void)sda;
	(void)scl;
}

int32_t i2cbb_write_byte_data(uint8_t addr, uint8_t cmd, uint8_t val)
{
	(void)addr;
	(void)cmd;
	(void)val;
	return 0;
}

int32_t i2cbb_read_byte_data(uint8_t addr, uint8_t cmd)
{
	(void)addr;
	(void)cmd;
	return 0;
}

int32_t i2cbb_write_i2c_block_data(uint8_t addr, uint8_t cmd, uint8_t len, const uint8_t *vals)
{
	(void)addr;
	(void)cmd;
	(void)len;
	(void)vals;
	return 0;
}

int32_t i2cbb_read_i2c_block_data(uint8_t addr, uint8_t cmd, uint8_t len, uint8_t *vals)
{
	(void)addr;
	(void)cmd;
	if (g_i2c_ret < 0)
		return g_i2c_ret;
	uint8_t n = len < g_i2c_len ? len : g_i2c_len;
	if (vals && n > 0)
		memcpy(vals, g_i2c_data, n);
	return g_i2c_ret;
}

/* --- ALSA / sound.h mocks --- */
int sound_thread_start(char *device)
{
	(void)device;
	return 0;
}

void sound_thread_stop(void) {}
void sound_input(int loop) { (void)loop; }
void sound_reset(int force) { (void)force; }

void sound_mixer(char *card_name, char *element, int make_on)
{
	(void)card_name;
	record_event(MOCK_EVT_MIXER_SET, -1, make_on, 0, element);
	for (int i = 0; i < g_mixer_count; i++) {
		if (!strcmp(g_mixers[i].element, element)) {
			g_mixers[i].value = make_on;
			return;
		}
	}
	if (g_mixer_count < 32) {
		snprintf(g_mixers[g_mixer_count].element, sizeof(g_mixers[g_mixer_count].element),
		         "%s", element);
		g_mixers[g_mixer_count].value = make_on;
		g_mixer_count++;
	}
}

void sound_volume(char *card_name, char *element, int volume)
{
	sound_mixer(card_name, element, volume);
}

void sound_usb_set_volume(const char *dev, int volume_pct)
{
	record_event(MOCK_EVT_USB_VOL, -1, volume_pct, 0, dev);
}

void sound_usb_set_capture(const char *dev, int gain_pct)
{
	record_event(MOCK_EVT_USB_CAP, -1, gain_pct, 0, dev);
}

void sound_usb_enable_capture(const char *dev, int enable)
{
	record_event(MOCK_EVT_USB_CAP_EN, -1, enable, 0, dev);
}

int sound_find_usb_audio(char *out_play, char *out_cap, int maxlen)
{
	(void)out_play;
	(void)out_cap;
	(void)maxlen;
	return 0;
}

int sound_usb_device_present(const char *device)
{
	(void)device;
	return 0;
}

__attribute__((weak)) int get_input_volume(void) { return input_volume; }
void check_r1_volume(void) {}

double scaleNoiseThreshold(int control)
{
	return (double)control * 0.01;
}

/* --- HPSDR stub --- */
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

/* --- Weak stubs for optional DSP callbacks when not linking modems.c/sbitx_gtk.c --- */
__attribute__((weak)) void modem_init(void) {}
__attribute__((weak)) void modem_rx(int mode, int32_t *samples, int count)
{
	(void)mode;
	(void)samples;
	(void)count;
}
__attribute__((weak)) void modem_poll(int mode) { (void)mode; }
__attribute__((weak)) float modem_next_sample(int mode)
{
	(void)mode;
	return 0.0f;
}
__attribute__((weak)) void modem_abort(bool terminate_qso) { (void)terminate_qso; }
__attribute__((weak)) void sdr_modulation_update(int32_t *samples, int count, double scale_up)
{
	(void)samples;
	(void)count;
	(void)scale_up;
}
__attribute__((weak)) FILE *wav_start_writing(const char *path)
{
	(void)path;
	return NULL;
}
__attribute__((weak)) int get_pitch(void) { return 700; }
__attribute__((weak)) int get_cw_tx_pitch(void) { return 700; }
__attribute__((weak)) int get_modem_pitch(void) { return 1500; }
__attribute__((weak)) int get_wpm(void) { return 18; }
__attribute__((weak)) int get_cw_delay(void) { return 300; }
__attribute__((weak)) int get_data_delay(void) { return 300; }
__attribute__((weak)) int get_cw_input_method(void) { return CW_STRAIGHT; }
__attribute__((weak)) int key_poll(void) { return 0; }
__attribute__((weak)) int key_poll2(void) { return 0; }
__attribute__((weak)) int get_passband_bw(void) { return 2800; }
__attribute__((weak)) int get_default_passband_bw(void) { return 2800; }
__attribute__((weak)) long get_freq(void) { return 14074000; }
__attribute__((weak)) time_t time_sbitx(void) { return 1735084800; }
__attribute__((weak)) int is_in_tx(void) { return 0; }
__attribute__((weak)) void tx_on(int trigger) { (void)trigger; }
__attribute__((weak)) void tx_off(void) {}
__attribute__((weak)) void abort_tx(void) {}
__attribute__((weak)) void check_and_handle_vswr(int vswr) { (void)vswr; }
__attribute__((weak)) void init_vswr_monitor(void) {}
__attribute__((weak)) void reset_vswr_tripped(void) {}
__attribute__((weak)) float max_vswr = 3.0f;
__attribute__((weak)) int vswr_tripped = 0;
__attribute__((weak)) int vswr_on = 1;
