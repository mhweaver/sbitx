#include "qmx_cat.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

char qmx_mode_to_cat_code(const char *mode)
{
	if (!mode) return '3';
	if (!strcasecmp(mode, "LSB")) return '1';
	if (!strcasecmp(mode, "USB")) return '2';
	if (!strcasecmp(mode, "CW"))  return '3';
	if (!strcasecmp(mode, "CWR")) return '7';
	if (!strcasecmp(mode, "FT8") || !strcasecmp(mode, "FT4") || !strcasecmp(mode, "DIGI")) return '6';
	return '3';
}

const char *qmx_cat_code_to_mode(char code)
{
	switch (code) {
	case '1': return "LSB";
	case '2': return "USB";
	case '3': return "CW";
	case '6': return "DIGI";
	case '7': return "CWR";
	case '9': return "DIGI";
	default:  return "CW";
	}
}

static const char *freq_to_band_qmx(uint64_t f)
{
	if (f < 2500000ULL) return "160M";
	if (f < 4500000ULL) return "80M";
	if (f < 6000000ULL) return "60M";
	if (f < 8500000ULL) return "40M";
	if (f < 12000000ULL) return "30M";
	if (f < 16000000ULL) return "20M";
	if (f < 19500000ULL) return "17M";
	if (f < 23000000ULL) return "15M";
	if (f < 26500000ULL) return "12M";
	return "10M";
}

void qmx_cat_init(qmx_cat_t *c, qmx_serial_write_fn write_fn, qmx_serial_read_fn read_fn, void *io_ctx)
{
	memset(c, 0, sizeof(*c));
	c->write = write_fn;
	c->read = read_fn;
	c->io_ctx = io_ctx;
	c->poll_interval_ms = 200;

	c->state.vfo_active = 'A';
	c->state.vfo_a_hz = 7030000ULL;
	c->state.vfo_b_hz = 14060000ULL;
	c->state.freq_hz = 7030000ULL;
	snprintf(c->state.mode, sizeof(c->state.mode), "CW");
	snprintf(c->state.vfo_a_mode, sizeof(c->state.vfo_a_mode), "CW");
	snprintf(c->state.vfo_b_mode, sizeof(c->state.vfo_b_mode), "CW");
	snprintf(c->state.band, sizeof(c->state.band), "40M");
	c->state.step_hz = 100;
	c->state.bw_low_hz = 400;
	c->state.bw_high_hz = 900;
	c->state.af_gain = 50;
	c->state.rf_gain_db = 63;
	c->state.pwr_w = 5;
	c->state.wpm = 18;
	c->state.pitch_hz = 700;
	snprintf(c->state.agc, sizeof(c->state.agc), "FAST");
	snprintf(c->state.tx_source, sizeof(c->state.tx_source), "none");
	snprintf(c->state.mfk_target, sizeof(c->state.mfk_target), "AF");
	c->state.watchdog_ms = 5000;
	c->state.state_version = 1;
}

/* Sanitizes outbound CAT command: strips any '\r'/'\n' so QMX NEVER enters terminal mode */
int qmx_cat_send_raw(qmx_cat_t *c, const char *cmd)
{
	if (!c || !c->write || !cmd || !cmd[0]) return -1;
	char buf[256];
	size_t n = 0;
	for (size_t i = 0; cmd[i] && n + 2 < sizeof(buf); i++) {
		unsigned char ch = (unsigned char)cmd[i];
		if (ch == '\r' || ch == '\n') continue; /* HARD SAFETY: prevent QMX terminal mode */
		buf[n++] = (char)ch;
	}
	if (n == 0) return -1;
	if (buf[n - 1] != ';') buf[n++] = ';';
	return c->write(c->io_ctx, (const uint8_t *)buf, n);
}

