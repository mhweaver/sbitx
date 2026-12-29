#include "qmx_backend.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
	qmx_transport_t tr;
	qmx_cat_t cat;
	qmx_iq_fft_t fft;
	rig_caps_t caps;
	rig_qso_row_t logs[RIG_MAX_LOGS];
	int log_count;
	int next_log_id;
	bool inited;
	uint64_t last_iq_ms;
} qmx_ctx_t;

static int qmx_poll(rig_backend_t *b, uint64_t now_ms)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (!q->inited) {
		q->inited = true;
		qmx_cat_connect_init(&q->cat, q->tr.enable_iq_on_connect, now_ms);
	}
	qmx_cat_poll(&q->cat, now_ms);
	q->caps.cat_connected = q->cat.connected;

	if (q->tr.iq_read_s16) {
		int16_t buf[512 * 2];
		int n = q->tr.iq_read_s16(q->tr.io_ctx, buf, 512);
		if (n > 0) {
			qmx_iq_fft_push_s16(&q->fft, buf, n, q->cat.state.tx, now_ms);
			q->last_iq_ms = now_ms;
			q->caps.iq_streaming = true;
		} else if (now_ms > q->last_iq_ms + 2000ULL) {
			q->caps.iq_streaming = false;
		}
	}
	return 0;
}

static void qmx_destroy(rig_backend_t *b)
{
	if (!b) return;
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (q) {
		/* Mandatory RF safety: unkey QMX on teardown */
		if (q->cat.state.tx)
			qmx_cat_set_tx(&q->cat, false, 0);
		if (q->tr.close_io)
			q->tr.close_io(q->tr.io_ctx);
		free(q);
	}
	free(b);
}

static void qmx_get_caps(rig_backend_t *b, rig_caps_t *out) { *out = ((qmx_ctx_t *)b->ctx)->caps; }
static void qmx_get_state(rig_backend_t *b, rig_state_t *out) { *out = ((qmx_ctx_t *)b->ctx)->cat.state; }
static void qmx_get_meter(rig_backend_t *b, rig_meter_t *out) { *out = ((qmx_ctx_t *)b->ctx)->cat.meter; }

static bool qmx_get_spectrum(rig_backend_t *b, rig_spectrum_frame_t *out)
{
	return qmx_iq_fft_get_frame(&((qmx_ctx_t *)b->ctx)->fft, out);
}

static int qmx_set_freq(rig_backend_t *b, uint64_t freq_hz)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (q->cat.state.vfo_lock) return 0;
	if (q->cat.state.vfo_active == 'B') return qmx_cat_set_vfo_b(&q->cat, freq_hz);
	return qmx_cat_set_freq(&q->cat, freq_hz);
}

static int qmx_set_mode(rig_backend_t *b, const char *mode)
{
	return qmx_cat_set_mode(&((qmx_ctx_t *)b->ctx)->cat, mode);
}

static int qmx_set_band(rig_backend_t *b, const char *band)
{
	if (!band) return -1;
	uint64_t f = 7030000ULL;
	const char *m = "CW";
	if (!strcasecmp(band, "160M")) { f = 1810000ULL; m = "CW"; }
	else if (!strcasecmp(band, "80M")) { f = 3560000ULL; m = "CW"; }
	else if (!strcasecmp(band, "60M")) { f = 5357000ULL; m = "DIGI"; }
	else if (!strcasecmp(band, "40M")) { f = 7030000ULL; m = "CW"; }
	else if (!strcasecmp(band, "30M")) { f = 10116000ULL; m = "CW"; }
	else if (!strcasecmp(band, "20M")) { f = 14060000ULL; m = "CW"; }
	else if (!strcasecmp(band, "17M")) { f = 18086000ULL; m = "CW"; }
	else if (!strcasecmp(band, "15M")) { f = 21060000ULL; m = "CW"; }
	else if (!strcasecmp(band, "12M")) { f = 24906000ULL; m = "CW"; }
	else if (!strcasecmp(band, "10M")) { f = 28060000ULL; m = "CW"; }
	qmx_set_freq(b, f);
	return qmx_set_mode(b, m);
}

