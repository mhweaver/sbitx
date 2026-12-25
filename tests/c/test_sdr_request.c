#include "test_assert.h"
#include "mocks/mock_hal.h"
#include "mocks/mock_sdr_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wiringPi.h>

#include "panadapter_fft.h"
#include "sdr.h"
#include "sdr_ui.h"
#include "sound.h"

/* Pin numbers from src/sbitx.c & src/sdr_ui.h */
#define TEST_TX_LINE 4
#define TEST_LPF_A   5
#define TEST_LPF_B   6
#define TEST_LPF_C   10
#define TEST_LPF_D   11

extern int bfo_freq;
extern int ctcss_get_tx(void);
extern int ctcss_get_rx(void);

static int test_freq_and_lpf_switching(void)
{
	char resp[128] = { 0 };

	/* 80m -> LPF_D (freq < 5.5 MHz) */
	sdr_request("r1:mode=USB", resp);
	sdr_request("r1:freq=3573000", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_EQ_INT(3573000, freq_hdr);
	ASSERT_EQ_INT(HIGH, mock_hal_get_pin(TEST_LPF_D));
	ASSERT_EQ_INT(LOW, mock_hal_get_pin(TEST_LPF_C));
	ASSERT_EQ_INT(LOW, mock_hal_get_pin(TEST_LPF_B));
	ASSERT_EQ_INT(LOW, mock_hal_get_pin(TEST_LPF_A));
	ASSERT_EQ_INT((uint32_t)(3573000 + bfo_freq - 24000), mock_hal_get_si5351_freq(2));

	/* 40m -> LPF_C (5.5..10.5 MHz) */
	sdr_request("r1:freq=7074000", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_EQ_INT(7074000, freq_hdr);
	ASSERT_EQ_INT(HIGH, mock_hal_get_pin(TEST_LPF_C));
	ASSERT_EQ_INT(LOW, mock_hal_get_pin(TEST_LPF_D));

	/* 20m -> LPF_B (10.5..18.5 MHz) */
	sdr_request("r1:freq=14074000", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_EQ_INT(14074000, freq_hdr);
	ASSERT_EQ_INT(HIGH, mock_hal_get_pin(TEST_LPF_B));
	ASSERT_EQ_INT(LOW, mock_hal_get_pin(TEST_LPF_C));

	/* 10m -> LPF_A (>= 18.5 MHz) */
	sdr_request("r1:freq=28074000", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_EQ_INT(28074000, freq_hdr);
	ASSERT_EQ_INT(HIGH, mock_hal_get_pin(TEST_LPF_A));
	ASSERT_EQ_INT(LOW, mock_hal_get_pin(TEST_LPF_B));

	return 0;
}

static int test_modes_and_cw_offset(void)
{
	char resp[128] = { 0 };

	sdr_request("rx_pitch=700", resp);
	sdr_request("r1:freq=14025000", resp);

	sdr_request("r1:mode=USB", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_EQ_INT(MODE_USB, rx_list->mode);
	uint32_t usb_clk2 = mock_hal_get_si5351_freq(2);

	sdr_request("r1:mode=CW", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_EQ_INT(MODE_CW, rx_list->mode);
	ASSERT_EQ_INT(usb_clk2 - 700, mock_hal_get_si5351_freq(2));

	sdr_request("r1:mode=CWR", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_EQ_INT(MODE_CWR, rx_list->mode);
	ASSERT_EQ_INT(usb_clk2 + 700, mock_hal_get_si5351_freq(2));

	const struct { const char *name; int mode; } table[] = {
		{ "LSB",   MODE_LSB },
		{ "AM",    MODE_AM },
		{ "FM",    MODE_FM },
		{ "FT8",   MODE_FT8 },
		{ "FT4",   MODE_FT4 },
		{ "DIGI",  MODE_DIGITAL },
		{ "2TONE", MODE_2TONE },
		{ "TUNE",  MODE_CALIBRATE },
		{ "USB",   MODE_USB },
	};
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "r1:mode=%s", table[i].name);
		resp[0] = '\0';
		sdr_request(cmd, resp);
		ASSERT_EQ_STR("ok", resp);
		ASSERT_EQ_INT(table[i].mode, rx_list->mode);
	}

	/* Verify USB audio capture switch is muted in FT8 and unmuted in USB */
	strcpy(usb_audio_play_device, "plughw:CARD=Headset,DEV=0");
	int ev_start = mock_hal_event_count();
	sdr_request("r1:mode=FT8", resp);
	ASSERT_TRUE(mock_hal_find_event(ev_start, MOCK_EVT_USB_CAP_EN, -1, NULL, 0) >= 0);

	ev_start = mock_hal_event_count();
	sdr_request("r1:mode=USB", resp);
	ASSERT_TRUE(mock_hal_find_event(ev_start, MOCK_EVT_USB_CAP_EN, -1, NULL, 1) >= 0);
	usb_audio_play_device[0] = '\0';

	return 0;
}

static int test_filter_agc_gain_volume(void)
{
	char resp[128] = { 0 };

	sdr_request("r1:low=250", resp);
	sdr_request("r1:high=2750", resp);
	ASSERT_EQ_INT(250, rx_list->low_hz);
	ASSERT_EQ_INT(2750, rx_list->high_hz);

	sdr_request("r1:agc=OFF", resp);
	ASSERT_EQ_INT(-1, rx_list->agc_speed);
	sdr_request("r1:agc=SLOW", resp);
	ASSERT_EQ_INT(100, rx_list->agc_speed);
	sdr_request("r1:agc=MED", resp);
	ASSERT_EQ_INT(33, rx_list->agc_speed);
	sdr_request("r1:agc=FAST", resp);
	ASSERT_EQ_INT(10, rx_list->agc_speed);

	sdr_request("r1:gain=55", resp);
	ASSERT_EQ_INT(55, get_rx_gain());
	int found = 0;
	ASSERT_EQ_INT(55, mock_hal_get_mixer("Capture", &found));
	ASSERT_EQ_INT(1, found);

	/* Logarithmic volume scaling */
	sdr_request("r1:volume=0", resp);
	ASSERT_EQ_INT(0, mock_hal_get_mixer("Master", &found));
	sdr_request("r1:volume=100", resp);
	ASSERT_EQ_INT(100, mock_hal_get_mixer("Master", &found));
	sdr_request("r1:volume=50", resp);
	int vol50 = mock_hal_get_mixer("Master", &found);
	ASSERT_TRUE(vol50 > 80 && vol50 < 95);

	return 0;
}

static int test_squelch_ctcss_cessb_and_malformed(void)
{
	char resp[128] = { 0 };

	sdr_request("squelch=8", resp);
	ASSERT_EQ_STR("ok", resp);
	sdr_request("squelch=0", resp);
	ASSERT_EQ_STR("ok", resp);

	sdr_request("ctcss_tx=100.0", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_TRUE(ctcss_get_tx() > 0);
	sdr_request("ctcss_tx=OFF", resp);
	ASSERT_EQ_INT(0, ctcss_get_tx());

	sdr_request("ctcss_rx=88.5", resp);
	ASSERT_EQ_STR("ok", resp);
	ASSERT_TRUE(ctcss_get_rx() > 0);
	sdr_request("ctcss_rx=OFF", resp);
	ASSERT_EQ_INT(0, ctcss_get_rx());

	sdr_request("cessb=on", resp);
	ASSERT_EQ_STR("ok", resp);
	sdr_request("cessb=status", resp);
	ASSERT_EQ_STR("ok on", resp);
	sdr_request("cessb_clip=0.85", resp);
	ASSERT_EQ_STR("ok", resp);
	sdr_request("cessb_clip=1.50", resp);
	ASSERT_EQ_STR("error invalid range", resp);
	sdr_request("cessb_limit=1.2", resp);
	ASSERT_EQ_STR("ok", resp);
	sdr_request("cessb_limit=2.5", resp);
	ASSERT_EQ_STR("error invalid range", resp);
	sdr_request("cessb=off", resp);
	ASSERT_EQ_STR("ok", resp);
	sdr_request("cessb=status", resp);
	ASSERT_EQ_STR("ok off", resp);

	/* Malformed command without '=' must be a safe no-op */
	strcpy(resp, "untouched");
	sdr_request("malformed_no_equals", resp);
	ASSERT_EQ_STR("untouched", resp);

	return 0;
}

static int test_tr_switch_safety_sequence(void)
{
	char resp[128] = { 0 };

	sdr_request("r1:mode=USB", resp);
	sdr_request("r1:gain=65", resp);
	ext_ptt_enable = 1;

	sdr_request("stat:tx=1", resp);
	ASSERT_EQ_STR("ok off", resp);

	/* Key TX */
	int tx_start = mock_hal_event_count();
	sdr_request("tx=on", resp);
	ASSERT_EQ_STR("ok", resp);
	sdr_request("stat:tx=1", resp);
	ASSERT_EQ_STR("ok on", resp);
	ASSERT_EQ_INT(HIGH, mock_hal_get_pin(EXT_PTT));
	ASSERT_EQ_INT(HIGH, mock_hal_get_pin(TEST_TX_LINE));

	/* Verify Capture=0 before TX_LINE=HIGH */
	int cap_zero_tx = mock_hal_find_event(tx_start, MOCK_EVT_MIXER_SET, -1, "Capture", 0);
	int tx_line_hi  = mock_hal_find_event(tx_start, MOCK_EVT_GPIO_WRITE, TEST_TX_LINE, NULL, HIGH);
	ASSERT_TRUE(cap_zero_tx >= 0 && tx_line_hi > cap_zero_tx);

	/* Unkey TX -> verify strict RF-safe settling order in tr_switch(0):
	 * Master=0 & Capture=0 BEFORE EXT_PTT=LOW & TX_LINE=LOW,
	 * and Capture=rx_gain AFTER TX_LINE=LOW. */
	int rx_start = mock_hal_event_count();
	sdr_request("tx=off", resp);
	ASSERT_EQ_STR("ok", resp);
	sdr_request("stat:tx=1", resp);
	ASSERT_EQ_STR("ok off", resp);
	ASSERT_EQ_INT(LOW, mock_hal_get_pin(EXT_PTT));
	ASSERT_EQ_INT(LOW, mock_hal_get_pin(TEST_TX_LINE));

	int m_mute   = mock_hal_find_event(rx_start, MOCK_EVT_MIXER_SET, -1, "Master", 0);
	int c_mute   = mock_hal_find_event(rx_start, MOCK_EVT_MIXER_SET, -1, "Capture", 0);
	int eptt_low = mock_hal_find_event(rx_start, MOCK_EVT_GPIO_WRITE, EXT_PTT, NULL, LOW);
	int txl_low  = mock_hal_find_event(rx_start, MOCK_EVT_GPIO_WRITE, TEST_TX_LINE, NULL, LOW);
	int c_rest   = mock_hal_find_event(txl_low,  MOCK_EVT_MIXER_SET, -1, "Capture", 65);

	ASSERT_TRUE(m_mute >= 0);
	ASSERT_TRUE(c_mute >= 0);
	ASSERT_TRUE(eptt_low > c_mute);
	ASSERT_TRUE(txl_low > eptt_low);
	ASSERT_TRUE(c_rest > txl_low);

	ext_ptt_enable = 0;
	return 0;
}

int main(void)
{
	/* Isolated HOME/sbitx/data so hw_settings.ini & FFTW wisdom stay out of repo */
	if (mock_hal_setup_sandbox_home() != 0)
		return 1;

	mock_hal_reset();
	mock_ui_reset();

	setup();
	panadapter_init(PANADAPTER_FFT_MIN_HISTORY_SAMPLES);

	RUN_TEST(test_freq_and_lpf_switching);
	RUN_TEST(test_modes_and_cw_offset);
	RUN_TEST(test_filter_agc_gain_volume);
	RUN_TEST(test_squelch_ctcss_cessb_and_malformed);
	RUN_TEST(test_tr_switch_safety_sequence);

	panadapter_fft_destroy(panadapter_fft_context);
	panadapter_fft_destroy(web_panadapter_fft_context);
	panadapter_fft_context = NULL;
	web_panadapter_fft_context = NULL;

	TEST_SUMMARY("test_sdr_request");
}