static void qmx_handle_response(qmx_cat_t *c, const char *msg, uint64_t now_ms)
{
	size_t len = strlen(msg);
	if (len == 0) return;
	c->last_rx_ms = now_ms;
	c->connected = true;
	snprintf(c->last_reply, sizeof(c->last_reply), "%s", msg);

	if (len == 1 && msg[0] == '?') {
		c->error_count++;
		return;
	}

	if (!strncmp(msg, "FA", 2) && len >= 13) {
		uint64_t hz = strtoull(msg + 2, NULL, 10);
		if (hz > 0) {
			c->state.vfo_a_hz = hz;
			if (c->state.vfo_active == 'A') {
				c->state.freq_hz = hz;
				snprintf(c->state.band, sizeof(c->state.band), "%s", freq_to_band_qmx(hz));
			}
			c->state.state_version++;
		}
	} else if (!strncmp(msg, "FB", 2) && len >= 13) {
		uint64_t hz = strtoull(msg + 2, NULL, 10);
		if (hz > 0) {
			c->state.vfo_b_hz = hz;
			if (c->state.vfo_active == 'B') {
				c->state.freq_hz = hz;
				snprintf(c->state.band, sizeof(c->state.band), "%s", freq_to_band_qmx(hz));
			}
			c->state.state_version++;
		}
	} else if (!strncmp(msg, "MD", 2) && len >= 3) {
		const char *m = qmx_cat_code_to_mode(msg[2]);
		snprintf(c->state.mode, sizeof(c->state.mode), "%s", m);
		if (c->state.vfo_active == 'A') snprintf(c->state.vfo_a_mode, sizeof(c->state.vfo_a_mode), "%s", m);
		else snprintf(c->state.vfo_b_mode, sizeof(c->state.vfo_b_mode), "%s", m);
		c->state.state_version++;
	} else if (!strncmp(msg, "AG", 2) && len >= 5) {
		/* QMX returns AG0nnn (0.25 dB steps; map 0..200 -> 0..100%) */
		int raw = atoi(msg + 3);
		int pct = raw / 2;
		if (pct < 0) pct = 0;
		if (pct > 100) pct = 100;
		c->state.af_gain = pct;
		c->state.state_version++;
	} else if (!strncmp(msg, "RG", 2) && len >= 5) {
		int db = atoi(msg + 2);
		if (db < 0) db = 0;
		if (db > 80) db = 80;
		c->state.rf_gain_db = db;
		c->state.state_version++;
	} else if (!strncmp(msg, "SM", 2) && len >= 6) {
		/* QMX SM0xxxx returns dB or S-meter reading (0..120 -> S0..S9+40) */
		int raw = atoi(msg + 3);
		if (raw < 0) raw = 0;
		float dbm = -127.0f + (float)raw;
		if (dbm > -33.0f) dbm = -33.0f;
		float su = (dbm + 127.0f) / 6.0f;
		c->meter.s_dbm = dbm;
		if (su <= 9.0f) {
			c->meter.s_units = su;
			c->meter.s_over_db = 0.0f;
		} else {
			c->meter.s_units = 9.0f;
			c->meter.s_over_db = dbm + 73.0f;
			if (c->meter.s_over_db > 40.0f) c->meter.s_over_db = 40.0f;
		}
	} else if (!strncmp(msg, "TQ", 2) && len >= 3) {
		bool tx = (msg[2] == '1');
		c->state.tx = tx;
		c->meter.tx = tx;
		snprintf(c->state.tx_source, sizeof(c->state.tx_source), "%s", tx ? "cat" : "none");
		c->state.state_version++;
	} else if (!strncmp(msg, "SP", 2) && len >= 3) {
		c->state.split = (msg[2] == '1');
		c->state.state_version++;
	} else if (!strncmp(msg, "FR", 2) && len >= 3) {
		c->state.vfo_active = (msg[2] == '1') ? 'B' : 'A';
		c->state.freq_hz = (c->state.vfo_active == 'B') ? c->state.vfo_b_hz : c->state.vfo_a_hz;
		c->state.state_version++;
	} else if (!strncmp(msg, "KS", 2) && len >= 5) {
		int wpm = atoi(msg + 2);
		if (wpm >= 5 && wpm <= 50) c->state.wpm = wpm;
		c->state.state_version++;
	} else if (!strncmp(msg, "Q9", 2) && len >= 3) {
		c->iq_enabled = (msg[2] == '1');
		c->state.iq_mode = c->iq_enabled;
		c->state.state_version++;
	} else if (!strncmp(msg, "QB", 2) && len >= 3) {
		c->watchdog_armed = (msg[2] == '1');
	} else if (!strncmp(msg, "ID", 2) && len >= 3) {
		snprintf(c->id_str, sizeof(c->id_str), "%s", msg + 2);
	} else if (!strncmp(msg, "IF", 2) && len >= 36) {
		/* TS-480 38-char composite IF response:
		 * IF + 11-digit freq[2..12] + 5 spaces + 5-digit RIT[18..22] + rit_on[23] + xit[24]
		 * + mem[25..27] + tx[28] + mode[29] + vfo[30] + scan[31] + split[32] */
		char fbuf[12];
		memcpy(fbuf, msg + 2, 11);
		fbuf[11] = '\0';
		uint64_t hz = strtoull(fbuf, NULL, 10);
		if (hz > 0) {
			c->state.freq_hz = hz;
			c->state.vfo_a_hz = hz;
			snprintf(c->state.band, sizeof(c->state.band), "%s", freq_to_band_qmx(hz));
		}
		if (msg[18] == '+' || msg[18] == '-') {
			char rbuf[6];
			memcpy(rbuf, msg + 18, 5);
			rbuf[5] = '\0';
			c->state.rit_hz = atoi(rbuf);
		}
		c->state.rit_on = (msg[23] == '1');
		c->state.tx = (msg[28] == '1');
		c->meter.tx = c->state.tx;
		snprintf(c->state.mode, sizeof(c->state.mode), "%s", qmx_cat_code_to_mode(msg[29]));
		c->state.vfo_active = (msg[30] == '1') ? 'B' : 'A';
		c->state.split = (msg[32] == '1');
		c->state.state_version++;
	}
}

