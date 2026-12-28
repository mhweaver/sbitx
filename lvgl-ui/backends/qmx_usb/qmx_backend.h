#ifndef UNIFIED_QMX_BACKEND_H
#define UNIFIED_QMX_BACKEND_H

#include "qmx_cat.h"
#include "qmx_iq_fft.h"
#include "rig_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	qmx_serial_write_fn serial_write;
	qmx_serial_read_fn serial_read;
	int (*iq_read_s16)(void *io_ctx, int16_t *stereo_out, int max_frames);
	void (*close_io)(void *io_ctx);
	void *io_ctx;
	bool enable_iq_on_connect;
	const char *rig_label;
} qmx_transport_t;

rig_backend_t *qmx_backend_create(const qmx_transport_t *transport);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_QMX_BACKEND_H */
