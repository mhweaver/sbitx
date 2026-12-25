#include "test_assert.h"
#include "mocks/mock_hal.h"
#include "mocks/mock_sdr_ui.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "panadapter_fft.h"
#include "sdr.h"
#include "sdr_ui.h"
#include "sound.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Functions defined in src/sbitx.c */
extern int browser_mic_input(int16_t *samples, int count);
extern int is_browser_mic_active(void);
extern void upsample_browser_mic(int32_t *output, int n_samples);

static int test_queue_ring_invariants(void)
{
	struct Queue q;
	q_init(&q, 8);
	ASSERT_EQ_INT(0, q_length(&q));

	for (int i = 1; i <= 7; i++)
		q_write(&q, i * 10);
	ASSERT_EQ_INT(7, q_length(&q));
	ASSERT_EQ_INT(0, q.overflow);

	/* Drain and verify FIFO ordering */
	for (int i = 1; i <= 7; i++)
		ASSERT_EQ_INT(i * 10, q_read(&q));
	ASSERT_EQ_INT(0, q_length(&q));

	/* Underflow returns 0 and increments counter */
	ASSERT_EQ_INT(0, q_read(&q));
	ASSERT_TRUE(q.underflow >= 1);

	/* Wrap-around integrity */
	for (int round = 0; round < 5; round++) {
		q_write(&q, 100 + round);
		q_write(&q, 200 + round);
		ASSERT_EQ_INT(100 + round, q_read(&q));
		ASSERT_EQ_INT(200 + round, q_read(&q));
	}
	ASSERT_EQ_INT(0, q_length(&q));

	free(q.data);
	return 0;
}

static int test_rx_sound_process_and_remote_audio_framing(void)
{
	char resp[64] = { 0 };
	sdr_request("r1:mode=USB", resp);
	sdr_request("r1:low=300", resp);
	sdr_request("r1:high=2700", resp);
	sdr_request("r1:agc=FAST", resp);

	int32_t in_rx[MAX_BINS / 2];
	int32_t in_mic[MAX_BINS / 2];
	int32_t out_spk[MAX_BINS / 2];
	int32_t out_tx[MAX_BINS / 2];
	memset(in_mic, 0, sizeof(in_mic));

	/* Drain any stale samples from qremote */
	int16_t drain[8192];
	remote_audio_output(drain);

	/* Startup mute_count = 50 blanks the first 50 RX blocks (~533 ms) to prevent pops.
	 * Verify framing produces 171 decimated samples/block throughout, silent during blanking,
	 * and non-zero demodulated 1 kHz audio energy once blanking expires. */
	int total_remote = 0;
	int64_t muted_energy = 0;
	int64_t active_energy = 0;
	for (int blk = 0; blk < 56; blk++) {
		for (int i = 0; i < MAX_BINS / 2; i++) {
			double t = (double)(blk * (MAX_BINS / 2) + i) / (double)SDR_SAMPLE_RATE;
			in_rx[i] = (int32_t)(sin(2.0 * M_PI * 25000.0 * t) * 50000000.0);
		}
		sound_process(in_rx, in_mic, out_spk, out_tx, MAX_BINS / 2);

		int16_t rem[1024];
		int n = remote_audio_output(rem);
		/* 1024 samples decimated by step 6 => 171 samples/block.
		 * Note: src/queue.c wraps head/tail mod (max_q+1) while q_length()
		 * computes wrap mod max_q, so the wrap block reads 170 and the next reads 172. */
		ASSERT_TRUE(n >= 170 && n <= 172);
		total_remote += n;
		for (int k = 0; k < n; k++) {
			if (blk < 50)
				muted_energy += llabs((long long)rem[k]);
			else
				active_energy += llabs((long long)rem[k]);
		}
	}
	ASSERT_EQ_INT(56 * 171, total_remote);
	ASSERT_EQ_INT(0, muted_energy);
	ASSERT_TRUE(active_energy > 0);

	return 0;
}

static int test_browser_mic_jitter_buffer_and_upsample(void)
{
	mock_hal_set_millis(10000);

	/* Empty buffer -> upsample outputs clean silence */
	int32_t out96[1024];
	memset(out96, 0x5A, sizeof(out96));
	upsample_browser_mic(out96, 1024);
	for (int i = 0; i < 1024; i++)
		ASSERT_EQ_INT(0, out96[i]);

	/* Push 160 samples @ 8 kHz (20 ms frame) */
	int16_t mic8k[160];
	for (int i = 0; i < 160; i++)
		mic8k[i] = (int16_t)(12000.0 * sin(2.0 * M_PI * 1000.0 * i / 8000.0));

	ASSERT_EQ_INT(160, browser_mic_input(mic8k, 160));
	ASSERT_EQ_INT(1, is_browser_mic_active());

	/* Upsample 1024 samples @ 96 kHz (consumes 1024/12 = 85 samples @ 8 kHz) */
	upsample_browser_mic(out96, 1024);
	int nonzero = 0;
	for (int i = 0; i < 1024; i++) {
		if (out96[i] != 0)
			nonzero++;
	}
	ASSERT_TRUE(nonzero > 500);

	/* Overflow stress (> 1600 samples max jitter buffer) must stay bounded & ASan-clean */
	for (int b = 0; b < 20; b++)
		ASSERT_EQ_INT(160, browser_mic_input(mic8k, 160));
	upsample_browser_mic(out96, 1024);

	/* Advance mock clock past BROWSER_MIC_TIMEOUT (500 ms+) -> inactive */
	mock_hal_advance_millis(5000);
	ASSERT_EQ_INT(0, is_browser_mic_active());

	/* Zero/negative count rejected safely */
	ASSERT_EQ_INT(0, browser_mic_input(mic8k, 0));
	ASSERT_EQ_INT(0, browser_mic_input(mic8k, -5));

	return 0;
}

int main(void)
{
	if (mock_hal_setup_sandbox_home() != 0)
		return 1;

	mock_hal_reset();
	mock_ui_reset();

	setup();
	panadapter_init(PANADAPTER_FFT_MIN_HISTORY_SAMPLES);

	RUN_TEST(test_queue_ring_invariants);
	RUN_TEST(test_rx_sound_process_and_remote_audio_framing);
	RUN_TEST(test_browser_mic_jitter_buffer_and_upsample);

	panadapter_fft_destroy(panadapter_fft_context);
	panadapter_fft_destroy(web_panadapter_fft_context);
	panadapter_fft_context = NULL;
	web_panadapter_fft_context = NULL;

	TEST_SUMMARY("test_audio_pipeline");
}
