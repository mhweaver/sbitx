#include "test_assert.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "panadapter_fft.h"
#include "panadapter_presets.h"
#include "panadapter_view.h"
#include "sdr.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void push_complex_tone(struct panadapter_fft *ctx, double freq_hz, double amp,
                              int total_samples, uint64_t *sample_cursor)
{
	enum { CHUNK = 1024 };
	double buf_i[CHUNK];
	double buf_q[CHUNK];
	int remaining = total_samples;

	while (remaining > 0) {
		int n = remaining < CHUNK ? remaining : CHUNK;
		for (int k = 0; k < n; k++) {
			double phase = 2.0 * M_PI * freq_hz * (double)(*sample_cursor) / (double)SDR_SAMPLE_RATE;
			buf_i[k] = amp * cos(phase);
			buf_q[k] = amp * sin(phase);
			(*sample_cursor)++;
		}
		panadapter_fft_push(ctx, buf_i, buf_q, n);
		remaining -= n;
	}
}

static bool request_and_wait_frame(struct panadapter_fft *ctx,
                                   const struct panadapter_fft_config *cfg,
                                   struct panadapter_fft_frame *frame)
{
	for (int attempt = 0; attempt < 200; attempt++) {
		panadapter_fft_request(ctx, cfg);
		if (panadapter_fft_get_frame(ctx, cfg, frame) && frame->count > 0)
			return true;
		usleep(5000);
	}
	return false;
}

static int find_peak_bin(const struct panadapter_fft_frame *frame)
{
	int best = 0;
	for (int i = 1; i < frame->count; i++) {
		if (frame->bins[i] > frame->bins[best])
			best = i;
	}
	return best;
}

static int test_ring_size_bounds(void)
{
	ASSERT_EQ_INT(PANADAPTER_FFT_MIN_HISTORY_SAMPLES, panadapter_fft_ring_size(0));
	ASSERT_EQ_INT(PANADAPTER_FFT_MIN_HISTORY_SAMPLES, panadapter_fft_ring_size(1000));
	ASSERT_EQ_INT(512 * 1024, panadapter_fft_ring_size(500 * 1024));
	ASSERT_EQ_INT(PANADAPTER_FFT_MAX_HISTORY_SAMPLES,
	              panadapter_fft_ring_size(PANADAPTER_FFT_MAX_HISTORY_SAMPLES * 4ULL));
	return 0;
}

static int test_tone_frequency_and_zoom_invariants(void)
{
	struct panadapter_fft *ctx = panadapter_fft_create(PANADAPTER_FFT_MIN_HISTORY_SAMPLES);
	ASSERT_TRUE(ctx != NULL);

	uint64_t cursor = 0;
	const double tone_hz = 3500.0;
	/* Push enough samples for even the narrowest high-FFT window */
	push_complex_tone(ctx, tone_hz, 0.5, 160000, &cursor);

	/* 1. Full 48 kHz span */
	struct panadapter_fft_config cfg_full = {
		.display_span_hz = 48000,
		.center_hz = 0,
		.is_cw = 0,
		.is_tx = 0,
		.wpm = 20,
		.refresh_ms = 1,
		.display_width_px = 1024,
		.max_bins = 0,
	};
	struct panadapter_fft_frame f_full;
	ASSERT_TRUE(request_and_wait_frame(ctx, &cfg_full, &f_full));
	ASSERT_TRUE(f_full.count > 100 && f_full.count <= PANADAPTER_FFT_FRAME_BINS);
	ASSERT_TRUE(f_full.fft_bins >= PANADAPTER_FFT_MIN_BINS);
	ASSERT_TRUE(f_full.bin_step_hz < 0.0);

	int peak_full = find_peak_bin(&f_full);
	double peak_full_hz = f_full.first_hz + peak_full * f_full.bin_step_hz;
	double tol_full = fabs(f_full.bin_step_hz) * 1.5;
	ASSERT_NEAR(tone_hz, peak_full_hz, tol_full);

	/* 2. Zoomed 10 kHz span centered near +3000 Hz */
	struct panadapter_fft_config cfg_zoom = {
		.display_span_hz = 10000,
		.center_hz = 3000,
		.is_cw = 0,
		.is_tx = 0,
		.wpm = 20,
		.refresh_ms = 1,
		.display_width_px = 1024,
		.max_bins = 0,
	};
	struct panadapter_fft_frame f_zoom;
	ASSERT_TRUE(request_and_wait_frame(ctx, &cfg_zoom, &f_zoom));
	ASSERT_TRUE(f_zoom.decimation >= f_full.decimation);
	ASSERT_TRUE(fabs(f_zoom.bin_step_hz) < fabs(f_full.bin_step_hz));

	int peak_zoom = find_peak_bin(&f_zoom);
	double peak_zoom_hz = f_zoom.first_hz + peak_zoom * f_zoom.bin_step_hz;
	double tol_zoom = fabs(f_zoom.bin_step_hz) * 1.5;
	ASSERT_NEAR(tone_hz, peak_zoom_hz, tol_zoom);

	/* panadapter_fft calibrates length_scale = sqrt(2048 * decimation / observed)
	 * to hold incoherent noise floor flat across zoom levels. For a coherent tone,
	 * FFT gain scales as N = observed, so expected peak delta is:
	 *   10 * log10((observed_zoom * decimation_zoom) / (observed_full * decimation_full)) */
	double expected_gain_db = 10.0 * log10(
		((double)f_zoom.observation_samples * (double)f_zoom.decimation) /
		((double)f_full.observation_samples * (double)f_full.decimation));
	ASSERT_NEAR((double)f_full.bins[peak_full] + expected_gain_db,
	            (double)f_zoom.bins[peak_zoom], 2.5);

	panadapter_fft_destroy(ctx);
	return 0;
}

