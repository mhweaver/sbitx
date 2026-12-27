#include "ws_protocol.h"
#include "ptt_watchdog.h"
#include "radio_core.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "modem_ft8.h"
#include "mongoose.h"
#include "panadapter_fft.h"
#include "sdr.h"
#include "sdr_ui.h"

#define WS_MAX_CLIENTS      16
#define BIN_SPECTRUM_FRAME  0x01
#define BIN_AUDIO_RX        0x02
#define BIN_AUDIO_TX        0x03
#define AUDIO_CODEC_PCM16   0x01
#define WS_SEND_HIGH_WATER  (128 * 1024)

typedef struct {
	bool in_use;
	struct mg_connection *conn;
	char session_id[48];
	bool authenticated;
	bool sub_state;
	bool sub_meter;
	bool sub_console;
	bool sub_digi;
	bool sub_spectrum;
	bool sub_audio_rx;
	struct panadapter_fft_config pan_cfg;
	uint64_t last_spectrum_ms;
	uint64_t last_frame_sample_end;
	uint64_t last_state_ver;
	uint32_t last_console_row;
	uint32_t audio_rx_seq;
} ws_client_t;

static struct mg_mgr g_mgr;
static bool g_mgr_inited = false;
static char g_web_root[256] = "web-ui";
static ws_client_t g_ws_clients[WS_MAX_CLIENTS];
static uint64_t g_session_seq = 0;
static uint64_t g_last_meter_ms = 0;
static uint64_t g_last_audio_ms = 0;
static char g_mfk_focus_owner[48] = "";

/* --- Little-endian binary serialization helpers --- */
static void put_u16_le(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_u32_le(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
	p[2] = (uint8_t)((v >> 16) & 0xffu);
	p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void put_u64_le(uint8_t *p, uint64_t v)
{
	for (int i = 0; i < 8; i++)
		p[i] = (uint8_t)((v >> (8 * i)) & 0xffu);
}

static void put_f64_le(uint8_t *p, double v)
{
	uint64_t bits = 0;
	memcpy(&bits, &v, sizeof(bits));
	put_u64_le(p, bits);
}

static uint16_t get_u16_le(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void json_escape(const char *src, char *dst, size_t dst_sz)
{
	size_t o = 0;
	if (!dst || dst_sz == 0) return;
	if (!src) { dst[0] = '\0'; return; }
	for (size_t i = 0; src[i] && o + 6 < dst_sz; i++) {
		unsigned char c = (unsigned char)src[i];
		if (c == '"' || c == '\\') {
			dst[o++] = '\\';
			dst[o++] = (char)c;
		} else if (c == '\n') {
			dst[o++] = '\\'; dst[o++] = 'n';
		} else if (c == '\r') {
			dst[o++] = '\\'; dst[o++] = 'r';
		} else if (c == '\t') {
			dst[o++] = '\\'; dst[o++] = 't';
		} else if (c >= 0x20) {
			dst[o++] = (char)c;
		}
	}
	dst[o] = '\0';
}

static const char *semantic_name(uint8_t sem)
{
	switch (sem) {
		case STYLE_TIME:          return "TIME";
		case STYLE_SNR:           return "SNR";
		case STYLE_FREQ:          return "FREQ";
		case STYLE_MYCALL:        return "MYCALL";
		case STYLE_CALLER:        return "CALLER";
		case STYLE_RECENT_CALLER: return "RECENT_CALLER";
		case STYLE_CALLEE:        return "CALLEE";
		case STYLE_GRID:          return "GRID";
		case STYLE_EXISTING_GRID: return "EXISTING_GRID";
		case STYLE_RST:           return "RST";
		case STYLE_FT8_TX:        return "FT8_TX";
		case STYLE_FT8_QUEUED:    return "FT8_QUEUED";
		default:                  return "TEXT";
	}
}

static ws_client_t *find_client(struct mg_connection *c)
{
	for (int i = 0; i < WS_MAX_CLIENTS; i++) {
		if (g_ws_clients[i].in_use && g_ws_clients[i].conn == c)
			return &g_ws_clients[i];
	}
	return NULL;
}

static ws_client_t *alloc_client(struct mg_connection *c)
{
	for (int i = 0; i < WS_MAX_CLIENTS; i++) {
		if (!g_ws_clients[i].in_use) {
			ws_client_t *cl = &g_ws_clients[i];
			memset(cl, 0, sizeof(*cl));
			cl->in_use = true;
			cl->conn = c;
			g_session_seq++;
			snprintf(cl->session_id, sizeof(cl->session_id), "s-%06llx",
			         (unsigned long long)g_session_seq);
			/* Default native panadapter config (full 48 kHz span, no arbitrary downsampling) */
			cl->pan_cfg.display_span_hz = 48000;
			cl->pan_cfg.center_hz = 0;
			cl->pan_cfg.is_cw = 0;
			cl->pan_cfg.is_tx = 0;
			cl->pan_cfg.wpm = 18;
			cl->pan_cfg.refresh_ms = 50;
			cl->pan_cfg.display_width_px = 1024;
			cl->pan_cfg.max_bins = 0;
			return cl;
		}
	}
	return NULL;
}

static void ws_send_text(struct mg_connection *c, const char *json)
{
	if (c && !c->is_closing && json)
		mg_ws_send(c, json, strlen(json), WEBSOCKET_OP_TEXT);
}

static void send_error(struct mg_connection *c, const char *req_id,
                       const char *code, const char *message)
{
	char esc_msg[256], esc_id[64];
	json_escape(message, esc_msg, sizeof(esc_msg));
	json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
	char buf[512];
	snprintf(buf, sizeof(buf),
	         "{\"v\":1,\"type\":\"error\",\"id\":\"%s\",\"ts_ms\":%llu,"
	         "\"payload\":{\"code\":\"%s\",\"message\":\"%s\"}}",
	         esc_id, (unsigned long long)ptt_wd_monotonic_ms(), code, esc_msg);
	ws_send_text(c, buf);
}

static void format_utc_iso(char *out, size_t sz)
{
	time_t now = time(NULL);
	struct tm tm_utc;
	gmtime_r(&now, &tm_utc);
	snprintf(out, sz, "%04d-%02d-%02dT%02d:%02d:%02dZ",
	         tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday,
	         tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec);
}

static void send_state_message(struct mg_connection *c, const char *msg_type)
{
	radio_state_snapshot_t st;
	radio_core_get_state(&st);
	char utc[32], esc_call[64], esc_grid[32], esc_pota[64];
	char esc_xota[32], esc_exch[64], esc_ftxcq[48], esc_qfull[48], esc_clk[32];
	char esc_usbo[128], esc_usbi[128], esc_tel[256], esc_udpd[256], esc_adifd[256];
	format_utc_iso(utc, sizeof(utc));
	json_escape(st.mycall, esc_call, sizeof(esc_call));
	json_escape(st.mygrid, esc_grid, sizeof(esc_grid));
	json_escape(st.pota_ref, esc_pota, sizeof(esc_pota));
	json_escape(st.xota, esc_xota, sizeof(esc_xota));
	json_escape(st.sent_exchange, esc_exch, sizeof(esc_exch));
	json_escape(st.ftx_cq, esc_ftxcq, sizeof(esc_ftxcq));
	json_escape(st.ftx_queue_full, esc_qfull, sizeof(esc_qfull));
	json_escape(st.ftx_click_behavior, esc_clk, sizeof(esc_clk));
	json_escape(st.usb_audio_out, esc_usbo, sizeof(esc_usbo));
	json_escape(st.usb_audio_in, esc_usbi, sizeof(esc_usbi));
	json_escape(st.telnet_url, esc_tel, sizeof(esc_tel));
	json_escape(st.udp_destinations, esc_udpd, sizeof(esc_udpd));
	json_escape(st.adif_destinations, esc_adifd, sizeof(esc_adifd));

	char buf[4096];
	snprintf(buf, sizeof(buf),
	         "{\"v\":1,\"type\":\"%s\",\"ts_ms\":%llu,\"payload\":{"
	         "\"vfo_active\":\"%s\",\"vfo_a_hz\":%llu,\"vfo_b_hz\":%llu,"
	         "\"vfo_a_mode\":\"%s\",\"vfo_b_mode\":\"%s\",\"vfo_lock\":%s,"
	         "\"freq_hz\":%llu,\"mode\":\"%s\",\"band\":\"%s\","
	         "\"step_hz\":%d,\"bw_low_hz\":%d,\"bw_high_hz\":%d,"
	         "\"af_gain\":%d,\"mute\":%s,\"rec\":%s,\"if_gain\":%d,\"agc\":\"%s\","
	         "\"drive\":%d,\"mic_gain\":%d,\"comp\":%d,\"cessb\":%s,"
	         "\"rit_on\":%s,\"rit_hz\":%d,\"split\":%s,"
	         "\"nr\":%s,\"nb\":%s,\"apf\":%s,\"apf_gain_db\":%d,\"apf_width_hz\":%d,"
	         "\"txmon\":%d,\"sidetone\":%d,"
	         "\"zerobeat\":%s,\"cw_decode\":%s,\"tx_eq\":%s,\"rx_eq\":%s,"
	         "\"notch_on\":%s,\"notch_hz\":%d,\"notch_bw_hz\":%d,"
	         "\"ctcss_tx\":\"%s\",\"ctcss_rx\":\"%s\","
	         "\"dsp_threshold\":%d,\"dsp_interval\":%d,"
	         "\"cw_input\":\"%s\",\"cw_delay_ms\":%d,\"zero_sens\":%d,\"bfo_offset_hz\":%d,"
	         "\"tune_power\":%d,\"tune_duration_s\":%d,"
	         "\"max_vswr\":%.1f,\"vswr_on\":%s,\"warn_voltage\":%.1f,\"crit_voltage\":%.1f,"
	         "\"ftx_repeat\":%d,\"ftx_cq\":\"%s\",\"ftx_auto_freq\":%s,"
	         "\"ftx_queue_max\":%d,\"ftx_queue_full\":\"%s\",\"ftx_click_behavior\":\"%s\","
	         "\"recent_qso_age\":%d,\"xota\":\"%s\",\"sent_exchange\":\"%s\",\"contest_serial\":%d,"
	         "\"usb_audio_out\":\"%s\",\"usb_audio_in\":\"%s\",\"telnet_url\":\"%s\","
	         "\"udp_enable\":%s,\"udp_destinations\":\"%s\","
	         "\"adif_enable\":%s,\"adif_destinations\":\"%s\","
	         "\"squelch\":%d,\"wpm\":%d,\"pitch_hz\":%d,"
	         "\"tx_pitch_hz\":%d,\"rx_pitch_hz\":%d,"
	         "\"tx\":%s,\"tx_source\":\"%s\",\"tune\":%s,\"vswr_tripped\":%s,"
	         "\"mfk_target\":\"%s\","
	         "\"mycall\":\"%s\",\"mygrid\":\"%s\",\"pota_ref\":\"%s\","
	         "\"watchdog_ms\":%u,\"utc\":\"%s\"}}",
	         msg_type, (unsigned long long)ptt_wd_monotonic_ms(),
	         st.vfo_active, (unsigned long long)st.vfo_a_hz, (unsigned long long)st.vfo_b_hz,
	         st.vfo_a_mode, st.vfo_b_mode, st.vfo_lock ? "true" : "false",
	         (unsigned long long)st.freq_hz, st.mode, st.band,
	         st.step_hz, st.bw_low_hz, st.bw_high_hz,
	         st.af_gain, st.mute ? "true" : "false", st.rec ? "true" : "false",
	         st.if_gain, st.agc,
	         st.drive, st.mic_gain, st.comp, st.cessb ? "true" : "false",
	         st.rit_on ? "true" : "false", st.rit_hz, st.split ? "true" : "false",
	         st.nr ? "true" : "false", st.nb ? "true" : "false",
	         st.apf ? "true" : "false", st.apf_gain_db, st.apf_width_hz,
	         st.txmon, st.sidetone,
	         st.zerobeat ? "true" : "false", st.cw_decode ? "true" : "false",
	         st.tx_eq ? "true" : "false", st.rx_eq ? "true" : "false",
	         st.notch_on ? "true" : "false", st.notch_hz, st.notch_bw_hz,
	         st.ctcss_tx, st.ctcss_rx,
	         st.dsp_threshold, st.dsp_interval,
	         st.cw_input, st.cw_delay_ms, st.zero_sens, st.bfo_offset_hz,
	         st.tune_power, st.tune_duration_s,
	         st.max_vswr, st.vswr_on ? "true" : "false", st.warn_voltage, st.crit_voltage,
	         st.ftx_repeat, esc_ftxcq, st.ftx_auto_freq ? "true" : "false",
	         st.ftx_queue_max, esc_qfull, esc_clk,
	         st.recent_qso_age, esc_xota, esc_exch, st.contest_serial,
	         esc_usbo, esc_usbi, esc_tel,
	         st.udp_enable ? "true" : "false", esc_udpd,
	         st.adif_enable ? "true" : "false", esc_adifd,
	         st.squelch, st.wpm, st.pitch_hz,
	         st.tx_pitch_hz, st.rx_pitch_hz,
	         st.tx ? "true" : "false", st.tx_source,
	         st.tune ? "true" : "false", st.vswr_tripped ? "true" : "false",
	         st.mfk_target[0] ? st.mfk_target : "AF",
	         esc_call, esc_grid, esc_pota, st.watchdog_ms, utc);
	ws_send_text(c, buf);
}

static void send_eq_state(struct mg_connection *c, const char *req_id)
{
	radio_eq_state_t eqs;
	radio_core_get_eq(&eqs);
	char esc_id[64];
	json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
	char buf[2048];
	int pos = snprintf(buf, sizeof(buf),
		"{\"v\":1,\"type\":\"eq.state\",\"id\":\"%s\",\"ts_ms\":%llu,\"payload\":{"
		"\"tx_enabled\":%s,\"rx_enabled\":%s,\"tx\":[",
		esc_id, (unsigned long long)ptt_wd_monotonic_ms(),
		eqs.tx_enabled ? "true" : "false", eqs.rx_enabled ? "true" : "false");
	for (int i = 0; i < 5; i++) {
		pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos,
			"%s{\"freq\":%.0f,\"gain\":%.1f,\"bw\":%.1f}",
			i > 0 ? "," : "", eqs.tx_bands[i].freq_hz,
			eqs.tx_bands[i].gain_db, eqs.tx_bands[i].bandwidth);
	}
	pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, "],\"rx\":[");
	for (int i = 0; i < 5; i++) {
		pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos,
			"%s{\"freq\":%.0f,\"gain\":%.1f,\"bw\":%.1f}",
			i > 0 ? "," : "", eqs.rx_bands[i].freq_hz,
			eqs.rx_bands[i].gain_db, eqs.rx_bands[i].bandwidth);
	}
	snprintf(buf + pos, sizeof(buf) - (size_t)pos, "]}}");
	ws_send_text(c, buf);
}

