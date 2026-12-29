#include "sbitx_ws_backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	ws_transport_t tr;
	ws_v1_codec_t codec;
	char passkey[64];
} ws_ctx_t;

static int send_encoded(ws_ctx_t *w, const char *buf, int n)
{
	if (n <= 0 || !w->tr.send_text) return -1;
	return w->tr.send_text(w->tr.io_ctx, buf, (size_t)n);
}

static int ws_poll(rig_backend_t *b, uint64_t now_ms)
{
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	if (w->tr.poll) w->tr.poll(w->tr.io_ctx, now_ms);
	if (ws_v1_heartbeat_due(&w->codec, now_ms)) {
		char buf[192];
		int n = ws_v1_encode_ptt_heartbeat(&w->codec, now_ms, buf, sizeof(buf));
		send_encoded(w, buf, n);
	}
	return 0;
}

static void ws_destroy(rig_backend_t *b)
{
	if (!b) return;
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	if (w) {
		if (w->codec.has_lease) {
			char buf[192];
			int n = ws_v1_encode_ptt_release(&w->codec, buf, sizeof(buf));
			send_encoded(w, buf, n);
		}
		if (w->tr.close_io) w->tr.close_io(w->tr.io_ctx);
		free(w);
	}
	free(b);
}

static void ws_get_caps(rig_backend_t *b, rig_caps_t *out) { *out = ((ws_ctx_t *)b->ctx)->codec.caps; }
static void ws_get_state(rig_backend_t *b, rig_state_t *out) { *out = ((ws_ctx_t *)b->ctx)->codec.state; }
static void ws_get_meter(rig_backend_t *b, rig_meter_t *out) { *out = ((ws_ctx_t *)b->ctx)->codec.meter; }

static bool ws_get_spectrum(rig_backend_t *b, rig_spectrum_frame_t *out)
{
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	if (!w->codec.has_spectrum) return false;
	*out = w->codec.spec;
	return true;
}

static int ws_set_u64(rig_backend_t *b, const char *k, uint64_t v) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[192]; return send_encoded(w, buf, ws_v1_encode_rig_set_u64(&w->codec, k, v, buf, sizeof(buf))); }
static int ws_set_i32(rig_backend_t *b, const char *k, int32_t v) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[192]; return send_encoded(w, buf, ws_v1_encode_rig_set_i32(&w->codec, k, v, buf, sizeof(buf))); }
static int ws_set_bool(rig_backend_t *b, const char *k, bool v) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[192]; return send_encoded(w, buf, ws_v1_encode_rig_set_bool(&w->codec, k, v, buf, sizeof(buf))); }
static int ws_set_str(rig_backend_t *b, const char *k, const char *v) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[256]; return send_encoded(w, buf, ws_v1_encode_rig_set_str(&w->codec, k, v, buf, sizeof(buf))); }

static int ws_set_freq(rig_backend_t *b, uint64_t f) { return ws_set_u64(b, "freq_hz", f); }
static int ws_set_mode(rig_backend_t *b, const char *m) { return ws_set_str(b, "mode", m); }
static int ws_set_band(rig_backend_t *b, const char *bnd) { return ws_set_str(b, "band", bnd); }
static int ws_vfo_swap(rig_backend_t *b) { return ws_set_bool(b, "vfo_swap", true); }
static int ws_set_vfo_lock(rig_backend_t *b, bool l) { return ws_set_bool(b, "vfo_lock", l); }
static int ws_set_step(rig_backend_t *b, int32_t s) { return ws_set_i32(b, "step_hz", s); }
static int ws_set_bw(rig_backend_t *b, int32_t lo, int32_t hi) { ws_set_i32(b, "bw_low_hz", lo); return ws_set_i32(b, "bw_high_hz", hi); }
static int ws_set_af_gain(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "af_gain", v); }
static int ws_set_mute(rig_backend_t *b, bool v) { return ws_set_bool(b, "mute", v); }
static int ws_set_if_gain(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "if_gain", v); }
static int ws_set_agc(rig_backend_t *b, const char *v) { return ws_set_str(b, "agc", v); }
static int ws_set_drive(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "drive", v); }
static int ws_set_mic(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "mic_gain", v); }
static int ws_set_comp(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "comp", v); }
static int ws_set_cessb(rig_backend_t *b, bool v) { return ws_set_bool(b, "cessb", v); }
static int ws_set_rit(rig_backend_t *b, bool on, int32_t hz) { ws_set_bool(b, "rit_on", on); return ws_set_i32(b, "rit_hz", hz); }
static int ws_set_split(rig_backend_t *b, bool v) { return ws_set_bool(b, "split", v); }
static int ws_set_nr(rig_backend_t *b, bool v) { return ws_set_bool(b, "nr", v); }
static int ws_set_nb(rig_backend_t *b, bool v) { return ws_set_bool(b, "nb", v); }
static int ws_set_apf(rig_backend_t *b, bool v) { return ws_set_bool(b, "apf", v); }
static int ws_set_notch(rig_backend_t *b, bool on, int32_t hz) { ws_set_bool(b, "notch_on", on); return ws_set_i32(b, "notch_hz", hz); }
static int ws_set_squelch(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "squelch", v); }
static int ws_set_wpm(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "wpm", v); }
static int ws_set_pitch(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "pitch_hz", v); }
static int ws_set_sidetone(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "sidetone", v); }
static int ws_set_txmon(rig_backend_t *b, int32_t v) { return ws_set_i32(b, "txmon", v); }
static int ws_set_tx_eq(rig_backend_t *b, bool v) { return ws_set_bool(b, "tx_eq", v); }
static int ws_set_rx_eq(rig_backend_t *b, bool v) { return ws_set_bool(b, "rx_eq", v); }
static int ws_set_cw_decode(rig_backend_t *b, bool v) { return ws_set_bool(b, "cw_decode", v); }
static int ws_set_rec(rig_backend_t *b, bool v) { return ws_set_bool(b, "rec", v); }

