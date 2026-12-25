#include "radio_core.h"

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ftx_rules.h"
#include "logbook.h"
#include "modem_ft8.h"
#include "panadapter_fft.h"
#include "sdr.h"
#include "sdr_ui.h"
#include "sound.h"
#include "udp_broadcast.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Functions from src/sbitx.c */
extern int calculate_s_meter(struct rx *r, double rx_gain);
extern int browser_mic_input(int16_t *samples, int count);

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
static int g_in_tx_flag = 0;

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

	pthread_mutex_lock(&g_audio_mu);
	int count = 0;
	while (count < max_samples && g_audio_rx_tail != g_audio_rx_head) {
		out_pcm16[count++] = g_audio_rx_ring[g_audio_rx_tail];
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
	char req[128], resp[128] = { 0 };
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

int radio_core_set_band(const char *band)
{
	if (!band) return -1;
	struct { const char *name; uint64_t freq; const char *mode; } bands[] = {
		{ "80M", 3573000ULL,  "FT8" },
		{ "60M", 5357000ULL,  "USB" },
		{ "40M", 7074000ULL,  "FT8" },
		{ "30M", 10136000ULL, "FT8" },
		{ "20M", 14074000ULL, "FT8" },
		{ "17M", 18100000ULL, "FT8" },
		{ "15M", 21074000ULL, "FT8" },
		{ "12M", 24915000ULL, "FT8" },
		{ "10M", 28074000ULL, "FT8" },
	};
	for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); i++) {
		if (!strcasecmp(band, bands[i].name)) {
			radio_core_set_freq(bands[i].freq);
			return 0;
		}
	}
	return -1;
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
	send_sdr_int("r1:volume=%lld", vol);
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

int radio_core_set_notch(bool on, int notch_hz)
{
	if (notch_hz < 200) notch_hz = 200;
	if (notch_hz > 4000) notch_hz = 4000;
	notch_enabled = on ? 1 : 0;
	notch_freq = (double)notch_hz;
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
	pthread_mutex_lock(&g_mu);
	g_state.wpm = wpm;
	g_state.state_version++;
	pthread_mutex_unlock(&g_mu);
	return 0;
}

