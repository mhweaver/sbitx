#include "ws_v1_codec.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t rd_u16_le(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint64_t rd_u64_le(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 0; i < 8; i++) v |= ((uint64_t)p[i] << (8 * i));
	return v;
}

static double rd_f64_le(const uint8_t *p)
{
	uint64_t bits = rd_u64_le(p);
	double d = 0.0;
	memcpy(&d, &bits, sizeof(d));
	return d;
}

static void json_escape_copy(const char *src, char *dst, size_t dst_sz)
{
	size_t o = 0;
	if (!dst || dst_sz == 0) return;
	if (!src) { dst[0] = '\0'; return; }
	for (size_t i = 0; src[i] && o + 2 < dst_sz; i++) {
		char c = src[i];
		if (c == '"' || c == '\\') {
			if (o + 3 >= dst_sz) break;
			dst[o++] = '\\';
			dst[o++] = c;
		} else if ((unsigned char)c >= 0x20) {
			dst[o++] = c;
		}
	}
	dst[o] = '\0';
}

/* Minimal, bounds-safe flat JSON key lookup (handles strings, numbers, booleans). */
static const char *find_json_value(const char *json, size_t len, const char *key)
{
	char pat[64];
	int pn = snprintf(pat, sizeof(pat), "\"%s\"", key);
	if (pn <= 0 || (size_t)pn >= len) return NULL;
	const char *end = json + len;
	const char *p = json;
	while (p + pn < end) {
		const char *hit = NULL;
		for (const char *q = p; q + pn <= end; q++) {
			if (memcmp(q, pat, (size_t)pn) == 0) { hit = q; break; }
		}
		if (!hit) return NULL;
		const char *v = hit + pn;
		while (v < end && (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n')) v++;
		if (v < end && *v == ':') {
			v++;
			while (v < end && (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n')) v++;
			return v < end ? v : NULL;
		}
		p = hit + 1;
	}
	return NULL;
}

static bool json_get_str(const char *json, size_t len, const char *key, char *out, size_t out_sz)
{
	const char *v = find_json_value(json, len, key);
	if (!v || *v != '"') return false;
	const char *end = json + len;
	v++;
	size_t o = 0;
	while (v < end && *v != '"') {
		if (*v == '\\' && v + 1 < end) {
			v++;
		}
		if (o + 1 < out_sz) out[o++] = *v;
		v++;
	}
	if (out_sz > 0) out[o] = '\0';
	return true;
}

static bool json_get_num(const char *json, size_t len, const char *key, double *out)
{
	const char *v = find_json_value(json, len, key);
	if (!v) return false;
	if (!(isdigit((unsigned char)*v) || *v == '-' || *v == '+')) return false;
	char buf[64];
	const char *end = json + len;
	size_t n = 0;
	while (v + n < end && n + 1 < sizeof(buf)) {
		char ch = v[n];
		if (isdigit((unsigned char)ch) || ch == '-' || ch == '+' || ch == '.' || ch == 'e' || ch == 'E')
			buf[n++] = ch;
		else
			break;
	}
	buf[n] = '\0';
	*out = strtod(buf, NULL);
	return true;
}

static bool json_get_bool(const char *json, size_t len, const char *key, bool *out)
{
	const char *v = find_json_value(json, len, key);
	if (!v) return false;
	size_t rem = (size_t)((json + len) - v);
	if (rem >= 4 && memcmp(v, "true", 4) == 0) { *out = true; return true; }
	if (rem >= 5 && memcmp(v, "false", 5) == 0) { *out = false; return true; }
	return false;
}

void ws_v1_init(ws_v1_codec_t *c)
{
	memset(c, 0, sizeof(*c));
	c->caps.profile = RIG_PROFILE_SBITX;
	snprintf(c->caps.rig_id, sizeof(c->caps.rig_id), "sbitx");
	snprintf(c->caps.rig_label, sizeof(c->caps.rig_label), "sBitx WS Remote");
	c->caps.rx_panadapter = true;
	c->caps.tx_panadapter = true;
	c->caps.ftx_queue = true;
	c->caps.native_span_hz = 96000;
	c->caps.iq_if_offset_hz = 0;
	c->caps.control_mask = rig_caps_mask_sbitx();

	c->state.vfo_active = 'A';
	c->state.freq_hz = 14074000ULL;
	c->state.vfo_a_hz = 14074000ULL;
	c->state.vfo_b_hz = 7074000ULL;
	snprintf(c->state.mode, sizeof(c->state.mode), "FT8");
	snprintf(c->state.band, sizeof(c->state.band), "20M");
	c->state.step_hz = 100;
	c->state.bw_low_hz = 200;
	c->state.bw_high_hz = 3000;
	c->state.af_gain = 60;
	c->state.if_gain = 60;
	c->state.drive = 40;
	c->state.wpm = 18;
	c->state.pitch_hz = 700;
	snprintf(c->state.agc, sizeof(c->state.agc), "SLOW");
	snprintf(c->state.tx_source, sizeof(c->state.tx_source), "none");
	snprintf(c->state.mfk_target, sizeof(c->state.mfk_target), "AF");
	c->state.watchdog_ms = 5000;
	c->ttl_ms = 5000;
	c->hb_interval_ms = 1000;
}

static void apply_state_fields(ws_v1_codec_t *c, const char *p, size_t n)
{
	double d = 0.0;
	bool b = false;
	char s[48];

	if (json_get_str(p, n, "vfo_active", s, sizeof(s)) && s[0]) c->state.vfo_active = s[0];
	if (json_get_num(p, n, "vfo_a_hz", &d)) c->state.vfo_a_hz = (uint64_t)(d + 0.5);
	if (json_get_num(p, n, "vfo_b_hz", &d)) c->state.vfo_b_hz = (uint64_t)(d + 0.5);
	if (json_get_str(p, n, "vfo_a_mode", s, sizeof(s))) snprintf(c->state.vfo_a_mode, sizeof(c->state.vfo_a_mode), "%s", s);
	if (json_get_str(p, n, "vfo_b_mode", s, sizeof(s))) snprintf(c->state.vfo_b_mode, sizeof(c->state.vfo_b_mode), "%s", s);
	if (json_get_bool(p, n, "vfo_lock", &b)) c->state.vfo_lock = b;
	if (json_get_num(p, n, "freq_hz", &d)) c->state.freq_hz = (uint64_t)(d + 0.5);
	if (json_get_str(p, n, "mode", s, sizeof(s))) snprintf(c->state.mode, sizeof(c->state.mode), "%s", s);
	if (json_get_str(p, n, "band", s, sizeof(s))) snprintf(c->state.band, sizeof(c->state.band), "%s", s);
	if (json_get_num(p, n, "step_hz", &d)) c->state.step_hz = (int32_t)d;
	if (json_get_num(p, n, "bw_low_hz", &d)) c->state.bw_low_hz = (int32_t)d;
	if (json_get_num(p, n, "bw_high_hz", &d)) c->state.bw_high_hz = (int32_t)d;
	if (json_get_num(p, n, "af_gain", &d)) c->state.af_gain = (int32_t)d;
	if (json_get_bool(p, n, "mute", &b)) c->state.mute = b;
	if (json_get_bool(p, n, "rec", &b)) c->state.rec = b;
	if (json_get_num(p, n, "if_gain", &d)) c->state.if_gain = (int32_t)d;
	if (json_get_str(p, n, "agc", s, sizeof(s))) snprintf(c->state.agc, sizeof(c->state.agc), "%s", s);
	if (json_get_num(p, n, "drive", &d)) c->state.drive = (int32_t)d;
	if (json_get_num(p, n, "mic_gain", &d)) c->state.mic_gain = (int32_t)d;
	if (json_get_num(p, n, "comp", &d)) c->state.comp = (int32_t)d;
	if (json_get_bool(p, n, "cessb", &b)) c->state.cessb = b;
	if (json_get_bool(p, n, "rit_on", &b)) c->state.rit_on = b;
	if (json_get_num(p, n, "rit_hz", &d)) c->state.rit_hz = (int32_t)d;
	if (json_get_bool(p, n, "split", &b)) c->state.split = b;
	if (json_get_bool(p, n, "nr", &b)) c->state.nr = b;
	if (json_get_bool(p, n, "nb", &b)) c->state.nb = b;
	if (json_get_bool(p, n, "apf", &b)) c->state.apf = b;
	if (json_get_bool(p, n, "notch_on", &b)) c->state.notch_on = b;
	if (json_get_num(p, n, "notch_hz", &d)) c->state.notch_hz = (int32_t)d;
	if (json_get_bool(p, n, "tx_eq", &b)) c->state.tx_eq = b;
	if (json_get_bool(p, n, "rx_eq", &b)) c->state.rx_eq = b;
	if (json_get_bool(p, n, "cw_decode", &b)) c->state.cw_decode = b;
	if (json_get_num(p, n, "squelch", &d)) c->state.squelch = (int32_t)d;
	if (json_get_num(p, n, "wpm", &d)) c->state.wpm = (int32_t)d;
	if (json_get_num(p, n, "pitch_hz", &d)) c->state.pitch_hz = (int32_t)d;
	if (json_get_num(p, n, "sidetone", &d)) c->state.sidetone = (int32_t)d;
	if (json_get_num(p, n, "txmon", &d)) c->state.txmon = (int32_t)d;
	if (json_get_bool(p, n, "tx", &b)) { c->state.tx = b; c->meter.tx = b; }
	if (json_get_bool(p, n, "tune", &b)) c->state.tune = b;
	if (json_get_bool(p, n, "vswr_tripped", &b)) c->state.vswr_tripped = b;
	if (json_get_str(p, n, "tx_source", s, sizeof(s))) snprintf(c->state.tx_source, sizeof(c->state.tx_source), "%s", s);
	if (json_get_str(p, n, "mfk_target", s, sizeof(s))) snprintf(c->state.mfk_target, sizeof(c->state.mfk_target), "%s", s);
	if (json_get_str(p, n, "mycall", s, sizeof(s))) snprintf(c->state.mycall, sizeof(c->state.mycall), "%s", s);
	if (json_get_str(p, n, "mygrid", s, sizeof(s))) snprintf(c->state.mygrid, sizeof(c->state.mygrid), "%s", s);
	if (json_get_str(p, n, "pota_ref", s, sizeof(s))) snprintf(c->state.pota_ref, sizeof(c->state.pota_ref), "%s", s);
	if (json_get_str(p, n, "sota_ref", s, sizeof(s))) snprintf(c->state.sota_ref, sizeof(c->state.sota_ref), "%s", s);
	if (json_get_str(p, n, "iota_ref", s, sizeof(s))) snprintf(c->state.iota_ref, sizeof(c->state.iota_ref), "%s", s);
	if (json_get_num(p, n, "watchdog_ms", &d)) c->state.watchdog_ms = (uint32_t)d;
	c->state.state_version++;
}

int ws_v1_parse_json(ws_v1_codec_t *c, const char *json, size_t len, uint64_t now_ms)
{
	if (!c || !json || len == 0) return -1;
	char type[48] = "";
	if (!json_get_str(json, len, "type", type, sizeof(type))) return -1;

	const char *pl = find_json_value(json, len, "payload");
	const char *sub = (pl && *pl == '{') ? pl : json;
	size_t sub_len = (size_t)((json + len) - sub);

	if (!strcmp(type, "session.welcome")) {
		c->authenticated = true;
		c->caps.cat_connected = true;
		char rig_id[32];
		if (json_get_str(sub, sub_len, "rig_id", rig_id, sizeof(rig_id))) {
			snprintf(c->caps.rig_id, sizeof(c->caps.rig_id), "%s", rig_id);
			if (!strcmp(rig_id, "qmx") || !strcmp(rig_id, "qmx+")) {
				c->caps.profile = RIG_PROFILE_QMX;
				c->caps.control_mask = rig_caps_mask_qmx();
				c->caps.native_span_hz = 48000;
				c->caps.iq_if_offset_hz = 12000;
			}
		}
		double wd = 0;
		if (json_get_num(sub, sub_len, "watchdog_default_ms", &wd) && wd >= 1000)
			c->state.watchdog_ms = (uint32_t)wd;
	} else if (!strcmp(type, "state.snapshot") || !strcmp(type, "state.patch")) {
		apply_state_fields(c, sub, sub_len);
	} else if (!strcmp(type, "meter")) {
		double d = 0;
		bool b = false;
		if (json_get_num(sub, sub_len, "s_units", &d)) c->meter.s_units = (float)d;
		if (json_get_num(sub, sub_len, "s_over_db", &d)) c->meter.s_over_db = (float)d;
		if (json_get_num(sub, sub_len, "s_dbm", &d)) c->meter.s_dbm = (float)d;
		if (json_get_num(sub, sub_len, "fwd_w", &d)) c->meter.fwd_w = (float)d;
		if (json_get_num(sub, sub_len, "vswr", &d)) c->meter.vswr = (float)d;
		if (json_get_num(sub, sub_len, "alc", &d)) c->meter.alc = (float)d;
		if (json_get_num(sub, sub_len, "volts", &d)) c->meter.volts = (float)d;
		if (json_get_num(sub, sub_len, "amps", &d)) c->meter.amps = (float)d;
		if (json_get_num(sub, sub_len, "voip_dbfs", &d)) c->meter.voip_dbfs = (float)d;
		if (json_get_bool(sub, sub_len, "tx", &b)) c->meter.tx = b;
	} else if (!strcmp(type, "ptt.granted")) {
		c->has_lease = true;
		c->last_hb_ms = now_ms;
		c->hb_seq = 0;
		json_get_str(sub, sub_len, "lease_id", c->lease_id, sizeof(c->lease_id));
		double d = 0;
		if (json_get_num(sub, sub_len, "ttl_ms", &d) && d >= 500) c->ttl_ms = (uint32_t)d;
		if (json_get_num(sub, sub_len, "heartbeat_interval_ms", &d) && d >= 100) c->hb_interval_ms = (uint32_t)d;
		else c->hb_interval_ms = c->ttl_ms / 3;
	} else if (!strcmp(type, "ptt.watchdog_trip")) {
		c->has_lease = false;
		c->lease_id[0] = '\0';
		c->state.tx = false;
		c->state.tune = false;
		c->meter.tx = false;
		c->watchdog_trips++;
		char reason[48] = "timeout";
		json_get_str(sub, sub_len, "reason", reason, sizeof(reason));
		snprintf(c->last_console, sizeof(c->last_console), "WATCHDOG TRIP: %s", reason);
		c->state.state_version++;
	} else if (!strcmp(type, "cmd.output")) {
		json_get_str(sub, sub_len, "text", c->last_console, sizeof(c->last_console));
	} else if (!strcmp(type, "error")) {
		char code[32] = "ERR", msg[64] = "";
		json_get_str(sub, sub_len, "code", code, sizeof(code));
		json_get_str(sub, sub_len, "message", msg, sizeof(msg));
		snprintf(c->last_error, sizeof(c->last_error), "%s: %s", code, msg);
	}
	return 0;
}

/* Matches daemon/ws_protocol.c pump_spectrum_frames() byte-for-byte:
 * 48-byte LE header + count * int16_t LE (tenths of a dB). */
int ws_v1_parse_binary(ws_v1_codec_t *c, const uint8_t *data, size_t len)
{
	if (!c || !data || len < 48) return -1;
	if (data[0] != 0x01) return 0; /* Only spectrum frames decoded here */

	uint8_t flags = data[1];
	uint16_t count = rd_u16_le(data + 2);
	uint16_t fft_bins = rd_u16_le(data + 4);
	uint16_t decimation = rd_u16_le(data + 6);
	if (count == 0 || count > RIG_SPECTRUM_MAX_BINS) return -1;
	if (48u + (size_t)count * 2u > len) return -1;

	double first_hz = rd_f64_le(data + 8);
	double bin_step_hz = rd_f64_le(data + 16);
	uint64_t sample_end_ms = rd_u64_le(data + 40);

	c->spec.count = (int32_t)count;
	c->spec.fft_bins = (int32_t)fft_bins;
	c->spec.decimation = (int32_t)decimation;
	c->spec.first_hz = first_hz;
	c->spec.bin_step_hz = bin_step_hz;
	c->spec.sample_end_ms = sample_end_ms;
	c->spec.is_tx = (flags & 1u) != 0;
	c->spec.is_cw = (flags & 2u) != 0;

	double last_hz = first_hz + bin_step_hz * (double)(count - 1);
	double lo = first_hz < last_hz ? first_hz : last_hz;
	double hi = first_hz > last_hz ? first_hz : last_hz;
	c->spec.valid_min_hz = (int32_t)lo;
	c->spec.valid_max_hz = (int32_t)hi;

	for (int i = 0; i < (int)count; i++) {
		int16_t tenths = (int16_t)rd_u16_le(data + 48 + i * 2);
		c->spec.bins_db[i] = (float)tenths * 0.1f;
	}
	c->has_spectrum = true;
	c->caps.iq_streaming = true;
	return 1;
}

static int fmt_checked(char *out, size_t out_sz, int n)
{
	if (n < 0 || (size_t)n >= out_sz) return -1;
	return n;
}

int ws_v1_encode_hello(ws_v1_codec_t *c, const char *client, const char *passkey, char *out, size_t out_sz)
{
	char ec[64], ep[64];
	json_escape_copy(client ? client : "lvgl-ui", ec, sizeof(ec));
	json_escape_copy(passkey ? passkey : "", ep, sizeof(ep));
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"session.hello\",\"id\":\"%u\",\"payload\":{"
		"\"client\":\"%s\",\"client_version\":\"0.2.0\",\"passkey\":\"%s\","
		"\"subscriptions\":[\"state\",\"meter\",\"console\",\"digi\",\"spectrum\"]}}",
		++c->req_seq, ec, ep));
}

int ws_v1_encode_rig_set_u64(ws_v1_codec_t *c, const char *key, uint64_t val, char *out, size_t out_sz)
{
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"rig.set\",\"id\":\"%u\",\"payload\":{\"%s\":%llu}}",
		++c->req_seq, key, (unsigned long long)val));
}