static int qmx_vfo_swap(rig_backend_t *b)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	char next = (q->cat.state.vfo_active == 'A') ? 'B' : 'A';
	return qmx_cat_set_vfo_active(&q->cat, next);
}

static int qmx_set_vfo_lock(rig_backend_t *b, bool locked)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	q->cat.state.vfo_lock = locked;
	q->cat.state.state_version++;
	return 0;
}

static int qmx_set_step(rig_backend_t *b, int32_t step_hz)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	q->cat.state.step_hz = step_hz > 0 ? step_hz : 100;
	q->cat.state.state_version++;
	return 0;
}

static int qmx_set_bw(rig_backend_t *b, int32_t lo, int32_t hi)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	q->cat.state.bw_low_hz = lo;
	q->cat.state.bw_high_hz = hi;
	q->cat.state.state_version++;
	return 0;
}

static int qmx_set_af_gain(rig_backend_t *b, int32_t pct) { return qmx_cat_set_af_gain(&((qmx_ctx_t *)b->ctx)->cat, pct); }
static int qmx_set_mute(rig_backend_t *b, bool mute) {
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	q->cat.state.mute = mute;
	q->cat.state.state_version++;
	return qmx_cat_set_af_gain(&q->cat, mute ? 0 : q->cat.state.af_gain);
}
static int qmx_set_rf_gain(rig_backend_t *b, int32_t db) { return qmx_cat_set_rf_gain(&((qmx_ctx_t *)b->ctx)->cat, db); }
static int qmx_set_att(rig_backend_t *b, int32_t att_db) {
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	q->cat.state.att_db = att_db <= -15 ? -20 : (att_db <= -5 ? -10 : 0);
	q->cat.state.state_version++;
	return 0;
}
static int qmx_set_agc(rig_backend_t *b, const char *agc) {
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (agc) snprintf(q->cat.state.agc, sizeof(q->cat.state.agc), "%s", agc);
	q->cat.state.state_version++;
	return 0;
}
static int qmx_set_pwr_w(rig_backend_t *b, int32_t w) {
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (w < 1) w = 1;
	if (w > 5) w = 5;
	q->cat.state.pwr_w = w;
	q->cat.state.state_version++;
	return 0;
}
static int qmx_set_qsk(rig_backend_t *b, bool full) {
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	q->cat.state.qsk_full = full;
	q->cat.state.state_version++;
	return 0;
}
static int qmx_set_iq_mode(rig_backend_t *b, bool on) { return qmx_cat_set_iq_mode(&((qmx_ctx_t *)b->ctx)->cat, on); }
static int qmx_set_rit(rig_backend_t *b, bool on, int32_t hz) { return qmx_cat_set_rit(&((qmx_ctx_t *)b->ctx)->cat, on, hz); }
static int qmx_set_split(rig_backend_t *b, bool on) { return qmx_cat_set_split(&((qmx_ctx_t *)b->ctx)->cat, on); }
static int qmx_set_wpm(rig_backend_t *b, int32_t wpm) { return qmx_cat_set_wpm(&((qmx_ctx_t *)b->ctx)->cat, wpm); }
static int qmx_set_pitch(rig_backend_t *b, int32_t hz) {
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (hz < 300) hz = 300;
	if (hz > 1200) hz = 1200;
	q->cat.state.pitch_hz = hz;
	q->cat.state.state_version++;
	return 0;
}
static int qmx_set_station(rig_backend_t *b, const char *call, const char *grid,
                           const char *pota, const char *sota, const char *iota) {
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (call) snprintf(q->cat.state.mycall, sizeof(q->cat.state.mycall), "%s", call);
	if (grid) snprintf(q->cat.state.mygrid, sizeof(q->cat.state.mygrid), "%s", grid);
	if (pota) snprintf(q->cat.state.pota_ref, sizeof(q->cat.state.pota_ref), "%s", pota);
	if (sota) snprintf(q->cat.state.sota_ref, sizeof(q->cat.state.sota_ref), "%s", sota);
	if (iota) snprintf(q->cat.state.iota_ref, sizeof(q->cat.state.iota_ref), "%s", iota);
	q->cat.state.state_version++;
	return 0;
}
static int qmx_set_watchdog_ms(rig_backend_t *b, uint32_t ms) {
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (ms < 1000) ms = 1000;
	if (ms > 15000) ms = 15000;
	q->cat.state.watchdog_ms = ms;
	return 0;
}