static bool valid_mc_name(const char *name)
{
	if (!name || !name[0] || strstr(name, "..") || strchr(name, '/') || strchr(name, '\\'))
		return false;
	size_t len = strlen(name);
	return len >= 4 && !strcasecmp(name + len - 3, ".mc");
}

static const char *find_macro_dir(char *buf, size_t sz)
{
	DIR *d = opendir("web");
	if (d) { closedir(d); snprintf(buf, sz, "web"); return buf; }
	const char *home = getenv("HOME");
	if (home && home[0]) {
		snprintf(buf, sz, "%s/sbitx/web", home);
		d = opendir(buf);
		if (d) { closedir(d); return buf; }
	}
	snprintf(buf, sz, ".");
	return buf;
}

static void send_macro_list(struct mg_connection *c, const char *req_id)
{
	char dirpath[256];
	find_macro_dir(dirpath, sizeof(dirpath));
	char esc_id[64];
	json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
	char buf[2048];
	int pos = snprintf(buf, sizeof(buf),
		"{\"v\":1,\"type\":\"macro.list\",\"id\":\"%s\",\"ts_ms\":%llu,\"payload\":{\"files\":[",
		esc_id, (unsigned long long)ptt_wd_monotonic_ms());
	DIR *d = opendir(dirpath);
	int count = 0;
	if (d) {
		struct dirent *ent;
		while ((ent = readdir(d)) != NULL) {
			if (valid_mc_name(ent->d_name) && (size_t)pos < sizeof(buf) - 128) {
				char esc_n[96];
				json_escape(ent->d_name, esc_n, sizeof(esc_n));
				pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos,
					"%s\"%s\"", count > 0 ? "," : "", esc_n);
				count++;
			}
		}
		closedir(d);
	}
	snprintf(buf + pos, sizeof(buf) - (size_t)pos, "]}}");
	ws_send_text(c, buf);
}