int ws_v1_encode_rig_set_i32(ws_v1_codec_t *c, const char *key, int32_t val, char *out, size_t out_sz)
{
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"rig.set\",\"id\":\"%u\",\"payload\":{\"%s\":%d}}",
		++c->req_seq, key, (int)val));
}

int ws_v1_encode_rig_set_bool(ws_v1_codec_t *c, const char *key, bool val, char *out, size_t out_sz)
{
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"rig.set\",\"id\":\"%u\",\"payload\":{\"%s\":%s}}",
		++c->req_seq, key, val ? "true" : "false"));
}

int ws_v1_encode_rig_set_str(ws_v1_codec_t *c, const char *key, const char *val, char *out, size_t out_sz)
{
	char ev[128];
	json_escape_copy(val, ev, sizeof(ev));
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"rig.set\",\"id\":\"%u\",\"payload\":{\"%s\":\"%s\"}}",
		++c->req_seq, key, ev));
}

int ws_v1_encode_mfk_focus(ws_v1_codec_t *c, const char *ctrl_id, char *out, size_t out_sz)
{
	char ec[32];
	json_escape_copy(ctrl_id && ctrl_id[0] ? ctrl_id : "AF", ec, sizeof(ec));
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"mfk.focus\",\"id\":\"%u\",\"payload\":{\"control\":\"%s\"}}",
		++c->req_seq, ec));
}