static int qmx_set_mfk_target(rig_backend_t *b, const char *control_id)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	char norm[24] = "AF";
	if (control_id && control_id[0]) {
		size_t i = 0;
		for (; i < sizeof(norm) - 1 && control_id[i]; i++)
			norm[i] = (char)toupper((unsigned char)control_id[i]);
		norm[i] = '\0';
	}
	snprintf(q->cat.state.mfk_target, sizeof(q->cat.state.mfk_target), "%s", norm);
	q->cat.state.state_version++;
	return 0;
}

static int qmx_apply_mfk_delta(rig_backend_t *b, int32_t ticks)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	const char *t = q->cat.state.mfk_target[0] ? q->cat.state.mfk_target : "AF";
	if (!strcmp(t, "RF_GAIN") || !strcmp(t, "RF"))
		return qmx_set_rf_gain(b, q->cat.state.rf_gain_db + ticks * 2);
	if (!strcmp(t, "PWR"))
		return qmx_set_pwr_w(b, q->cat.state.pwr_w + ticks);
	if (!strcmp(t, "WPM"))
		return qmx_set_wpm(b, q->cat.state.wpm + ticks);
	if (!strcmp(t, "PITCH"))
		return qmx_set_pitch(b, q->cat.state.pitch_hz + ticks * 10);
	if (!strcmp(t, "RIT"))
		return qmx_set_rit(b, true, q->cat.state.rit_hz + ticks * 10);
	return qmx_set_af_gain(b, q->cat.state.af_gain + ticks * 2);
}

static int qmx_mfk_press(rig_backend_t *b)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	const char *t = q->cat.state.mfk_target[0] ? q->cat.state.mfk_target : "AF";
	if (!strcmp(t, "AF")) return qmx_set_mute(b, !q->cat.state.mute);
	if (!strcmp(t, "RIT")) return qmx_set_rit(b, !q->cat.state.rit_on, q->cat.state.rit_hz);
	return qmx_set_mfk_target(b, "AF");
}

static int qmx_ptt_set(rig_backend_t *b, bool tx_on, bool is_tune)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	q->cat.state.tune = tx_on && is_tune;
	return qmx_cat_set_tx(&q->cat, tx_on, q->cat.last_poll_ms);
}

static int qmx_ptt_heartbeat(rig_backend_t *b)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	qmx_cat_heartbeat(&q->cat, q->cat.last_poll_ms);
	return 0;
}

static int qmx_tx_abort(rig_backend_t *b)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	q->cat.state.tune = false;
	return qmx_cat_set_tx(&q->cat, false, q->cat.last_poll_ms);
}

static int qmx_cw_send(rig_backend_t *b, const char *text) { return qmx_cat_send_cw(&((qmx_ctx_t *)b->ctx)->cat, text); }

static int qmx_cmd_exec(rig_backend_t *b, const char *cmd, char *reply, size_t reply_sz)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	int rc = qmx_cat_send_raw(&q->cat, cmd);
	if (reply && reply_sz > 0)
		snprintf(reply, reply_sz, "%s", q->cat.last_reply[0] ? q->cat.last_reply : (rc >= 0 ? "CAT SENT" : "CAT ERR"));
	return rc;
}

static int qmx_get_logs(rig_backend_t *b, rig_qso_row_t *out, int max_rows)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	int n = q->log_count < max_rows ? q->log_count : max_rows;
	for (int i = 0; i < n; i++) out[i] = q->logs[i];
	return n;
}

