#include "qmx_cat.h"
#include "qmx_linux_transport.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Stateful QRP Labs QMX firmware emulator with CR/LF terminal-mode trap! */
typedef struct {
	uint64_t fa;
	uint64_t fb;
	char mode;
	int af_raw;
	int rf_db;
	int wpm;
	int tx;
	int split;
	int iq_mode;
	int watchdog_on;
	int rit_on;
	int rit_hz;
	char last_cw[64];
	int crlf_violations;
	int total_cmds;
	int tx_off_count;

	char cmd_buf[128];
	size_t cmd_len;
	uint8_t out_buf[1024];
	size_t out_len;
	size_t out_pos;
} qmx_emu_t;

static void emu_reply(qmx_emu_t *e, const char *s)
{
	size_t n = strlen(s);
	if (e->out_pos == e->out_len) { e->out_pos = 0; e->out_len = 0; }
	if (e->out_len + n < sizeof(e->out_buf)) {
		memcpy(e->out_buf + e->out_len, s, n);
		e->out_len += n;
	}
}

static void emu_exec(qmx_emu_t *e, const char *cmd)
{
	char r[96];
	e->total_cmds++;
	if (!strcmp(cmd, "FA")) {
		snprintf(r, sizeof(r), "FA%011llu;", (unsigned long long)e->fa);
		emu_reply(e, r);
	} else if (!strncmp(cmd, "FA", 2) && strlen(cmd) >= 13) {
		e->fa = strtoull(cmd + 2, NULL, 10);
	} else if (!strcmp(cmd, "FB")) {
		snprintf(r, sizeof(r), "FB%011llu;", (unsigned long long)e->fb);
		emu_reply(e, r);
	} else if (!strncmp(cmd, "FB", 2) && strlen(cmd) >= 13) {
		e->fb = strtoull(cmd + 2, NULL, 10);
	} else if (!strcmp(cmd, "MD")) {
		snprintf(r, sizeof(r), "MD%c;", e->mode);
		emu_reply(e, r);
	} else if (!strncmp(cmd, "MD", 2) && strlen(cmd) == 3) {
		e->mode = cmd[2];
	} else if (!strcmp(cmd, "AG") || !strcmp(cmd, "AG0")) {
		snprintf(r, sizeof(r), "AG0%03d;", e->af_raw);
		emu_reply(e, r);
	} else if (!strncmp(cmd, "AG0", 3)) {
		e->af_raw = atoi(cmd + 3);
	} else if (!strcmp(cmd, "RG")) {
		snprintf(r, sizeof(r), "RG%03d;", e->rf_db);
		emu_reply(e, r);
	} else if (!strncmp(cmd, "RG", 2)) {
		e->rf_db = atoi(cmd + 2);
	} else if (!strcmp(cmd, "SM0")) {
		emu_reply(e, "SM00048;"); /* S8 */
	} else if (!strcmp(cmd, "KS")) {
		snprintf(r, sizeof(r), "KS%03d;", e->wpm);
		emu_reply(e, r);
	} else if (!strncmp(cmd, "KS", 2)) {
		e->wpm = atoi(cmd + 2);
	} else if (!strcmp(cmd, "TQ")) {
		snprintf(r, sizeof(r), "TQ%d;", e->tx);
		emu_reply(e, r);
	} else if (!strcmp(cmd, "TQ1") || !strcmp(cmd, "TX")) {
		e->tx = 1;
	} else if (!strcmp(cmd, "TQ0") || !strcmp(cmd, "RX")) {
		if (e->tx) e->tx_off_count++;
		e->tx = 0;
	} else if (!strcmp(cmd, "SP1")) { e->split = 1; }
	else if (!strcmp(cmd, "SP0")) { e->split = 0; }
	else if (!strcmp(cmd, "RT1")) { e->rit_on = 1; }
	else if (!strcmp(cmd, "RT0")) { e->rit_on = 0; }
	else if (!strcmp(cmd, "RC"))  { e->rit_hz = 0; }
	else if (!strncmp(cmd, "RU", 2)) { e->rit_hz = atoi(cmd + 2); }
	else if (!strncmp(cmd, "RD", 2)) { e->rit_hz = -atoi(cmd + 2); }
	else if (!strcmp(cmd, "Q91")) { e->iq_mode = 1; emu_reply(e, "Q91;"); }
	else if (!strcmp(cmd, "Q90")) { e->iq_mode = 0; emu_reply(e, "Q90;"); }
	else if (!strcmp(cmd, "QB1")) { e->watchdog_on = 1; emu_reply(e, "QB1;"); }
	else if (!strcmp(cmd, "ID"))  { emu_reply(e, "ID020;"); }
	else if (!strncmp(cmd, "KY ", 3)) {
		snprintf(e->last_cw, sizeof(e->last_cw), "%s", cmd + 3);
	} else {
		emu_reply(e, "?;");
	}
}

