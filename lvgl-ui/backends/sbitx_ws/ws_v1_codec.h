#ifndef UNIFIED_WS_V1_CODEC_H
#define UNIFIED_WS_V1_CODEC_H

/* Pure-C docs/PROTOCOL.md v1 codec (zero external JSON library dependency).
 * Safely decodes state.snapshot / state.patch / meter / ptt.* / binary 0x01
 * native spectrum frames (48-byte header + int16 tenths-of-dB bins).
 */

#include "rig_backend.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	bool authenticated;
	bool has_lease;
	char lease_id[48];
	uint32_t ttl_ms;
	uint32_t hb_interval_ms;
	uint64_t last_hb_ms;
	uint32_t hb_seq;
	uint32_t req_seq;
	uint32_t watchdog_trips;
	char last_error[96];
	char last_console[160];

	rig_caps_t caps;
	rig_state_t state;
	rig_meter_t meter;
	rig_spectrum_frame_t spec;
	bool has_spectrum;
} ws_v1_codec_t;

void ws_v1_init(ws_v1_codec_t *c);

/* Inbound parsers */
int  ws_v1_parse_json(ws_v1_codec_t *c, const char *json, size_t len, uint64_t now_ms);
int  ws_v1_parse_binary(ws_v1_codec_t *c, const uint8_t *data, size_t len);

/* Outbound encoders (return byte length written or -1 on truncation) */
int  ws_v1_encode_hello(ws_v1_codec_t *c, const char *client, const char *passkey, char *out, size_t out_sz);
int  ws_v1_encode_rig_set_u64(ws_v1_codec_t *c, const char *key, uint64_t val, char *out, size_t out_sz);
int  ws_v1_encode_rig_set_i32(ws_v1_codec_t *c, const char *key, int32_t val, char *out, size_t out_sz);
int  ws_v1_encode_rig_set_bool(ws_v1_codec_t *c, const char *key, bool val, char *out, size_t out_sz);
int  ws_v1_encode_rig_set_str(ws_v1_codec_t *c, const char *key, const char *val, char *out, size_t out_sz);
int  ws_v1_encode_mfk_focus(ws_v1_codec_t *c, const char *ctrl_id, char *out, size_t out_sz);
int  ws_v1_encode_mfk_step(ws_v1_codec_t *c, int32_t ticks, char *out, size_t out_sz);
int  ws_v1_encode_mfk_press(ws_v1_codec_t *c, char *out, size_t out_sz);
int  ws_v1_encode_ptt_acquire(ws_v1_codec_t *c, bool is_tune, uint32_t ttl_ms, char *out, size_t out_sz);
int  ws_v1_encode_ptt_heartbeat(ws_v1_codec_t *c, uint64_t now_ms, char *out, size_t out_sz);
int  ws_v1_encode_ptt_release(ws_v1_codec_t *c, char *out, size_t out_sz);
int  ws_v1_encode_pan_configure(ws_v1_codec_t *c, const rig_pan_config_t *cfg, char *out, size_t out_sz);
int  ws_v1_encode_cw_send(ws_v1_codec_t *c, const char *text, char *out, size_t out_sz);
int  ws_v1_encode_cmd_exec(ws_v1_codec_t *c, const char *cmd, char *out, size_t out_sz);
int  ws_v1_encode_tx_abort(ws_v1_codec_t *c, char *out, size_t out_sz);

/* Returns true if a ptt.heartbeat frame should be sent right now */
bool ws_v1_heartbeat_due(const ws_v1_codec_t *c, uint64_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_WS_V1_CODEC_H */