int ws_v1_encode_mfk_step(ws_v1_codec_t *c, int32_t ticks, char *out, size_t out_sz)
{
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"mfk.step\",\"id\":\"%u\",\"payload\":{\"ticks\":%d}}",
		++c->req_seq, (int)ticks));
}

int ws_v1_encode_mfk_press(ws_v1_codec_t *c, char *out, size_t out_sz)
{
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"mfk.press\",\"id\":\"%u\",\"payload\":{}}", ++c->req_seq));
}

int ws_v1_encode_ptt_acquire(ws_v1_codec_t *c, bool is_tune, uint32_t ttl_ms, char *out, size_t out_sz)
{
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"ptt.acquire\",\"id\":\"%u\",\"payload\":{\"mode\":\"%s\",\"ttl_ms\":%u}}",
		++c->req_seq, is_tune ? "tune" : "tx", ttl_ms > 0 ? ttl_ms : 5000u));
}

int ws_v1_encode_ptt_heartbeat(ws_v1_codec_t *c, uint64_t now_ms, char *out, size_t out_sz)
{
	c->last_hb_ms = now_ms;
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"ptt.heartbeat\",\"payload\":{\"lease_id\":\"%s\",\"seq\":%u}}",
		c->lease_id, ++c->hb_seq));
}