static void emu_feed(qmx_emu_t *e, const uint8_t *data, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (data[i] == '\r' || data[i] == '\n') {
			e->crlf_violations++;
			continue;
		}
		if (data[i] == ';') {
			e->cmd_buf[e->cmd_len] = '\0';
			if (e->cmd_len > 0) emu_exec(e, e->cmd_buf);
			e->cmd_len = 0;
		} else if (e->cmd_len + 1 < sizeof(e->cmd_buf)) {
			e->cmd_buf[e->cmd_len++] = (char)data[i];
		}
	}
}

static int mock_write(void *ctx, const uint8_t *d, size_t n)
{
	emu_feed((qmx_emu_t *)ctx, d, n);
	return (int)n;
}

static int mock_read_1byte(void *ctx, uint8_t *buf, size_t cap)
{
	qmx_emu_t *e = (qmx_emu_t *)ctx;
	if (e->out_pos >= e->out_len || cap == 0) return 0;
	buf[0] = e->out_buf[e->out_pos++]; /* Deliberately fragmented 1-byte reads! */
	return 1;
}

static void pump_pty(int master_fd, qmx_emu_t *e)
{
	uint8_t buf[256];
	for (int iter = 0; iter < 8; iter++) {
		ssize_t n = read(master_fd, buf, sizeof(buf));
		if (n > 0) emu_feed(e, buf, (size_t)n);
		else break;
	}
	if (e->out_pos < e->out_len) {
		ssize_t w = write(master_fd, e->out_buf + e->out_pos, e->out_len - e->out_pos);
		if (w > 0) e->out_pos += (size_t)w;
	}
}

