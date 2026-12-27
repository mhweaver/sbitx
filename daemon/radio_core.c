#include "radio_core.h"
#include "hw_bridge.h"

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ftx_rules.h"
#include "ini.h"
#include "logbook.h"
#include "modem_ft8.h"
#include "panadapter_fft.h"
#include "para_eq.h"
#include "sdr.h"
#include "sdr_ui.h"
#include "sound.h"
#include "swr_monitor.h"
#include "udp_broadcast.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Functions & globals from src/sbitx.c / hw_bridge.c */
extern int calculate_s_meter(struct rx *r, double rx_gain);
extern int browser_mic_input(int16_t *samples, int count);
extern int fwdpower;
extern int vswr;
extern float alc_level;
extern int input_volume;
extern int eq_is_enabled;
extern int rx_eq_is_enabled;
extern parametriceq tx_eq;
extern parametriceq rx_eq;
extern int noise_threshold;
extern int noise_update_interval;
extern int zero_beat_min_magnitude;
extern int bfo_freq_runtime_offset;
extern struct apf apf1;
extern int txmon_control_level;
extern char usb_audio_play_device[64];
extern char usb_audio_cap_device[64];

/* Weak fallbacks for mock builds (overridden by daemon/hw_bridge.c in real sbitxd) */
__attribute__((weak)) int hw_bridge_init(void) { return 0; }
__attribute__((weak)) void hw_bridge_shutdown(void) {}
__attribute__((weak)) bool hw_bridge_is_real(void) { return false; }
__attribute__((weak)) bool hw_bridge_read_ina260(float *v, float *a) { (void)v; (void)a; return false; }
__attribute__((weak)) void hw_bridge_set_apf(bool on, float gain_db, float width_hz)
{
	apf1.gain = gain_db;
	apf1.width = width_hz;
	double binw = 96000.0 / (double)MAX_BINS;
	double q = 2.0 * (double)width_hz * (double)width_hz;
	if (q > 1e-6) {
		apf1.coeff[0] = (float)pow(10.0, (double)gain_db * exp(-(16.0 * binw * binw) / q) / 10.0);
		apf1.coeff[1] = (float)pow(10.0, (double)gain_db * exp(-(9.0 * binw * binw) / q) / 10.0);
		apf1.coeff[2] = (float)pow(10.0, (double)gain_db * exp(-(4.0 * binw * binw) / q) / 10.0);
		apf1.coeff[3] = (float)pow(10.0, (double)gain_db * exp(-(binw * binw) / q) / 10.0);
		apf1.coeff[4] = (float)pow(10.0, (double)gain_db / 10.0);
		apf1.coeff[5] = apf1.coeff[3];
		apf1.coeff[6] = apf1.coeff[2];
		apf1.coeff[7] = apf1.coeff[1];
		apf1.coeff[8] = apf1.coeff[0];
	}
	apf1.ison = on ? 1 : 0;
}
__attribute__((weak)) void hw_bridge_set_tune_key(bool down) { (void)down; }
__attribute__((weak)) void hw_bridge_sync_usb_mode(const char *mode) { (void)mode; }
__attribute__((weak)) void hw_bridge_poll_encoders(int *vt, int *mt, bool *e1s, bool *e2s, bool *e2l)
{
	if (vt) *vt = 0;
	if (mt) *mt = 0;
	if (e1s) *e1s = false;
	if (e2s) *e2s = false;
	if (e2l) *e2l = false;
}
__attribute__((weak)) int poll_vswr_alert_timeout(void) { return 0; }

#define MAX_FIELDS 128

typedef struct {
	char cmd[48];
	char label[48];
	char value[160];
} core_field_t;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static core_field_t g_fields[MAX_FIELDS];
static int g_field_count = 0;

static radio_console_entry_t g_console[RADIO_CONSOLE_RING_CAP];
static uint32_t g_console_next_row = 1;
static int g_console_head = 0;
static int g_console_count = 0;

static ptt_watchdog_t g_watchdog;
static radio_state_snapshot_t g_state;
static radio_meter_t g_meters;
static char g_passkey[64] = "123";
static bool g_mock_hw = false;
static bool g_sim_rf = false;
static bool g_running = false;

static sqlite3 *g_db = NULL;
static char g_db_path[256] = "/tmp/sbitxd_logbook.db";

static pthread_t g_sim_thread;
static bool g_sim_thread_started = false;
static pthread_t g_hw_thread;
static bool g_hw_thread_started = false;
static int g_in_tx_flag = 0;
static time_t g_last_ini_save = 0;

/* Ring buffer for 16 kHz PCM16 remote RX audio */
#define AUDIO_RX_RING_CAP 16384
static int16_t g_audio_rx_ring[AUDIO_RX_RING_CAP];
static int g_audio_rx_head = 0;
static int g_audio_rx_tail = 0;
static pthread_mutex_t g_audio_mu = PTHREAD_MUTEX_INITIALIZER;

static void audio_rx_push_samples(const int16_t *samples, int count)
{
	pthread_mutex_lock(&g_audio_mu);
	for (int i = 0; i < count; i++) {
		int next = (g_audio_rx_head + 1) % AUDIO_RX_RING_CAP;
		if (next == g_audio_rx_tail)
			g_audio_rx_tail = (g_audio_rx_tail + 1) % AUDIO_RX_RING_CAP;
		g_audio_rx_ring[g_audio_rx_head] = samples[i];
		g_audio_rx_head = next;
	}
	pthread_mutex_unlock(&g_audio_mu);
}

int radio_core_audio_rx_pop(int16_t *out_pcm16, int max_samples)
{
	/* First drain any real DSP audio queued in sbitx.c's qremote */
	int16_t tmp[2048];
	int n_dsp = remote_audio_output(tmp);
	if (n_dsp > 0)
		audio_rx_push_samples(tmp, n_dsp);

	pthread_mutex_lock(&g_mu);
	bool muted = g_state.mute;
	pthread_mutex_unlock(&g_mu);

	pthread_mutex_lock(&g_audio_mu);
	int count = 0;
	while (count < max_samples && g_audio_rx_tail != g_audio_rx_head) {
		int16_t s = g_audio_rx_ring[g_audio_rx_tail];
		out_pcm16[count++] = muted ? 0 : s;
		g_audio_rx_tail = (g_audio_rx_tail + 1) % AUDIO_RX_RING_CAP;
	}
	pthread_mutex_unlock(&g_audio_mu);
	return count;
}

int radio_core_audio_tx_push(const char *owner_id, const int16_t *pcm16,
                             int sample_count, int sample_rate_hz)
{
	if (!ptt_wd_is_owner(&g_watchdog, owner_id))
		return -1;
	if (!pcm16 || sample_count <= 0)
		return 0;

	/* Convert 16 kHz remote PCM16 to 8 kHz with a 2-tap anti-alias average for sbitx.c's
	 * browser_mic_input() jitter buffer (which expects 8 kHz PCM16). */
	if (sample_rate_hz == 16000) {
		int out_n = sample_count / 2;
		int16_t buf8k[1024];
		if (out_n > 1024)
			out_n = 1024;
		for (int i = 0; i < out_n; i++) {
			int32_t avg = ((int32_t)pcm16[2 * i] + (int32_t)pcm16[2 * i + 1]) / 2;
			buf8k[i] = (int16_t)avg;
		}
		return browser_mic_input(buf8k, out_n);
	}
	int n = sample_count > 1024 ? 1024 : sample_count;
	return browser_mic_input((int16_t *)pcm16, n);
}

/* --- Internal field store (locked helpers) --- */
static core_field_t *find_field_locked(const char *key)
{
	if (!key)
		return NULL;
	for (int i = 0; i < g_field_count; i++) {
		if (!strcasecmp(g_fields[i].label, key) || !strcasecmp(g_fields[i].cmd, key))
			return &g_fields[i];
	}
	return NULL;
}

static void set_field_pair_locked(const char *cmd, const char *label, const char *val)
{
	core_field_t *f = find_field_locked(label);
	if (!f)
		f = find_field_locked(cmd);
	if (!f) {
		if (g_field_count >= MAX_FIELDS)
			return;
		f = &g_fields[g_field_count++];
		memset(f, 0, sizeof(*f));
	}
	if (cmd && cmd[0])
		snprintf(f->cmd, sizeof(f->cmd), "%s", cmd);
	if (label && label[0])
		snprintf(f->label, sizeof(f->label), "%s", label);
	snprintf(f->value, sizeof(f->value), "%s", val ? val : "");
}

static void sync_state_from_fields_locked(void)
{
	core_field_t *f;
	if ((f = find_field_locked("CALL"))) snprintf(g_state.call, sizeof(g_state.call), "%s", f->value);
	if ((f = find_field_locked("EXCH"))) snprintf(g_state.grid, sizeof(g_state.grid), "%s", f->value);
	if ((f = find_field_locked("SENT"))) snprintf(g_state.sent, sizeof(g_state.sent), "%s", f->value);
	if ((f = find_field_locked("RECV"))) snprintf(g_state.rcvd, sizeof(g_state.rcvd), "%s", f->value);
	if ((f = find_field_locked("FTX_AUTO"))) snprintf(g_state.ftx_auto, sizeof(g_state.ftx_auto), "%s", f->value);
	if ((f = find_field_locked("FTX_TX1ST"))) snprintf(g_state.ftx_tx1st, sizeof(g_state.ftx_tx1st), "%s", f->value);
	if ((f = find_field_locked("TX_PITCH"))) g_state.tx_pitch_hz = atoi(f->value);
	if ((f = find_field_locked("FTX_RX_PITCH"))) g_state.rx_pitch_hz = atoi(f->value);
	g_state.state_version++;
}

static const char *band_for_freq(uint64_t f)
{
	if (f < 4200000ULL)  return "80M";
	if (f < 5600000ULL)  return "60M";
	if (f < 8000000ULL)  return "40M";
	if (f < 11000000ULL) return "30M";
	if (f < 15000000ULL) return "20M";
	if (f < 19000000ULL) return "17M";
	if (f < 22000000ULL) return "15M";
	if (f < 26000000ULL) return "12M";
	return "10M";
}

/* --- sdr_ui.h implementation (used by modem_ft8.c & sbitx.c) --- */
const char *field_str(const char *label)
{
	/* Note: callers in modem_ft8.c expect a persistent pointer; core_field_t::value lives in static storage. */
	pthread_mutex_lock(&g_mu);
	core_field_t *f = find_field_locked(label);
	const char *ret = f ? f->value : "";
	pthread_mutex_unlock(&g_mu);
	return ret;
}

int field_int(char *label)
{
	const char *v = field_str(label);
	return v ? atoi(v) : 0;
}