int ws_v1_encode_ptt_release(ws_v1_codec_t *c, char *out, size_t out_sz)
{
	char lid[48];
	snprintf(lid, sizeof(lid), "%s", c->lease_id);
	c->has_lease = false;
	c->lease_id[0] = '\0';
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"ptt.release\",\"id\":\"%u\",\"payload\":{\"lease_id\":\"%s\"}}",
		++c->req_seq, lid));
}

int ws_v1_encode_pan_configure(ws_v1_codec_t *c, const rig_pan_config_t *cfg, char *out, size_t out_sz)
{
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"pan.configure\",\"id\":\"%u\",\"payload\":{"
		"\"enabled\":%s,\"display_span_hz\":%d,\"center_hz\":%d,"
		"\"display_width_px\":%d,\"max_bins\":0,\"refresh_ms\":%d}}",
		++c->req_seq, cfg->enabled ? "true" : "false",
		(int)cfg->display_span_hz, (int)cfg->center_hz,
		(int)cfg->display_width_px, (int)cfg->refresh_ms));
}

int ws_v1_encode_cw_send(ws_v1_codec_t *c, const char *text, char *out, size_t out_sz)
{
	char et[160];
	json_escape_copy(text, et, sizeof(et));
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"cw.send\",\"id\":\"%u\",\"payload\":{\"text\":\"%s\"}}",
		++c->req_seq, et));
}

int ws_v1_encode_cmd_exec(ws_v1_codec_t *c, const char *cmd, char *out, size_t out_sz)
{
	char ec[160];
	json_escape_copy(cmd, ec, sizeof(ec));
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"cmd.exec\",\"id\":\"%u\",\"payload\":{\"cmd\":\"%s\"}}",
		++c->req_seq, ec));
}

int ws_v1_encode_tx_abort(ws_v1_codec_t *c, char *out, size_t out_sz)
{
	return fmt_checked(out, out_sz, snprintf(out, out_sz,
		"{\"v\":1,\"type\":\"tx.abort\",\"id\":\"%u\",\"payload\":{}}", ++c->req_seq));
}

bool ws_v1_heartbeat_due(const ws_v1_codec_t *c, uint64_t now_ms)
{
	if (!c || !c->has_lease || !c->state.tx) return false;
	return (now_ms - c->last_hb_ms) >= (uint64_t)(c->hb_interval_ms > 0 ? c->hb_interval_ms : 1000u);
}