void qmx_cat_feed_bytes(qmx_cat_t *c, const uint8_t *data, size_t len, uint64_t now_ms)
{
	if (!c || !data) return;
	for (size_t i = 0; i < len; i++) {
		char ch = (char)data[i];
		if (ch == '\r' || ch == '\n') continue;
		if (ch == ';') {
			c->rx_buf[c->rx_len] = '\0';
			if (c->rx_len > 0) qmx_handle_response(c, c->rx_buf, now_ms);
			c->rx_len = 0;
		} else if (c->rx_len + 1 < sizeof(c->rx_buf)) {
			c->rx_buf[c->rx_len++] = ch;
		} else {
			/* Overflow guard: drop partial garbage frame cleanly */
			c->rx_len = 0;
			c->error_count++;
		}
	}
}

int qmx_cat_connect_init(qmx_cat_t *c, bool enable_iq, uint64_t now_ms)
{
	/* Arm QMX built-in hardware CAT TX timeout watchdog (QB1;) and query ID */
	qmx_cat_send_raw(c, "QB1;");
	c->watchdog_armed = true;
	qmx_cat_send_raw(c, "ID;");
	if (enable_iq) {
		qmx_cat_send_raw(c, "Q91;");
		c->iq_enabled = true;
		c->state.iq_mode = true;
	}
	c->last_poll_ms = 0;
	c->last_hb_ms = now_ms;
	return qmx_cat_poll(c, now_ms);
}

int qmx_cat_poll(qmx_cat_t *c, uint64_t now_ms)
{
	if (!c) return -1;

	/* Drain any pending serial bytes */
	if (c->read) {
		uint8_t tmp[256];
		for (int iter = 0; iter < 4; iter++) {
			int n = c->read(c->io_ctx, tmp, sizeof(tmp));
			if (n <= 0) break;
			qmx_cat_feed_bytes(c, tmp, (size_t)n, now_ms);
		}
	}

	/* Host-side monotonic TX dead-man watchdog (defense in depth alongside QB1;) */
	if (c->state.tx && c->state.watchdog_ms > 0 && now_ms - c->last_hb_ms > c->state.watchdog_ms) {
		qmx_cat_send_raw(c, "TQ0;RX;");
		c->state.tx = false;
		c->meter.tx = false;
		snprintf(c->state.tx_source, sizeof(c->state.tx_source), "none");
		snprintf(c->last_reply, sizeof(c->last_reply), "CAT WATCHDOG TRIP");
		c->state.state_version++;
	}

	if (c->last_poll_ms == 0 || now_ms - c->last_poll_ms >= c->poll_interval_ms) {
		c->last_poll_ms = now_ms;
		qmx_cat_send_raw(c, "FA;FB;MD;SM0;TQ;AG;RG;KS;");
	}
	return 0;
}