static int qmx_log_add(rig_backend_t *b, const char *call, const char *rst_s,
                       const char *rst_r, const char *grid, const char *comments)
{
	qmx_ctx_t *q = (qmx_ctx_t *)b->ctx;
	if (!call || !call[0]) return -1;
	if (q->log_count < RIG_MAX_LOGS) {
		memmove(&q->logs[1], &q->logs[0], (size_t)q->log_count * sizeof(rig_qso_row_t));
		q->log_count++;
	} else {
		memmove(&q->logs[1], &q->logs[0], (size_t)(RIG_MAX_LOGS - 1) * sizeof(rig_qso_row_t));
	}
	rig_qso_row_t *r = &q->logs[0];
	memset(r, 0, sizeof(*r));
	r->id = q->next_log_id++;
	snprintf(r->freq_khz, sizeof(r->freq_khz), "%.1f", (double)q->cat.state.freq_hz / 1000.0);
	snprintf(r->mode, sizeof(r->mode), "%s", q->cat.state.mode);
	snprintf(r->call, sizeof(r->call), "%s", call);
	snprintf(r->rst_sent, sizeof(r->rst_sent), "%s", rst_s && rst_s[0] ? rst_s : "599");
	snprintf(r->rst_rcvd, sizeof(r->rst_rcvd), "%s", rst_r && rst_r[0] ? rst_r : "599");
	snprintf(r->grid, sizeof(r->grid), "%s", grid ? grid : "");
	snprintf(r->comments, sizeof(r->comments), "%s", comments ? comments : "");
	return 0;
}

static const rig_backend_ops_t g_qmx_ops = {
	.poll = qmx_poll,
	.destroy = qmx_destroy,
	.get_caps = qmx_get_caps,
	.get_state = qmx_get_state,
	.get_meter = qmx_get_meter,
	.get_spectrum = qmx_get_spectrum,
	.set_freq = qmx_set_freq,
	.set_mode = qmx_set_mode,
	.set_band = qmx_set_band,
	.vfo_swap = qmx_vfo_swap,
	.set_vfo_lock = qmx_set_vfo_lock,
	.set_step = qmx_set_step,
	.set_bw = qmx_set_bw,
	.set_af_gain = qmx_set_af_gain,
	.set_mute = qmx_set_mute,
	.set_rf_gain = qmx_set_rf_gain,
	.set_att = qmx_set_att,
	.set_agc = qmx_set_agc,
	.set_pwr_w = qmx_set_pwr_w,
	.set_qsk = qmx_set_qsk,
	.set_iq_mode = qmx_set_iq_mode,
	.set_rit = qmx_set_rit,
	.set_split = qmx_set_split,
	.set_wpm = qmx_set_wpm,
	.set_pitch = qmx_set_pitch,
	.set_station = qmx_set_station,
	.set_watchdog_ms = qmx_set_watchdog_ms,
	.set_mfk_target = qmx_set_mfk_target,
	.apply_mfk_delta = qmx_apply_mfk_delta,
	.mfk_press = qmx_mfk_press,
	.ptt_set = qmx_ptt_set,
	.ptt_heartbeat = qmx_ptt_heartbeat,
	.tx_abort = qmx_tx_abort,
	.cw_send = qmx_cw_send,
	.digi_send = qmx_cw_send,
	.cmd_exec = qmx_cmd_exec,
	.get_logs = qmx_get_logs,
	.log_add = qmx_log_add,
};

rig_backend_t *qmx_backend_create(const qmx_transport_t *transport)
{
	if (!transport) return NULL;
	rig_backend_t *b = (rig_backend_t *)calloc(1, sizeof(*b));
	qmx_ctx_t *q = (qmx_ctx_t *)calloc(1, sizeof(*q));
	if (!b || !q) {
		free(b);
		free(q);
		return NULL;
	}
	b->ops = &g_qmx_ops;
	b->ctx = q;
	q->tr = *transport;
	q->next_log_id = 1;
	qmx_cat_init(&q->cat, transport->serial_write, transport->serial_read, transport->io_ctx);
	qmx_iq_fft_init(&q->fft);

	q->caps.profile = RIG_PROFILE_QMX;
	snprintf(q->caps.rig_id, sizeof(q->caps.rig_id), "qmx");
	snprintf(q->caps.rig_label, sizeof(q->caps.rig_label), "%s",
	         transport->rig_label ? transport->rig_label : "QMX/QMX+ USB CAT+IQ");
	q->caps.rx_panadapter = true;
	q->caps.tx_panadapter = false;
	q->caps.ftx_queue = false;
	q->caps.cat_connected = false;
	q->caps.iq_streaming = false;
	q->caps.native_span_hz = 48000;
	q->caps.iq_if_offset_hz = 12000;
	q->caps.control_mask = rig_caps_mask_qmx();
	return b;
}