int radio_core_set_pitch(int pitch_hz)
{
	if (pitch_hz < 200) pitch_hz = 200;
	if (pitch_hz > 3000) pitch_hz = 3000;
	send_sdr_int("rx_pitch=%lld", pitch_hz);
	pthread_mutex_lock(&g_mu);
	g_state.pitch_hz = pitch_hz;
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

/* --- Watchdog-guarded TX lifecycle --- */
int radio_core_tx_acquire(ptt_source_t src, const char *owner_id, uint32_t req_ttl_ms,
                          bool is_tune, char *out_lease, size_t lease_sz, uint32_t *out_ttl)
{
	if (ptt_wd_acquire(&g_watchdog, src, owner_id, req_ttl_ms, is_tune,
	                   out_lease, lease_sz, out_ttl) != 0)
		return -1;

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

	g_mock_hw = opts ? opts->mock_hw : true;
	g_sim_rf = opts ? opts->sim_rf : false;
	if (opts && opts->passkey && opts->passkey[0])
		snprintf(g_passkey, sizeof(g_passkey), "%s", opts->passkey);
	if (opts && opts->db_path && opts->db_path[0])
		snprintf(g_db_path, sizeof(g_db_path), "%s", opts->db_path);

	uint32_t wd_ms = (opts && opts->watchdog_ms > 0) ? opts->watchdog_ms : PTT_WD_DEFAULT_TTL_MS;
	ptt_wd_init(&g_watchdog, wd_ms);

	/* Initialize field defaults */
	pthread_mutex_lock(&g_mu);
	set_field_pair_locked("r1:freq", "FREQ", "14074000");
	set_field_pair_locked("r1:mode", "MODE", "FT8");
	set_field_pair_locked("r1:low", "LOW", "200");
	set_field_pair_locked("r1:high", "HIGH", "3000");
	set_field_pair_locked("r1:gain", "IF", "60");
	set_field_pair_locked("r1:volume", "AUDIO", "60");
	set_field_pair_locked("r1:agc", "AGC", "SLOW");
	set_field_pair_locked("tx_power", "DRIVE", "40");
	set_field_pair_locked("tx_gain", "MIC", "30");
	set_field_pair_locked("rx_pitch", "PITCH", "700");
	set_field_pair_locked("#tx_pitch", "TX_PITCH", "1500");
	set_field_pair_locked("#ftx_rx_pitch", "FTX_RX_PITCH", "1500");
	set_field_pair_locked("#mycallsign", "MYCALLSIGN", "N0CALL");
	set_field_pair_locked("#mygrid", "MYGRID", "DN70");
	set_field_pair_locked("#contact_callsign", "CALL", "");
	set_field_pair_locked("#rst_sent", "SENT", "");
	set_field_pair_locked("#rst_received", "RECV", "");
	set_field_pair_locked("#exchange_received", "EXCH", "");
	set_field_pair_locked("#exchange_sent", "NR", "");
	set_field_pair_locked("#ftx_auto", "FTX_AUTO", "ANS");
	set_field_pair_locked("#ftx_tx1st", "FTX_TX1ST", "ON");
	set_field_pair_locked("#ftx_repeat", "FTX_REPEAT", "3");
	set_field_pair_locked("#ftx_cq", "FTX_CQ", "CQ");
	set_field_pair_locked("#ftx_queue_max", "FTX_QUEUE_MAX", "8");
	set_field_pair_locked("#ftx_queue_full", "FTX_QUEUE_FULL", "REJECT");
	set_field_pair_locked("#ftx_click_behavior", "FTX_CLICK_BEHAVIOR", "ENQUEUE");
	set_field_pair_locked("#recent_qso_age", "RECENT_QSO_AGE", "24");
	set_field_pair_locked("#xota", "xOTA", "OFF");
	set_field_pair_locked("#location", "LOCATION", "");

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
	g_state.wpm = 18;
	g_state.pitch_hz = 700;
	g_state.tx_pitch_hz = 1500;
	g_state.rx_pitch_hz = 1500;
	snprintf(g_state.tx_source, sizeof(g_state.tx_source), "none");
	snprintf(g_state.mycall, sizeof(g_state.mycall), "N0CALL");
	snprintf(g_state.mygrid, sizeof(g_state.mygrid), "DN70");
	snprintf(g_state.ftx_auto, sizeof(g_state.ftx_auto), "ANS");
	snprintf(g_state.ftx_tx1st, sizeof(g_state.ftx_tx1st), "ON");
	g_state.watchdog_ms = ptt_wd_get_default_ttl(&g_watchdog);
	g_state.state_version = 1;

	g_meters.s_units = 5;
	g_meters.s_dbm = -97.0;
	g_meters.vswr = 1.0;
	g_meters.alc = 1.0;
	g_meters.volts = 13.6;
	g_meters.amps = 0.78;
	g_meters.voip_dbfs = -60.0;
	pthread_mutex_unlock(&g_mu);

	/* Initialize real sBitx DSP + native panadapter FFT */
	setup();
	panadapter_init(PANADAPTER_FFT_MIN_HISTORY_SAMPLES);

	/* Apply initial radio parameters through sdr_request() */
	radio_core_set_mode("FT8");
	radio_core_set_freq(14074000ULL);
	radio_core_set_bw(200, 3000);
	radio_core_set_if_gain(60);
	radio_core_set_af_gain(60);
	radio_core_set_agc("SLOW");
	radio_core_set_drive(40);
	radio_core_set_mic_gain(30);

	logbook_open();

	write_console(STYLE_LOG, "sbitxd headless daemon initialized (" VER_STR ")");

	g_running = true;
	if (g_sim_rf) {
		if (pthread_create(&g_sim_thread, NULL, sim_rf_thread_fn, NULL) == 0)
			g_sim_thread_started = true;
	}
	return 0;
}

void radio_core_shutdown(void)
{
	radio_core_tx_force_off("daemon_shutdown", NULL);
	g_running = false;
	if (g_sim_thread_started) {
		pthread_join(g_sim_thread, NULL);
		g_sim_thread_started = false;
	}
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
	if (!g_sim_rf && rx_list && !g_state.tx) {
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