int qmx_cat_set_freq(qmx_cat_t *c, uint64_t freq_hz)
{
	char cmd[32];
	snprintf(cmd, sizeof(cmd), "FA%011llu;", (unsigned long long)freq_hz);
	c->state.vfo_a_hz = freq_hz;
	if (c->state.vfo_active == 'A') {
		c->state.freq_hz = freq_hz;
		snprintf(c->state.band, sizeof(c->state.band), "%s", freq_to_band_qmx(freq_hz));
	}
	c->state.state_version++;
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_set_vfo_b(qmx_cat_t *c, uint64_t freq_hz)
{
	char cmd[32];
	snprintf(cmd, sizeof(cmd), "FB%011llu;", (unsigned long long)freq_hz);
	c->state.vfo_b_hz = freq_hz;
	if (c->state.vfo_active == 'B') {
		c->state.freq_hz = freq_hz;
		snprintf(c->state.band, sizeof(c->state.band), "%s", freq_to_band_qmx(freq_hz));
	}
	c->state.state_version++;
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_set_mode(qmx_cat_t *c, const char *mode)
{
	char code = qmx_mode_to_cat_code(mode);
	char cmd[16];
	snprintf(cmd, sizeof(cmd), "MD%c;", code);
	snprintf(c->state.mode, sizeof(c->state.mode), "%s", qmx_cat_code_to_mode(code));
	c->state.state_version++;
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_set_vfo_active(qmx_cat_t *c, char vfo)
{
	char cmd[16];
	bool is_b = (vfo == 'B' || vfo == 'b');
	snprintf(cmd, sizeof(cmd), "FR%c;FT%c;", is_b ? '1' : '0', is_b ? '1' : '0');
	c->state.vfo_active = is_b ? 'B' : 'A';
	c->state.freq_hz = is_b ? c->state.vfo_b_hz : c->state.vfo_a_hz;
	snprintf(c->state.band, sizeof(c->state.band), "%s", freq_to_band_qmx(c->state.freq_hz));
	c->state.state_version++;
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_set_split(qmx_cat_t *c, bool on)
{
	c->state.split = on;
	c->state.state_version++;
	return qmx_cat_send_raw(c, on ? "SP1;" : "SP0;");
}

int qmx_cat_set_af_gain(qmx_cat_t *c, int32_t pct)
{
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	int raw = pct * 2; /* Map 0..100% -> 0..200 (0..50 dB in 0.25 dB steps) */
	char cmd[16];
	snprintf(cmd, sizeof(cmd), "AG0%03d;", raw);
	c->state.af_gain = pct;
	c->state.state_version++;
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_set_rf_gain(qmx_cat_t *c, int32_t db)
{
	if (db < 0) db = 0;
	if (db > 80) db = 80;
	char cmd[16];
	snprintf(cmd, sizeof(cmd), "RG%03d;", db);
	c->state.rf_gain_db = db;
	c->state.state_version++;
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_set_rit(qmx_cat_t *c, bool on, int32_t rit_hz)
{
	if (rit_hz < -5000) rit_hz = -5000;
	if (rit_hz > 5000) rit_hz = 5000;
	c->state.rit_on = on;
	c->state.rit_hz = rit_hz;
	c->state.state_version++;
	char cmd[32];
	if (!on) {
		snprintf(cmd, sizeof(cmd), "RT0;RC;");
	} else if (rit_hz >= 0) {
		snprintf(cmd, sizeof(cmd), "RT1;RU%04d;", rit_hz);
	} else {
		snprintf(cmd, sizeof(cmd), "RT1;RD%04d;", -rit_hz);
	}
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_set_wpm(qmx_cat_t *c, int32_t wpm)
{
	if (wpm < 5) wpm = 5;
	if (wpm > 50) wpm = 50;
	char cmd[16];
	snprintf(cmd, sizeof(cmd), "KS%03d;", wpm);
	c->state.wpm = wpm;
	c->state.state_version++;
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_send_cw(qmx_cat_t *c, const char *text)
{
	if (!text || !text[0]) return -1;
	char cmd[64];
	size_t n = 0;
	cmd[n++] = 'K';
	cmd[n++] = 'Y';
	cmd[n++] = ' ';
	for (size_t i = 0; text[i] && n + 2 < sizeof(cmd) && i < 24; i++) {
		unsigned char ch = (unsigned char)text[i];
		/* Strip CR/LF and ';' so QMX never splits command or enters terminal mode */
		if (ch == '\r' || ch == '\n' || ch == ';') continue;
		cmd[n++] = (char)toupper(ch);
	}
	cmd[n++] = ';';
	cmd[n] = '\0';
	return qmx_cat_send_raw(c, cmd);
}

int qmx_cat_set_tx(qmx_cat_t *c, bool tx_on, uint64_t now_ms)
{
	c->state.tx = tx_on;
	c->meter.tx = tx_on;
	c->last_hb_ms = now_ms;
	snprintf(c->state.tx_source, sizeof(c->state.tx_source), "%s", tx_on ? "cat" : "none");
	c->state.state_version++;
	return qmx_cat_send_raw(c, tx_on ? "TQ1;" : "TQ0;RX;");
}

void qmx_cat_heartbeat(qmx_cat_t *c, uint64_t now_ms)
{
	if (c) c->last_hb_ms = now_ms;
}

int qmx_cat_set_iq_mode(qmx_cat_t *c, bool on)
{
	c->iq_enabled = on;
	c->state.iq_mode = on;
	c->state.state_version++;
	return qmx_cat_send_raw(c, on ? "Q91;" : "Q90;");
}