static int test_cw_observation_cap(void)
{
	struct panadapter_fft *ctx = panadapter_fft_create(PANADAPTER_FFT_MIN_HISTORY_SAMPLES);
	ASSERT_TRUE(ctx != NULL);

	uint64_t cursor = 0;
	push_complex_tone(ctx, -1200.0, 0.25, 160000, &cursor);

	struct panadapter_fft_config cfg_slow = {
		.display_span_hz = 10000,
		.center_hz = 0,
		.is_cw = 1,
		.is_tx = 0,
		.wpm = 10,
		.refresh_ms = 1,
		.display_width_px = 800,
		.max_bins = 0,
	};
	struct panadapter_fft_config cfg_fast = cfg_slow;
	cfg_fast.wpm = 35;

	struct panadapter_fft_frame f_slow, f_fast;
	ASSERT_TRUE(request_and_wait_frame(ctx, &cfg_slow, &f_slow));
	ASSERT_TRUE(request_and_wait_frame(ctx, &cfg_fast, &f_fast));

	ASSERT_TRUE(f_fast.observation_samples < f_slow.observation_samples);
	ASSERT_TRUE(f_fast.observation_samples > 0);

	panadapter_fft_destroy(ctx);
	return 0;
}

static int test_history_batch_reconstruction(void)
{
	struct panadapter_fft *ctx = panadapter_fft_create(512 * 1024);
	ASSERT_TRUE(ctx != NULL);

	uint64_t cursor = 0;
	/* Segment A: tone at -4000 Hz */
	push_complex_tone(ctx, -4000.0, 0.5, 120000, &cursor);
	uint64_t end_a = cursor;

	/* Segment B: tone at +6000 Hz */
	push_complex_tone(ctx, 6000.0, 0.5, 120000, &cursor);
	uint64_t end_b = cursor;

	struct panadapter_fft_config cfg = {
		.display_span_hz = 24000,
		.center_hz = 0,
		.is_cw = 0,
		.is_tx = 0,
		.wpm = 20,
		.refresh_ms = 1,
		.display_width_px = 800,
		.max_bins = 4096,
	};
	uint64_t ends[2] = { end_a, end_b };
	ASSERT_TRUE(panadapter_fft_request_history_batch(ctx, &cfg, ends, 2, 42));

	struct panadapter_fft_frame *batch = NULL;
	int batch_count = 0;
	for (int attempt = 0; attempt < 200; attempt++) {
		batch = panadapter_fft_take_history_batch(ctx, 42, &batch_count);
		if (batch)
			break;
		usleep(5000);
	}
	ASSERT_TRUE(batch != NULL);
	ASSERT_EQ_INT(2, batch_count);
	ASSERT_TRUE(batch[0].count > 0 && batch[1].count > 0);

	int pk_a = find_peak_bin(&batch[0]);
	double hz_a = batch[0].first_hz + pk_a * batch[0].bin_step_hz;
	ASSERT_NEAR(-4000.0, hz_a, fabs(batch[0].bin_step_hz) * 2.0);

	int pk_b = find_peak_bin(&batch[1]);
	double hz_b = batch[1].first_hz + pk_b * batch[1].bin_step_hz;
	ASSERT_NEAR(6000.0, hz_b, fabs(batch[1].bin_step_hz) * 2.0);

	free(batch);
	panadapter_fft_destroy(ctx);
	return 0;
}

static int test_view_and_presets_invariants(void)
{
	struct panadapter_view v;
	panadapter_view_reset(&v);
	ASSERT_TRUE(panadapter_view_is_default(&v));
	ASSERT_EQ_INT(48000, panadapter_view_span_hz(&v, 48000));
	ASSERT_EQ_INT(0, panadapter_view_center_hz(&v, 48000));

	panadapter_view_zoom_at(&v, 2.0, 0.5);
	ASSERT_FALSE(panadapter_view_is_default(&v));
	ASSERT_EQ_INT(24000, panadapter_view_span_hz(&v, 48000));
	ASSERT_EQ_INT(0, panadapter_view_center_hz(&v, 48000));

	struct panadapter_preset p;
	ASSERT_TRUE(panadapter_preset_lookup("LOW", &p));
	ASSERT_TRUE(panadapter_preset_matches("LOW", &p));
	ASSERT_TRUE(panadapter_preset_lookup("MED", &p));
	ASSERT_TRUE(panadapter_preset_matches("MED", &p));
	ASSERT_TRUE(panadapter_preset_lookup("HIGH", &p));
	ASSERT_TRUE(panadapter_preset_matches("HIGH", &p));
	ASSERT_FALSE(panadapter_preset_lookup("CUSTOM", &p));

	return 0;
}

int main(void)
{
	RUN_TEST(test_ring_size_bounds);
	RUN_TEST(test_tone_frequency_and_zoom_invariants);
	RUN_TEST(test_cw_observation_cap);
	RUN_TEST(test_history_batch_reconstruction);
	RUN_TEST(test_view_and_presets_invariants);

	TEST_SUMMARY("test_panadapter_fft");
}
