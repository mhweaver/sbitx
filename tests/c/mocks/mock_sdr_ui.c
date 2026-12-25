#include "mock_sdr_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ftx_rules.h"
#include "logbook.h"
#include "sdr.h"
#include "udp_broadcast.h"

#define MOCK_MAX_FIELDS 96

typedef struct {
	char cmd[48];
	char label[48];
	char value[160];
} mock_field_t;

typedef struct {
	uint32_t row;
	char text[256];
	int len;
	text_span_semantic spans[MAX_CONSOLE_LINE_STYLES];
} mock_console_line_t;

static mock_field_t g_fields[MOCK_MAX_FIELDS];
static int g_field_count = 0;

static mock_console_line_t g_console[MOCK_MAX_CONSOLE];
static int g_console_count = 0;
static uint32_t g_next_row = 1;

static mock_qso_record_t g_qsos[MOCK_MAX_QSOS];
static int g_qso_count = 0;

static int g_tx_on_calls = 0;
static int g_tx_off_calls = 0;
static int g_call_wipe_calls = 0;
static int g_enter_qso_calls = 0;
static int g_in_tx = 0;
static int g_ftx_priority = 10;
static time_t g_time_now = 1735084800; /* 2024-12-25 00:00:00 UTC */

static mock_field_t *find_by_label(const char *label)
{
	if (!label)
		return NULL;
	for (int i = 0; i < g_field_count; i++) {
		if (!strcasecmp(g_fields[i].label, label))
			return &g_fields[i];
	}
	return NULL;
}

static mock_field_t *find_by_cmd(const char *cmd)
{
	if (!cmd)
		return NULL;
	for (int i = 0; i < g_field_count; i++) {
		if (!strcasecmp(g_fields[i].cmd, cmd))
			return &g_fields[i];
	}
	return NULL;
}

void mock_ui_set_field_pair(const char *cmd, const char *label, const char *value)
{
	mock_field_t *f = find_by_label(label);
	if (!f)
		f = find_by_cmd(cmd);
	if (!f) {
		if (g_field_count >= MOCK_MAX_FIELDS)
			return;
		f = &g_fields[g_field_count++];
		memset(f, 0, sizeof(*f));
	}
	if (cmd)
		snprintf(f->cmd, sizeof(f->cmd), "%s", cmd);
	if (label)
		snprintf(f->label, sizeof(f->label), "%s", label);
	snprintf(f->value, sizeof(f->value), "%s", value ? value : "");
}

void mock_ui_reset(void)
{
	g_field_count = 0;
	g_console_count = 0;
	g_next_row = 1;
	g_qso_count = 0;
	g_tx_on_calls = 0;
	g_tx_off_calls = 0;
	g_call_wipe_calls = 0;
	g_enter_qso_calls = 0;
	g_in_tx = 0;
	g_ftx_priority = 10;
	g_time_now = 1735084800;

	/* Standard defaults matching main_controls[] in src/sbitx_gtk.c */
	mock_ui_set_field_pair("r1:freq", "FREQ", "14074000");
	mock_ui_set_field_pair("r1:mode", "MODE", "FT8");
	mock_ui_set_field_pair("r1:low", "LOW", "200");
	mock_ui_set_field_pair("r1:high", "HIGH", "3000");
	mock_ui_set_field_pair("r1:gain", "IF", "60");
	mock_ui_set_field_pair("r1:volume", "AUDIO", "60");
	mock_ui_set_field_pair("r1:agc", "AGC", "SLOW");
	mock_ui_set_field_pair("tx_power", "DRIVE", "40");
	mock_ui_set_field_pair("tx_gain", "MIC", "30");
	mock_ui_set_field_pair("rx_pitch", "PITCH", "1500");
	mock_ui_set_field_pair("#tx_pitch", "TX_PITCH", "1500");
	mock_ui_set_field_pair("#ftx_rx_pitch", "FTX_RX_PITCH", "1500");
	mock_ui_set_field_pair("#mycallsign", "MYCALLSIGN", "K7TEST");
	mock_ui_set_field_pair("#mygrid", "MYGRID", "DN70AA");
	mock_ui_set_field_pair("#contact_callsign", "CALL", "");
	mock_ui_set_field_pair("#rst_sent", "SENT", "");
	mock_ui_set_field_pair("#rst_received", "RECV", "");
	mock_ui_set_field_pair("#exchange_received", "EXCH", "");
	mock_ui_set_field_pair("#exchange_sent", "NR", "");
	mock_ui_set_field_pair("#ftx_auto", "FTX_AUTO", "ANS");
	mock_ui_set_field_pair("#ftx_tx1st", "FTX_TX1ST", "ON");
	mock_ui_set_field_pair("#ftx_repeat", "FTX_REPEAT", "3");
	mock_ui_set_field_pair("#ftx_cq", "FTX_CQ", "CQ");
	mock_ui_set_field_pair("#ftx_queue_max", "FTX_QUEUE_MAX", "8");
	mock_ui_set_field_pair("#ftx_queue_full", "FTX_QUEUE_FULL", "REJECT");
	mock_ui_set_field_pair("#ftx_click_behavior", "FTX_CLICK_BEHAVIOR", "ENQUEUE");
	mock_ui_set_field_pair("#recent_qso_age", "RECENT_QSO_AGE", "24");
	mock_ui_set_field_pair("#xota", "xOTA", "OFF");
	mock_ui_set_field_pair("#location", "LOCATION", "");
}