int field_set(const char *label, const char *new_value)
{
	pthread_mutex_lock(&g_mu);
	core_field_t *f = find_field_locked(label);
	if (!f)
		set_field_pair_locked(label, label, new_value);
	else
		snprintf(f->value, sizeof(f->value), "%s", new_value ? new_value : "");
	sync_state_from_fields_locked();
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int set_field_int(const char *id, int value)
{
	char buf[32];
	snprintf(buf, sizeof(buf), "%d", value);
	return field_set(id, buf);
}

int get_field_value(const char *id, char *value)
{
	pthread_mutex_lock(&g_mu);
	core_field_t *f = find_field_locked(id);
	if (!f) {
		value[0] = '\0';
		pthread_mutex_unlock(&g_mu);
		return -1;
	}
	strcpy(value, f->value);
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int get_field_value_by_label(const char *label, char *value)
{
	return get_field_value(label, value);
}

uint32_t write_console_semantic(const char *text, const text_span_semantic *sem, int sem_count)
{
	pthread_mutex_lock(&g_mu);
	uint32_t row = g_console_next_row++;
	int idx = g_console_head;
	g_console_head = (g_console_head + 1) % RADIO_CONSOLE_RING_CAP;
	if (g_console_count < RADIO_CONSOLE_RING_CAP)
		g_console_count++;

	radio_console_entry_t *e = &g_console[idx];
	memset(e, 0, sizeof(*e));
	e->row = row;
	snprintf(e->text, sizeof(e->text), "%s", text ? text : "");
	e->len = (int)strlen(e->text);
	int n = sem_count > MAX_CONSOLE_LINE_STYLES ? MAX_CONSOLE_LINE_STYLES : sem_count;
	e->sem_count = n;
	for (int i = 0; i < n; i++) {
		e->spans[i] = sem[i];
		e->spans[i].start_row = row;
	}
	e->is_digi_decode = (n > 0 && (sem[0].semantic == STYLE_FT8_RX ||
	                               sem[0].semantic == STYLE_FT8_TX ||
	                               sem[0].semantic == STYLE_FT8_QUEUED ||
	                               sem[0].semantic == STYLE_FT8_REPLY));
	pthread_mutex_unlock(&g_mu);
	return row;
}

void write_console(sbitx_style style, const char *text)
{
	size_t l = text ? strlen(text) : 0;
	text_span_semantic s = {
		.start_row = 0,
		.start_column = 0,
		.length = (uint8_t)(l > 255 ? 255 : l),
		.semantic = (uint8_t)style
	};
	write_console_semantic(text ? text : "", &s, 1);
}

int extract_single_semantic(const char *text, int text_len, text_span_semantic span,
                            char *out, int outlen)
{
	int start = span.start_column;
	int len = span.length;
	int sem = span.semantic;
	if (!text || !out || outlen <= 0 || len <= 0 || start < 0 || start + len > text_len)
		return -1;
	--len;
	if (text[start + len] == ' ')
		--len;
	if (sem == STYLE_CALLER || sem == STYLE_CALLEE || sem == STYLE_MYCALL) {
		if (len >= 0 && text[start + len] == '>')
			--len;
		if (len >= 0 && text[start] == '<') {
			++start;
			--len;
		}
	}
	++len;
	if (start < 0 || len < 0)
		return -1;
	int copy_len = len < outlen - 1 ? len : outlen - 1;
	memcpy(out, text + start, (size_t)copy_len);
	out[copy_len] = '\0';
	return start;
}

int extract_semantic(const char *text, int text_len, const text_span_semantic *spans,
                     sbitx_style sem, char *out, int outlen)
{
	if (!text || !spans || !out || outlen <= 0)
		return -1;
	sbitx_style alt = sem;
	if (sem == STYLE_CALLER) alt = STYLE_RECENT_CALLER;
	else if (sem == STYLE_GRID) alt = STYLE_EXISTING_GRID;

	for (int i = 0; i < MAX_CONSOLE_LINE_STYLES; i++) {
		if (spans[i].length == 0)
			continue;
		if (spans[i].semantic == sem || spans[i].semantic == alt)
			return extract_single_semantic(text, text_len, spans[i], out, outlen);
	}
	return -1;
}

int console_line_by_row(uint32_t row, const char **out_text, int *out_len,
                        const text_span_semantic **out_spans)
{
	pthread_mutex_lock(&g_mu);
	for (int i = 0; i < g_console_count; i++) {
		int idx = (g_console_head - 1 - i + RADIO_CONSOLE_RING_CAP) % RADIO_CONSOLE_RING_CAP;
		if (g_console[idx].row == row) {
			if (out_text) *out_text = g_console[idx].text;
			if (out_len) *out_len = g_console[idx].len;
			if (out_spans) *out_spans = g_console[idx].spans;
			pthread_mutex_unlock(&g_mu);
			return 0;
		}
	}
	pthread_mutex_unlock(&g_mu);
	return -1;
}

int console_extract_semantic(uint32_t row, sbitx_style sem, char *out, int outlen)
{
	const char *txt = NULL;
	int len = 0;
	const text_span_semantic *spans = NULL;
	if (console_line_by_row(row, &txt, &len, &spans) != 0)
		return -1;
	return extract_semantic(txt, len, spans, sem, out, outlen);
}

int radio_core_console_since(uint32_t last_row, radio_console_entry_t *out, int max_out)
{
	pthread_mutex_lock(&g_mu);
	int count = 0;
	int oldest = (g_console_head - g_console_count + RADIO_CONSOLE_RING_CAP) % RADIO_CONSOLE_RING_CAP;
	for (int i = 0; i < g_console_count && count < max_out; i++) {
		int idx = (oldest + i) % RADIO_CONSOLE_RING_CAP;
		if (g_console[idx].row > last_row)
			out[count++] = g_console[idx];
	}
	pthread_mutex_unlock(&g_mu);
	return count;
}

/* --- SQLite headless logbook (zero GTK) --- */
void logbook_open(void)
{
	if (g_db)
		return;
	if (sqlite3_open(g_db_path, &g_db) != SQLITE_OK) {
		fprintf(stderr, "sbitxd: unable to open logbook %s\n", g_db_path);
		return;
	}
	const char *create_sql =
		"CREATE TABLE IF NOT EXISTS logbook ("
		"id INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,"
		"mode TEXT,"
		"freq TEXT,"
		"qso_date TEXT,"
		"qso_time TEXT,"
		"callsign_sent TEXT,"
		"rst_sent TEXT,"
		"exch_sent TEXT,"
		"callsign_recv TEXT,"
		"rst_recv TEXT,"
		"exch_recv TEXT,"
		"tx_id TEXT,"
		"comments TEXT,"
		"tx_power INT,"
		"vswr INT,"
		"xota TEXT,"
		"xota_loc TEXT);";
	sqlite3_exec(g_db, create_sql, NULL, NULL, NULL);
}

void logbook_close(void)
{
	if (g_db) {
		sqlite3_close(g_db);
		g_db = NULL;
	}
}

void logbook_add(const char *contact_callsign, const char *rst_sent, const char *exchange_sent,
                 const char *rst_recv, const char *exchange_recv, int tx_power, int tx_vswr,
                 const char *xota, const char *xota_loc, const char *comments)
{
	if (!contact_callsign || !contact_callsign[0])
		return;
	logbook_open();
	if (!g_db)
		return;

	time_t now = time(NULL);
	struct tm tm_utc;
	gmtime_r(&now, &tm_utc);
	char date_str[16], time_str[16], freq_str[24];
	snprintf(date_str, sizeof(date_str), "%04d-%02d-%02d",
	         tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
	snprintf(time_str, sizeof(time_str), "%02d%02d", tm_utc.tm_hour, tm_utc.tm_min);

	pthread_mutex_lock(&g_mu);
	snprintf(freq_str, sizeof(freq_str), "%.1f", (double)g_state.freq_hz / 1000.0);
	char mode_copy[16], mycall_copy[24];
	snprintf(mode_copy, sizeof(mode_copy), "%s", g_state.mode);
	snprintf(mycall_copy, sizeof(mycall_copy), "%s", g_state.mycall);
	pthread_mutex_unlock(&g_mu);

	const char *sql =
		"INSERT INTO logbook (mode, freq, qso_date, qso_time, callsign_sent, rst_sent, "
		"exch_sent, callsign_recv, rst_recv, exch_recv, tx_id, comments, tx_power, vswr, xota, xota_loc) "
		"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, '', ?, ?, ?, ?, ?);";
	sqlite3_stmt *stmt = NULL;
	if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, mode_copy, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 2, freq_str, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 3, date_str, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 4, time_str, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 5, mycall_copy, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 6, rst_sent ? rst_sent : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 7, exchange_sent ? exchange_sent : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 8, contact_callsign, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 9, rst_recv ? rst_recv : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 10, exchange_recv ? exchange_recv : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 11, comments ? comments : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_int(stmt, 12, tx_power);
		sqlite3_bind_int(stmt, 13, tx_vswr);
		sqlite3_bind_text(stmt, 14, xota ? xota : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 15, xota_loc ? xota_loc : "", -1, SQLITE_TRANSIENT);
		sqlite3_step(stmt);
		sqlite3_finalize(stmt);
	}
}

time_t logbook_last_qso(const char *callsign, int len)
{
	(void)callsign;
	(void)len;
	return 0;
}

time_t logbook_grid_last_qso(const char *id, int len)
{
	(void)id;
	(void)len;
	return 0;
}

int radio_core_log_add_manual(const char *call, const char *rst_sent, const char *exch_sent,
                              const char *rst_recv, const char *exch_recv,
                              uint64_t freq_hz, const char *mode, const char *comments)
{
	if (!call || !call[0])
		return -1;
	logbook_open();
	if (!g_db)
		return -1;

	time_t now = time(NULL);
	struct tm tm_utc;
	gmtime_r(&now, &tm_utc);
	char date_str[16], time_str[16], freq_str[24];
	snprintf(date_str, sizeof(date_str), "%04d-%02d-%02d",
	         tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
	snprintf(time_str, sizeof(time_str), "%02d%02d", tm_utc.tm_hour, tm_utc.tm_min);

	pthread_mutex_lock(&g_mu);
	uint64_t f = freq_hz > 0 ? freq_hz : g_state.freq_hz;
	snprintf(freq_str, sizeof(freq_str), "%.1f", (double)f / 1000.0);
	char mode_copy[16], mycall_copy[24], xota_copy[16], pota_copy[24];
	snprintf(mode_copy, sizeof(mode_copy), "%s", (mode && mode[0]) ? mode : g_state.mode);
	snprintf(mycall_copy, sizeof(mycall_copy), "%s", g_state.mycall);
	snprintf(xota_copy, sizeof(xota_copy), "%s", g_state.xota);
	snprintf(pota_copy, sizeof(pota_copy), "%s", g_state.pota_ref);
	int pwr = (int)(g_meters.fwd_watts * 10.0);
	int swr = (int)(g_meters.vswr * 10.0);
	pthread_mutex_unlock(&g_mu);

	const char *sql =
		"INSERT INTO logbook (mode, freq, qso_date, qso_time, callsign_sent, rst_sent, "
		"exch_sent, callsign_recv, rst_recv, exch_recv, tx_id, comments, tx_power, vswr, xota, xota_loc) "
		"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, '', ?, ?, ?, ?, ?);";
	sqlite3_stmt *stmt = NULL;
	int rc = -1;
	if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, mode_copy, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 2, freq_str, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 3, date_str, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 4, time_str, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 5, mycall_copy, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 6, rst_sent ? rst_sent : "599", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 7, exch_sent ? exch_sent : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 8, call, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 9, rst_recv ? rst_recv : "599", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 10, exch_recv ? exch_recv : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 11, comments ? comments : "", -1, SQLITE_TRANSIENT);
		sqlite3_bind_int(stmt, 12, pwr);
		sqlite3_bind_int(stmt, 13, swr);
		sqlite3_bind_text(stmt, 14, xota_copy, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(stmt, 15, pota_copy, -1, SQLITE_TRANSIENT);
		if (sqlite3_step(stmt) == SQLITE_DONE)
			rc = (int)sqlite3_last_insert_rowid(g_db);
		sqlite3_finalize(stmt);
	}
	return rc;
}

int radio_core_log_delete(int qso_id)
{
	if (qso_id <= 0)
		return -1;
	logbook_open();
	if (!g_db)
		return -1;
	sqlite3_stmt *stmt = NULL;
	int rc = -1;
	if (sqlite3_prepare_v2(g_db, "DELETE FROM logbook WHERE id = ?;", -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_int(stmt, 1, qso_id);
		if (sqlite3_step(stmt) == SQLITE_DONE)
			rc = 0;
		sqlite3_finalize(stmt);
	}
	return rc;
}

int radio_core_log_query(const char *search, int from_id, int limit,
                         radio_qso_row_t *out, int max_out)
{
	logbook_open();
	if (!g_db || !out || max_out <= 0)
		return 0;
	if (limit <= 0 || limit > max_out)
		limit = max_out;

	sqlite3_stmt *stmt = NULL;
	const char *sql;
	if (search && search[0]) {
		sql = from_id > 0
			? "SELECT id,qso_date,qso_time,freq,mode,callsign_recv,rst_sent,exch_sent,rst_recv,exch_recv,tx_power,vswr,comments "
			  "FROM logbook WHERE callsign_recv LIKE ? AND id < ? ORDER BY id DESC LIMIT ?;"
			: "SELECT id,qso_date,qso_time,freq,mode,callsign_recv,rst_sent,exch_sent,rst_recv,exch_recv,tx_power,vswr,comments "
			  "FROM logbook WHERE callsign_recv LIKE ? ORDER BY id DESC LIMIT ?;";
	} else {
		sql = from_id > 0
			? "SELECT id,qso_date,qso_time,freq,mode,callsign_recv,rst_sent,exch_sent,rst_recv,exch_recv,tx_power,vswr,comments "
			  "FROM logbook WHERE id < ? ORDER BY id DESC LIMIT ?;"
			: "SELECT id,qso_date,qso_time,freq,mode,callsign_recv,rst_sent,exch_sent,rst_recv,exch_recv,tx_power,vswr,comments "
			  "FROM logbook ORDER BY id DESC LIMIT ?;";
	}

	if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK)
		return 0;

	char pattern[64];
	int idx = 1;
	if (search && search[0]) {
		snprintf(pattern, sizeof(pattern), "%s%%", search);
		sqlite3_bind_text(stmt, idx++, pattern, -1, SQLITE_TRANSIENT);
	}
	if (from_id > 0)
		sqlite3_bind_int(stmt, idx++, from_id);
	sqlite3_bind_int(stmt, idx, limit);

	int n = 0;
	while (n < limit && sqlite3_step(stmt) == SQLITE_ROW) {
		radio_qso_row_t *r = &out[n++];
		memset(r, 0, sizeof(*r));
		r->id = sqlite3_column_int(stmt, 0);
		const char *s;
		if ((s = (const char *)sqlite3_column_text(stmt, 1))) snprintf(r->qso_date, sizeof(r->qso_date), "%s", s);
		if ((s = (const char *)sqlite3_column_text(stmt, 2))) snprintf(r->qso_time, sizeof(r->qso_time), "%s", s);
		if ((s = (const char *)sqlite3_column_text(stmt, 3))) snprintf(r->freq, sizeof(r->freq), "%s", s);
		if ((s = (const char *)sqlite3_column_text(stmt, 4))) snprintf(r->mode, sizeof(r->mode), "%s", s);
		if ((s = (const char *)sqlite3_column_text(stmt, 5))) snprintf(r->call, sizeof(r->call), "%s", s);
		if ((s = (const char *)sqlite3_column_text(stmt, 6))) snprintf(r->rst_sent, sizeof(r->rst_sent), "%s", s);
		if ((s = (const char *)sqlite3_column_text(stmt, 7))) snprintf(r->exch_sent, sizeof(r->exch_sent), "%s", s);
		if ((s = (const char *)sqlite3_column_text(stmt, 8))) snprintf(r->rst_recv, sizeof(r->rst_recv), "%s", s);
		if ((s = (const char *)sqlite3_column_text(stmt, 9))) snprintf(r->exch_recv, sizeof(r->exch_recv), "%s", s);
		r->tx_power = sqlite3_column_int(stmt, 10);
		r->vswr = sqlite3_column_int(stmt, 11);
		if ((s = (const char *)sqlite3_column_text(stmt, 12))) snprintf(r->comments, sizeof(r->comments), "%s", s);
	}
	sqlite3_finalize(stmt);
	return n;
}

char *radio_core_export_adif_alloc(size_t *out_len)
{
	radio_qso_row_t rows[RADIO_MAX_QSO_QUERY];
	int n = radio_core_log_query(NULL, 0, RADIO_MAX_QSO_QUERY, rows, RADIO_MAX_QSO_QUERY);

	size_t cap = 4096 + (size_t)n * 320;
	char *buf = (char *)malloc(cap);
	if (!buf)
		return NULL;

	size_t pos = (size_t)snprintf(buf, cap,
		"ADIF Export from sbitxd Unified Console\n"
		"<ADIF_VER:5>3.1.4\n"
		"<PROGRAMID:6>sbitxd\n"
		"<EOH>\n");

	for (int i = 0; i < n; i++) {
		char date_compact[16] = { 0 };
		int di = 0;
		for (int k = 0; rows[i].qso_date[k] && di < 8; k++) {
			if (isdigit((unsigned char)rows[i].qso_date[k]))
				date_compact[di++] = rows[i].qso_date[k];
		}
		double freq_mhz = atof(rows[i].freq) / 1000.0;
		char freq_mhz_s[24];
		snprintf(freq_mhz_s, sizeof(freq_mhz_s), "%.6f", freq_mhz);

		int w = snprintf(buf + pos, cap - pos,
			"<CALL:%zu>%s <QSO_DATE:%zu>%s <TIME_ON:%zu>%s <FREQ:%zu>%s <MODE:%zu>%s "
			"<RST_SENT:%zu>%s <RST_RCVD:%zu>%s <GRIDSQUARE:%zu>%s <EOR>\n",
			strlen(rows[i].call), rows[i].call,
			strlen(date_compact), date_compact,
			strlen(rows[i].qso_time), rows[i].qso_time,
			strlen(freq_mhz_s), freq_mhz_s,
			strlen(rows[i].mode), rows[i].mode,
			strlen(rows[i].rst_sent), rows[i].rst_sent,
			strlen(rows[i].rst_recv), rows[i].rst_recv,
			strlen(rows[i].exch_recv), rows[i].exch_recv);
		if (w > 0 && pos + (size_t)w < cap)
			pos += (size_t)w;
	}
	if (out_len)
		*out_len = pos;
	return buf;
}

void call_wipe(void)
{
	field_set("CALL", "");
	field_set("SENT", "");
	field_set("RECV", "");
	field_set("EXCH", "");
	field_set("NR", "");
}

void enter_qso(void)
{
	char call[32], sent[16], nr[16], recv[16], exch[16], pota[24];
	get_field_value_by_label("CALL", call);
	get_field_value_by_label("SENT", sent);
	get_field_value_by_label("NR", nr);
	get_field_value_by_label("RECV", recv);
	get_field_value_by_label("EXCH", exch);
	pthread_mutex_lock(&g_mu);
	snprintf(pota, sizeof(pota), "%s", g_state.pota_ref);
	pthread_mutex_unlock(&g_mu);

	logbook_add(call, sent, nr, recv, exch, 0, 10, pota[0] ? "POTA" : "", pota, "");
	char msg[128];
	snprintf(msg, sizeof(msg), "Logged QSO: %s (%s) SENT %s RCVD %s\n", call, exch, sent, recv);
	write_console(STYLE_LOG, msg);
}

int is_in_tx(void) { return g_in_tx_flag; }

static void apply_hw_tx(bool on)
{
	char resp[64] = { 0 };
	sdr_request(on ? "tx=on" : "tx=off", resp);
	g_in_tx_flag = on ? 1 : 0;
}

void tx_on(int trigger)
{
	(void)trigger;
	apply_hw_tx(true);
	pthread_mutex_lock(&g_mu);
	g_state.tx = true;
	snprintf(g_state.tx_source, sizeof(g_state.tx_source), "modem");
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
}

void tx_off(void)
{
	hw_bridge_set_tune_key(false);
	apply_hw_tx(false);
	pthread_mutex_lock(&g_mu);
	g_state.tx = false;
	g_state.tune = false;
	snprintf(g_state.tx_source, sizeof(g_state.tx_source), "none");
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
}

void abort_tx(void) { tx_off(); }
time_t time_sbitx(void) { return time(NULL); }

/* --- CW / Modem callbacks expected by src/modems.c & src/modem_cw.c --- */
int cw_decode_enabled = 0;
int text_ready = 0;

static pthread_mutex_t g_cw_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_cw_tx_buf[512];
static int g_cw_tx_head = 0;
static int g_cw_tx_tail = 0;

int get_pitch(void)
{
	pthread_mutex_lock(&g_mu);
	int p = g_state.pitch_hz > 0 ? g_state.pitch_hz : 700;
	pthread_mutex_unlock(&g_mu);
	return p;
}

int get_cw_tx_pitch(void) { return get_pitch(); }

int get_modem_pitch(void)
{
	pthread_mutex_lock(&g_mu);
	int p = g_state.tx_pitch_hz > 0 ? g_state.tx_pitch_hz : 1500;
	pthread_mutex_unlock(&g_mu);
	return p;
}

int get_wpm(void)
{
	pthread_mutex_lock(&g_mu);
	int w = g_state.wpm > 0 ? g_state.wpm : 18;
	pthread_mutex_unlock(&g_mu);
	return w;
}

int get_cw_delay(void)
{
	pthread_mutex_lock(&g_mu);
	int d = g_state.cw_delay_ms >= 50 ? g_state.cw_delay_ms : 300;
	pthread_mutex_unlock(&g_mu);
	return d;
}

int get_data_delay(void) { return get_cw_delay(); }

int get_cw_input_method(void)
{
	pthread_mutex_lock(&g_mu);
	char m[16];
	snprintf(m, sizeof(m), "%s", g_state.cw_input);
	pthread_mutex_unlock(&g_mu);
	if (!strcasecmp(m, "IAMBIC")) return CW_IAMBIC;
	if (!strcasecmp(m, "IAMBICB")) return CW_IAMBICB;
	return CW_STRAIGHT;
}

int get_tx_data_byte(char *c)
{
	pthread_mutex_lock(&g_cw_mu);
	if (g_cw_tx_tail == g_cw_tx_head) {
		text_ready = 0;
		pthread_mutex_unlock(&g_cw_mu);
		if (c) *c = 0;
		return 0;
	}
	char ch = g_cw_tx_buf[g_cw_tx_tail];
	g_cw_tx_tail = (g_cw_tx_tail + 1) % (int)sizeof(g_cw_tx_buf);
	if (g_cw_tx_tail == g_cw_tx_head)
		text_ready = 0;
	pthread_mutex_unlock(&g_cw_mu);
	if (c) *c = ch;
	return 1;
}

int get_tx_data_length(void)
{
	pthread_mutex_lock(&g_cw_mu);
	int n = (g_cw_tx_head - g_cw_tx_tail + (int)sizeof(g_cw_tx_buf)) % (int)sizeof(g_cw_tx_buf);
	pthread_mutex_unlock(&g_cw_mu);
	return n;
}

int radio_core_cw_send_text(const char *text)
{
	if (!text || !text[0])
		return 0;
	pthread_mutex_lock(&g_cw_mu);
	int added = 0;
	for (size_t i = 0; text[i]; i++) {
		int next = (g_cw_tx_head + 1) % (int)sizeof(g_cw_tx_buf);
		if (next == g_cw_tx_tail)
			break;
		g_cw_tx_buf[g_cw_tx_head] = text[i];
		g_cw_tx_head = next;
		added++;
	}
	if (added > 0)
		text_ready = 1;
	pthread_mutex_unlock(&g_cw_mu);
	if (added > 0) {
		char logline[200];
		snprintf(logline, sizeof(logline), "CW TX> %.160s", text);
		write_console(STYLE_CW_TX, logline);
	}
	return added;
}

void radio_core_abort_all_tx(void)
{
	pthread_mutex_lock(&g_cw_mu);
	g_cw_tx_head = g_cw_tx_tail = 0;
	text_ready = 0;
	pthread_mutex_unlock(&g_cw_mu);
	ft8_abort(true);
	radio_core_tx_force_off("user_abort", NULL);
	write_console(STYLE_LOG, " *TX ABORTED (ESC)");
}

/* --- ftx_rules & udp_broadcast headless defaults (weak so real ones can link if desired) --- */
__attribute__((weak)) int load_ftx_rules(void) { return 0; }
__attribute__((weak)) void clear_ftx_rules(void) {}
__attribute__((weak)) int ftx_rules_count(void) { return 0; }
__attribute__((weak)) int ftx_priority(const char *text, int text_len,
                                       const text_span_semantic *sem, int sem_count,
                                       bool *is_to_me)
{
	(void)text; (void)text_len; (void)sem; (void)sem_count;
	if (is_to_me) *is_to_me = false;
	return 10;
}
__attribute__((weak)) int udp_broadcast_init(void) { return 0; }
__attribute__((weak)) void udp_broadcast_close(void) {}
__attribute__((weak)) int udp_broadcast_heartbeat(void) { return 0; }
__attribute__((weak)) int udp_broadcast_status(uint64_t f, const char *m, const char *dc,
                                               const char *r, bool te, bool tx, bool dec,
                                               uint32_t rdf, uint32_t tdf, const char *de,
                                               const char *dg, const char *dxg)
{
	(void)f; (void)m; (void)dc; (void)r; (void)te; (void)tx; (void)dec;
	(void)rdf; (void)tdf; (void)de; (void)dg; (void)dxg;
	return 0;
}
__attribute__((weak)) int udp_broadcast_decode(uint32_t tm, int32_t snr, double dt, uint32_t df,
                                               const char *m, const char *msg, bool lc, bool oa)
{
	(void)tm; (void)snr; (void)dt; (void)df; (void)m; (void)msg; (void)lc; (void)oa;
	return 0;
}
__attribute__((weak)) uint32_t udp_timestamp_to_ms(const char *ts) { (void)ts; return 0; }
__attribute__((weak)) int udp_broadcast_status_auto(void) { return 0; }

/* --- Structured radio control setters --- */
static void send_sdr(const char *cmd_fmt, const char *arg)
{
	char req[512], resp[128] = { 0 };
	snprintf(req, sizeof(req), cmd_fmt, arg);
	sdr_request(req, resp);
}

static void send_sdr_int(const char *cmd_fmt, long long arg)
{
	char req[128], resp[128] = { 0 };
	snprintf(req, sizeof(req), cmd_fmt, arg);
	sdr_request(req, resp);
}

int radio_core_set_freq(uint64_t freq_hz)
{
	pthread_mutex_lock(&g_mu);
	bool locked = g_state.vfo_lock;
	pthread_mutex_unlock(&g_mu);
	if (locked)
		return -1;

	if (freq_hz < 500000ULL) freq_hz = 500000ULL;
	if (freq_hz > 32000000ULL) freq_hz = 32000000ULL;

	send_sdr_int("r1:freq=%lld", (long long)freq_hz);
	char fbuf[32];
	snprintf(fbuf, sizeof(fbuf), "%llu", (unsigned long long)freq_hz);

	pthread_mutex_lock(&g_mu);
	const char *prev_band = band_for_freq(g_state.freq_hz);
	const char *new_band = band_for_freq(freq_hz);
	bool band_changed = strcmp(prev_band, new_band) != 0;

	g_state.freq_hz = freq_hz;
	snprintf(g_state.band, sizeof(g_state.band), "%s", new_band);
	if (g_state.vfo_active[0] == 'B')
		g_state.vfo_b_hz = freq_hz;
	else
		g_state.vfo_a_hz = freq_hz;
	set_field_pair_locked("r1:freq", "FREQ", fbuf);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);

	if (band_changed)
		ftx_queue_clear();
	return 0;
}

int radio_core_set_mode(const char *mode)
{
	if (!mode || !mode[0])
		return -1;
	char umode[16];
	size_t i = 0;
	for (; i < sizeof(umode) - 1 && mode[i]; i++)
		umode[i] = (char)toupper((unsigned char)mode[i]);
	umode[i] = '\0';

	send_sdr("r1:mode=%s", umode);
	hw_bridge_sync_usb_mode(umode);

	pthread_mutex_lock(&g_mu);
	snprintf(g_state.mode, sizeof(g_state.mode), "%s", umode);
	if (g_state.vfo_active[0] == 'B')
		snprintf(g_state.vfo_b_mode, sizeof(g_state.vfo_b_mode), "%s", umode);
	else
		snprintf(g_state.vfo_a_mode, sizeof(g_state.vfo_a_mode), "%s", umode);
	set_field_pair_locked("r1:mode", "MODE", umode);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

/* 3-slot band stacks per HF band (FT8 / CW / SSB) — tapping the active band cycles slots */
typedef struct {
	const char *name;
	uint64_t freqs[3];
	const char *modes[3];
	int pos;
} band_stack_t;

static band_stack_t g_band_stacks[] = {
	{ "80M", { 3573000ULL,  3530000ULL,  3850000ULL  }, { "FT8", "CW", "LSB" }, 0 },
	{ "60M", { 5357000ULL,  5351500ULL,  5332000ULL  }, { "FT8", "CW", "USB" }, 0 },
	{ "40M", { 7074000ULL,  7030000ULL,  7185000ULL  }, { "FT8", "CW", "LSB" }, 0 },
	{ "30M", { 10136000ULL, 10116000ULL, 10140000ULL }, { "FT8", "CW", "FT4" }, 0 },
	{ "20M", { 14074000ULL, 14025000ULL, 14200000ULL }, { "FT8", "CW", "USB" }, 0 },
	{ "17M", { 18100000ULL, 18080000ULL, 18130000ULL }, { "FT8", "CW", "USB" }, 0 },
	{ "15M", { 21074000ULL, 21030000ULL, 21280000ULL }, { "FT8", "CW", "USB" }, 0 },
	{ "12M", { 24915000ULL, 24900000ULL, 24940000ULL }, { "FT8", "CW", "USB" }, 0 },
	{ "10M", { 28074000ULL, 28030000ULL, 28400000ULL }, { "FT8", "CW", "USB" }, 0 },
};

int radio_core_set_band(const char *band)
{
	if (!band) return -1;
	pthread_mutex_lock(&g_mu);
	if (g_state.vfo_lock) {
		pthread_mutex_unlock(&g_mu);
		return -1;
	}
	char cur_band[16];
	uint64_t cur_freq = g_state.freq_hz;
	snprintf(cur_band, sizeof(cur_band), "%s", g_state.band);

	/* Save current frequency into active band's current stack slot */
	for (size_t i = 0; i < sizeof(g_band_stacks) / sizeof(g_band_stacks[0]); i++) {
		if (!strcasecmp(cur_band, g_band_stacks[i].name)) {
			g_band_stacks[i].freqs[g_band_stacks[i].pos] = cur_freq;
			break;
		}
	}

	uint64_t target_freq = 0;
	const char *target_mode = NULL;
	bool same_band = !strcasecmp(cur_band, band);
	for (size_t i = 0; i < sizeof(g_band_stacks) / sizeof(g_band_stacks[0]); i++) {
		if (!strcasecmp(band, g_band_stacks[i].name)) {
			if (same_band)
				g_band_stacks[i].pos = (g_band_stacks[i].pos + 1) % 3;
			target_freq = g_band_stacks[i].freqs[g_band_stacks[i].pos];
			target_mode = g_band_stacks[i].modes[g_band_stacks[i].pos];
			break;
		}
	}
	pthread_mutex_unlock(&g_mu);

	if (target_freq == 0)
		return -1;
	radio_core_set_freq(target_freq);
	if (same_band && target_mode)
		radio_core_set_mode(target_mode);
	return 0;
}

int radio_core_set_vfo_lock(bool locked)
{
	pthread_mutex_lock(&g_mu);
	g_state.vfo_lock = locked;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_vfo(const char *vfo)
{
	if (!vfo) return -1;
	bool to_b = (vfo[0] == 'B' || vfo[0] == 'b');
	uint64_t target_f;
	char target_m[16];

	pthread_mutex_lock(&g_mu);
	snprintf(g_state.vfo_active, sizeof(g_state.vfo_active), "%s", to_b ? "B" : "A");
	target_f = to_b ? g_state.vfo_b_hz : g_state.vfo_a_hz;
	snprintf(target_m, sizeof(target_m), "%s", to_b ? g_state.vfo_b_mode : g_state.vfo_a_mode);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);

	radio_core_set_mode(target_m);
	radio_core_set_freq(target_f);
	return 0;
}

int radio_core_vfo_swap(void)
{
	uint64_t new_f;
	char new_m[16];
	pthread_mutex_lock(&g_mu);
	uint64_t tf = g_state.vfo_a_hz;
	g_state.vfo_a_hz = g_state.vfo_b_hz;
	g_state.vfo_b_hz = tf;

	char tm[16];
	snprintf(tm, sizeof(tm), "%s", g_state.vfo_a_mode);
	snprintf(g_state.vfo_a_mode, sizeof(g_state.vfo_a_mode), "%s", g_state.vfo_b_mode);
	snprintf(g_state.vfo_b_mode, sizeof(g_state.vfo_b_mode), "%s", tm);

	bool is_b = (g_state.vfo_active[0] == 'B');
	new_f = is_b ? g_state.vfo_b_hz : g_state.vfo_a_hz;
	snprintf(new_m, sizeof(new_m), "%s", is_b ? g_state.vfo_b_mode : g_state.vfo_a_mode);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);

	radio_core_set_mode(new_m);
	radio_core_set_freq(new_f);
	return 0;
}

int radio_core_vfo_copy_ab(void)
{
	pthread_mutex_lock(&g_mu);
	g_state.vfo_b_hz = g_state.vfo_a_hz;
	snprintf(g_state.vfo_b_mode, sizeof(g_state.vfo_b_mode), "%s", g_state.vfo_a_mode);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_bw(int low_hz, int high_hz)
{
	if (low_hz < 50) low_hz = 50;
	if (high_hz > 6000) high_hz = 6000;
	if (high_hz < low_hz + 50) high_hz = low_hz + 50;
	send_sdr_int("r1:low=%lld", low_hz);
	send_sdr_int("r1:high=%lld", high_hz);
	pthread_mutex_lock(&g_mu);
	g_state.bw_low_hz = low_hz;
	g_state.bw_high_hz = high_hz;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_step(int step_hz)
{
	if (step_hz < 10) step_hz = 10;
	if (step_hz > 100000) step_hz = 100000;
	pthread_mutex_lock(&g_mu);
	g_state.step_hz = step_hz;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_af_gain(int val)
{
	if (val < 0) val = 0;
	if (val > 100) val = 100;
	pthread_mutex_lock(&g_mu);
	g_state.af_gain = val;
	bool muted = g_state.mute;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	input_volume = muted ? 0 : val;
	send_sdr_int("r1:volume=%lld", muted ? 0 : val);
	return 0;
}

int radio_core_set_mute(bool on)
{
	pthread_mutex_lock(&g_mu);
	g_state.mute = on;
	int vol = on ? 0 : g_state.af_gain;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	input_volume = vol;
	send_sdr_int("r1:volume=%lld", vol);
	return 0;
}

int radio_core_set_rec(bool on)
{
	if (on) {
		const char *home = getenv("HOME");
		char dir[256], path[320];
		snprintf(dir, sizeof(dir), "%s/sbitx/audio", home ? home : "/tmp");
		mkdir(dir, 0755);
		time_t now = time(NULL);
		struct tm tm_utc;
		gmtime_r(&now, &tm_utc);
		snprintf(path, sizeof(path), "%s/sbitx_%04d%02d%02d_%02d%02d%02d.wav",
		         dir, tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday,
		         tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec);
		send_sdr("record=%s", path);
	} else {
		send_sdr("record=%s", "off");
	}
	pthread_mutex_lock(&g_mu);
	g_state.rec = on;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_if_gain(int val)
{
	if (val < 0) val = 0;
	if (val > 100) val = 100;
	send_sdr_int("r1:gain=%lld", val);
	pthread_mutex_lock(&g_mu);
	g_state.if_gain = val;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_agc(const char *agc)
{
	if (!agc) return -1;
	char u[16];
	size_t i = 0;
	for (; i < sizeof(u) - 1 && agc[i]; i++) u[i] = (char)toupper((unsigned char)agc[i]);
	u[i] = '\0';
	send_sdr("r1:agc=%s", u);
	pthread_mutex_lock(&g_mu);
	snprintf(g_state.agc, sizeof(g_state.agc), "%s", u);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_drive(int val)
{
	if (val < 1) val = 1;
	if (val > 100) val = 100;
	send_sdr_int("tx_power=%lld", val);
	pthread_mutex_lock(&g_mu);
	g_state.drive = val;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_mic_gain(int val)
{
	if (val < 0) val = 0;
	if (val > 100) val = 100;
	send_sdr_int("tx_gain=%lld", val);
	pthread_mutex_lock(&g_mu);
	g_state.mic_gain = val;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_comp(int val)
{
	if (val < 0) val = 0;
	if (val > 10) val = 10;
	compression_control_level = val;
	pthread_mutex_lock(&g_mu);
	g_state.comp = val;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_cessb(bool on)
{
	send_sdr("cessb=%s", on ? "on" : "off");
	pthread_mutex_lock(&g_mu);
	g_state.cessb = on;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_rit(bool on, int rit_hz)
{
	if (rit_hz < -5000) rit_hz = -5000;
	if (rit_hz > 5000) rit_hz = 5000;
	pthread_mutex_lock(&g_mu);
	g_state.rit_on = on;
	g_state.rit_hz = rit_hz;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_split(bool on)
{
	pthread_mutex_lock(&g_mu);
	g_state.split = on;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_nr(bool on)
{
	anr_enabled = on ? 1 : 0;
	pthread_mutex_lock(&g_mu);
	g_state.nr = on;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_nb(bool on)
{
	dsp_enabled = on ? 1 : 0;
	pthread_mutex_lock(&g_mu);
	g_state.nb = on;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_apf(bool on)
{
	pthread_mutex_lock(&g_mu);
	g_state.apf = on;
	float g = g_state.apf_gain_db > 0 ? (float)g_state.apf_gain_db : 6.0f;
	float w = g_state.apf_width_hz > 0 ? (float)g_state.apf_width_hz : 60.0f;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	hw_bridge_set_apf(on, g, w);
	return 0;
}

int radio_core_set_txmon(int val)
{
	if (val < 0) val = 0;
	if (val > 100) val = 100;
	txmon_control_level = (val == 0) ? 0 : (val + 9) / 10;
	if (txmon_control_level > 10)
		txmon_control_level = 10;
	pthread_mutex_lock(&g_mu);
	g_state.txmon = val;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_sidetone(int val)
{
	if (val < 0) val = 0;
	if (val > 100) val = 100;
	send_sdr_int("sidetone=%lld", val);
	pthread_mutex_lock(&g_mu);
	g_state.sidetone = val;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_zerobeat(bool on)
{
	pthread_mutex_lock(&g_mu);
	g_state.zerobeat = on;
	if (!on)
		g_meters.zerobeat_hz = 0;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_cw_decode(bool on)
{
	cw_decode_enabled = on ? 1 : 0;
	pthread_mutex_lock(&g_mu);
	g_state.cw_decode = on;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_tx_eq(bool on)
{
	eq_is_enabled = on ? 1 : 0;
	pthread_mutex_lock(&g_mu);
	g_state.tx_eq = on;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_rx_eq(bool on)
{
	rx_eq_is_enabled = on ? 1 : 0;
	pthread_mutex_lock(&g_mu);
	g_state.rx_eq = on;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_notch(bool on, int notch_hz)
{
	if (notch_hz < 200) notch_hz = 200;
	if (notch_hz > 4000) notch_hz = 4000;
	notch_enabled = on ? 1 : 0;
	notch_freq = (double)notch_hz;
	if (notch_bandwidth < 20.0)
		notch_bandwidth = 100.0;
	pthread_mutex_lock(&g_mu);
	g_state.notch_on = on;
	g_state.notch_hz = notch_hz;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_squelch(int val)
{
	if (val < 0) val = 0;
	if (val > 20) val = 20;
	send_sdr_int("squelch=%lld", val);
	pthread_mutex_lock(&g_mu);
	g_state.squelch = val;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_wpm(int wpm)
{
	if (wpm < 5) wpm = 5;
	if (wpm > 50) wpm = 50;
	char buf[16];
	snprintf(buf, sizeof(buf), "%d", wpm);
	pthread_mutex_lock(&g_mu);
	g_state.wpm = wpm;
	set_field_pair_locked("#tx_wpm", "WPM", buf);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_pitch(int pitch_hz)
{
	if (pitch_hz < 200) pitch_hz = 200;
	if (pitch_hz > 3000) pitch_hz = 3000;
	send_sdr_int("rx_pitch=%lld", pitch_hz);
	char buf[16];
	snprintf(buf, sizeof(buf), "%d", pitch_hz);
	pthread_mutex_lock(&g_mu);
	g_state.pitch_hz = pitch_hz;
	set_field_pair_locked("rx_pitch", "PITCH", buf);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_tx_pitch(int pitch_hz)
{
	if (pitch_hz < 200) pitch_hz = 200;
	if (pitch_hz > 3000) pitch_hz = 3000;
	char buf[16];
	snprintf(buf, sizeof(buf), "%d", pitch_hz);
	field_set("TX_PITCH", buf);
	return 0;
}

int radio_core_set_station(const char *mycall, const char *mygrid, const char *pota_ref)
{
	pthread_mutex_lock(&g_mu);
	if (mycall) {
		snprintf(g_state.mycall, sizeof(g_state.mycall), "%s", mycall);
		set_field_pair_locked("#mycallsign", "MYCALLSIGN", mycall);
	}
	if (mygrid) {
		snprintf(g_state.mygrid, sizeof(g_state.mygrid), "%s", mygrid);
		set_field_pair_locked("#mygrid", "MYGRID", mygrid);
	}
	if (pota_ref) {
		snprintf(g_state.pota_ref, sizeof(g_state.pota_ref), "%s", pota_ref);
	}
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_watchdog_ms(uint32_t ms)
{
	ptt_wd_set_default_ttl(&g_watchdog, ms);
	uint32_t clamped = ptt_wd_get_default_ttl(&g_watchdog);
	pthread_mutex_lock(&g_mu);
	g_state.watchdog_ms = clamped;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_apf_params(int gain_db, int width_hz)
{
	if (gain_db < 0) gain_db = 0;
	if (gain_db > 15) gain_db = 15;
	if (width_hz < 10) width_hz = 10;
	if (width_hz > 500) width_hz = 500;
	pthread_mutex_lock(&g_mu);
	g_state.apf_gain_db = gain_db;
	g_state.apf_width_hz = width_hz;
	bool on = g_state.apf;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	hw_bridge_set_apf(on, (float)gain_db, (float)width_hz);
	return 0;
}

int radio_core_set_notch_bw(int bw_hz)
{
	if (bw_hz < 10) bw_hz = 10;
	if (bw_hz > 1000) bw_hz = 1000;
	notch_bandwidth = (double)bw_hz;
	pthread_mutex_lock(&g_mu);
	g_state.notch_bw_hz = bw_hz;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_ctcss(const char *tx_tone, const char *rx_tone)
{
	if (tx_tone && tx_tone[0]) {
		send_sdr("ctcss_tx=%s", tx_tone);
		pthread_mutex_lock(&g_mu);
		snprintf(g_state.ctcss_tx, sizeof(g_state.ctcss_tx), "%s", tx_tone);
		g_state.state_version++;
		pthread_mutex_unlock(&g_mu);
	}
	if (rx_tone && rx_tone[0]) {
		send_sdr("ctcss_rx=%s", rx_tone);
		pthread_mutex_lock(&g_mu);
		snprintf(g_state.ctcss_rx, sizeof(g_state.ctcss_rx), "%s", rx_tone);
		g_state.state_version++;
		pthread_mutex_unlock(&g_mu);
	}
	return 0;
}

int radio_core_set_dsp_params(int threshold, int interval)
{
	if (threshold >= 0) {
		if (threshold > 100) threshold = 100;
		noise_threshold = threshold;
	}
	if (interval >= 10) {
		if (interval > 200) interval = 200;
		noise_update_interval = interval;
	}
	pthread_mutex_lock(&g_mu);
	if (threshold >= 0) g_state.dsp_threshold = threshold;
	if (interval >= 10) g_state.dsp_interval = interval;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_cw_params(const char *cw_input, int cw_delay_ms)
{
	pthread_mutex_lock(&g_mu);
	if (cw_input && cw_input[0])
		snprintf(g_state.cw_input, sizeof(g_state.cw_input), "%s", cw_input);
	if (cw_delay_ms >= 50) {
		if (cw_delay_ms > 1000) cw_delay_ms = 1000;
		g_state.cw_delay_ms = cw_delay_ms;
	}
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_zero_sens(int sens)
{
	if (sens < 1) sens = 1;
	if (sens > 10) sens = 10;
	zero_beat_min_magnitude = sens;
	pthread_mutex_lock(&g_mu);
	g_state.zero_sens = sens;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_bfo_offset(int offset_hz)
{
	if (offset_hz < -5000) offset_hz = -5000;
	if (offset_hz > 5000) offset_hz = 5000;
	bfo_freq_runtime_offset = offset_hz;
	pthread_mutex_lock(&g_mu);
	g_state.bfo_offset_hz = offset_hz;
	uint64_t f = g_state.freq_hz;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	send_sdr_int("r1:freq=%lld", (long long)f);
	return 0;
}

int radio_core_set_tune_params(int power_pct, int duration_s)
{
	pthread_mutex_lock(&g_mu);
	if (power_pct >= 1) {
		if (power_pct > 100) power_pct = 100;
		g_state.tune_power = power_pct;
	}
	if (duration_s >= 1) {
		if (duration_s > 30) duration_s = 30;
		g_state.tune_duration_s = duration_s;
	}
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_vswr_params(double max_swr, bool enabled, bool reset_trip)
{
	if (max_swr >= 1.2 && max_swr <= 10.0)
		max_vswr = (float)max_swr;
	vswr_on = enabled ? 1 : 0;
	if (reset_trip)
		reset_vswr_tripped();
	pthread_mutex_lock(&g_mu);
	g_state.max_vswr = (double)max_vswr;
	g_state.vswr_on = enabled;
	if (reset_trip) g_state.vswr_tripped = false;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_voltage_limits(double warn_v, double crit_v)
{
	pthread_mutex_lock(&g_mu);
	if (warn_v >= 8.0 && warn_v <= 18.0) g_state.warn_voltage = warn_v;
	if (crit_v >= 8.0 && crit_v <= 18.0) g_state.crit_voltage = crit_v;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_ftx_config(int repeat, const char *cq_type, int auto_freq,
                              int queue_max, const char *queue_full,
                              const char *click_behavior, int recent_age)
{
	char numbuf[16];
	pthread_mutex_lock(&g_mu);
	if (repeat >= 1 && repeat <= 10) {
		g_state.ftx_repeat = repeat;
		snprintf(numbuf, sizeof(numbuf), "%d", repeat);
		set_field_pair_locked("#ftx_repeat", "FTX_REPEAT", numbuf);
	}
	if (cq_type && cq_type[0]) {
		snprintf(g_state.ftx_cq, sizeof(g_state.ftx_cq), "%s", cq_type);
		set_field_pair_locked("#ftx_cq", "FTX_CQ", cq_type);
	}
	if (auto_freq >= 0) {
		g_state.ftx_auto_freq = (auto_freq != 0);
		set_field_pair_locked("#ftx_auto_freq", "FTXAUTOFREQ", auto_freq ? "ON" : "OFF");
	}
	if (queue_max >= 0 && queue_max <= 20) {
		g_state.ftx_queue_max = queue_max;
		snprintf(numbuf, sizeof(numbuf), "%d", queue_max);
		set_field_pair_locked("#ftx_queue_max", "FTX_QUEUE_MAX", numbuf);
	}
	if (queue_full && queue_full[0]) {
		snprintf(g_state.ftx_queue_full, sizeof(g_state.ftx_queue_full), "%s", queue_full);
		set_field_pair_locked("#ftx_queue_full", "FTX_QUEUE_FULL", queue_full);
	}
	if (click_behavior && click_behavior[0]) {
		snprintf(g_state.ftx_click_behavior, sizeof(g_state.ftx_click_behavior), "%s", click_behavior);
		set_field_pair_locked("#ftx_click_behavior", "FTX_CLICK_BEHAVIOR", click_behavior);
	}
	if (recent_age >= 0 && recent_age <= 99999) {
		g_state.recent_qso_age = recent_age;
		snprintf(numbuf, sizeof(numbuf), "%d", recent_age);
		set_field_pair_locked("#recent_qso_age", "RECENT_QSO_AGE", numbuf);
	}
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_contest_meta(const char *xota, const char *sent_exch, int serial)
{
	pthread_mutex_lock(&g_mu);
	if (xota && xota[0]) {
		snprintf(g_state.xota, sizeof(g_state.xota), "%s", xota);
		set_field_pair_locked("#xota", "xOTA", xota);
	}
	if (sent_exch) {
		snprintf(g_state.sent_exchange, sizeof(g_state.sent_exchange), "%s", sent_exch);
		set_field_pair_locked("#sent_exchange", "SENT_EXCHANGE", sent_exch);
	}
	if (serial >= 0) {
		g_state.contest_serial = serial;
		char nb[16];
		snprintf(nb, sizeof(nb), "%d", serial);
		set_field_pair_locked("#contest_serial", "CONTEST_SERIAL", nb);
	}
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_net_audio_config(const char *usb_out, const char *usb_in,
                                    const char *telnet_url,
                                    int udp_en, const char *udp_dest,
                                    int adif_en, const char *adif_dest)
{
	pthread_mutex_lock(&g_mu);
	if (usb_out) {
		snprintf(g_state.usb_audio_out, sizeof(g_state.usb_audio_out), "%s", usb_out);
		snprintf(usb_audio_play_device, sizeof(usb_audio_play_device), "%s", usb_out);
	}
	if (usb_in) {
		snprintf(g_state.usb_audio_in, sizeof(g_state.usb_audio_in), "%s", usb_in);
		snprintf(usb_audio_cap_device, sizeof(usb_audio_cap_device), "%s", usb_in);
	}
	if (telnet_url)
		snprintf(g_state.telnet_url, sizeof(g_state.telnet_url), "%s", telnet_url);
	if (udp_en >= 0) g_state.udp_enable = (udp_en != 0);
	if (udp_dest)
		snprintf(g_state.udp_destinations, sizeof(g_state.udp_destinations), "%s", udp_dest);
	if (adif_en >= 0) g_state.adif_enable = (adif_en != 0);
	if (adif_dest)
		snprintf(g_state.adif_destinations, sizeof(g_state.adif_destinations), "%s", adif_dest);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_passkey(const char *new_passkey)
{
	if (!new_passkey || !new_passkey[0])
		return -1;
	pthread_mutex_lock(&g_mu);
	snprintf(g_passkey, sizeof(g_passkey), "%s", new_passkey);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

/* --- 5-Band Parametric EQ (TX & RX) --- */
static void ensure_eq_initialized(void)
{
	static bool inited = false;
	if (!inited) {
		static const double def_f[5] = { 80.0, 250.0, 500.0, 1200.0, 2500.0 };
		for (int i = 0; i < 5; i++) {
			if (tx_eq.bands[i].frequency <= 0.0) {
				tx_eq.bands[i].frequency = def_f[i];
				tx_eq.bands[i].gain = 0.0;
				tx_eq.bands[i].bandwidth = 1.0;
			}
			if (rx_eq.bands[i].frequency <= 0.0) {
				rx_eq.bands[i].frequency = def_f[i];
				rx_eq.bands[i].gain = 0.0;
				rx_eq.bands[i].bandwidth = 1.0;
			}
		}
		inited = true;
	}
}

void radio_core_get_eq(radio_eq_state_t *out)
{
	if (!out) return;
	ensure_eq_initialized();
	pthread_mutex_lock(&g_mu);
	out->tx_enabled = g_state.tx_eq;
	out->rx_enabled = g_state.rx_eq;
	for (int i = 0; i < 5; i++) {
		out->tx_bands[i].freq_hz = tx_eq.bands[i].frequency;
		out->tx_bands[i].gain_db = tx_eq.bands[i].gain;
		out->tx_bands[i].bandwidth = tx_eq.bands[i].bandwidth;
		out->rx_bands[i].freq_hz = rx_eq.bands[i].frequency;
		out->rx_bands[i].gain_db = rx_eq.bands[i].gain;
		out->rx_bands[i].bandwidth = rx_eq.bands[i].bandwidth;
	}
	pthread_mutex_unlock(&g_mu);
}

int radio_core_set_eq_band(bool is_rx, int band_idx, double freq_hz, double gain_db, double bw)
{
	if (band_idx < 0 || band_idx >= 5)
		return -1;
	ensure_eq_initialized();
	if (freq_hz < 40.0) freq_hz = 40.0;
	if (freq_hz > 4000.0) freq_hz = 4000.0;
	if (gain_db < -16.0) gain_db = -16.0;
	if (gain_db > 16.0) gain_db = 16.0;
	if (bw < 0.5) bw = 0.5;
	if (bw > 10.0) bw = 10.0;

	parametriceq *target = is_rx ? &rx_eq : &tx_eq;
	pthread_mutex_lock(&g_mu);
	target->bands[band_idx].frequency = freq_hz;
	target->bands[band_idx].gain = gain_db;
	target->bands[band_idx].bandwidth = bw;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

/* --- Band SWR Sweep --- */
int radio_core_swr_sweep(uint64_t start_hz, uint64_t stop_hz, int steps,
                         radio_swr_point_t *out_pts, int max_pts)
{
	if (!out_pts || max_pts <= 0 || stop_hz <= start_hz)
		return 0;
	if (steps < 5) steps = 5;
	if (steps > max_pts) steps = max_pts;
	if (steps > 61) steps = 61;

	if (!hw_bridge_is_real() || g_mock_hw) {
		/* Realistic resonant dipole / EFHW simulation centered near band midpoint */
		double center = 0.5 * (double)(start_hz + stop_hz);
		double span = (double)(stop_hz - start_hz);
		double half_bw = span * 0.28;
		if (half_bw < 25000.0) half_bw = 25000.0;
		for (int i = 0; i < steps; i++) {
			double frac = (steps > 1) ? ((double)i / (double)(steps - 1)) : 0.5;
			uint64_t f = start_hz + (uint64_t)(frac * span);
			double d = ((double)f - center) / half_bw;
			double swr = 1.12 + 1.65 * d * d;
			if (swr > 6.0) swr = 6.0;
			out_pts[i].freq_hz = f;
			out_pts[i].vswr = swr;
			out_pts[i].fwd_watts = 5.0;
		}
		return steps;
	}

	/* Real sBitx hardware sweep: temporarily step frequency with low tune power and measure vswr */
	radio_state_snapshot_t saved;
	radio_core_get_state(&saved);
	bool was_locked = saved.vfo_lock;
	if (was_locked) radio_core_set_vfo_lock(false);

	int saved_drive = saved.drive;
	int sweep_drive = saved.tune_power > 0 ? saved.tune_power : 15;
	if (sweep_drive > 25) sweep_drive = 25; /* safe low-power sweep ceiling */
	radio_core_set_drive(sweep_drive);

	char lease[48] = { 0 };
	uint32_t ttl = 0;
	int count = 0;
	if (radio_core_tx_acquire(PTT_SRC_REMOTE_WS, "swr_sweep", 10000, true,
	                          lease, sizeof(lease), &ttl) == 0) {
		double span = (double)(stop_hz - start_hz);
		for (int i = 0; i < steps; i++) {
			double frac = (steps > 1) ? ((double)i / (double)(steps - 1)) : 0.5;
			uint64_t f = start_hz + (uint64_t)(frac * span);
			send_sdr_int("r1:freq=%lld", (long long)f);
			usleep(60000); /* 60 ms settle per step */
			out_pts[count].freq_hz = f;
			out_pts[count].vswr = (vswr > 0) ? ((double)vswr / 10.0) : 1.0;
			out_pts[count].fwd_watts = (double)fwdpower / 10.0;
			count++;
			if (vswr_tripped) break;
		}
		radio_core_tx_release("swr_sweep", lease);
	}

	radio_core_set_drive(saved_drive);
	radio_core_set_freq(saved.freq_hz);
	if (was_locked) radio_core_set_vfo_lock(true);
	return count;
}

/* --- Multi-Function Knob (ENC1): defaults to AF, temporarily tracks focused UI control --- */
static bool is_valid_mfk_target(const char *id)
{
	static const char *const valid[] = {
		"AF", "IF", "DRIVE", "MIC", "COMP", "BW", "LOW", "HIGH",
		"RIT", "NOTCH", "NOTCH_BW", "APF_GAIN", "APF_WIDTH",
		"WPM", "PITCH", "SIDETONE", "CW_DELAY", "TXMON",
		"SQ", "SQUELCH", "BFO", "TNPWR", "TNDUR"
	};
	if (!id || !id[0]) return false;
	for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
		if (!strcasecmp(id, valid[i]))
			return true;
	}
	return false;
}

int radio_core_set_mfk_target(const char *control_id)
{
	char norm[24] = "AF";
	if (control_id && control_id[0] && is_valid_mfk_target(control_id)) {
		size_t i = 0;
		for (; i < sizeof(norm) - 1 && control_id[i]; i++)
			norm[i] = (char)toupper((unsigned char)control_id[i]);
		norm[i] = '\0';
		if (!strcmp(norm, "SQUELCH"))
			snprintf(norm, sizeof(norm), "SQ");
	}
	pthread_mutex_lock(&g_mu);
	if (strcmp(g_state.mfk_target, norm) != 0) {
		snprintf(g_state.mfk_target, sizeof(g_state.mfk_target), "%s", norm);
		g_state.state_version++;
	}
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_apply_mfk_delta(int ticks)
{
	if (ticks == 0)
		return 0;
	radio_state_snapshot_t st;
	radio_core_get_state(&st);
	const char *t = st.mfk_target[0] ? st.mfk_target : "AF";

	if (!strcmp(t, "IF"))
		return radio_core_set_if_gain(st.if_gain + ticks * 2);
	if (!strcmp(t, "DRIVE"))
		return radio_core_set_drive(st.drive + ticks * 2);
	if (!strcmp(t, "MIC"))
		return radio_core_set_mic_gain(st.mic_gain + ticks * 2);
	if (!strcmp(t, "COMP"))
		return radio_core_set_comp(st.comp + ticks);
	if (!strcmp(t, "BW")) {
		int cur_bw = st.bw_high_hz - st.bw_low_hz;
		int next_bw = cur_bw + ticks * 50;
		if (next_bw < 100) next_bw = 100;
		if (next_bw > 5000) next_bw = 5000;
		return radio_core_set_bw(st.bw_low_hz, st.bw_low_hz + next_bw);
	}
	if (!strcmp(t, "LOW")) {
		int lo = st.bw_low_hz + ticks * 50;
		if (lo < 50) lo = 50;
		if (lo > 1500) lo = 1500;
		return radio_core_set_bw(lo, st.bw_high_hz > lo + 100 ? st.bw_high_hz : lo + 100);
	}
	if (!strcmp(t, "HIGH")) {
		int hi = st.bw_high_hz + ticks * 50;
		if (hi < 400) hi = 400;
		if (hi > 5000) hi = 5000;
		return radio_core_set_bw(st.bw_low_hz < hi - 100 ? st.bw_low_hz : hi - 100, hi);
	}
	if (!strcmp(t, "RIT"))
		return radio_core_set_rit(true, st.rit_hz + ticks * 10);
	if (!strcmp(t, "NOTCH"))
		return radio_core_set_notch(true, st.notch_hz + ticks * 25);
	if (!strcmp(t, "NOTCH_BW"))
		return radio_core_set_notch_bw(st.notch_bw_hz + ticks * 10);
	if (!strcmp(t, "APF_GAIN"))
		return radio_core_set_apf_params(st.apf_gain_db + ticks, st.apf_width_hz);
	if (!strcmp(t, "APF_WIDTH"))
		return radio_core_set_apf_params(st.apf_gain_db, st.apf_width_hz + ticks * 10);
	if (!strcmp(t, "WPM"))
		return radio_core_set_wpm(st.wpm + ticks);
	if (!strcmp(t, "PITCH"))
		return radio_core_set_pitch(st.pitch_hz + ticks * 10);
	if (!strcmp(t, "SIDETONE"))
		return radio_core_set_sidetone(st.sidetone + ticks * 2);
	if (!strcmp(t, "CW_DELAY"))
		return radio_core_set_cw_params(NULL, st.cw_delay_ms + ticks * 25);
	if (!strcmp(t, "TXMON"))
		return radio_core_set_txmon(st.txmon + ticks * 5);
	if (!strcmp(t, "SQ") || !strcmp(t, "SQUELCH"))
		return radio_core_set_squelch(st.squelch + ticks);
	if (!strcmp(t, "BFO"))
		return radio_core_set_bfo_offset(st.bfo_offset_hz + ticks * 10);
	if (!strcmp(t, "TNPWR"))
		return radio_core_set_tune_params(st.tune_power + ticks * 5, -1);
	if (!strcmp(t, "TNDUR"))
		return radio_core_set_tune_params(-1, st.tune_duration_s + ticks);

	/* Default: AF Gain */
	return radio_core_set_af_gain(st.af_gain + ticks * 2);
}

int radio_core_mfk_button_press(void)
{
	radio_state_snapshot_t st;
	radio_core_get_state(&st);
	const char *t = st.mfk_target[0] ? st.mfk_target : "AF";

	if (!strcmp(t, "AF"))
		return radio_core_set_mute(!st.mute);
	if (!strcmp(t, "RIT"))
		return radio_core_set_rit(!st.rit_on, st.rit_hz);
	if (!strcmp(t, "NOTCH"))
		return radio_core_set_notch(!st.notch_on, st.notch_hz);
	/* For other scalar controls, pressing ENC1 returns the knob to AF/Volume */
	return radio_core_set_mfk_target("AF");
}

/* --- Watchdog-guarded TX lifecycle --- */
int radio_core_tx_acquire(ptt_source_t src, const char *owner_id, uint32_t req_ttl_ms,
                          bool is_tune, char *out_lease, size_t lease_sz, uint32_t *out_ttl)
{
	if (ptt_wd_acquire(&g_watchdog, src, owner_id, req_ttl_ms, is_tune,
	                   out_lease, lease_sz, out_ttl) != 0)
		return -1;

	hw_bridge_set_tune_key(is_tune);
	apply_hw_tx(true);
	pthread_mutex_lock(&g_mu);
	g_state.tx = true;
	g_state.tune = is_tune;
	snprintf(g_state.tx_source, sizeof(g_state.tx_source), "%s", ptt_source_name(src));
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_tx_heartbeat(const char *owner_id, const char *lease_id)
{
	return ptt_wd_heartbeat(&g_watchdog, owner_id, lease_id);
}

int radio_core_tx_release(const char *owner_id, const char *lease_id)
{
	if (ptt_wd_release(&g_watchdog, owner_id, lease_id) != 0)
		return -1;

	hw_bridge_set_tune_key(false);
	apply_hw_tx(false);
	pthread_mutex_lock(&g_mu);
	g_state.tx = false;
	g_state.tune = false;
	snprintf(g_state.tx_source, sizeof(g_state.tx_source), "none");
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

static void handle_watchdog_trip_side_effects(const ptt_wd_trip_t *trip)
{
	hw_bridge_set_tune_key(false);
	apply_hw_tx(false);
	pthread_mutex_lock(&g_mu);
	g_state.tx = false;
	g_state.tune = false;
	snprintf(g_state.tx_source, sizeof(g_state.tx_source), "none");
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);

	char msg[160];
	snprintf(msg, sizeof(msg), "[WATCHDOG] TX dropped (%s, owner=%s, elapsed=%llums)\n",
	         trip->reason, trip->previous_owner, (unsigned long long)trip->elapsed_ms);
	write_console(STYLE_LOG, msg);
}

bool radio_core_tx_owner_disconnected(const char *owner_id, ptt_wd_trip_t *trip)
{
	ptt_wd_trip_t local_trip;
	if (!ptt_wd_owner_disconnected(&g_watchdog, owner_id, &local_trip))
		return false;
	handle_watchdog_trip_side_effects(&local_trip);
	if (trip)
		*trip = local_trip;
	return true;
}

bool radio_core_tx_poll_watchdog(ptt_wd_trip_t *trip)
{
	ptt_wd_trip_t local_trip;
	if (!ptt_wd_poll(&g_watchdog, &local_trip))
		return false;
	handle_watchdog_trip_side_effects(&local_trip);
	if (trip)
		*trip = local_trip;
	return true;
}

void radio_core_tx_force_off(const char *reason, ptt_wd_trip_t *trip)
{
	ptt_wd_trip_t local_trip;
	bool was_active = ptt_wd_force_trip(&g_watchdog, reason, &local_trip);
	hw_bridge_set_tune_key(false);
	apply_hw_tx(false);
	pthread_mutex_lock(&g_mu);
	g_state.tx = false;
	g_state.tune = false;
	snprintf(g_state.tx_source, sizeof(g_state.tx_source), "none");
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	if (was_active && trip)
		*trip = local_trip;
}

/* --- Digi / ftx-queue integration --- */
int radio_core_digi_click_row(uint32_t row)
{
	const char *text = NULL;
	int len = 0;
	const text_span_semantic *spans = NULL;
	if (console_line_by_row(row, &text, &len, &spans) != 0)
		return -1;
	ftx_call_or_continue(text, len, spans, true);
	pthread_mutex_lock(&g_mu);
	sync_state_from_fields_locked();
	pthread_mutex_unlock(&g_mu);
	return 0;
}

void radio_core_digi_update_selected(const char *call, const char *grid,
                                     const char *sent, const char *rcvd, int tone_hz)
{
	if (call) field_set("CALL", call);
	if (grid) field_set("EXCH", grid);
	if (sent) field_set("SENT", sent);
	if (rcvd) field_set("RECV", rcvd);
	if (tone_hz >= 200 && tone_hz <= 3000) radio_core_set_tx_pitch(tone_hz);
}

void radio_core_digi_set_auto(const char *auto_mode)
{
	if (!auto_mode) return;
	field_set("FTX_AUTO", auto_mode);
}

void radio_core_digi_set_even_odd(const char *even_odd)
{
	if (!even_odd) return;
	field_set("FTX_TX1ST", !strcasecmp(even_odd, "EVEN") || !strcasecmp(even_odd, "ON") ? "ON" : "OFF");
}

void radio_core_digi_request_cq(const char *cq_text)
{
	if (!cq_text || !cq_text[0]) {
		char def_cq[64];
		pthread_mutex_lock(&g_mu);
		char g4[5];
		snprintf(g4, sizeof(g4), "%.4s", g_state.mygrid);
		snprintf(def_cq, sizeof(def_cq), "CQ %s %s", g_state.mycall, g4);
		pthread_mutex_unlock(&g_mu);
		ftx_request_cq(def_cq);
	} else {
		ftx_request_cq(cq_text);
	}
	pthread_mutex_lock(&g_mu);
	sync_state_from_fields_locked();
	pthread_mutex_unlock(&g_mu);
}

void radio_core_digi_send_free_text(const char *text, int tone_hz)
{
	if (!text || !text[0]) return;
	char buf[64];
	snprintf(buf, sizeof(buf), "%s", text);
	int pitch = (tone_hz >= 200 && tone_hz <= 3000) ? tone_hz : field_int("TX_PITCH");
	ft8_tx(buf, pitch);
	pthread_mutex_lock(&g_mu);
	sync_state_from_fields_locked();
	pthread_mutex_unlock(&g_mu);
}

bool radio_core_digi_queue_remove(int rank)
{
	bool ok = ftx_queue_remove_at(rank);
	pthread_mutex_lock(&g_mu);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return ok;
}

void radio_core_digi_queue_clear(void)
{
	ftx_queue_clear();
	pthread_mutex_lock(&g_mu);
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
}

void radio_core_digi_end_qso(void)
{
	ftx_end_qso();
	pthread_mutex_lock(&g_mu);
	sync_state_from_fields_locked();
	pthread_mutex_unlock(&g_mu);
}

void radio_core_digi_log_qso(void)
{
	enter_qso();
}

/* --- Legacy sBitx \command parser --- */
void radio_core_cmd_exec(const char *cmd, char *reply, size_t reply_sz)
{
	if (!cmd) return;
	while (*cmd == ' ' || *cmd == '\\') cmd++;
	if (!*cmd) return;

	char buf[256];
	snprintf(buf, sizeof(buf), "%s", cmd);
	char *verb = strtok(buf, " \t\r\n");
	char *arg = strtok(NULL, "\r\n");
	if (!verb) return;

	char out[256] = "OK";
	if (!strcasecmp(verb, "freq") || !strcasecmp(verb, "f")) {
		if (arg) {
			double v = atof(arg);
			uint64_t hz = v < 100000.0 ? (uint64_t)llround(v * 1000.0) : (uint64_t)llround(v);
			radio_core_set_freq(hz);
			snprintf(out, sizeof(out), "FREQ %llu Hz", (unsigned long long)hz);
		} else {
			radio_state_snapshot_t st;
			radio_core_get_state(&st);
			snprintf(out, sizeof(out), "FREQ %llu Hz", (unsigned long long)st.freq_hz);
		}
	} else if (!strcasecmp(verb, "mode") || !strcasecmp(verb, "m")) {
		if (arg) {
			radio_core_set_mode(arg);
			snprintf(out, sizeof(out), "MODE %s", arg);
		}
	} else if (!strcasecmp(verb, "bw")) {
		if (arg) {
			int bw = atoi(arg);
			radio_core_set_bw(200, 200 + bw);
			snprintf(out, sizeof(out), "BW %d Hz", bw);
		}
	} else if (!strcasecmp(verb, "call") && arg) {
		radio_core_set_station(arg, NULL, NULL);
		snprintf(out, sizeof(out), "MYCALLSIGN %s", arg);
	} else if (!strcasecmp(verb, "grid") && arg) {
		radio_core_set_station(NULL, arg, NULL);
		snprintf(out, sizeof(out), "MYGRID %s", arg);
	} else if (!strcasecmp(verb, "watchdog")) {
		if (arg)
			radio_core_set_watchdog_ms((uint32_t)atoi(arg));
		bool act = false, tune = false;
		ptt_source_t src = PTT_SRC_NONE;
		char owner[48], reason[32];
		uint32_t ttl = 0;
		uint64_t rem = 0, trips = 0;
		ptt_wd_snapshot(&g_watchdog, &act, &tune, &src, owner, sizeof(owner),
		                &ttl, &rem, &trips, reason, sizeof(reason));
		snprintf(out, sizeof(out), "WATCHDOG ttl=%ums active=%d src=%s rem=%llums trips=%llu last=%s",
		         ttl, act ? 1 : 0, ptt_source_name(src),
		         (unsigned long long)rem, (unsigned long long)trips,
		         reason[0] ? reason : "none");
	} else if (!strcasecmp(verb, "status")) {
		radio_state_snapshot_t st;
		radio_core_get_state(&st);
		snprintf(out, sizeof(out), "STATUS %s %lluHz %s BW=%d-%d TX=%d Q=%d WD=%ums",
		         st.vfo_active, (unsigned long long)st.freq_hz, st.mode,
		         st.bw_low_hz, st.bw_high_hz, st.tx ? 1 : 0,
		         ftx_queue_count(), st.watchdog_ms);
	} else if (!strcasecmp(verb, "wipe")) {
		radio_core_digi_end_qso();
		snprintf(out, sizeof(out), "WIPED");
	} else if (!strcasecmp(verb, "cq")) {
		radio_core_digi_request_cq(arg);
		snprintf(out, sizeof(out), "CQ queued/armed");
	} else if (!strcasecmp(verb, "help")) {
		snprintf(out, sizeof(out), "Commands: \\freq <kHz|Hz>, \\mode <M>, \\bw <Hz>, \\call <C>, \\grid <G>, \\watchdog [ms], \\status, \\cq, \\wipe");
	} else {
		snprintf(out, sizeof(out), "Unknown command: %s (try \\help)", verb);
	}

	write_console(STYLE_LOG, out);
	if (reply && reply_sz > 0)
		snprintf(reply, reply_sz, "%s", out);
}

/* --- Realistic RF Simulator Thread (when --sim-rf is enabled) --- */
static void inject_sim_ft8_decode(int idx)
{
	static const struct {
		const char *snr;
		const char *pitch;
		const char *callee;
		const char *caller;
		const char *extra;
		sbitx_style extra_sem;
	} samples[] = {
		{ "-06", "1240", "CQ",   "W1AW",   "FN31", STYLE_GRID },
		{ "-11", "1580", "CQ",   "K7IHZ",  "DN06", STYLE_GRID },
		{ "-04", "1820", "CQ",   "VE7DX",  "CN89", STYLE_GRID },
		{ "-14", "1050", "CQ",   "JA1XYZ", "PM95", STYLE_GRID },
		{ "-08", "2110", "CQ",   "G3PQR",  "IO91", STYLE_GRID },
		{ "+02", "1420", "W1AW", "N0CALL", "-07",  STYLE_RST  },
	};
	int sidx = idx % (int)(sizeof(samples) / sizeof(samples[0]));

	time_t now = time(NULL);
	struct tm tm_utc;
	gmtime_r(&now, &tm_utc);
	char hhmmss[16];
	int slot_sec = (tm_utc.tm_sec / 15) * 15;
	snprintf(hhmmss, sizeof(hhmmss), "%02d%02d%02d", tm_utc.tm_hour, tm_utc.tm_min, slot_sec);

	char line[200];
	text_span_semantic spans[MAX_CONSOLE_LINE_STYLES];
	memset(spans, 0, sizeof(spans));
	int pos = 0, sc = 1;

	#define SIM_TOK(txt, sty) do { \
		int _st = pos; \
		int _l = (int)strlen(txt); \
		memcpy(line + pos, (txt), (size_t)_l); \
		pos += _l; \
		if ((sty) != STYLE_LOG && sc < MAX_CONSOLE_LINE_STYLES) { \
			spans[sc].start_column = (uint16_t)_st; \
			spans[sc].length = (uint8_t)_l; \
			spans[sc].semantic = (uint8_t)(sty); \
			sc++; \
		} \
		line[pos++] = ' '; \
	} while (0)

	SIM_TOK(hhmmss, STYLE_TIME);
	SIM_TOK(samples[sidx].snr, STYLE_SNR);
	SIM_TOK("0.2", STYLE_LOG);
	SIM_TOK(samples[sidx].pitch, STYLE_FREQ);
	SIM_TOK("~", STYLE_LOG);
	if (!strcmp(samples[sidx].callee, "CQ")) {
		SIM_TOK("CQ", STYLE_LOG);
	} else {
		SIM_TOK(samples[sidx].callee, STYLE_CALLEE);
	}
	SIM_TOK(samples[sidx].caller, STYLE_CALLER);
	SIM_TOK(samples[sidx].extra, samples[sidx].extra_sem);
	#undef SIM_TOK

	if (pos > 0 && line[pos - 1] == ' ')
		pos--;
	line[pos] = '\0';
	spans[0].start_column = 0;
	spans[0].length = (uint8_t)pos;
	spans[0].semantic = STYLE_FT8_RX;

	write_console_semantic(line, spans, sc);
}

static void *sim_rf_thread_fn(void *arg)
{
	(void)arg;
	enum { BLOCK = 1024 };
	double iq_i[BLOCK], iq_q[BLOCK];
	int16_t audio_chunk[171];

	/* Synthetic on-air RF stations across HF bands (frequency in Hz, amplitude, type) */
	typedef struct {
		double rf_hz;
		double amp;
		int kind; /* 0=CW, 1=SSB, 2=FT8 tone cluster */
	} sim_station_t;

	static const sim_station_t stations[] = {
		/* 80m */
		{ 3574200.0,  0.045, 2 }, { 3574800.0, 0.030, 2 }, { 3560000.0, 0.038, 0 },
		/* 60m */
		{ 5358100.0,  0.042, 1 }, { 5359500.0, 0.025, 0 },
		/* 40m */
		{ 7075200.0,  0.055, 2 }, { 7075750.0, 0.038, 2 }, { 7076100.0, 0.028, 2 },
		{ 7030000.0,  0.048, 0 }, { 7032400.0, 0.032, 0 }, { 7185000.0, 0.060, 1 },
		/* 30m */
		{ 10137100.0, 0.046, 2 }, { 10137650.0, 0.032, 2 }, { 10116000.0, 0.040, 0 },
		/* 20m FT8 + CW + SSB + QRM carrier */
		{ 14075050.0, 0.026, 2 }, { 14075240.0, 0.048, 2 }, { 14075580.0, 0.034, 2 },
		{ 14075820.0, 0.062, 2 }, { 14076110.0, 0.040, 2 }, { 14076450.0, 0.030, 2 },
		{ 14025000.0, 0.050, 0 }, { 14028400.0, 0.034, 0 }, { 14062000.0, 0.040, 0 },
		{ 14200000.0, 0.065, 1 }, { 14207500.0, 0.036, 1 }, { 14228000.0, 0.052, 1 },
		/* 17m, 15m, 12m, 10m */
		{ 18101200.0, 0.044, 2 }, { 18101850.0, 0.030, 2 },
		{ 21075100.0, 0.048, 2 }, { 21075700.0, 0.034, 2 },
		{ 24916200.0, 0.040, 2 },
		{ 28075100.0, 0.050, 2 }, { 28075650.0, 0.036, 2 }, { 28400000.0, 0.055, 1 },
	};
	const int n_stations = (int)(sizeof(stations) / sizeof(stations[0]));

	uint64_t sample_idx = 0;
	uint32_t rng = 0x12345678u;
	uint64_t last_decode_ms = ptt_wd_monotonic_ms();
	int decode_counter = 0;

	/* Seed two initial FT8 decodes so DIGI view is populated immediately */
	inject_sim_ft8_decode(decode_counter++);
	inject_sim_ft8_decode(decode_counter++);

	while (g_running) {
		radio_state_snapshot_t st;
		radio_core_get_state(&st);
		double center_rf = (double)st.freq_hz + (st.rit_on ? (double)st.rit_hz : 0.0);
		double t_sec = (double)sample_idx / (double)SDR_SAMPLE_RATE;
		double if_scale = 0.25 + 1.25 * ((double)st.if_gain / 100.0);
		double nr_noise_scale = st.nr ? 0.35 : 1.0;

		/* Periodic QRN impulse crash unless NB (Noise Blanker) is enabled */
		bool qrn_burst = !st.nb && !st.tx && (((sample_idx / BLOCK) % 29) == 0);
		double peak_in_passband = 0.0;

		for (int n = 0; n < BLOCK; n++) {
			rng = rng * 1664525u + 1013904223u;
			double n1 = ((double)(int32_t)rng / 2147483648.0) * 0.00065 * nr_noise_scale * if_scale;
			rng = rng * 1664525u + 1013904223u;
			double n2 = ((double)(int32_t)rng / 2147483648.0) * 0.00065 * nr_noise_scale * if_scale;
			if (qrn_burst && (n & 31) == 0) {
				n1 *= 9.0;
				n2 *= 9.0;
			}

			double si = n1, sq = n2;
			double tn = (double)(sample_idx + (uint64_t)n) / (double)SDR_SAMPLE_RATE;

			if (st.tx) {
				double tx_off = st.tune ? 0.0 : (double)st.tx_pitch_hz;
				double tx_amp = 0.08 * ((double)st.drive / 50.0) * (1.0 + (double)st.comp * 0.04) * (st.cessb ? 1.15 : 1.0);
				double ph = 2.0 * M_PI * tx_off * tn;
				si += tx_amp * cos(ph);
				sq += tx_amp * sin(ph);
			} else {
				for (int s = 0; s < n_stations; s++) {
					double df = stations[s].rf_hz - center_rf;
					if (fabs(df) > 23500.0)
						continue;
					double env = stations[s].amp * if_scale;
					if (st.notch_on && fabs(fabs(df) - (double)st.notch_hz) < 120.0)
						env *= 0.06;
					if (stations[s].kind == 0) {
						double wpm_rate = ((double)(st.wpm > 0 ? st.wpm : 18)) / 2.2;
						int beat = (int)(tn * wpm_rate + s * 1.7) % 6;
						if (beat == 2 || beat == 5) env *= 0.04;
					} else if (stations[s].kind == 1) {
						double syll = 0.55 + 0.45 * sin(2.0 * M_PI * 3.1 * tn + s);
						double ph1 = 2.0 * M_PI * (df + 600.0) * tn;
						double ph2 = 2.0 * M_PI * (df + 1350.0) * tn;
						si += env * syll * (0.6 * cos(ph1) + 0.4 * cos(ph2));
						sq += env * syll * (0.6 * sin(ph1) + 0.4 * sin(ph2));
						if (fabs(df) <= (double)st.bw_high_hz && env * syll > peak_in_passband)
							peak_in_passband = env * syll;
						continue;
					} else if (stations[s].kind == 2) {
						int sym = ((int)(tn * 6.25) + s * 3) & 7;
						df += (double)sym * 6.25;
					}
					double ph = 2.0 * M_PI * df * tn;
					si += env * cos(ph);
					sq += env * sin(ph);
					if (fabs(df) <= (double)st.bw_high_hz && env > peak_in_passband)
						peak_in_passband = env;
				}
			}
			iq_i[n] = si;
			iq_q[n] = sq;
		}
		sample_idx += BLOCK;

		if (panadapter_fft_context)
			panadapter_fft_push(panadapter_fft_context, iq_i, iq_q, BLOCK);

		/* Synthesize gentle RX audio (16 kHz PCM16) for remote speaker stream */
		double af_scale = ((double)st.af_gain / 100.0) * 1800.0;
		for (int k = 0; k < 171; k++) {
			double tk = t_sec + (double)k / 16000.0;
			double tone = st.tx ? 0.0 : (peak_in_passband > 0.005 ? sin(2.0 * M_PI * 800.0 * tk) * peak_in_passband * 12.0 : 0.0);
			rng = rng * 1664525u + 1013904223u;
			double hiss = ((double)(int32_t)rng / 2147483648.0) * 0.08;
			double v = (tone + hiss) * af_scale;
			if (v > 32000.0) v = 32000.0;
			if (v < -32000.0) v = -32000.0;
			audio_chunk[k] = (int16_t)v;
		}
		audio_rx_push_samples(audio_chunk, 171);

		/* Update realistic damped S-meter & TX SWR/power telemetry */
		pthread_mutex_lock(&g_mu);
		if (st.tx) {
			double target_w = 25.0 * ((double)st.drive / 100.0);
			g_meters.fwd_watts = g_meters.fwd_watts * 0.6 + target_w * 0.4;
			g_meters.vswr = 1.25 + 0.05 * sin(t_sec * 2.0);
			g_meters.alc = 0.85;
			g_meters.volts = 13.1;
			g_meters.amps = 1.1 + g_meters.fwd_watts * 0.14;
			g_meters.s_units = 0;
			g_meters.s_over_db = 0;
			g_meters.s_dbm = -127.0;
		} else {
			double sig_dbm = -112.0 + 20.0 * log10(fmax(peak_in_passband * 30.0, 0.02)) + 3.0 * sin(t_sec * 1.4);
			if (sig_dbm < -121.0) sig_dbm = -121.0;
			if (sig_dbm > -35.0) sig_dbm = -35.0;
			g_meters.s_dbm = g_meters.s_dbm * 0.7 + sig_dbm * 0.3;
			double above_s1 = g_meters.s_dbm - (-121.0);
			if (above_s1 <= 48.0) {
				g_meters.s_units = 1 + (int)(above_s1 / 6.0);
				if (g_meters.s_units < 1) g_meters.s_units = 1;
				if (g_meters.s_units > 9) g_meters.s_units = 9;
				g_meters.s_over_db = 0;
			} else {
				g_meters.s_units = 9;
				g_meters.s_over_db = (int)(above_s1 - 48.0);
				if (g_meters.s_over_db > 40) g_meters.s_over_db = 40;
			}
			g_meters.fwd_watts = 0.0;
			g_meters.vswr = 1.0;
			g_meters.alc = 1.0;
			g_meters.volts = 13.6;
			g_meters.amps = 0.78;
			g_meters.zerobeat_hz = (int)(12.0 * sin(t_sec * 0.9));
		}
		pthread_mutex_unlock(&g_mu);

		/* Periodically emit a realistic FT8 decode when in FT8/FT4 mode */
		uint64_t now_ms = ptt_wd_monotonic_ms();
		if ((strcmp(st.mode, "FT8") == 0 || strcmp(st.mode, "FT4") == 0) &&
		    now_ms - last_decode_ms >= 5000ULL) {
			last_decode_ms = now_ms;
			inject_sim_ft8_decode(decode_counter++);
		}

		usleep(10667); /* 1024 samples @ 96 kHz = 10.67 ms */
	}
	return NULL;
}

/* --- user_settings.ini persistence (loads/saves ~/sbitx/data/user_settings.ini) --- */
static int parse_step_str(const char *val)
{
	if (!val || !val[0]) return 100;
	int n = atoi(val);
	if (strchr(val, 'K') || strchr(val, 'k'))
		n *= 1000;
	if (n < 10) n = 10;
	if (n > 100000) n = 100000;
	return n;
}

static bool ini_is_on(const char *val)
{
	return val && (!strcasecmp(val, "ON") || !strcmp(val, "1") || !strcasecmp(val, "true"));
}

static int user_settings_ini_handler(void *user, const char *section,
                                     const char *name, const char *value)
{
	(void)user; (void)section;
	if (!name || !value)
		return 1;

	if (!strcmp(name, "r1:freq")) {
		uint64_t f = strtoull(value, NULL, 10);
		if (f >= 500000ULL && f <= 30000000ULL) {
			g_state.freq_hz = f;
			g_state.vfo_a_hz = f;
			snprintf(g_state.band, sizeof(g_state.band), "%s", band_for_freq(f));
		}
	} else if (!strcmp(name, "#vfo_a_freq")) {
		uint64_t f = strtoull(value, NULL, 10);
		if (f >= 500000ULL && f <= 30000000ULL) g_state.vfo_a_hz = f;
	} else if (!strcmp(name, "#vfo_b_freq")) {
		uint64_t f = strtoull(value, NULL, 10);
		if (f >= 500000ULL && f <= 30000000ULL) g_state.vfo_b_hz = f;
	} else if (!strcmp(name, "r1:mode")) {
		if (value[0]) {
			snprintf(g_state.mode, sizeof(g_state.mode), "%s", value);
			snprintf(g_state.vfo_a_mode, sizeof(g_state.vfo_a_mode), "%s", value);
		}
	} else if (!strcmp(name, "r1:low")) {
		int v = atoi(value);
		if (v >= 50 && v <= 3000) g_state.bw_low_hz = v;
	} else if (!strcmp(name, "r1:high")) {
		int v = atoi(value);
		if (v >= 200 && v <= 6000) g_state.bw_high_hz = v;
	} else if (!strcmp(name, "r1:gain")) {
		int v = atoi(value);
		if (v >= 0 && v <= 100) g_state.if_gain = v;
	} else if (!strcmp(name, "r1:volume")) {
		int v = atoi(value);
		if (v >= 0 && v <= 100) g_state.af_gain = v;
	} else if (!strcmp(name, "r1:agc")) {
		if (value[0]) snprintf(g_state.agc, sizeof(g_state.agc), "%s", value);
	} else if (!strcmp(name, "tx_power")) {
		int v = atoi(value);
		if (v >= 1 && v <= 100) g_state.drive = v;
	} else if (!strcmp(name, "tx_gain")) {
		int v = atoi(value);
		if (v >= 0 && v <= 100) g_state.mic_gain = v;
	} else if (!strcmp(name, "rx_pitch")) {
		int v = atoi(value);
		if (v >= 200 && v <= 3000) g_state.pitch_hz = v;
	} else if (!strcmp(name, "#tx_pitch")) {
		int v = atoi(value);
		if (v >= 200 && v <= 3000) g_state.tx_pitch_hz = v;
	} else if (!strcmp(name, "#tx_wpm")) {
		int v = atoi(value);
		if (v >= 5 && v <= 50) g_state.wpm = v;
	} else if (!strcmp(name, "#step")) {
		g_state.step_hz = parse_step_str(value);
	} else if (!strcmp(name, "#rit")) {
		g_state.rit_on = ini_is_on(value);
	} else if (!strcmp(name, "#rit_delta")) {
		int v = atoi(value);
		if (v >= -5000 && v <= 5000) g_state.rit_hz = v;
	} else if (!strcmp(name, "#split")) {
		g_state.split = ini_is_on(value);
	} else if (!strcmp(name, "#mycallsign")) {
		if (value[0]) snprintf(g_state.mycall, sizeof(g_state.mycall), "%s", value);
	} else if (!strcmp(name, "#mygrid")) {
		if (value[0]) snprintf(g_state.mygrid, sizeof(g_state.mygrid), "%s", value);
	} else if (!strcmp(name, "#pota_ref")) {
		snprintf(g_state.pota_ref, sizeof(g_state.pota_ref), "%s", value);
	} else if (!strcmp(name, "#passkey")) {
		if (value[0] && g_passkey[0] == '\0')
			snprintf(g_passkey, sizeof(g_passkey), "%s", value);
	} else if (!strcmp(name, "#comp_plugin")) {
		int v = atoi(value);
		if (v >= 0 && v <= 10) g_state.comp = v;
	} else if (!strcmp(name, "#anr_plugin")) {
		g_state.nr = ini_is_on(value);
	} else if (!strcmp(name, "#dsp_plugin")) {
		g_state.nb = ini_is_on(value);
	} else if (!strcmp(name, "#notch_plugin")) {
		g_state.notch_on = ini_is_on(value);
	} else if (!strcmp(name, "#notch_freq")) {
		int v = atoi(value);
		if (v >= 200 && v <= 4000) g_state.notch_hz = v;
	} else if (!strcmp(name, "#notch_bandwidth")) {
		double bw = atof(value);
		if (bw >= 10.0 && bw <= 1000.0) {
			notch_bandwidth = bw;
			g_state.notch_bw_hz = (int)bw;
		}
	} else if (!strcmp(name, "ctcss_tx")) {
		if (value[0]) snprintf(g_state.ctcss_tx, sizeof(g_state.ctcss_tx), "%s", value);
	} else if (!strcmp(name, "ctcss_rx")) {
		if (value[0]) snprintf(g_state.ctcss_rx, sizeof(g_state.ctcss_rx), "%s", value);
	} else if (!strcmp(name, "#apf_plugin")) {
		g_state.apf = ini_is_on(value);
	} else if (!strcmp(name, "#apf_gain")) {
		int v = atoi(value);
		if (v >= 0 && v <= 15) g_state.apf_gain_db = v;
	} else if (!strcmp(name, "#apf_width")) {
		int v = atoi(value);
		if (v >= 10 && v <= 500) g_state.apf_width_hz = v;
	} else if (!strcmp(name, "#dsp_threshold")) {
		int v = atoi(value);
		if (v >= 0 && v <= 100) { g_state.dsp_threshold = v; noise_threshold = v; }
	} else if (!strcmp(name, "#dsp_interval")) {
		int v = atoi(value);
		if (v >= 10 && v <= 200) { g_state.dsp_interval = v; noise_update_interval = v; }
	} else if (!strcmp(name, "#cwinput")) {
		if (value[0]) snprintf(g_state.cw_input, sizeof(g_state.cw_input), "%s", value);
	} else if (!strcmp(name, "#cwdelay")) {
		int v = atoi(value);
		if (v >= 50 && v <= 1000) g_state.cw_delay_ms = v;
	} else if (!strcmp(name, "#zero_sense")) {
		int v = atoi(value);
		if (v >= 1 && v <= 10) { g_state.zero_sens = v; zero_beat_min_magnitude = v; }
	} else if (!strcmp(name, "#bfo_manual_offset")) {
		int v = atoi(value);
		if (v >= -5000 && v <= 5000) { g_state.bfo_offset_hz = v; bfo_freq_runtime_offset = v; }
	} else if (!strcmp(name, "#tune_power")) {
		int v = atoi(value);
		if (v >= 1 && v <= 100) g_state.tune_power = v;
	} else if (!strcmp(name, "#tune_duration")) {
		int v = atoi(value);
		if (v >= 1 && v <= 30) g_state.tune_duration_s = v;
	} else if (!strcmp(name, "#warn_voltage")) {
		double v = atof(value);
		if (v >= 8.0 && v <= 18.0) g_state.warn_voltage = v;
	} else if (!strcmp(name, "#critical_voltage")) {
		double v = atof(value);
		if (v >= 8.0 && v <= 18.0) g_state.crit_voltage = v;
	} else if (!strcmp(name, "#ftx_repeat")) {
		int v = atoi(value);
		if (v >= 1 && v <= 10) g_state.ftx_repeat = v;
	} else if (!strcmp(name, "#ftx_cq")) {
		if (value[0]) snprintf(g_state.ftx_cq, sizeof(g_state.ftx_cq), "%s", value);
	} else if (!strcmp(name, "#ftx_auto_freq")) {
		g_state.ftx_auto_freq = ini_is_on(value);
	} else if (!strcmp(name, "#ftx_queue_max")) {
		int v = atoi(value);
		if (v >= 0 && v <= 20) g_state.ftx_queue_max = v;
	} else if (!strcmp(name, "#ftx_queue_full")) {
		if (value[0]) snprintf(g_state.ftx_queue_full, sizeof(g_state.ftx_queue_full), "%s", value);
	} else if (!strcmp(name, "#ftx_click_behavior")) {
		if (value[0]) snprintf(g_state.ftx_click_behavior, sizeof(g_state.ftx_click_behavior), "%s", value);
	} else if (!strcmp(name, "recent_qso_age")) {
		int v = atoi(value);
		if (v >= 0 && v <= 99999) g_state.recent_qso_age = v;
	} else if (!strcmp(name, "#xota")) {
		if (value[0]) snprintf(g_state.xota, sizeof(g_state.xota), "%s", value);
	} else if (!strcmp(name, "#xota_loc")) {
		snprintf(g_state.pota_ref, sizeof(g_state.pota_ref), "%s", value);
	} else if (!strcmp(name, "#sent_exchange")) {
		snprintf(g_state.sent_exchange, sizeof(g_state.sent_exchange), "%s", value);
	} else if (!strcmp(name, "#contest_serial")) {
		int v = atoi(value);
		if (v >= 0) g_state.contest_serial = v;
	} else if (!strcmp(name, "#telneturl")) {
		snprintf(g_state.telnet_url, sizeof(g_state.telnet_url), "%s", value);
	} else if (!strcmp(name, "#udp_enable")) {
		g_state.udp_enable = ini_is_on(value);
	} else if (!strcmp(name, "#udp_destinations")) {
		snprintf(g_state.udp_destinations, sizeof(g_state.udp_destinations), "%s", value);
	} else if (!strcmp(name, "#adif_enable")) {
		g_state.adif_enable = ini_is_on(value);
	} else if (!strcmp(name, "#adif_destinations")) {
		snprintf(g_state.adif_destinations, sizeof(g_state.adif_destinations), "%s", value);
	} else if (!strcmp(name, "#eq_plugin")) {
		g_state.tx_eq = ini_is_on(value);
	} else if (!strcmp(name, "#rx_eq_plugin")) {
		g_state.rx_eq = ini_is_on(value);
	} else if (!strcmp(name, "#tx_monitor")) {
		int v = atoi(value);
		if (v >= 0 && v <= 10) g_state.txmon = v * 10;
		else if (v > 10 && v <= 100) g_state.txmon = v;
	} else if (!strcmp(name, "#sidetone") || !strcmp(name, "sidetone")) {
		int v = atoi(value);
		if (v >= 0 && v <= 100) g_state.sidetone = v;
	} else if (!strcmp(name, "#decode")) {
		g_state.cw_decode = ini_is_on(value);
	} else if (!strcmp(name, "#maxvswr")) {
		float swr = (float)atof(value);
		if (swr >= 0.0f && swr <= 10.0f) {
			max_vswr = swr;
			vswr_on = (swr > 0.0f) ? 1 : 0;
			g_state.max_vswr = (double)swr;
			g_state.vswr_on = (vswr_on != 0);
		}
	} else if (!strcmp(name, "#usb_audio_out")) {
		snprintf(usb_audio_play_device, sizeof(usb_audio_play_device), "%s", value);
		snprintf(g_state.usb_audio_out, sizeof(g_state.usb_audio_out), "%s", value);
	} else if (!strcmp(name, "#usb_audio_in")) {
		snprintf(usb_audio_cap_device, sizeof(usb_audio_cap_device), "%s", value);
		snprintf(g_state.usb_audio_in, sizeof(g_state.usb_audio_in), "%s", value);
	}
	return 1;
}

static void load_user_settings_ini(void)
{
	const char *home = getenv("HOME");
	if (!home || !home[0])
		return;

	char path[512];
	snprintf(path, sizeof(path), "%s/sbitx/data/user_settings.ini", home);
	if (ini_parse(path, user_settings_ini_handler, NULL) == 0) {
		return;
	}
	/* On real hardware, fall back to default_settings.ini when user_settings.ini is absent.
	 * In mock/CI mode, keep deterministic test defaults unless user_settings.ini exists. */
	if (!g_mock_hw) {
		snprintf(path, sizeof(path), "%s/sbitx/data/default_settings.ini", home);
		ini_parse(path, user_settings_ini_handler, NULL);
	}
}

void save_user_settings(int forced)
{
	time_t now = time(NULL);
	if (!forced && (now - g_last_ini_save) < 5)
		return;

	const char *home = getenv("HOME");
	if (!home || !home[0])
		return;

	char dir1[384], dir2[448], path[512], tmp_path[528];
	snprintf(dir1, sizeof(dir1), "%s/sbitx", home);
	snprintf(dir2, sizeof(dir2), "%s/sbitx/data", home);
	mkdir(dir1, 0755);
	mkdir(dir2, 0755);
	snprintf(path, sizeof(path), "%s/user_settings.ini", dir2);
	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

	radio_state_snapshot_t st;
	radio_core_get_state(&st);

	FILE *f = fopen(tmp_path, "w");
	if (!f)
		return;

	fprintf(f, "# Saved by sbitxd (" VER_STR ")\n");
	fprintf(f, "r1:freq=%llu\n", (unsigned long long)st.freq_hz);
	fprintf(f, "#vfo_a_freq=%llu\n", (unsigned long long)st.vfo_a_hz);
	fprintf(f, "#vfo_b_freq=%llu\n", (unsigned long long)st.vfo_b_hz);
	fprintf(f, "r1:mode=%s\n", st.mode);
	fprintf(f, "r1:low=%d\n", st.bw_low_hz);
	fprintf(f, "r1:high=%d\n", st.bw_high_hz);
	fprintf(f, "r1:gain=%d\n", st.if_gain);
	fprintf(f, "r1:volume=%d\n", st.af_gain);
	fprintf(f, "r1:agc=%s\n", st.agc);
	fprintf(f, "tx_power=%d\n", st.drive);
	fprintf(f, "tx_gain=%d\n", st.mic_gain);
	fprintf(f, "rx_pitch=%d\n", st.pitch_hz);
	fprintf(f, "#tx_pitch=%d\n", st.tx_pitch_hz);
	fprintf(f, "#tx_wpm=%d\n", st.wpm);
	fprintf(f, "#step=%dH\n", st.step_hz);
	fprintf(f, "#rit=%s\n", st.rit_on ? "ON" : "OFF");
	fprintf(f, "#rit_delta=%d\n", st.rit_hz);
	fprintf(f, "#split=%s\n", st.split ? "ON" : "OFF");
	fprintf(f, "#mycallsign=%s\n", st.mycall);
	fprintf(f, "#mygrid=%s\n", st.mygrid);
	fprintf(f, "#pota_ref=%s\n", st.pota_ref);
	fprintf(f, "#xota=%s\n", st.xota);
	fprintf(f, "#xota_loc=%s\n", st.pota_ref);
	fprintf(f, "#sent_exchange=%s\n", st.sent_exchange);
	fprintf(f, "#contest_serial=%d\n", st.contest_serial);
	fprintf(f, "#passkey=%s\n", g_passkey);
	fprintf(f, "#comp_plugin=%d\n", st.comp);
	fprintf(f, "#anr_plugin=%s\n", st.nr ? "ON" : "OFF");
	fprintf(f, "#dsp_plugin=%s\n", st.nb ? "ON" : "OFF");
	fprintf(f, "#dsp_threshold=%d\n", st.dsp_threshold);
	fprintf(f, "#dsp_interval=%d\n", st.dsp_interval);
	fprintf(f, "#notch_plugin=%s\n", st.notch_on ? "ON" : "OFF");
	fprintf(f, "#notch_freq=%d\n", st.notch_hz);
	fprintf(f, "#notch_bandwidth=%d\n", st.notch_bw_hz > 0 ? st.notch_bw_hz : 100);
	fprintf(f, "#apf_plugin=%s\n", st.apf ? "ON" : "OFF");
	fprintf(f, "#apf_gain=%d\n", st.apf_gain_db);
	fprintf(f, "#apf_width=%d\n", st.apf_width_hz);
	fprintf(f, "ctcss_tx=%s\n", st.ctcss_tx);
	fprintf(f, "ctcss_rx=%s\n", st.ctcss_rx);
	fprintf(f, "#cwinput=%s\n", st.cw_input);
	fprintf(f, "#cwdelay=%d\n", st.cw_delay_ms);
	fprintf(f, "#zero_sense=%d\n", st.zero_sens);
	fprintf(f, "#bfo_manual_offset=%d\n", st.bfo_offset_hz);
	fprintf(f, "#tune_power=%d\n", st.tune_power);
	fprintf(f, "#tune_duration=%d\n", st.tune_duration_s);
	fprintf(f, "#warn_voltage=%.1f\n", st.warn_voltage);
	fprintf(f, "#critical_voltage=%.1f\n", st.crit_voltage);
	fprintf(f, "#ftx_repeat=%d\n", st.ftx_repeat);
	fprintf(f, "#ftx_cq=%s\n", st.ftx_cq);
	fprintf(f, "#ftx_auto_freq=%s\n", st.ftx_auto_freq ? "ON" : "OFF");
	fprintf(f, "#ftx_queue_max=%d\n", st.ftx_queue_max);
	fprintf(f, "#ftx_queue_full=%s\n", st.ftx_queue_full);
	fprintf(f, "#ftx_click_behavior=%s\n", st.ftx_click_behavior);
	fprintf(f, "recent_qso_age=%d\n", st.recent_qso_age);
	fprintf(f, "#eq_plugin=%s\n", st.tx_eq ? "ON" : "OFF");
	fprintf(f, "#rx_eq_plugin=%s\n", st.rx_eq ? "ON" : "OFF");
	fprintf(f, "#tx_monitor=%d\n", st.txmon);
	fprintf(f, "#sidetone=%d\n", st.sidetone);
	fprintf(f, "#decode=%s\n", st.cw_decode ? "ON" : "OFF");
	fprintf(f, "#maxvswr=%.1f\n", st.vswr_on ? st.max_vswr : 0.0);
	fprintf(f, "#telneturl=%s\n", st.telnet_url);
	fprintf(f, "#udp_enable=%s\n", st.udp_enable ? "ON" : "OFF");
	fprintf(f, "#udp_destinations=%s\n", st.udp_destinations);
	fprintf(f, "#adif_enable=%s\n", st.adif_enable ? "ON" : "OFF");
	fprintf(f, "#adif_destinations=%s\n", st.adif_destinations);
	if (usb_audio_play_device[0])
		fprintf(f, "#usb_audio_out=%s\n", usb_audio_play_device);
	if (usb_audio_cap_device[0])
		fprintf(f, "#usb_audio_in=%s\n", usb_audio_cap_device);

	fclose(f);
	if (rename(tmp_path, path) == 0)
		g_last_ini_save = now;
}

/* --- Real Hardware Polling Thread (runs when --sim-rf is off) ---
 * Polls real S-meter, TX forward power / VSWR safety monitor, optional INA260 V/A,
 * zerobeat, real modem_poll() (CW / FT8 / FT4), physical GPIO PTT, and debounced INI save.
 */
static void *hw_poll_thread_fn(void *arg)
{
	(void)arg;
	static const char *const band_order[] = {
		"80M", "60M", "40M", "30M", "20M", "17M", "15M", "12M", "10M"
	};
	uint64_t last_meter_ms = 0;
	uint64_t last_ina_ms = 0;
	uint64_t last_saved_ver = radio_core_state_version();
	bool gpio_ptt_held = false;
	char gpio_lease[48] = { 0 };

	while (g_running) {
		uint64_t now_ms = ptt_wd_monotonic_ms();
		radio_state_snapshot_t st;
		radio_core_get_state(&st);
		bool is_cw_mode = (!strcasecmp(st.mode, "CW") || !strcasecmp(st.mode, "CWR"));

		/* 1. Tick real modems (every loop in CW/CWR for crisp straight-key/paddle response, 20 Hz otherwise) */
		if (rx_list && (is_cw_mode || (now_ms - last_meter_ms >= 50)))
			modem_poll(rx_list->mode);

		/* 2. Physical GPIO PTT + front-panel rotary encoders (ENC1 = AF/MUTE, ENC2 = VFO/BAND/LOCK) */
		if (hw_bridge_is_real()) {
			int vfo_ticks = 0, mfk_ticks = 0;
			bool enc1_short = false, enc2_short = false, enc2_long = false;
			hw_bridge_poll_encoders(&vfo_ticks, &mfk_ticks, &enc1_short, &enc2_short, &enc2_long);

			if (vfo_ticks != 0 && !st.vfo_lock) {
				int step = st.step_hz > 0 ? st.step_hz : 100;
				int64_t next_f = (int64_t)st.freq_hz + (int64_t)vfo_ticks * (int64_t)step;
				if (next_f < 500000LL) next_f = 500000LL;
				if (next_f > 32000000LL) next_f = 32000000LL;
				radio_core_set_freq((uint64_t)next_f);
			}
			if (mfk_ticks != 0) {
				radio_core_apply_mfk_delta(mfk_ticks);
			}
			if (enc1_short) {
				radio_core_mfk_button_press();
			}
			if (enc2_long) {
				radio_core_set_vfo_lock(!st.vfo_lock);
				write_console(STYLE_LOG, !st.vfo_lock ? "VFO Lock ON\n" : "VFO Lock OFF\n");
			} else if (enc2_short && !st.vfo_lock) {
				size_t n_bands = sizeof(band_order) / sizeof(band_order[0]);
				size_t idx = 0;
				for (size_t i = 0; i < n_bands; i++) {
					if (!strcasecmp(st.band, band_order[i])) { idx = i; break; }
				}
				radio_core_set_band(band_order[(idx + 1) % n_bands]);
			}

			if (!is_cw_mode) {
				int kp = key_poll();
				bool ptt_down = (kp != CW_IDLE) && !st.tune;
				if (ptt_down && !gpio_ptt_held) {
					uint32_t ttl = 0;
					if (radio_core_tx_acquire(PTT_SRC_HW_PTT, "gpio_ptt", 0, false,
					                          gpio_lease, sizeof(gpio_lease), &ttl) == 0) {
						gpio_ptt_held = true;
					}
				} else if (ptt_down && gpio_ptt_held) {
					radio_core_tx_heartbeat("gpio_ptt", gpio_lease);
				} else if (!ptt_down && gpio_ptt_held) {
					radio_core_tx_release("gpio_ptt", gpio_lease);
					gpio_ptt_held = false;
					gpio_lease[0] = '\0';
				}
			}
		}

		/* 3. Live RX/TX meters + headless VSWR protection (20 Hz) */
		if (now_ms - last_meter_ms >= 50) {
			last_meter_ms = now_ms;
			if (st.tx) {
				if (fwdpower > 0)
					check_and_handle_vswr(vswr);
				pthread_mutex_lock(&g_mu);
				g_meters.fwd_watts = (double)fwdpower / 10.0;
				g_meters.vswr = (vswr > 0) ? ((double)vswr / 10.0) : 1.0;
				g_meters.alc = (double)alc_level;
				bool tripped = (vswr_tripped != 0);
				if (g_state.vswr_tripped != tripped) {
					g_state.vswr_tripped = tripped;
					g_state.state_version++;
				}
				pthread_mutex_unlock(&g_mu);
			} else {
				poll_vswr_alert_timeout();
				int sm = rx_list ? calculate_s_meter(rx_list, (double)get_rx_gain()) : 0;
				int zb = (st.zerobeat && rx_list) ? calculate_zero_beat(rx_list, 96000.0) : 0;
				pthread_mutex_lock(&g_mu);
				g_meters.s_units = sm / 100;
				g_meters.s_over_db = sm % 100;
				g_meters.s_dbm = -127.0 + g_meters.s_units * 6.0 + g_meters.s_over_db;
				g_meters.fwd_watts = 0.0;
				g_meters.vswr = 1.0;
				g_meters.zerobeat_hz = zb;
				bool tripped = (vswr_tripped != 0);
				if (g_state.vswr_tripped != tripped) {
					g_state.vswr_tripped = tripped;
					g_state.state_version++;
				}
				pthread_mutex_unlock(&g_mu);
			}

			/* 5. Debounced settings persistence on real hardware */
			if (!g_mock_hw) {
				uint64_t cur_ver = radio_core_state_version();
				if (cur_ver != last_saved_ver) {
					save_user_settings(0);
					last_saved_ver = cur_ver;
				}
			}
		}

		/* 4. Optional INA260 supply voltage & current (1 Hz) */
		if (now_ms - last_ina_ms >= 1000) {
			last_ina_ms = now_ms;
			float v = 0.0f, a = 0.0f;
			if (hw_bridge_read_ina260(&v, &a)) {
				pthread_mutex_lock(&g_mu);
				g_meters.volts = (double)v;
				g_meters.amps = (double)a;
				pthread_mutex_unlock(&g_mu);
			}
		}

		usleep(hw_bridge_is_real() ? 5000 : 50000);
	}

	if (gpio_ptt_held)
		radio_core_tx_release("gpio_ptt", gpio_lease);
	return NULL;
}

/* --- Public lifecycle & getters --- */
int radio_core_init(const radio_core_opts_t *opts)
{
	memset(&g_state, 0, sizeof(g_state));
	memset(&g_meters, 0, sizeof(g_meters));
	g_field_count = 0;
	g_console_count = 0;
	g_console_head = 0;
	g_console_next_row = 1;
	g_in_tx_flag = 0;
	g_last_ini_save = 0;

	g_mock_hw = opts ? opts->mock_hw : true;
	g_sim_rf = opts ? opts->sim_rf : false;
	g_passkey[0] = '\0';
	if (opts && opts->passkey && opts->passkey[0])
		snprintf(g_passkey, sizeof(g_passkey), "%s", opts->passkey);
	if (opts && opts->db_path && opts->db_path[0])
		snprintf(g_db_path, sizeof(g_db_path), "%s", opts->db_path);

	uint32_t wd_ms = (opts && opts->watchdog_ms > 0) ? opts->watchdog_ms : PTT_WD_DEFAULT_TTL_MS;
	ptt_wd_init(&g_watchdog, wd_ms);

	/* Baseline defaults (overridden by user_settings.ini when present) */
	pthread_mutex_lock(&g_mu);
	snprintf(g_state.vfo_active, sizeof(g_state.vfo_active), "A");
	g_state.vfo_a_hz = 14074000ULL;
	g_state.vfo_b_hz = 7074000ULL;
	snprintf(g_state.vfo_a_mode, sizeof(g_state.vfo_a_mode), "FT8");
	snprintf(g_state.vfo_b_mode, sizeof(g_state.vfo_b_mode), "FT8");
	g_state.freq_hz = 14074000ULL;
	snprintf(g_state.mode, sizeof(g_state.mode), "FT8");
	snprintf(g_state.band, sizeof(g_state.band), "20M");
	g_state.step_hz = 100;
	g_state.bw_low_hz = 200;
	g_state.bw_high_hz = 3000;
	g_state.af_gain = 60;
	g_state.if_gain = 60;
	snprintf(g_state.agc, sizeof(g_state.agc), "SLOW");
	g_state.drive = 40;
	g_state.mic_gain = 30;
	g_state.sidetone = 40;
	g_state.notch_hz = 1000;
	g_state.notch_bw_hz = 100;
	g_state.apf_gain_db = 6;
	g_state.apf_width_hz = 60;
	g_state.dsp_threshold = 50;
	g_state.dsp_interval = 50;
	snprintf(g_state.ctcss_tx, sizeof(g_state.ctcss_tx), "OFF");
	snprintf(g_state.ctcss_rx, sizeof(g_state.ctcss_rx), "OFF");
	snprintf(g_state.cw_input, sizeof(g_state.cw_input), "STRAIGHT");
	g_state.cw_delay_ms = 300;
	g_state.zero_sens = 5;
	g_state.bfo_offset_hz = 0;
	g_state.tune_power = 30;
	g_state.tune_duration_s = 5;
	g_state.max_vswr = 3.0;
	g_state.vswr_on = true;
	g_state.warn_voltage = 11.5;
	g_state.crit_voltage = 10.8;
	g_state.ftx_repeat = 3;
	snprintf(g_state.ftx_cq, sizeof(g_state.ftx_cq), "CQ");
	g_state.ftx_auto_freq = false;
	g_state.ftx_queue_max = 8;
	snprintf(g_state.ftx_queue_full, sizeof(g_state.ftx_queue_full), "REJECT");
	snprintf(g_state.ftx_click_behavior, sizeof(g_state.ftx_click_behavior), "ENQUEUE");
	g_state.recent_qso_age = 24;
	snprintf(g_state.xota, sizeof(g_state.xota), "OFF");
	g_state.contest_serial = 1;
	snprintf(g_state.telnet_url, sizeof(g_state.telnet_url), "dxc.nc7j.com:7373");
	g_state.wpm = 18;
	g_state.pitch_hz = 700;
	g_state.tx_pitch_hz = 1500;
	g_state.rx_pitch_hz = 1500;
	snprintf(g_state.tx_source, sizeof(g_state.tx_source), "none");
	snprintf(g_state.mycall, sizeof(g_state.mycall), "N0CALL");
	snprintf(g_state.mygrid, sizeof(g_state.mygrid), "DN70");
	snprintf(g_state.ftx_auto, sizeof(g_state.ftx_auto), "ANS");
	snprintf(g_state.ftx_tx1st, sizeof(g_state.ftx_tx1st), "ON");
	snprintf(g_state.mfk_target, sizeof(g_state.mfk_target), "AF");
	g_state.watchdog_ms = ptt_wd_get_default_ttl(&g_watchdog);

	/* Load saved user_settings.ini (before audio threads start so USB audio device names apply) */
	load_user_settings_ini();
	if (g_passkey[0] == '\0')
		snprintf(g_passkey, sizeof(g_passkey), "123");

	/* Mirror resolved state into headless field store */
	char numbuf[32];
	snprintf(numbuf, sizeof(numbuf), "%llu", (unsigned long long)g_state.freq_hz);
	set_field_pair_locked("r1:freq", "FREQ", numbuf);
	set_field_pair_locked("r1:mode", "MODE", g_state.mode);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.bw_low_hz);
	set_field_pair_locked("r1:low", "LOW", numbuf);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.bw_high_hz);
	set_field_pair_locked("r1:high", "HIGH", numbuf);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.if_gain);
	set_field_pair_locked("r1:gain", "IF", numbuf);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.af_gain);
	set_field_pair_locked("r1:volume", "AUDIO", numbuf);
	set_field_pair_locked("r1:agc", "AGC", g_state.agc);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.drive);
	set_field_pair_locked("tx_power", "DRIVE", numbuf);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.mic_gain);
	set_field_pair_locked("tx_gain", "MIC", numbuf);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.wpm);
	set_field_pair_locked("#tx_wpm", "WPM", numbuf);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.pitch_hz);
	set_field_pair_locked("rx_pitch", "PITCH", numbuf);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.tx_pitch_hz);
	set_field_pair_locked("#tx_pitch", "TX_PITCH", numbuf);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.rx_pitch_hz);
	set_field_pair_locked("#ftx_rx_pitch", "FTX_RX_PITCH", numbuf);
	set_field_pair_locked("#mycallsign", "MYCALLSIGN", g_state.mycall);
	set_field_pair_locked("#mygrid", "MYGRID", g_state.mygrid);
	set_field_pair_locked("#contact_callsign", "CALL", "");
	set_field_pair_locked("#rst_sent", "SENT", "");
	set_field_pair_locked("#rst_received", "RECV", "");
	set_field_pair_locked("#exchange_received", "EXCH", "");
	set_field_pair_locked("#exchange_sent", "NR", "");
	set_field_pair_locked("#ftx_auto", "FTX_AUTO", "ANS");
	set_field_pair_locked("#ftx_tx1st", "FTX_TX1ST", "ON");
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.ftx_repeat);
	set_field_pair_locked("#ftx_repeat", "FTX_REPEAT", numbuf);
	set_field_pair_locked("#ftx_cq", "FTX_CQ", g_state.ftx_cq);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.ftx_queue_max);
	set_field_pair_locked("#ftx_queue_max", "FTX_QUEUE_MAX", numbuf);
	set_field_pair_locked("#ftx_queue_full", "FTX_QUEUE_FULL", g_state.ftx_queue_full);
	set_field_pair_locked("#ftx_click_behavior", "FTX_CLICK_BEHAVIOR", g_state.ftx_click_behavior);
	snprintf(numbuf, sizeof(numbuf), "%d", g_state.recent_qso_age);
	set_field_pair_locked("#recent_qso_age", "RECENT_QSO_AGE", numbuf);
	set_field_pair_locked("#xota", "xOTA", g_state.xota);
	set_field_pair_locked("#location", "LOCATION", g_state.pota_ref);
	g_state.state_version = 1;

	g_meters.s_units = 5;
	g_meters.s_dbm = -97.0;
	g_meters.vswr = 1.0;
	g_meters.alc = 1.0;
	g_meters.volts = 13.6;
	g_meters.amps = 0.78;
	g_meters.voip_dbfs = -60.0;
	radio_state_snapshot_t init_st = g_state;
	pthread_mutex_unlock(&g_mu);

	/* Initialize real sBitx DSP + modems (CW/FT8) + native panadapter FFT + hardware bridge (ALSA/GPIO) */
	setup();
	modem_init();
	panadapter_init(PANADAPTER_FFT_MIN_HISTORY_SAMPLES);
	if (!g_mock_hw)
		hw_bridge_init();

	/* Re-apply saved parameters through sdr_request() AFTER audio threads start
	 * (order: drive/tx_power before mic_gain/tx_gain, matching src/sbitx_gtk.c). */
	radio_core_set_mode(init_st.mode);
	radio_core_set_freq(init_st.freq_hz);
	radio_core_set_bw(init_st.bw_low_hz, init_st.bw_high_hz);
	radio_core_set_if_gain(init_st.if_gain);
	radio_core_set_af_gain(init_st.af_gain);
	radio_core_set_agc(init_st.agc);
	radio_core_set_drive(init_st.drive);
	radio_core_set_mic_gain(init_st.mic_gain);
	radio_core_set_comp(init_st.comp);
	radio_core_set_pitch(init_st.pitch_hz);
	radio_core_set_sidetone(init_st.sidetone);
	radio_core_set_nr(init_st.nr);
	radio_core_set_nb(init_st.nb);
	radio_core_set_notch_bw(init_st.notch_bw_hz);
	radio_core_set_notch(init_st.notch_on, init_st.notch_hz);
	radio_core_set_apf_params(init_st.apf_gain_db, init_st.apf_width_hz);
	radio_core_set_apf(init_st.apf);
	radio_core_set_ctcss(init_st.ctcss_tx, init_st.ctcss_rx);
	radio_core_set_dsp_params(init_st.dsp_threshold, init_st.dsp_interval);
	radio_core_set_zero_sens(init_st.zero_sens);
	radio_core_set_txmon(init_st.txmon);
	radio_core_set_cw_decode(init_st.cw_decode);
	radio_core_set_tx_eq(init_st.tx_eq);
	radio_core_set_rx_eq(init_st.rx_eq);

	logbook_open();

	write_console(STYLE_LOG, "sbitxd headless daemon initialized (" VER_STR ")");

	g_running = true;
	if (g_sim_rf) {
		if (pthread_create(&g_sim_thread, NULL, sim_rf_thread_fn, NULL) == 0)
			g_sim_thread_started = true;
	} else {
		if (pthread_create(&g_hw_thread, NULL, hw_poll_thread_fn, NULL) == 0)
			g_hw_thread_started = true;
	}
	return 0;
}

void radio_core_shutdown(void)
{
	radio_core_tx_force_off("daemon_shutdown", NULL);
	if (!g_mock_hw)
		save_user_settings(1);
	g_running = false;
	if (g_sim_thread_started) {
		pthread_join(g_sim_thread, NULL);
		g_sim_thread_started = false;
	}
	if (g_hw_thread_started) {
		pthread_join(g_hw_thread, NULL);
		g_hw_thread_started = false;
	}
	if (!g_mock_hw)
		hw_bridge_shutdown();
	if (panadapter_fft_context) {
		panadapter_fft_destroy(panadapter_fft_context);
		panadapter_fft_context = NULL;
	}
	if (web_panadapter_fft_context) {
		panadapter_fft_destroy(web_panadapter_fft_context);
		web_panadapter_fft_context = NULL;
	}
	logbook_close();
	ptt_wd_destroy(&g_watchdog);
}

ptt_watchdog_t *radio_core_watchdog(void) { return &g_watchdog; }
const char *radio_core_passkey(void) { return g_passkey; }

void radio_core_get_state(radio_state_snapshot_t *out)
{
	pthread_mutex_lock(&g_mu);
	*out = g_state;
	pthread_mutex_unlock(&g_mu);
}

void radio_core_get_meters(radio_meter_t *out)
{
	pthread_mutex_lock(&g_mu);
	if (!g_sim_rf && !g_hw_thread_started && rx_list && !g_state.tx) {
		int sm = calculate_s_meter(rx_list, (double)get_rx_gain());
		g_meters.s_units = sm / 100;
		g_meters.s_over_db = sm % 100;
		g_meters.s_dbm = -127.0 + g_meters.s_units * 6.0 + g_meters.s_over_db;
	}
	*out = g_meters;
	pthread_mutex_unlock(&g_mu);
}

uint64_t radio_core_state_version(void)
{
	pthread_mutex_lock(&g_mu);
	uint64_t v = g_state.state_version;
	pthread_mutex_unlock(&g_mu);
	return v;
}
