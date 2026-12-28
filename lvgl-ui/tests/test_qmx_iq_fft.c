#include "qmx_iq_fft.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int find_peak_bin(const rig_spectrum_frame_t *f, int skip_lo, int skip_hi)
{
	int best = -1;
	float best_db = -999.0f;
	for (int i = 0; i < f->count; i++) {
		if (i >= skip_lo && i <= skip_hi) continue;
		if (f->bins_db[i] > best_db) {
			best_db = f->bins_db[i];
			best = i;
		}
	}
	return best;
}

static void feed_tone(qmx_iq_fft_t *fft, double rel_to_dial_hz, float amp, float dc_i, float dc_q, bool is_tx)
{
	/* Relative to QMX 48 kHz IQ center (= dial - 12 kHz):
	 *   tone_iq_hz = rel_to_dial_hz + 12000 Hz */
	double tone_iq_hz = rel_to_dial_hz + QMX_IQ_IF_OFFSET_HZ;
	int16_t buf[QMX_IQ_FFT_SIZE * 2];
	for (int k = 0; k < QMX_IQ_FFT_SIZE; k++) {
		double ph = 2.0 * M_PI * tone_iq_hz * (double)k / QMX_IQ_SAMPLE_RATE;
		float i_s = dc_i + amp * (float)cos(ph);
		float q_s = dc_q + amp * (float)sin(ph);
		if (i_s > 0.99f) i_s = 0.99f; if (i_s < -0.99f) i_s = -0.99f;
		if (q_s > 0.99f) q_s = 0.99f; if (q_s < -0.99f) q_s = -0.99f;
		buf[k * 2 + 0] = (int16_t)(i_s * 32767.0f);
		buf[k * 2 + 1] = (int16_t)(q_s * 32767.0f);
	}
	qmx_iq_fft_push_s16(fft, buf, QMX_IQ_FFT_SIZE, is_tx, 100);
}

int main(void)
{
	const double test_freqs[] = { 0.0, 5000.0, -10000.0, -20000.0 };
	for (size_t t = 0; t < sizeof(test_freqs) / sizeof(test_freqs[0]); t++) {
		qmx_iq_fft_t fft;
		qmx_iq_fft_init(&fft);
		fft.ema_alpha = 1.0f;

		/* Inject strong DC offset to verify DC removal + suppression */
		feed_tone(&fft, test_freqs[t], 0.35f, 0.25f, -0.20f, false);

		rig_spectrum_frame_t frame;
		assert(qmx_iq_fft_get_frame(&fft, &frame));
		assert(frame.count == QMX_IQ_FFT_SIZE);
		assert(frame.valid_min_hz == -36000);
		assert(frame.valid_max_hz == 12000);

		int peak = find_peak_bin(&frame, -1, -1);
		double peak_hz = frame.first_hz + frame.bin_step_hz * (double)peak;
		double err_hz = fabs(peak_hz - test_freqs[t]);
		assert(err_hz <= frame.bin_step_hz * 1.1);

		/* Verify image rejection (> 30 dB below main tone) */
		double iq_hz = test_freqs[t] + QMX_IQ_IF_OFFSET_HZ;
		if (fabs(iq_hz) > 2000.0) {
			double img_rel = -iq_hz - QMX_IQ_IF_OFFSET_HZ;
			int img_bin = (int)llround((img_rel - frame.first_hz) / frame.bin_step_hz);
			if (img_bin >= 2 && img_bin < frame.count - 2) {
				float rej_db = frame.bins_db[peak] - frame.bins_db[img_bin];
				assert(rej_db > 30.0f);
			}
		}

		/* Verify DC spike at -12 kHz is suppressed well below tone */
		int dc_bin = QMX_IQ_FFT_SIZE / 2;
		assert(frame.bins_db[peak] - frame.bins_db[dc_bin] > 35.0f);
	}
	printf("  [PASS] qmx_iq_fft_tones_dc_and_image_rejection\n");

	/* Verify TX blanking suppresses strong input to quiet floor */
	qmx_iq_fft_t fft;
	qmx_iq_fft_init(&fft);
	feed_tone(&fft, 0.0, 0.8f, 0.0f, 0.0f, true);
	rig_spectrum_frame_t tx_frame;
	assert(qmx_iq_fft_get_frame(&fft, &tx_frame));
	assert(tx_frame.is_tx);
	for (int i = 0; i < tx_frame.count; i++) {
		assert(tx_frame.bins_db[i] <= -115.0f);
	}
	printf("  [PASS] qmx_iq_fft_tx_blanking\n");
	printf("QMX IQ FFT suite: 2/2 passed\n");
	return 0;
}