static int ws_set_station(rig_backend_t *b, const char *call, const char *grid,
                          const char *pota, const char *sota, const char *iota)
{
	if (call) ws_set_str(b, "mycall", call);
	if (grid) ws_set_str(b, "mygrid", grid);
	if (pota) ws_set_str(b, "pota_ref", pota);
	if (sota) ws_set_str(b, "sota_ref", sota);
	if (iota) ws_set_str(b, "iota_ref", iota);
	return 0;
}

static int ws_set_watchdog_ms(rig_backend_t *b, uint32_t ms) { return ws_set_i32(b, "watchdog_ms", (int32_t)ms); }

static int ws_set_mfk_target(rig_backend_t *b, const char *id) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[192]; return send_encoded(w, buf, ws_v1_encode_mfk_focus(&w->codec, id, buf, sizeof(buf))); }
static int ws_apply_mfk_delta(rig_backend_t *b, int32_t ticks) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[192]; return send_encoded(w, buf, ws_v1_encode_mfk_step(&w->codec, ticks, buf, sizeof(buf))); }
static int ws_mfk_press(rig_backend_t *b) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[192]; return send_encoded(w, buf, ws_v1_encode_mfk_press(&w->codec, buf, sizeof(buf))); }

static int ws_ptt_set(rig_backend_t *b, bool tx_on, bool is_tune)
{
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	char buf[192];
	if (tx_on) return send_encoded(w, buf, ws_v1_encode_ptt_acquire(&w->codec, is_tune, w->codec.state.watchdog_ms, buf, sizeof(buf)));
	return send_encoded(w, buf, ws_v1_encode_ptt_release(&w->codec, buf, sizeof(buf)));
}

static int ws_ptt_heartbeat(rig_backend_t *b)
{
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	if (!w->codec.has_lease) return 0;
	char buf[192];
	return send_encoded(w, buf, ws_v1_encode_ptt_heartbeat(&w->codec, w->codec.last_hb_ms + w->codec.hb_interval_ms, buf, sizeof(buf)));
}

static int ws_tx_abort(rig_backend_t *b) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[192]; return send_encoded(w, buf, ws_v1_encode_tx_abort(&w->codec, buf, sizeof(buf))); }
static int ws_pan_configure(rig_backend_t *b, const rig_pan_config_t *cfg) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[256]; return send_encoded(w, buf, ws_v1_encode_pan_configure(&w->codec, cfg, buf, sizeof(buf))); }
static int ws_cw_send(rig_backend_t *b, const char *text) { ws_ctx_t *w = (ws_ctx_t *)b->ctx; char buf[256]; return send_encoded(w, buf, ws_v1_encode_cw_send(&w->codec, text, buf, sizeof(buf))); }

static int ws_cmd_exec(rig_backend_t *b, const char *cmd, char *reply, size_t reply_sz)
{
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	char buf[256];
	int rc = send_encoded(w, buf, ws_v1_encode_cmd_exec(&w->codec, cmd, buf, sizeof(buf)));
	if (reply && reply_sz > 0)
		snprintf(reply, reply_sz, "%s", w->codec.last_console[0] ? w->codec.last_console : "SENT");
	return rc;
}