int mock_ui_tx_on_count(void) { return g_tx_on_calls; }
int mock_ui_tx_off_count(void) { return g_tx_off_calls; }
int mock_ui_call_wipe_count(void) { return g_call_wipe_calls; }
int mock_ui_enter_qso_count(void) { return g_enter_qso_calls; }
int mock_ui_qso_count(void) { return g_qso_count; }

const mock_qso_record_t *mock_ui_qso_at(int index)
{
	if (index < 0 || index >= g_qso_count)
		return NULL;
	return &g_qsos[index];
}

int mock_ui_console_count(void) { return g_console_count; }
const char *mock_ui_console_text(int index)
{
	if (index < 0 || index >= g_console_count)
		return "";
	return g_console[index].text;
}

void mock_ui_set_ftx_priority(int pri) { g_ftx_priority = pri; }
void mock_ui_set_time_sbitx(time_t now) { g_time_now = now; }

/* --- sdr_ui.h implementations --- */
const char *field_str(const char *label)
{
	mock_field_t *f = find_by_label(label);
	if (!f)
		f = find_by_cmd(label);
	return f ? f->value : "";
}

int field_int(char *label)
{
	const char *v = field_str(label);
	return v ? atoi(v) : 0;
}

int field_set(const char *label, const char *new_value)
{
	mock_field_t *f = find_by_label(label);
	if (!f)
		f = find_by_cmd(label);
	if (!f) {
		mock_ui_set_field_pair(label, label, new_value);
		return 0;
	}
	snprintf(f->value, sizeof(f->value), "%s", new_value ? new_value : "");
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
	mock_field_t *f = find_by_cmd(id);
	if (!f)
		f = find_by_label(id);
	if (!f) {
		value[0] = '\0';
		return -1;
	}
	strcpy(value, f->value);
	return 0;
}

int get_field_value_by_label(const char *label, char *value)
{
	mock_field_t *f = find_by_label(label);
	if (!f) {
		value[0] = '\0';
		return -1;
	}
	strcpy(value, f->value);
	return 0;
}

void write_console(sbitx_style style, const char *text)
{
	text_span_semantic s = { .start_row = g_next_row, .start_column = 0,
	                         .length = (uint8_t)(strlen(text) > 255 ? 255 : strlen(text)),
	                         .semantic = (uint8_t)style };
	write_console_semantic(text, &s, 1);
}

