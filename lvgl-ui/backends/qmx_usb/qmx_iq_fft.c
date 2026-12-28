#include "qmx_iq_fft.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void fft_radix2(float *re, float *im, int n)
{
	/* Bit-reversal permutation */
	int j = 0;
	for (int i = 0; i < n; i++) {
		if (i < j) {
			float tr = re[i]; re[i] = re[j]; re[j] = tr;
			float ti = im[i]; im[i] = im[j]; im[j] = ti;
		}
		int m = n >> 1;
		while (m >= 1 && j >= m) {
			j -= m;
			m >>= 1;
		}
		j += m;
	}

	/* Cooley-Tukey butterflies */
	for (int len = 2; len <= n; len <<= 1) {
		double ang = -2.0 * M_PI / (double)len;
		float wlen_r = (float)cos(ang);
		float wlen_i = (float)sin(ang);
		int half = len >> 1;
		for (int i = 0; i < n; i += len) {
			float wr = 1.0f;
			float wi = 0.0f;
			for (int k = 0; k < half; k++) {
				int u = i + k;
				int v = u + half;
				float tr = wr * re[v] - wi * im[v];
				float ti = wr * im[v] + wi * re[v];
				re[v] = re[u] - tr;
				im[v] = im[u] - ti;
				re[u] += tr;
				im[u] += ti;
				float nwr = wr * wlen_r - wi * wlen_i;
				wi = wr * wlen_i + wi * wlen_r;
				wr = nwr;
			}
		}
	}
}

void qmx_iq_fft_init(qmx_iq_fft_t *f)
{
	memset(f, 0, sizeof(*f));
	for (int i = 0; i < QMX_IQ_FFT_SIZE; i++) {
		f->window[i] = 0.5f * (1.0f - (float)cos(2.0 * M_PI * (double)i / (double)(QMX_IQ_FFT_SIZE - 1)));
		f->smooth_db[i] = -112.0f;
	}
	f->ema_alpha = 0.35f;
	f->tx_blank_db = -118.0f;
}

static void qmx_iq_fft_compute(qmx_iq_fft_t *f, bool is_tx, uint64_t now_ms)
{
	const int n = QMX_IQ_FFT_SIZE;
	const double bin_hz = QMX_IQ_SAMPLE_RATE / (double)n; /* 46.875 Hz/bin */

	f->frame.count = n;
	f->frame.first_hz = -QMX_IQ_SAMPLE_RATE * 0.5 - QMX_IQ_IF_OFFSET_HZ; /* -36000 Hz */
	f->frame.bin_step_hz = bin_hz;
	f->frame.fft_bins = n;
	f->frame.decimation = 1;
	f->frame.valid_min_hz = -36000;
	f->frame.valid_max_hz = 12000;
	f->frame.sample_end_ms = now_ms;
	f->frame.is_tx = is_tx;
	f->frame.is_cw = false;

	if (is_tx) {
		/* Blank panadapter cleanly during TX to avoid ADC overload noise */
		for (int i = 0; i < n; i++) {
			f->smooth_db[i] = f->tx_blank_db;
			f->frame.bins_db[i] = f->tx_blank_db;
		}
		f->has_frame = true;
		return;
	}

	float re[QMX_IQ_FFT_SIZE];
	float im[QMX_IQ_FFT_SIZE];
	double mean_i = 0.0, mean_q = 0.0;
	for (int k = 0; k < n; k++) {
		int idx = (f->write_pos + k) & (n - 1);
		mean_i += f->ring_i[idx];
		mean_q += f->ring_q[idx];
	}
	mean_i /= (double)n;
	mean_q /= (double)n;

	for (int k = 0; k < n; k++) {
		int idx = (f->write_pos + k) & (n - 1);
		float s_i = (f->ring_i[idx] - (float)mean_i) * f->window[k];
		float s_q = (f->ring_q[idx] - (float)mean_q) * f->window[k];
		if (f->swap_iq) {
			float tmp = s_i; s_i = s_q; s_q = tmp;
		}
		if (f->invert_spectrum) s_q = -s_q;
		re[k] = s_i;
		im[k] = s_q;
	}

	fft_radix2(re, im, n);

	/* Compute centered FFT power spectrum (bin n/2 = DC = -12 kHz relative to dial) */
	float mag_db[QMX_IQ_FFT_SIZE];
	const float norm = 2.0f / (float)n; /* compensates Hann coherent gain ~0.5 */
	for (int k = 0; k < n; k++) {
		int shifted = (k + n / 2) & (n - 1);
		float mr = re[shifted] * norm;
		float mi = im[shifted] * norm;
		float pwr = mr * mr + mi * mi;
		float db = 10.0f * log10f(pwr + 1e-13f) - 18.0f;
		if (db < -120.0f) db = -120.0f;
		if (db > -20.0f) db = -20.0f;
		mag_db[k] = db;
	}

	/* Suppress residual DC spike at center bin (n/2) by neighbor interpolation */
	int dc = n / 2;
	float interp = 0.5f * (mag_db[dc - 2] + mag_db[dc + 2]);
	mag_db[dc - 1] = interp;
	mag_db[dc] = interp;
	mag_db[dc + 1] = interp;

	float a = f->ema_alpha;
	for (int k = 0; k < n; k++) {
		if (!f->has_frame) f->smooth_db[k] = mag_db[k];
		else f->smooth_db[k] = f->smooth_db[k] * (1.0f - a) + mag_db[k] * a;
		f->frame.bins_db[k] = f->smooth_db[k];
	}
	f->has_frame = true;
}

void qmx_iq_fft_push_s16(qmx_iq_fft_t *f, const int16_t *stereo_iq, int frame_count,
                         bool is_tx, uint64_t now_ms)
{
	if (!f || !stereo_iq || frame_count <= 0) return;
	const float inv = 1.0f / 32768.0f;
	for (int i = 0; i < frame_count; i++) {
		f->ring_i[f->write_pos] = (float)stereo_iq[i * 2] * inv;
		f->ring_q[f->write_pos] = (float)stereo_iq[i * 2 + 1] * inv;
		f->write_pos = (f->write_pos + 1) & (QMX_IQ_FFT_SIZE - 1);
		f->samples_since_fft++;
	}
	if (f->samples_since_fft >= QMX_IQ_FFT_SIZE / 2) {
		f->samples_since_fft = 0;
		qmx_iq_fft_compute(f, is_tx, now_ms);
	}
}

void qmx_iq_fft_push_float(qmx_iq_fft_t *f, const float *i_buf, const float *q_buf,
                           int count, bool is_tx, uint64_t now_ms)
{
	if (!f || !i_buf || !q_buf || count <= 0) return;
	for (int i = 0; i < count; i++) {
		f->ring_i[f->write_pos] = i_buf[i];
		f->ring_q[f->write_pos] = q_buf[i];
		f->write_pos = (f->write_pos + 1) & (QMX_IQ_FFT_SIZE - 1);
		f->samples_since_fft++;
	}
	if (f->samples_since_fft >= QMX_IQ_FFT_SIZE / 2) {
		f->samples_since_fft = 0;
		qmx_iq_fft_compute(f, is_tx, now_ms);
	}
}

bool qmx_iq_fft_get_frame(const qmx_iq_fft_t *f, rig_spectrum_frame_t *out)
{
	if (!f || !out || !f->has_frame) return false;
	*out = f->frame;
	return true;
}