static void test_mock_cat_protocol(void)
{
	qmx_emu_t emu = { .fa = 7030000, .fb = 14060000, .mode = '3', .af_raw = 110, .rf_db = 63, .wpm = 20 };
	qmx_cat_t cat;
	qmx_cat_init(&cat, mock_write, mock_read_1byte, &emu);
	cat.state.watchdog_ms = 2000;

	qmx_cat_connect_init(&cat, true, 100);
	assert(emu.watchdog_on == 1);
	assert(emu.iq_mode == 1);
	assert(emu.crlf_violations == 0);

	/* Poll until fragmented 1-byte responses complete */
	for (int i = 0; i < 120; i++) qmx_cat_poll(&cat, 100 + (uint64_t)i);
	assert(cat.connected);
	assert(cat.state.freq_hz == 7030000ULL);
	assert(strcmp(cat.state.mode, "CW") == 0);
	assert(cat.state.af_gain == 55);
	assert(cat.state.rf_gain_db == 63);
	assert(cat.state.wpm == 20);
	assert(strcmp(cat.id_str, "020") == 0);
	assert(cat.meter.s_units >= 7.5f && cat.meter.s_units <= 8.5f);

	/* Mutations + CR/LF injection attempt inside CW text */
	qmx_cat_set_freq(&cat, 14074000ULL);
	qmx_cat_set_mode(&cat, "FT8");
	qmx_cat_set_af_gain(&cat, 70);
	qmx_cat_set_rf_gain(&cat, 45);
	qmx_cat_set_wpm(&cat, 24);
	qmx_cat_set_rit(&cat, true, -120);
	qmx_cat_send_cw(&cat, "CQ\r\nDE;W1AW\r");
	assert(emu.fa == 14074000ULL);
	assert(emu.mode == '6');
	assert(emu.af_raw == 140);
	assert(emu.rf_db == 45);
	assert(emu.wpm == 24);
	assert(emu.rit_on == 1 && emu.rit_hz == -120);
	assert(emu.crlf_violations == 0); /* CRITICAL: zero CR/LF ever emitted! */
	assert(strchr(emu.last_cw, '\r') == NULL && strchr(emu.last_cw, '\n') == NULL && strchr(emu.last_cw, ';') == NULL);

	/* TS-480 composite IF parsing */
	const char *if_resp = "IF00007032500     +0050100000300100000;";
	qmx_cat_feed_bytes(&cat, (const uint8_t *)if_resp, strlen(if_resp), 300);
	assert(cat.state.freq_hz == 7032500ULL);
	assert(cat.state.rit_on == true && cat.state.rit_hz == 50);
	assert(cat.state.split == true);

	/* Unknown '?' reply increments error counter cleanly */
	qmx_cat_feed_bytes(&cat, (const uint8_t *)"?;", 2, 310);
	assert(cat.error_count == 1);

	/* Host monotonic TX dead-man watchdog trip */
	qmx_cat_set_tx(&cat, true, 1000);
	assert(emu.tx == 1 && cat.state.tx);
	qmx_cat_heartbeat(&cat, 2500);
	qmx_cat_poll(&cat, 4000); /* 1500ms < 2000ms -> stays TX */
	assert(emu.tx == 1);
	qmx_cat_poll(&cat, 5000); /* 2500ms > 2000ms -> MUST unkey! */
	assert(emu.tx == 0 && !cat.state.tx);
	assert(emu.tx_off_count >= 1);
	assert(emu.crlf_violations == 0);

	printf("  [PASS] mock_cat_protocol (CR/LF trap, 1-byte frag, IF parse, TX watchdog)\n");
}

static void test_real_posix_pty_serial(void)
{
	int master_fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	assert(master_fd >= 0);
	assert(grantpt(master_fd) == 0);
	assert(unlockpt(master_fd) == 0);
	char *slave_name = ptsname(master_fd);
	assert(slave_name != NULL);

	qmx_emu_t emu = { .fa = 10116000, .fb = 7030000, .mode = '3', .af_raw = 80, .rf_db = 50, .wpm = 18 };
	rig_backend_t *be = qmx_linux_backend_open(slave_name, 9600, NULL);
	assert(be != NULL);

	/* Pump bidirectional PTY traffic across kernel tty driver */
	for (int i = 0; i < 40; i++) {
		be->ops->poll(be, (uint64_t)(i * 20 + 1));
		usleep(1000);
		pump_pty(master_fd, &emu);
	}

	rig_state_t st;
	rig_caps_t caps;
	be->ops->get_state(be, &st);
	be->ops->get_caps(be, &caps);
	assert(caps.cat_connected == true);
	assert(st.freq_hz == 10116000ULL);
	assert(strcmp(st.mode, "CW") == 0);
	assert(st.af_gain == 40);
	assert(st.rf_gain_db == 50);
	assert(emu.watchdog_on == 1);
	assert(emu.iq_mode == 1);
	assert(emu.crlf_violations == 0);

	/* Tune & key TX then verify destroy() safely unkeys over real PTY */
	be->ops->set_freq(be, 7030000ULL);
	be->ops->ptt_set(be, true, false);
	usleep(2000);
	pump_pty(master_fd, &emu);
	assert(emu.fa == 7030000ULL);
	assert(emu.tx == 1);

	be->ops->destroy(be);
	usleep(2000);
	pump_pty(master_fd, &emu);
	assert(emu.tx == 0);
	assert(emu.crlf_violations == 0);

	close(master_fd);
	printf("  [PASS] real_posix_pty_serial (raw 8N1 termios, zero CR/LF, safe unkey on destroy)\n");
}

int main(void)
{
	test_mock_cat_protocol();
	test_real_posix_pty_serial();
	printf("QMX CAT suite: 2/2 passed\n");
	return 0;
}