uint32_t write_console_semantic(const char *text, const text_span_semantic *sem, int sem_count)
{
	uint32_t row = g_next_row++;
	if (g_console_count < MOCK_MAX_CONSOLE) {
		mock_console_line_t *slot = &g_console[g_console_count++];
		memset(slot, 0, sizeof(*slot));
		slot->row = row;
		snprintf(slot->text, sizeof(slot->text), "%s", text ? text : "");
		slot->len = (int)strlen(slot->text);
		int n = sem_count > MAX_CONSOLE_LINE_STYLES ? MAX_CONSOLE_LINE_STYLES : sem_count;
		for (int i = 0; i < n; i++) {
			slot->spans[i] = sem[i];
			slot->spans[i].start_row = row;
		}
	}
	return row;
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
	if (sem == STYLE_CALLER)
		alt = STYLE_RECENT_CALLER;
	else if (sem == STYLE_GRID)
		alt = STYLE_EXISTING_GRID;

	for (int i = 0; i < MAX_CONSOLE_LINE_STYLES; i++) {
		if (spans[i].length == 0)
			continue;
		if (spans[i].semantic == sem || spans[i].semantic == alt)
			return extract_single_semantic(text, text_len, spans[i], out, outlen);
	}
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

int console_line_by_row(uint32_t row, const char **out_text, int *out_len,
                        const text_span_semantic **out_spans)
{
	for (int i = 0; i < g_console_count; i++) {
		if (g_console[i].row == row) {
			if (out_text) *out_text = g_console[i].text;
			if (out_len) *out_len = g_console[i].len;
			if (out_spans) *out_spans = g_console[i].spans;
			return 0;
		}
	}
	return -1;
}

void call_wipe(void)
{
	g_call_wipe_calls++;
	field_set("CALL", "");
	field_set("SENT", "");
	field_set("RECV", "");
	field_set("EXCH", "");
	field_set("NR", "");
}

void logbook_add(const char *contact_callsign, const char *rst_sent, const char *exchange_sent,
                 const char *rst_recv, const char *exchange_recv, int tx_power, int tx_vswr,
                 const char *xota, const char *xota_loc, const char *comments)
{
	(void)tx_power;
	(void)tx_vswr;
	(void)xota;
	(void)xota_loc;
	(void)comments;
	if (g_qso_count >= MOCK_MAX_QSOS)
		return;
	mock_qso_record_t *q = &g_qsos[g_qso_count++];
	memset(q, 0, sizeof(*q));
	snprintf(q->callsign, sizeof(q->callsign), "%s", contact_callsign ? contact_callsign : "");
	snprintf(q->rst_sent, sizeof(q->rst_sent), "%s", rst_sent ? rst_sent : "");
	snprintf(q->exch_sent, sizeof(q->exch_sent), "%s", exchange_sent ? exchange_sent : "");
	snprintf(q->rst_recv, sizeof(q->rst_recv), "%s", rst_recv ? rst_recv : "");
	snprintf(q->exch_recv, sizeof(q->exch_recv), "%s", exchange_recv ? exchange_recv : "");
	snprintf(q->mode, sizeof(q->mode), "%s", field_str("MODE"));
	double freq_mhz = atof(field_str("FREQ")) / 1e6;
	snprintf(q->freq_khz, sizeof(q->freq_khz), "%.6f", freq_mhz);
	char adif_buf[512];
	snprintf(adif_buf, sizeof(adif_buf),
	         "<CALL:%zu>%s <MODE:%zu>%s <FREQ:%zu>%s <RST_SENT:%zu>%s "
	         "<RST_RCVD:%zu>%s <GRIDSQUARE:%zu>%s <MY_GRIDSQUARE:%zu>%s <EOR>",
	         strlen(q->callsign), q->callsign,
	         strlen(q->mode), q->mode,
	         strlen(q->freq_khz), q->freq_khz,
	         strlen(q->rst_sent), q->rst_sent,
	         strlen(q->rst_recv), q->rst_recv,
	         strlen(q->exch_recv), q->exch_recv,
	         strlen(q->exch_sent), q->exch_sent);
	snprintf(q->adif, sizeof(q->adif), "%s", adif_buf);
}

void enter_qso(void)
{
	g_enter_qso_calls++;
	logbook_add(field_str("CALL"), field_str("SENT"), field_str("NR"),
	            field_str("RECV"), field_str("EXCH"), 0, 10, "", "", "");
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

int is_in_tx(void) { return g_in_tx; }

void tx_on(int trigger)
{
	(void)trigger;
	g_tx_on_calls++;
	g_in_tx = 1;
}

void tx_off(void)
{
	g_tx_off_calls++;
	g_in_tx = 0;
}

void abort_tx(void)
{
	g_in_tx = 0;
}

time_t time_sbitx(void) { return g_time_now; }

/* --- ftx_rules.h stubs (controllable priority for deterministic queue tests) --- */
__attribute__((weak)) int load_ftx_rules(void) { return 0; }
__attribute__((weak)) void clear_ftx_rules(void) {}
__attribute__((weak)) int ftx_rules_count(void) { return 0; }
__attribute__((weak)) int ftx_priority(const char *text, int text_len,
                                       const text_span_semantic *sem, int sem_count,
                                       bool *is_to_me)
{
	(void)text;
	(void)text_len;
	(void)sem;
	(void)sem_count;
	if (is_to_me)
		*is_to_me = false;
	return g_ftx_priority;
}

/* --- udp_broadcast.h stubs --- */
int udp_broadcast_init(void) { return 0; }
void udp_broadcast_close(void) {}
int udp_broadcast_heartbeat(void) { return 0; }
int udp_broadcast_status(uint64_t frequency, const char *mode, const char *dx_call,
                         const char *report, bool tx_enabled, bool transmitting,
                         bool decoding, uint32_t rx_df, uint32_t tx_df,
                         const char *de_call, const char *de_grid, const char *dx_grid)
{
	(void)frequency; (void)mode; (void)dx_call; (void)report; (void)tx_enabled;
	(void)transmitting; (void)decoding; (void)rx_df; (void)tx_df;
	(void)de_call; (void)de_grid; (void)dx_grid;
	return 0;
}
int udp_broadcast_decode(uint32_t time_ms, int32_t snr, double delta_time,
                         uint32_t delta_freq, const char *mode, const char *message,
                         bool low_confidence, bool off_air)
{
	(void)time_ms; (void)snr; (void)delta_time; (void)delta_freq;
	(void)mode; (void)message; (void)low_confidence; (void)off_air;
	return 0;
}
uint32_t udp_timestamp_to_ms(const char *timestamp)
{
	(void)timestamp;
	return 0;
}
int udp_broadcast_status_auto(void) { return 0; }