static void send_macro_file(struct mg_connection *c, const char *req_id, const char *filename)
{
	if (!valid_mc_name(filename)) {
		send_error(c, req_id, "INVALID_PARAM", "Invalid macro filename");
		return;
	}
	char dirpath[256], full[512];
	find_macro_dir(dirpath, sizeof(dirpath));
	snprintf(full, sizeof(full), "%s/%s", dirpath, filename);

	char labels[12][32];
	char texts[12][160];
	memset(labels, 0, sizeof(labels));
	memset(texts, 0, sizeof(texts));

	FILE *f = fopen(full, "r");
	if (f) {
		char line[256];
		while (fgets(line, sizeof(line), f)) {
			size_t n = strlen(line);
			while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n'))
				line[--n] = '\0';
			if (line[0] != 'F' && line[0] != 'f')
				continue;
			int idx = atoi(line + 1);
			if (idx < 1 || idx > 12)
				continue;
			char *comma = strchr(line, ',');
			if (!comma)
				continue;
			*comma = '\0';
			char *lbl = line + 1;
			while (*lbl && isdigit((unsigned char)*lbl)) lbl++;
			while (*lbl == ' ' || *lbl == '\t') lbl++;
			char *txt = comma + 1;
			while (*txt == ' ' || *txt == '\t') txt++;
			snprintf(labels[idx - 1], sizeof(labels[idx - 1]), "%s", lbl);
			snprintf(texts[idx - 1], sizeof(texts[idx - 1]), "%s", txt);
		}
		fclose(f);
	}

	char esc_id[64], esc_fn[96];
	json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
	json_escape(filename, esc_fn, sizeof(esc_fn));
	char buf[4096];
	int pos = snprintf(buf, sizeof(buf),
		"{\"v\":1,\"type\":\"macro.data\",\"id\":\"%s\",\"ts_ms\":%llu,"
		"\"payload\":{\"file\":\"%s\",\"macros\":[",
		esc_id, (unsigned long long)ptt_wd_monotonic_ms(), esc_fn);
	for (int i = 0; i < 12; i++) {
		char el[64], et[320];
		json_escape(labels[i], el, sizeof(el));
		json_escape(texts[i], et, sizeof(et));
		pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos,
			"%s{\"key\":\"F%d\",\"label\":\"%s\",\"text\":\"%s\"}",
			i > 0 ? "," : "", i + 1, el, et);
	}
	snprintf(buf + pos, sizeof(buf) - (size_t)pos, "]}}");
	ws_send_text(c, buf);
}

static void send_digi_queue(struct mg_connection *c)
{
	radio_state_snapshot_t st;
	radio_core_get_state(&st);
	char esc_call[64], esc_grid[32], esc_sent[32], esc_rcvd[32], esc_tx[160];
	json_escape(st.call, esc_call, sizeof(esc_call));
	json_escape(st.grid, esc_grid, sizeof(esc_grid));
	json_escape(st.sent, esc_sent, sizeof(esc_sent));
	json_escape(st.rcvd, esc_rcvd, sizeof(esc_rcvd));
	json_escape(ftx_tx_text_for_test(), esc_tx, sizeof(esc_tx));

	char buf[3072];
	int pos = snprintf(buf, sizeof(buf),
		"{\"v\":1,\"type\":\"digi.queue\",\"ts_ms\":%llu,\"payload\":{"
		"\"auto_mode\":\"%s\",\"even_odd\":\"%s\",\"tx_active\":%s,\"tx_text\":\"%s\","
		"\"selected\":{\"call\":\"%s\",\"grid\":\"%s\",\"sent\":\"%s\",\"rcvd\":\"%s\",\"tone_hz\":%d},"
		"\"queue\":[",
		(unsigned long long)ptt_wd_monotonic_ms(),
		st.ftx_auto[0] ? st.ftx_auto : "ANS",
		(!strcmp(st.ftx_tx1st, "ON") || ftx_tx1st_for_test()) ? "EVEN" : "ODD",
		st.tx ? "true" : "false",
		esc_tx, esc_call, esc_grid, esc_sent, esc_rcvd, st.tx_pitch_hz);

	int qn = ftx_queue_count();
	for (int i = 0; i < qn && pos + 80 < (int)sizeof(buf); i++) {
		char esc_q[64];
		json_escape(ftx_queue_callsign_at(i), esc_q, sizeof(esc_q));
		pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos,
		                "%s{\"rank\":%d,\"call\":\"%s\"}",
		                i > 0 ? "," : "", i, esc_q);
	}
	snprintf(buf + pos, sizeof(buf) - (size_t)pos, "]}}");
	ws_send_text(c, buf);
}

static void broadcast_watchdog_trip(const ptt_wd_trip_t *trip)
{
	if (!trip || !trip->tripped)
		return;
	char buf[512];
	snprintf(buf, sizeof(buf),
	         "{\"v\":1,\"type\":\"ptt.watchdog_trip\",\"ts_ms\":%llu,\"payload\":{"
	         "\"reason\":\"%s\",\"elapsed_ms\":%llu,\"ttl_ms\":%u,\"previous_owner\":\"%s\"}}",
	         (unsigned long long)ptt_wd_monotonic_ms(),
	         trip->reason, (unsigned long long)trip->elapsed_ms,
	         trip->ttl_ms, trip->previous_owner);
	for (int i = 0; i < WS_MAX_CLIENTS; i++) {
		if (g_ws_clients[i].in_use && g_ws_clients[i].authenticated) {
			ws_send_text(g_ws_clients[i].conn, buf);
			send_state_message(g_ws_clients[i].conn, "state.patch");
		}
	}
}

static void broadcast_digi_queue_all(void)
{
	for (int i = 0; i < WS_MAX_CLIENTS; i++) {
		if (g_ws_clients[i].in_use && g_ws_clients[i].authenticated && g_ws_clients[i].sub_digi)
			send_digi_queue(g_ws_clients[i].conn);
	}
}

static void send_console_entry(ws_client_t *cl, const radio_console_entry_t *e)
{
	char esc_txt[512];
	json_escape(e->text, esc_txt, sizeof(esc_txt));
	char buf[2048];

	if (e->is_digi_decode && cl->sub_digi) {
		radio_state_snapshot_t st;
		radio_core_get_state(&st);
		int pos = snprintf(buf, sizeof(buf),
			"{\"v\":1,\"type\":\"digi.decode\",\"ts_ms\":%llu,\"payload\":{"
			"\"row\":%u,\"mode\":\"%s\",\"text\":\"%s\",\"spans\":[",
			(unsigned long long)ptt_wd_monotonic_ms(), e->row, st.mode, esc_txt);
		int emitted = 0;
		for (int s = 1; s < e->sem_count && pos + 80 < (int)sizeof(buf); s++) {
			if (e->spans[s].length == 0) continue;
			pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos,
			                "%s{\"col\":%u,\"len\":%u,\"sem\":\"%s\"}",
			                emitted++ > 0 ? "," : "",
			                e->spans[s].start_column, e->spans[s].length,
			                semantic_name(e->spans[s].semantic));
		}
		snprintf(buf + pos, sizeof(buf) - (size_t)pos, "]}}");
		ws_send_text(cl->conn, buf);
	} else if (cl->sub_console) {
		snprintf(buf, sizeof(buf),
		         "{\"v\":1,\"type\":\"cmd.output\",\"ts_ms\":%llu,\"payload\":{"
		         "\"row\":%u,\"text\":\"%s\"}}",
		         (unsigned long long)ptt_wd_monotonic_ms(), e->row, esc_txt);
		ws_send_text(cl->conn, buf);
	}
}

static void send_log_results(struct mg_connection *c, const char *req_id,
                             const char *search, int from_id, int limit)
{
	radio_qso_row_t rows[50];
	if (limit <= 0 || limit > 50) limit = 50;
	int n = radio_core_log_query(search, from_id, limit, rows, 50);

	size_t cap = 1024 + (size_t)n * 384;
	char *buf = (char *)malloc(cap);
	if (!buf) return;

	char esc_id[64];
	json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
	size_t pos = (size_t)snprintf(buf, cap,
		"{\"v\":1,\"type\":\"log.results\",\"id\":\"%s\",\"ts_ms\":%llu,\"payload\":{\"rows\":[",
		esc_id, (unsigned long long)ptt_wd_monotonic_ms());

	for (int i = 0; i < n && pos + 320 < cap; i++) {
		char ec[64], em[32], es[32], er[32], ex[32], ecom[160];
		json_escape(rows[i].call, ec, sizeof(ec));
		json_escape(rows[i].mode, em, sizeof(em));
		json_escape(rows[i].rst_sent, es, sizeof(es));
		json_escape(rows[i].rst_recv, er, sizeof(er));
		json_escape(rows[i].exch_recv, ex, sizeof(ex));
		json_escape(rows[i].comments, ecom, sizeof(ecom));
		pos += (size_t)snprintf(buf + pos, cap - pos,
			"%s{\"id\":%d,\"date\":\"%s\",\"time\":\"%s\",\"freq_khz\":\"%s\","
			"\"mode\":\"%s\",\"call\":\"%s\",\"rst_sent\":\"%s\",\"rst_rcvd\":\"%s\","
			"\"grid\":\"%s\",\"comments\":\"%s\"}",
			i > 0 ? "," : "", rows[i].id, rows[i].qso_date, rows[i].qso_time,
			rows[i].freq, em, ec, es, er, ex, ecom);
	}
	snprintf(buf + pos, cap - pos, "]}}");
	ws_send_text(c, buf);
	free(buf);
}

