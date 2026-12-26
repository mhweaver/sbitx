/* Real Raspberry Pi sBitx hardware bridge for headless sbitxd.
 *
 * Supplies the hardware-facing globals/callbacks expected by src/sbitx.c,
 * src/sbitx_sound.c, src/modems.c, and src/modem_cw.c WITHOUT pulling in GTK.
 * Linked into `sbitxd` (not into `sbitxd-mock`, which uses tests/c/mocks/mock_hal.c).
 */
#include "hw_bridge.h"
#include "radio_core.h"

#include <math.h>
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

/* sBitx Pi GPIO pins (wiringPi numbering, matching src/sbitx_gtk.c) */
#define SBITX_PIN_PTT  7
#define SBITX_PIN_DASH 21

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

/* --- Physical GPIO keyer / PTT polling --- */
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
	pinMode(SBITX_PIN_PTT, INPUT);
	pullUpDnControl(SBITX_PIN_PTT, PUD_UP);
	pinMode(SBITX_PIN_DASH, INPUT);
	pullUpDnControl(SBITX_PIN_DASH, PUD_UP);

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
