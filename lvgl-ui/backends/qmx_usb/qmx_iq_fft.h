#ifndef UNIFIED_QMX_IQ_FFT_H
#define UNIFIED_QMX_IQ_FFT_H

/* Portable 48 kHz Stereo I/Q Panadapter FFT Engine for QRP Labs QMX/QMX+.
 * Self-contained radix-2 Cooley-Tukey FFT (zero FFTW dependency) compiling
 * identically on Linux, ESP32-P4 Tab5, and WebAssembly.
 *
 * Authentic QMX IF geometry:
 *   48 kHz span with dial frequency 12 kHz above center ->
 *   valid spectrum spans [-36000 Hz .. +12000 Hz] relative to dial.
 */

#include "rig_backend.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QMX_IQ_FFT_SIZE     1024
#define QMX_IQ_SAMPLE_RATE  48000.0
#define QMX_IQ_IF_OFFSET_HZ 12000.0

typedef struct {
	float window[QMX_IQ_FFT_SIZE];
	float ring_i[QMX_IQ_FFT_SIZE];
	float ring_q[QMX_IQ_FFT_SIZE];
	int write_pos;
	int samples_since_fft;
	bool has_frame;
	bool swap_iq;
	bool invert_spectrum;
	float ema_alpha;
	float smooth_db[QMX_IQ_FFT_SIZE];
	float tx_blank_db;
	rig_spectrum_frame_t frame;
} qmx_iq_fft_t;

void qmx_iq_fft_init(qmx_iq_fft_t *f);
void qmx_iq_fft_push_s16(qmx_iq_fft_t *f, const int16_t *stereo_iq, int frame_count,
                         bool is_tx, uint64_t now_ms);
void qmx_iq_fft_push_float(qmx_iq_fft_t *f, const float *i_buf, const float *q_buf,
                           int count, bool is_tx, uint64_t now_ms);
bool qmx_iq_fft_get_frame(const qmx_iq_fft_t *f, rig_spectrum_frame_t *out);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_QMX_IQ_FFT_H */