static bool is_loopback_conn(struct mg_connection *c)
{
	if (!c->rem.is_ip6) {
		return c->rem.ip[0] == 127 && c->rem.ip[1] == 0 &&
		       c->rem.ip[2] == 0 && c->rem.ip[3] == 1;
	}
	/* ::1 */
	for (int i = 0; i < 15; i++) {
		if (c->rem.ip[i] != 0) return false;
	}
	return c->rem.ip[15] == 1;
}

static void handle_ws_json(ws_client_t *cl, struct mg_str json)
{
	char *type = mg_json_get_str(json, "$.type");
	char *req_id = mg_json_get_str(json, "$.id");
	if (!type) {
		send_error(cl->conn, req_id, "INVALID_JSON", "Missing message type");
		free(req_id);
		return;
	}

	if (!strcmp(type, "session.hello")) {
		char *passkey = mg_json_get_str(json, "$.payload.passkey");
		const char *expected = radio_core_passkey();
		bool ok = is_loopback_conn(cl->conn) || !expected[0] ||
		          (passkey && strcmp(passkey, expected) == 0);
		/* If a non-empty wrong passkey was explicitly supplied even on loopback, still reject
		 * so integration tests on localhost can verify auth failure cleanly! */
		if (passkey && passkey[0] && expected[0] && strcmp(passkey, expected) != 0)
			ok = false;
		free(passkey);

		if (!ok) {
			send_error(cl->conn, req_id, "AUTH_FAILED", "Invalid passkey");
			cl->conn->is_draining = 1;
			free(type);
			free(req_id);
			return;
		}

		cl->authenticated = true;
		cl->sub_state = true;
		cl->sub_meter = true;
		cl->sub_console = true;
		cl->sub_digi = true;
		cl->sub_spectrum = true;
		cl->sub_audio_rx = false;

		/* Optional explicit subscription toggles */
		struct mg_str subs = mg_json_get_tok(json, "$.payload.subscriptions");
		if (subs.len > 0 && subs.buf[0] == '[') {
			cl->sub_state = strstr(subs.buf, "\"state\"") != NULL;
			cl->sub_meter = strstr(subs.buf, "\"meter\"") != NULL;
			cl->sub_console = strstr(subs.buf, "\"console\"") != NULL;
			cl->sub_digi = strstr(subs.buf, "\"digi\"") != NULL;
			cl->sub_spectrum = strstr(subs.buf, "\"spectrum\"") != NULL;
			cl->sub_audio_rx = strstr(subs.buf, "\"audio_rx\"") != NULL;
		}

		char esc_id[64];
		json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
		char welcome[1536];
		snprintf(welcome, sizeof(welcome),
			"{\"v\":1,\"type\":\"session.welcome\",\"id\":\"%s\",\"ts_ms\":%llu,\"payload\":{"
			"\"session_id\":\"%s\",\"rig_id\":\"sbitx\",\"rig_version\":\"%s\","
			"\"protocol_version\":1,\"watchdog_default_ms\":%u,"
			"\"watchdog_min_ms\":%u,\"watchdog_max_ms\":%u,"
			"\"capabilities\":{\"rx_panadapter\":true,\"tx_panadapter\":true,"
			"\"panadapter_history\":true,\"audio_rx\":true,\"audio_tx\":true,"
			"\"ftx_queue\":true,\"rigctld\":true,\"tci\":false,"
			"\"controls\":[\"BAND\",\"MODE\",\"STEP\",\"BW\",\"AF\",\"MUTE\",\"REC\",\"AGC\",\"RIT\",\"SPLIT\","
			"\"NR\",\"NB\",\"NOTCH\",\"NOTCH_BW\",\"APF\",\"APF_GAIN\",\"APF_WIDTH\","
			"\"LOW\",\"HIGH\",\"WPM\",\"PITCH\",\"SIDETONE\",\"TXMON\",\"ZEROBEAT\",\"DECODE\","
			"\"TXEQ\",\"RXEQ\",\"A/B\",\"VFOLK\",\"PAD\",\"CTCSS_TX\",\"CTCSS_RX\","
			"\"CW_INPUT\",\"CW_DELAY\",\"BFO\",\"TNPWR\",\"TNDUR\",\"SNAP\",\"ESC\","
			"\"IF\",\"DRIVE\",\"MIC\",\"COMP\",\"CESSB\",\"SQUELCH\",\"TUNE\"]}}}",
			esc_id, (unsigned long long)ptt_wd_monotonic_ms(),
			cl->session_id, VER_STR,
			ptt_wd_get_default_ttl(radio_core_watchdog()),
			PTT_WD_MIN_TTL_MS, PTT_WD_MAX_TTL_MS);
		ws_send_text(cl->conn, welcome);

		send_state_message(cl->conn, "state.snapshot");
		cl->last_state_ver = radio_core_state_version();
		if (cl->sub_digi)
			send_digi_queue(cl->conn);

		/* Replay recent console / FT8 decode history */
		radio_console_entry_t recent[32];
		int rn = radio_core_console_since(0, recent, 32);
		for (int i = 0; i < rn; i++) {
			send_console_entry(cl, &recent[i]);
			if (recent[i].row > cl->last_console_row)
				cl->last_console_row = recent[i].row;
		}
		free(type);
		free(req_id);
		return;
	}

	if (!cl->authenticated) {
		send_error(cl->conn, req_id, "AUTH_FAILED", "Must send session.hello first");
		free(type);
		free(req_id);
		return;
	}

	if (!strcmp(type, "ptt.acquire")) {
		char *mode = mg_json_get_str(json, "$.payload.mode");
		bool is_tune = (mode && !strcasecmp(mode, "tune"));
		long ttl = mg_json_get_long(json, "$.payload.ttl_ms", 0);
		free(mode);

		char lease[48];
		uint32_t granted_ttl = 0;
		if (radio_core_tx_acquire(PTT_SRC_REMOTE_WS, cl->session_id,
		                          ttl > 0 ? (uint32_t)ttl : 0, is_tune,
		                          lease, sizeof(lease), &granted_ttl) != 0) {
			send_error(cl->conn, req_id, "PTT_BUSY", "TX is currently owned by another source");
		} else {
			char esc_id[64];
			json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
			char resp[384];
			snprintf(resp, sizeof(resp),
				"{\"v\":1,\"type\":\"ptt.granted\",\"id\":\"%s\",\"ts_ms\":%llu,\"payload\":{"
				"\"lease_id\":\"%s\",\"ttl_ms\":%u,\"heartbeat_interval_ms\":%u,\"mode\":\"%s\"}}",
				esc_id, (unsigned long long)ptt_wd_monotonic_ms(),
				lease, granted_ttl, granted_ttl / 3, is_tune ? "tune" : "tx");
			ws_send_text(cl->conn, resp);
		}
	} else if (!strcmp(type, "ptt.heartbeat")) {
		char *lease = mg_json_get_str(json, "$.payload.lease_id");
		if (radio_core_tx_heartbeat(cl->session_id, lease) != 0)
			send_error(cl->conn, req_id, "PTT_NOT_OWNER", "Session does not hold active PTT lease");
		free(lease);
	} else if (!strcmp(type, "ptt.release")) {
		char *lease = mg_json_get_str(json, "$.payload.lease_id");
		if (radio_core_tx_release(cl->session_id, lease) != 0)
			send_error(cl->conn, req_id, "PTT_NOT_OWNER", "Cannot release another session's PTT lease");
		free(lease);
	} else if (!strcmp(type, "rig.set")) {
		double dval;
		bool bval;
		char *sval;
		if (mg_json_get_bool(json, "$.payload.vfo_swap", &bval) && bval)
			radio_core_vfo_swap();
		if ((sval = mg_json_get_str(json, "$.payload.vfo_copy")) != NULL) {
			if (!strcasecmp(sval, "A>B")) radio_core_vfo_copy_ab();
			free(sval);
		}
		if ((sval = mg_json_get_str(json, "$.payload.vfo")) != NULL) {
			radio_core_set_vfo(sval);
			free(sval);
		}
		if ((sval = mg_json_get_str(json, "$.payload.band")) != NULL) {
			radio_core_set_band(sval);
			free(sval);
		}
		if ((sval = mg_json_get_str(json, "$.payload.mode")) != NULL) {
			radio_core_set_mode(sval);
			free(sval);
		}
		if (mg_json_get_num(json, "$.payload.freq_hz", &dval))
			radio_core_set_freq((uint64_t)llround(dval));

		radio_state_snapshot_t cur;
		radio_core_get_state(&cur);
		int bw_lo = cur.bw_low_hz, bw_hi = cur.bw_high_hz;
		bool bw_chg = false;
		if (mg_json_get_num(json, "$.payload.bw_low_hz", &dval)) { bw_lo = (int)llround(dval); bw_chg = true; }
		if (mg_json_get_num(json, "$.payload.bw_high_hz", &dval)) { bw_hi = (int)llround(dval); bw_chg = true; }
		if (bw_chg) radio_core_set_bw(bw_lo, bw_hi);

		if (mg_json_get_num(json, "$.payload.step_hz", &dval)) radio_core_set_step((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.af_gain", &dval)) radio_core_set_af_gain((int)llround(dval));
		if (mg_json_get_bool(json, "$.payload.mute", &bval)) radio_core_set_mute(bval);
		if (mg_json_get_bool(json, "$.payload.rec", &bval)) radio_core_set_rec(bval);
		if (mg_json_get_num(json, "$.payload.if_gain", &dval)) radio_core_set_if_gain((int)llround(dval));
		if ((sval = mg_json_get_str(json, "$.payload.agc")) != NULL) { radio_core_set_agc(sval); free(sval); }
		if (mg_json_get_num(json, "$.payload.drive", &dval)) radio_core_set_drive((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.mic_gain", &dval)) radio_core_set_mic_gain((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.comp", &dval)) radio_core_set_comp((int)llround(dval));
		if (mg_json_get_bool(json, "$.payload.cessb", &bval)) radio_core_set_cessb(bval);

		bool rit_on = cur.rit_on;
		int rit_hz = cur.rit_hz;
		bool rit_chg = false;
		if (mg_json_get_bool(json, "$.payload.rit_on", &bval)) { rit_on = bval; rit_chg = true; }
		if (mg_json_get_num(json, "$.payload.rit_hz", &dval)) { rit_hz = (int)llround(dval); rit_chg = true; }
		if (rit_chg) radio_core_set_rit(rit_on, rit_hz);

		if (mg_json_get_bool(json, "$.payload.split", &bval)) radio_core_set_split(bval);
		if (mg_json_get_bool(json, "$.payload.nr", &bval)) radio_core_set_nr(bval);
		if (mg_json_get_bool(json, "$.payload.nb", &bval)) radio_core_set_nb(bval);
		if (mg_json_get_bool(json, "$.payload.apf", &bval)) radio_core_set_apf(bval);
		if (mg_json_get_num(json, "$.payload.txmon", &dval)) radio_core_set_txmon((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.sidetone", &dval)) radio_core_set_sidetone((int)llround(dval));
		if (mg_json_get_bool(json, "$.payload.zerobeat", &bval)) radio_core_set_zerobeat(bval);
		if (mg_json_get_bool(json, "$.payload.cw_decode", &bval)) radio_core_set_cw_decode(bval);
		if (mg_json_get_bool(json, "$.payload.tx_eq", &bval)) radio_core_set_tx_eq(bval);
		if (mg_json_get_bool(json, "$.payload.rx_eq", &bval)) radio_core_set_rx_eq(bval);

		bool notch_on = cur.notch_on;
		int notch_hz = cur.notch_hz;
		bool notch_chg = false;
		if (mg_json_get_bool(json, "$.payload.notch_on", &bval)) { notch_on = bval; notch_chg = true; }
		if (mg_json_get_num(json, "$.payload.notch_hz", &dval)) { notch_hz = (int)llround(dval); notch_chg = true; }
		if (notch_chg) radio_core_set_notch(notch_on, notch_hz);

		if (mg_json_get_bool(json, "$.payload.vfo_lock", &bval)) radio_core_set_vfo_lock(bval);
		if (mg_json_get_num(json, "$.payload.notch_bw_hz", &dval)) radio_core_set_notch_bw((int)llround(dval));

		int apf_g = cur.apf_gain_db, apf_w = cur.apf_width_hz;
		bool apf_p_chg = false;
		if (mg_json_get_num(json, "$.payload.apf_gain_db", &dval)) { apf_g = (int)llround(dval); apf_p_chg = true; }
		if (mg_json_get_num(json, "$.payload.apf_width_hz", &dval)) { apf_w = (int)llround(dval); apf_p_chg = true; }
		if (apf_p_chg) radio_core_set_apf_params(apf_g, apf_w);

		char *ctx = mg_json_get_str(json, "$.payload.ctcss_tx");
		char *crx = mg_json_get_str(json, "$.payload.ctcss_rx");
		if (ctx || crx) radio_core_set_ctcss(ctx, crx);
		free(ctx); free(crx);

		int dsp_th = -1, dsp_iv = -1;
		if (mg_json_get_num(json, "$.payload.dsp_threshold", &dval)) dsp_th = (int)llround(dval);
		if (mg_json_get_num(json, "$.payload.dsp_interval", &dval)) dsp_iv = (int)llround(dval);
		if (dsp_th >= 0 || dsp_iv >= 0) radio_core_set_dsp_params(dsp_th, dsp_iv);

		char *cwi = mg_json_get_str(json, "$.payload.cw_input");
		int cwd = -1;
		if (mg_json_get_num(json, "$.payload.cw_delay_ms", &dval)) cwd = (int)llround(dval);
		if (cwi || cwd >= 0) radio_core_set_cw_params(cwi, cwd);
		free(cwi);

		if (mg_json_get_num(json, "$.payload.zero_sens", &dval)) radio_core_set_zero_sens((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.bfo_offset_hz", &dval)) radio_core_set_bfo_offset((int)llround(dval));

		int tpwr = -1, tdur = -1;
		if (mg_json_get_num(json, "$.payload.tune_power", &dval)) tpwr = (int)llround(dval);
		if (mg_json_get_num(json, "$.payload.tune_duration_s", &dval)) tdur = (int)llround(dval);
		if (tpwr >= 0 || tdur >= 0) radio_core_set_tune_params(tpwr, tdur);

		double max_swr = cur.max_vswr;
		bool swr_en = cur.vswr_on, swr_rst = false, swr_chg = false;
		if (mg_json_get_num(json, "$.payload.max_vswr", &dval)) { max_swr = dval; swr_chg = true; }
		if (mg_json_get_bool(json, "$.payload.vswr_on", &bval)) { swr_en = bval; swr_chg = true; }
		if (mg_json_get_bool(json, "$.payload.vswr_reset", &bval) && bval) { swr_rst = true; swr_chg = true; }
		if (swr_chg) radio_core_set_vswr_params(max_swr, swr_en, swr_rst);

		double warn_v = -1.0, crit_v = -1.0;
		if (mg_json_get_num(json, "$.payload.warn_voltage", &dval)) warn_v = dval;
		if (mg_json_get_num(json, "$.payload.crit_voltage", &dval)) crit_v = dval;
		if (warn_v > 0.0 || crit_v > 0.0) radio_core_set_voltage_limits(warn_v, crit_v);

		int ftx_rep = -1, ftx_af = -1, ftx_qmax = -1, ftx_age = -1;
		char *ftx_cq = mg_json_get_str(json, "$.payload.ftx_cq");
		char *ftx_qf = mg_json_get_str(json, "$.payload.ftx_queue_full");
		char *ftx_cb = mg_json_get_str(json, "$.payload.ftx_click_behavior");
		if (mg_json_get_num(json, "$.payload.ftx_repeat", &dval)) ftx_rep = (int)llround(dval);
		if (mg_json_get_bool(json, "$.payload.ftx_auto_freq", &bval)) ftx_af = bval ? 1 : 0;
		if (mg_json_get_num(json, "$.payload.ftx_queue_max", &dval)) ftx_qmax = (int)llround(dval);
		if (mg_json_get_num(json, "$.payload.recent_qso_age", &dval)) ftx_age = (int)llround(dval);
		if (ftx_rep >= 0 || ftx_af >= 0 || ftx_qmax >= 0 || ftx_age >= 0 || ftx_cq || ftx_qf || ftx_cb)
			radio_core_set_ftx_config(ftx_rep, ftx_cq, ftx_af, ftx_qmax, ftx_qf, ftx_cb, ftx_age);
		free(ftx_cq); free(ftx_qf); free(ftx_cb);

		char *xota = mg_json_get_str(json, "$.payload.xota");
		char *sexch = mg_json_get_str(json, "$.payload.sent_exchange");
		int cser = -1;
		if (mg_json_get_num(json, "$.payload.contest_serial", &dval)) cser = (int)llround(dval);
		if (xota || sexch || cser >= 0) radio_core_set_contest_meta(xota, sexch, cser);
		free(xota); free(sexch);

		char *usbo = mg_json_get_str(json, "$.payload.usb_audio_out");
		char *usbi = mg_json_get_str(json, "$.payload.usb_audio_in");
		char *telu = mg_json_get_str(json, "$.payload.telnet_url");
		char *udpd = mg_json_get_str(json, "$.payload.udp_destinations");
		char *adifd = mg_json_get_str(json, "$.payload.adif_destinations");
		int udpe = -1, adife = -1;
		if (mg_json_get_bool(json, "$.payload.udp_enable", &bval)) udpe = bval ? 1 : 0;
		if (mg_json_get_bool(json, "$.payload.adif_enable", &bval)) adife = bval ? 1 : 0;
		if (usbo || usbi || telu || udpd || adifd || udpe >= 0 || adife >= 0)
			radio_core_set_net_audio_config(usbo, usbi, telu, udpe, udpd, adife, adifd);
		free(usbo); free(usbi); free(telu); free(udpd); free(adifd);

		char *newpk = mg_json_get_str(json, "$.payload.passkey");
		if (newpk && newpk[0]) radio_core_set_passkey(newpk);
		free(newpk);

		if (mg_json_get_num(json, "$.payload.squelch", &dval)) radio_core_set_squelch((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.wpm", &dval)) radio_core_set_wpm((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.pitch_hz", &dval)) radio_core_set_pitch((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.tx_pitch_hz", &dval)) radio_core_set_tx_pitch((int)llround(dval));
		if (mg_json_get_num(json, "$.payload.watchdog_ms", &dval)) radio_core_set_watchdog_ms((uint32_t)llround(dval));

		char *mc = mg_json_get_str(json, "$.payload.mycall");
		char *mg = mg_json_get_str(json, "$.payload.mygrid");
		char *pr = mg_json_get_str(json, "$.payload.pota_ref");
		if (mc || mg || pr)
			radio_core_set_station(mc, mg, pr);
		free(mc); free(mg); free(pr);
	} else if (!strcmp(type, "pan.configure")) {
		bool enabled;
		if (mg_json_get_bool(json, "$.payload.enabled", &enabled))
			cl->sub_spectrum = enabled;
		long span = mg_json_get_long(json, "$.payload.display_span_hz", cl->pan_cfg.display_span_hz);
		long center = mg_json_get_long(json, "$.payload.center_hz", cl->pan_cfg.center_hz);
		long width = mg_json_get_long(json, "$.payload.display_width_px", cl->pan_cfg.display_width_px);
		long maxb = mg_json_get_long(json, "$.payload.max_bins", cl->pan_cfg.max_bins);
		long ref_ms = mg_json_get_long(json, "$.payload.refresh_ms", cl->pan_cfg.refresh_ms);

		if (span < 1000) span = 1000;
		if (span > 48000) span = 48000;
		if (width < 64) width = 64;
		if (width > PANADAPTER_FFT_FRAME_BINS) width = PANADAPTER_FFT_FRAME_BINS;
		if (ref_ms < 20) ref_ms = 20;
		if (ref_ms > 500) ref_ms = 500;

		cl->pan_cfg.display_span_hz = (int)span;
		cl->pan_cfg.center_hz = (int)center;
		cl->pan_cfg.display_width_px = (int)width;
		cl->pan_cfg.max_bins = (int)maxb;
		cl->pan_cfg.refresh_ms = (int)ref_ms;
		cl->last_frame_sample_end = 0; /* force immediate fresh frame */
	} else if (!strcmp(type, "audio.configure")) {
		bool rx_on;
		if (mg_json_get_bool(json, "$.payload.rx_enabled", &rx_on))
			cl->sub_audio_rx = rx_on;
	} else if (!strcmp(type, "cmd.exec")) {
		char *cmd = mg_json_get_str(json, "$.payload.command");
		if (cmd) {
			char reply[256] = { 0 };
			radio_core_cmd_exec(cmd, reply, sizeof(reply));
			char esc_id[64], esc_rep[512];
			json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
			json_escape(reply, esc_rep, sizeof(esc_rep));
			char resp[768];
			snprintf(resp, sizeof(resp),
				"{\"v\":1,\"type\":\"cmd.reply\",\"id\":\"%s\",\"ts_ms\":%llu,"
				"\"payload\":{\"text\":\"%s\"}}",
				esc_id, (unsigned long long)ptt_wd_monotonic_ms(), esc_rep);
			ws_send_text(cl->conn, resp);
			free(cmd);
		}
	} else if (!strcmp(type, "eq.get")) {
		send_eq_state(cl->conn, req_id);
	} else if (!strcmp(type, "eq.set")) {
		char *which = mg_json_get_str(json, "$.payload.which");
		bool is_rx = (which && !strcasecmp(which, "rx"));
		free(which);
		long band = mg_json_get_long(json, "$.payload.band", -1);
		double freq = 0, gain = 0, bw = 1.0;
		if (band >= 0 && band < 5) {
			radio_eq_state_t cur_eq;
			radio_core_get_eq(&cur_eq);
			const radio_eq_band_t *b = is_rx ? &cur_eq.rx_bands[band] : &cur_eq.tx_bands[band];
			freq = b->freq_hz; gain = b->gain_db; bw = b->bandwidth;
			mg_json_get_num(json, "$.payload.freq", &freq);
			mg_json_get_num(json, "$.payload.gain", &gain);
			mg_json_get_num(json, "$.payload.bw", &bw);
			radio_core_set_eq_band(is_rx, (int)band, freq, gain, bw);
		}
		send_eq_state(cl->conn, req_id);
	} else if (!strcmp(type, "cw.send")) {
		char *text = mg_json_get_str(json, "$.payload.text");
		if (text) {
			radio_core_cw_send_text(text);
			free(text);
		}
	} else if (!strcmp(type, "tx.abort")) {
		radio_core_abort_all_tx();
		broadcast_digi_queue_all();
	} else if (!strcmp(type, "macro.list")) {
		send_macro_list(cl->conn, req_id);
	} else if (!strcmp(type, "macro.load")) {
		char *fn = mg_json_get_str(json, "$.payload.file");
		send_macro_file(cl->conn, req_id, fn ? fn : "CW1.mc");
		free(fn);
	} else if (!strcmp(type, "macro.save")) {
		char *fn = mg_json_get_str(json, "$.payload.file");
		char *content = mg_json_get_str(json, "$.payload.content");
		if (fn && content && valid_mc_name(fn)) {
			char dirpath[256], full[512];
			find_macro_dir(dirpath, sizeof(dirpath));
			snprintf(full, sizeof(full), "%s/%s", dirpath, fn);
			FILE *f = fopen(full, "w");
			if (f) { fputs(content, f); fclose(f); }
			send_macro_file(cl->conn, req_id, fn);
		} else {
			send_error(cl->conn, req_id, "INVALID_PARAM", "Invalid macro save request");
		}
		free(fn); free(content);
	} else if (!strcmp(type, "swr.sweep")) {
		double start_hz = 14000000.0, stop_hz = 14350000.0;
		mg_json_get_num(json, "$.payload.start_hz", &start_hz);
		mg_json_get_num(json, "$.payload.stop_hz", &stop_hz);
		long steps = mg_json_get_long(json, "$.payload.steps", 21);
		radio_swr_point_t pts[64];
		int n = radio_core_swr_sweep((uint64_t)llround(start_hz), (uint64_t)llround(stop_hz),
		                             (int)steps, pts, 64);
		char esc_id[64];
		json_escape(req_id ? req_id : "", esc_id, sizeof(esc_id));
		char resp[4096];
		int pos = snprintf(resp, sizeof(resp),
			"{\"v\":1,\"type\":\"swr.result\",\"id\":\"%s\",\"ts_ms\":%llu,\"payload\":{\"points\":[",
			esc_id, (unsigned long long)ptt_wd_monotonic_ms());
		for (int i = 0; i < n && (size_t)pos < sizeof(resp) - 96; i++) {
			pos += snprintf(resp + pos, sizeof(resp) - (size_t)pos,
				"%s{\"freq_hz\":%llu,\"vswr\":%.2f,\"fwd_w\":%.1f}",
				i > 0 ? "," : "", (unsigned long long)pts[i].freq_hz,
				pts[i].vswr, pts[i].fwd_watts);
		}
		snprintf(resp + pos, sizeof(resp) - (size_t)pos, "]}}");
		ws_send_text(cl->conn, resp);
	} else if (!strcmp(type, "digi.click_row")) {
		long row = mg_json_get_long(json, "$.payload.row", 0);
		if (row > 0) {
			radio_core_digi_click_row((uint32_t)row);
			broadcast_digi_queue_all();
		}
	} else if (!strcmp(type, "digi.select_update")) {
		char *call = mg_json_get_str(json, "$.payload.call");
		char *grid = mg_json_get_str(json, "$.payload.grid");
		char *sent = mg_json_get_str(json, "$.payload.sent");
		char *rcvd = mg_json_get_str(json, "$.payload.rcvd");
		long tone = mg_json_get_long(json, "$.payload.tone_hz", -1);
		radio_core_digi_update_selected(call, grid, sent, rcvd, (int)tone);
		free(call); free(grid); free(sent); free(rcvd);
		char *auto_m = mg_json_get_str(json, "$.payload.auto_mode");
		if (auto_m) { radio_core_digi_set_auto(auto_m); free(auto_m); }
		char *eo = mg_json_get_str(json, "$.payload.even_odd");
		if (eo) { radio_core_digi_set_even_odd(eo); free(eo); }
		broadcast_digi_queue_all();
	} else if (!strcmp(type, "digi.request_cq")) {
		char *text = mg_json_get_str(json, "$.payload.text");
		radio_core_digi_request_cq(text);
		free(text);
		broadcast_digi_queue_all();
	} else if (!strcmp(type, "digi.send_free_text")) {
		char *text = mg_json_get_str(json, "$.payload.text");
		long tone = mg_json_get_long(json, "$.payload.tone_hz", -1);
		radio_core_digi_send_free_text(text, (int)tone);
		free(text);
		broadcast_digi_queue_all();
	} else if (!strcmp(type, "digi.queue_remove")) {
		long rank = mg_json_get_long(json, "$.payload.rank", -1);
		if (rank >= 0) {
			radio_core_digi_queue_remove((int)rank);
			broadcast_digi_queue_all();
		}
	} else if (!strcmp(type, "digi.queue_clear")) {
		radio_core_digi_queue_clear();
		broadcast_digi_queue_all();
	} else if (!strcmp(type, "digi.end_qso")) {
		radio_core_digi_end_qso();
		broadcast_digi_queue_all();
	} else if (!strcmp(type, "digi.log_qso")) {
		radio_core_digi_log_qso();
		broadcast_digi_queue_all();
	} else if (!strcmp(type, "log.query")) {
		char *search = mg_json_get_str(json, "$.payload.search");
		long from_id = mg_json_get_long(json, "$.payload.from_id", 0);
		long limit = mg_json_get_long(json, "$.payload.limit", 50);
		send_log_results(cl->conn, req_id, search, (int)from_id, (int)limit);
		free(search);
	} else if (!strcmp(type, "log.add")) {
		char *call = mg_json_get_str(json, "$.payload.call");
		char *grid = mg_json_get_str(json, "$.payload.grid");
		char *sent = mg_json_get_str(json, "$.payload.rst_sent");
		char *exchs = mg_json_get_str(json, "$.payload.exch_sent");
		char *rcvd = mg_json_get_str(json, "$.payload.rst_rcvd");
		char *mode = mg_json_get_str(json, "$.payload.mode");
		char *comm = mg_json_get_str(json, "$.payload.comments");
		double fhz = 0;
		mg_json_get_num(json, "$.payload.freq_hz", &fhz);
		if (call && call[0]) {
			radio_core_log_add_manual(call, sent ? sent : "59", exchs ? exchs : "",
			                          rcvd ? rcvd : "59", grid ? grid : "",
			                          fhz > 0 ? (uint64_t)llround(fhz) : 0,
			                          mode, comm ? comm : "");
		} else {
			radio_core_digi_log_qso();
		}
		free(call); free(grid); free(sent); free(exchs); free(rcvd); free(mode); free(comm);
		send_log_results(cl->conn, req_id, NULL, 0, 50);
	} else if (!strcmp(type, "log.delete")) {
		long id = mg_json_get_long(json, "$.payload.id", 0);
		if (id > 0)
			radio_core_log_delete((int)id);
		send_log_results(cl->conn, req_id, NULL, 0, 50);
	} else if (!strcmp(type, "mfk.focus")) {
		char *ctrl = mg_json_get_str(json, "$.payload.control");
		radio_core_set_mfk_target(ctrl);
		free(ctrl);
		radio_state_snapshot_t st;
		radio_core_get_state(&st);
		if (st.mfk_target[0] && strcmp(st.mfk_target, "AF") != 0)
			snprintf(g_mfk_focus_owner, sizeof(g_mfk_focus_owner), "%s", cl->session_id);
		else
			g_mfk_focus_owner[0] = '\0';
	} else if (!strcmp(type, "mfk.step")) {
		long ticks = mg_json_get_long(json, "$.payload.ticks", 0);
		if (ticks != 0)
			radio_core_apply_mfk_delta((int)ticks);
	} else if (!strcmp(type, "mfk.press")) {
		radio_core_mfk_button_press();
		radio_state_snapshot_t st;
		radio_core_get_state(&st);
		if (!st.mfk_target[0] || !strcmp(st.mfk_target, "AF"))
			g_mfk_focus_owner[0] = '\0';
	} else {
		send_error(cl->conn, req_id, "INVALID_PARAM", "Unknown message type");
	}

	free(type);
	free(req_id);
}

static void handle_ws_binary(ws_client_t *cl, const uint8_t *data, size_t len)
{
	if (!cl->authenticated || !data || len < 16)
		return;
	if (data[0] != BIN_AUDIO_TX)
		return;
	uint8_t codec = data[1];
	uint16_t rate = get_u16_le(data + 2);
	uint16_t frame_samples = get_u16_le(data + 12);
	uint16_t payload_bytes = get_u16_le(data + 14);
	if (codec != AUDIO_CODEC_PCM16 || 16u + payload_bytes > len)
		return;
	if (payload_bytes < (uint16_t)(frame_samples * 2u))
		return;

	int rc = radio_core_audio_tx_push(cl->session_id, (const int16_t *)(data + 16),
	                                  (int)frame_samples, (int)rate);
	if (rc < 0)
		send_error(cl->conn, NULL, "PTT_NOT_OWNER", "TX audio rejected without active PTT lease");
}

static void http_ws_handler(struct mg_connection *c, int ev, void *ev_data)
{
	if (ev == MG_EV_HTTP_MSG) {
		struct mg_http_message *hm = (struct mg_http_message *)ev_data;
		if (mg_match(hm->uri, mg_str("/ws/v1"), NULL)) {
			mg_ws_upgrade(c, hm, NULL);
			alloc_client(c);
		} else if (mg_match(hm->uri, mg_str("/api/v1/health"), NULL)) {
			radio_state_snapshot_t st;
			radio_core_get_state(&st);
			mg_http_reply(c, 200, "Content-Type: application/json\r\n",
			              "{\"ok\":true,\"rig\":\"sbitx\",\"version\":\"%s\",\"tx\":%s,\"watchdog_ms\":%u}\n",
			              VER_STR, st.tx ? "true" : "false", st.watchdog_ms);
		} else if (mg_match(hm->uri, mg_str("/api/v1/adif"), NULL)) {
			size_t adif_len = 0;
			char *adif = radio_core_export_adif_alloc(&adif_len);
			if (!adif) {
				mg_http_reply(c, 500, "Content-Type: text/plain\r\n", "ADIF export error\n");
			} else {
				mg_http_reply(c, 200,
				              "Content-Type: text/plain; charset=utf-8\r\n"
				              "Content-Disposition: attachment; filename=\"sbitx_log.adi\"\r\n",
				              "%.*s", (int)adif_len, adif);
				free(adif);
			}
		} else {
			struct mg_http_serve_opts opts = { .root_dir = g_web_root };
			mg_http_serve_dir(c, hm, &opts);
		}
	} else if (ev == MG_EV_WS_MSG) {
		struct mg_ws_message *wm = (struct mg_ws_message *)ev_data;
		ws_client_t *cl = find_client(c);
		if (!cl) return;
		if ((wm->flags & 0x0f) == WEBSOCKET_OP_BINARY)
			handle_ws_binary(cl, (const uint8_t *)wm->data.buf, wm->data.len);
		else if ((wm->flags & 0x0f) == WEBSOCKET_OP_TEXT)
			handle_ws_json(cl, wm->data);
	} else if (ev == MG_EV_CLOSE || ev == MG_EV_ERROR) {
		ws_client_t *cl = find_client(c);
		if (cl) {
			/* MANDATORY RF SAFETY: immediately drop TX if this session held PTT */
			ptt_wd_trip_t trip;
			bool dropped = radio_core_tx_owner_disconnected(cl->session_id, &trip);
			/* Return ENC1 MFK to AF if this disconnecting client owned temporary focus */
			if (g_mfk_focus_owner[0] && !strcmp(g_mfk_focus_owner, cl->session_id)) {
				g_mfk_focus_owner[0] = '\0';
				radio_core_set_mfk_target("AF");
			}
			cl->in_use = false;
			cl->conn = NULL;
			if (dropped)
				broadcast_watchdog_trip(&trip);
		}
	}
}

static void pump_spectrum_frames(uint64_t now_ms)
{
	if (!panadapter_fft_context)
		return;
	radio_state_snapshot_t st;
	radio_core_get_state(&st);
	bool is_cw = (!strcmp(st.mode, "CW") || !strcmp(st.mode, "CWR"));

	for (int i = 0; i < WS_MAX_CLIENTS; i++) {
		ws_client_t *cl = &g_ws_clients[i];
		if (!cl->in_use || !cl->authenticated || !cl->sub_spectrum)
			continue;
		if (cl->conn->send.len > WS_SEND_HIGH_WATER)
			continue;
		if (now_ms - cl->last_spectrum_ms < (uint64_t)cl->pan_cfg.refresh_ms)
			continue;

		struct panadapter_fft_config cfg = cl->pan_cfg;
		cfg.is_cw = is_cw ? 1 : 0;
		cfg.is_tx = st.tx ? 1 : 0;
		cfg.wpm = st.wpm > 0 ? st.wpm : 18;

		/* Request exact native frame from panadapter_fft — ZERO arbitrary daemon resampling! */
		panadapter_fft_request(panadapter_fft_context, &cfg);
		struct panadapter_fft_frame frame;
		if (!panadapter_fft_get_frame(panadapter_fft_context, &cfg, &frame) || frame.count <= 0)
			continue;
		if (frame.sample_end == cl->last_frame_sample_end && frame.sample_end != 0)
			continue;

		uint8_t pkt[48 + PANADAPTER_FFT_FRAME_BINS * 2];
		uint8_t flags = (cfg.is_tx ? 1u : 0u) | (cfg.is_cw ? 2u : 0u);
		pkt[0] = BIN_SPECTRUM_FRAME;
		pkt[1] = flags;
		put_u16_le(pkt + 2, (uint16_t)frame.count);
		put_u16_le(pkt + 4, (uint16_t)frame.fft_bins);
		put_u16_le(pkt + 6, (uint16_t)frame.decimation);
		put_f64_le(pkt + 8, frame.first_hz);
		put_f64_le(pkt + 16, frame.bin_step_hz);
		put_u64_le(pkt + 24, st.freq_hz);
		put_u64_le(pkt + 32, frame.sample_end);
		put_u64_le(pkt + 40, frame.sample_end_ms);

		for (int b = 0; b < frame.count; b++) {
			int32_t tenths = frame.bins[b] * 10;
			if (tenths < -32768) tenths = -32768;
			if (tenths > 32767) tenths = 32767;
			put_u16_le(pkt + 48 + b * 2, (uint16_t)(int16_t)tenths);
		}

		mg_ws_send(cl->conn, pkt, 48u + (size_t)frame.count * 2u, WEBSOCKET_OP_BINARY);
		cl->last_spectrum_ms = now_ms;
		cl->last_frame_sample_end = frame.sample_end;
	}
}

static void pump_audio_rx_frames(uint64_t now_ms)
{
	if (now_ms - g_last_audio_ms < 20ULL)
		return;
	g_last_audio_ms = now_ms;

	int16_t pcm[320];
	int n = radio_core_audio_rx_pop(pcm, 320);
	if (n <= 0)
		return;

	uint8_t pkt[16 + 320 * 2];
	pkt[0] = BIN_AUDIO_RX;
	pkt[1] = AUDIO_CODEC_PCM16;
	put_u16_le(pkt + 2, 16000);
	put_u32_le(pkt + 8, (uint32_t)(now_ms & 0xffffffffu));
	put_u16_le(pkt + 12, (uint16_t)n);
	put_u16_le(pkt + 14, (uint16_t)(n * 2));
	for (int i = 0; i < n; i++)
		put_u16_le(pkt + 16 + i * 2, (uint16_t)pcm[i]);

	for (int i = 0; i < WS_MAX_CLIENTS; i++) {
		ws_client_t *cl = &g_ws_clients[i];
		if (!cl->in_use || !cl->authenticated || !cl->sub_audio_rx)
			continue;
		if (cl->conn->send.len > WS_SEND_HIGH_WATER)
			continue;
		put_u32_le(pkt + 4, ++cl->audio_rx_seq);
		mg_ws_send(cl->conn, pkt, 16u + (size_t)n * 2u, WEBSOCKET_OP_BINARY);
	}
}

static void pump_state_meters_and_console(uint64_t now_ms)
{
	/* 1. Server-side PTT dead-man watchdog check */
	ptt_wd_trip_t trip;
	if (radio_core_tx_poll_watchdog(&trip))
		broadcast_watchdog_trip(&trip);

	/* 2. State diffs & new console/FT8 decode lines */
	uint64_t ver = radio_core_state_version();
	radio_console_entry_t entries[16];

	for (int i = 0; i < WS_MAX_CLIENTS; i++) {
		ws_client_t *cl = &g_ws_clients[i];
		if (!cl->in_use || !cl->authenticated)
			continue;
		if (cl->sub_state && cl->last_state_ver != ver) {
			send_state_message(cl->conn, "state.patch");
			cl->last_state_ver = ver;
		}
		int n = radio_core_console_since(cl->last_console_row, entries, 16);
		for (int k = 0; k < n; k++) {
			send_console_entry(cl, &entries[k]);
			if (entries[k].row > cl->last_console_row)
				cl->last_console_row = entries[k].row;
		}
	}

	/* 3. Meters at ~15 Hz */
	if (now_ms - g_last_meter_ms >= 66ULL) {
		g_last_meter_ms = now_ms;
		radio_meter_t m;
		radio_core_get_meters(&m);
		char buf[512];
		snprintf(buf, sizeof(buf),
			"{\"v\":1,\"type\":\"meter.update\",\"ts_ms\":%llu,\"payload\":{"
			"\"s_units\":%d,\"s_over_db\":%d,\"s_dbm\":%.1f,"
			"\"fwd_watts\":%.2f,\"vswr\":%.2f,\"alc\":%.2f,"
			"\"volts\":%.2f,\"amps\":%.2f,\"zerobeat_hz\":%d,\"voip_dbfs\":%.1f}}",
			(unsigned long long)now_ms,
			m.s_units, m.s_over_db, m.s_dbm,
			m.fwd_watts, m.vswr, m.alc,
			m.volts, m.amps, m.zerobeat_hz, m.voip_dbfs);
		for (int i = 0; i < WS_MAX_CLIENTS; i++) {
			ws_client_t *cl = &g_ws_clients[i];
			if (cl->in_use && cl->authenticated && cl->sub_meter &&
			    cl->conn->send.len <= WS_SEND_HIGH_WATER)
				ws_send_text(cl->conn, buf);
		}
	}
}

int ws_server_init(const ws_server_opts_t *opts)
{
	memset(g_ws_clients, 0, sizeof(g_ws_clients));
	if (opts && opts->web_root && opts->web_root[0])
		snprintf(g_web_root, sizeof(g_web_root), "%s", opts->web_root);

	mg_mgr_init(&g_mgr);
	g_mgr_inited = true;

	uint16_t port = (opts && opts->http_port > 0) ? opts->http_port : 8080;
	char listen_url[64];
	snprintf(listen_url, sizeof(listen_url), "http://0.0.0.0:%u", port);
	if (mg_http_listen(&g_mgr, listen_url, http_ws_handler, NULL) == NULL) {
		fprintf(stderr, "sbitxd: failed to listen on %s\n", listen_url);
		mg_mgr_free(&g_mgr);
		g_mgr_inited = false;
		return -1;
	}
	return 0;
}

void ws_server_poll(int timeout_ms)
{
	if (!g_mgr_inited) return;
	mg_mgr_poll(&g_mgr, timeout_ms);
	uint64_t now_ms = ptt_wd_monotonic_ms();
	pump_state_meters_and_console(now_ms);
	pump_spectrum_frames(now_ms);
	pump_audio_rx_frames(now_ms);
}

void ws_server_shutdown(void)
{
	if (g_mgr_inited) {
		mg_mgr_free(&g_mgr);
		g_mgr_inited = false;
	}
}