static int ws_digi_send(rig_backend_t *b, const char *text)
{
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	if (!text || !text[0]) return -1;
	if (!strcmp(w->codec.state.mode, "CW") || !strcmp(w->codec.state.mode, "CWR"))
		return ws_cw_send(b, text);
	char cmd[192];
	snprintf(cmd, sizeof(cmd), "tx %s", text);
	return ws_cmd_exec(b, cmd, NULL, 0);
}

static const rig_backend_ops_t g_ws_ops = {
	.poll = ws_poll,
	.destroy = ws_destroy,
	.get_caps = ws_get_caps,
	.get_state = ws_get_state,
	.get_meter = ws_get_meter,
	.get_spectrum = ws_get_spectrum,
	.set_freq = ws_set_freq,
	.set_mode = ws_set_mode,
	.set_band = ws_set_band,
	.vfo_swap = ws_vfo_swap,
	.set_vfo_lock = ws_set_vfo_lock,
	.set_step = ws_set_step,
	.set_bw = ws_set_bw,
	.set_af_gain = ws_set_af_gain,
	.set_mute = ws_set_mute,
	.set_if_gain = ws_set_if_gain,
	.set_agc = ws_set_agc,
	.set_drive = ws_set_drive,
	.set_mic_gain = ws_set_mic,
	.set_comp = ws_set_comp,
	.set_cessb = ws_set_cessb,
	.set_rit = ws_set_rit,
	.set_split = ws_set_split,
	.set_nr = ws_set_nr,
	.set_nb = ws_set_nb,
	.set_apf = ws_set_apf,
	.set_notch = ws_set_notch,
	.set_squelch = ws_set_squelch,
	.set_wpm = ws_set_wpm,
	.set_pitch = ws_set_pitch,
	.set_sidetone = ws_set_sidetone,
	.set_txmon = ws_set_txmon,
	.set_tx_eq = ws_set_tx_eq,
	.set_rx_eq = ws_set_rx_eq,
	.set_cw_decode = ws_set_cw_decode,
	.set_rec = ws_set_rec,
	.set_station = ws_set_station,
	.set_watchdog_ms = ws_set_watchdog_ms,
	.set_mfk_target = ws_set_mfk_target,
	.apply_mfk_delta = ws_apply_mfk_delta,
	.mfk_press = ws_mfk_press,
	.ptt_set = ws_ptt_set,
	.ptt_heartbeat = ws_ptt_heartbeat,
	.tx_abort = ws_tx_abort,
	.pan_configure = ws_pan_configure,
	.cw_send = ws_cw_send,
	.digi_send = ws_digi_send,
	.cmd_exec = ws_cmd_exec,
};

rig_backend_t *sbitx_ws_backend_create(const ws_transport_t *transport)
{
	if (!transport) return NULL;
	rig_backend_t *b = (rig_backend_t *)calloc(1, sizeof(*b));
	ws_ctx_t *w = (ws_ctx_t *)calloc(1, sizeof(*w));
	if (!b || !w) {
		free(b);
		free(w);
		return NULL;
	}
	b->ops = &g_ws_ops;
	b->ctx = w;
	w->tr = *transport;
	ws_v1_init(&w->codec);
	snprintf(w->passkey, sizeof(w->passkey), "%s", transport->passkey ? transport->passkey : "123");
	if (transport->rig_label)
		snprintf(w->codec.caps.rig_label, sizeof(w->codec.caps.rig_label), "%s", transport->rig_label);
	return b;
}

void sbitx_ws_backend_on_open(rig_backend_t *b)
{
	if (!b) return;
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	char buf[256];
	send_encoded(w, buf, ws_v1_encode_hello(&w->codec, "lvgl-ui", w->passkey, buf, sizeof(buf)));
}

void sbitx_ws_backend_on_close(rig_backend_t *b)
{
	if (!b) return;
	ws_ctx_t *w = (ws_ctx_t *)b->ctx;
	w->codec.authenticated = false;
	w->codec.caps.cat_connected = false;
	w->codec.caps.iq_streaming = false;
	w->codec.has_lease = false;
	w->codec.lease_id[0] = '\0';
	w->codec.state.tx = false;
	w->codec.state.tune = false;
	w->codec.meter.tx = false;
}

void sbitx_ws_backend_on_text(rig_backend_t *b, const char *json, size_t len, uint64_t now_ms)
{
	if (!b) return;
	ws_v1_parse_json(&((ws_ctx_t *)b->ctx)->codec, json, len, now_ms);
}

void sbitx_ws_backend_on_binary(rig_backend_t *b, const uint8_t *data, size_t len)
{
	if (!b) return;
	ws_v1_parse_binary(&((ws_ctx_t *)b->ctx)->codec, data, len);
}
