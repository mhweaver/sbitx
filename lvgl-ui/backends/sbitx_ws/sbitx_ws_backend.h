#ifndef UNIFIED_SBITX_WS_BACKEND_H
#define UNIFIED_SBITX_WS_BACKEND_H

#include "rig_backend.h"
#include "ws_v1_codec.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	int  (*send_text)(void *io_ctx, const char *json, size_t len);
	void (*poll)(void *io_ctx, uint64_t now_ms);
	void (*close_io)(void *io_ctx);
	void *io_ctx;
	const char *passkey;
	const char *rig_label;
} ws_transport_t;

rig_backend_t *sbitx_ws_backend_create(const ws_transport_t *transport);
void sbitx_ws_backend_on_text(rig_backend_t *b, const char *json, size_t len, uint64_t now_ms);
void sbitx_ws_backend_on_binary(rig_backend_t *b, const uint8_t *data, size_t len);
void sbitx_ws_backend_on_open(rig_backend_t *b);
void sbitx_ws_backend_on_close(rig_backend_t *b);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_SBITX_WS_BACKEND_H */
