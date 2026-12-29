#include "sim_backend.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
	rig_caps_t caps;
	rig_state_t state;
	rig_meter_t meter;
	rig_pan_config_t pan_cfg;
	rig_spectrum_frame_t spec;
	rig_decode_row_t decodes[8];
	int decode_count;
	rig_qso_row_t logs[RIG_MAX_LOGS];
	int log_count;
	int next_log_id;
	char last_cmd_reply[160];

	uint64_t last_poll_ms;
	uint64_t last_spec_ms;
	uint64_t last_hb_ms;
	uint32_t rng;
	double phase;
} sim_ctx_t;

typedef struct {
	uint64_t freq_hz;
	float power_db;
	float width_hz;
	bool cw_key;
} sim_signal_t;

static const sim_signal_t g_sim_signals[] = {
	/* 40M CW & FT8 */
	{ 7025400, -76.0f, 120.0f, true },
	{ 7028200, -68.0f, 110.0f, true },
	{ 7030000, -62.0f, 100.0f, true },   /* QRP CW calling freq */
	{ 7031800, -74.0f, 130.0f, true },
	{ 7036500, -70.0f, 140.0f, false },
	{ 7074400, -70.0f,  90.0f, false },
	{ 7075120, -64.0f,  85.0f, false },
	{ 7075680, -78.0f,  80.0f, false },
	{ 7185000, -65.0f, 2400.0f, false }, /* 40M LSB */
	/* 20M CW, FT8, SSB */
	{ 14023500, -75.0f, 110.0f, true },
	{ 14025000, -63.0f, 120.0f, true },
	{ 14028400, -72.0f, 110.0f, true },
	{ 14060000, -66.0f, 100.0f, true },  /* 20M QRP CW */
	{ 14074450, -66.0f,  85.0f, false },
	{ 14075100, -58.0f,  95.0f, false },
	{ 14075720, -73.0f,  80.0f, false },
	{ 14076210, -69.0f,  85.0f, false },
	{ 14200000, -62.0f, 2600.0f, false },
	/* 80M / 30M / 15M / 10M */
	{ 3574200, -68.0f, 90.0f, false },
	{ 10116000, -70.0f, 110.0f, true },
	{ 21075100, -66.0f, 90.0f, false },
	{ 28075400, -64.0f, 90.0f, false },
};

static uint32_t sim_rand(sim_ctx_t *s)
{
	s->rng = s->rng * 1664525u + 1013904223u;
	return s->rng;
}

static float sim_randf(sim_ctx_t *s)
{
	return (float)(sim_rand(s) & 0xFFFFu) / 65535.0f;
}

static const char *freq_to_band(uint64_t f)
{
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

static uint64_t band_default_freq(const char *band, const char **out_mode)
{
	if (!strcasecmp(band, "80M")) { if (out_mode) *out_mode = "FT8"; return 3573000ULL; }
	if (!strcasecmp(band, "60M")) { if (out_mode) *out_mode = "USB"; return 5357000ULL; }
	if (!strcasecmp(band, "40M")) { if (out_mode) *out_mode = "CW";  return 7030000ULL; }
	if (!strcasecmp(band, "30M")) { if (out_mode) *out_mode = "CW";  return 10116000ULL; }
	if (!strcasecmp(band, "17M")) { if (out_mode) *out_mode = "CW";  return 18086000ULL; }
	if (!strcasecmp(band, "15M")) { if (out_mode) *out_mode = "FT8"; return 21074000ULL; }
	if (!strcasecmp(band, "12M")) { if (out_mode) *out_mode = "FT8"; return 24915000ULL; }
	if (!strcasecmp(band, "10M")) { if (out_mode) *out_mode = "FT8"; return 28074000ULL; }
	if (out_mode) *out_mode = "FT8";
	return 14074000ULL;
}

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

static void sim_synth_spectrum(sim_ctx_t *s, uint64_t now_ms)
{
	bool is_qmx = (s->caps.profile == RIG_PROFILE_QMX);
	int32_t n = is_qmx ? 512 : 512;
	double min_hz = is_qmx ? -36000.0 : -48000.0;
	double max_hz = is_qmx ?  12000.0 :  48000.0;
	double step_hz = (max_hz - min_hz) / (double)(n - 1);

	/* Slight gain impact from RF/IF/ATT */
	float gain_ofs = 0.0f;
	if (is_qmx) {
		gain_ofs = (float)(s->state.rf_gain_db - 63) * 0.25f + (float)s->state.att_db;
	} else {
		gain_ofs = (float)(s->state.if_gain - 60) * 0.25f;
	}

	float floor_db = -109.0f + gain_ofs * 0.4f;
	if (floor_db < -118.0f) floor_db = -118.0f;
	if (floor_db > -88.0f) floor_db = -88.0f;

	double t = (double)now_ms * 0.001;
	float peak_passband_db = floor_db;

	s->spec.count = n;
	s->spec.first_hz = min_hz;
	s->spec.bin_step_hz = step_hz;
	s->spec.fft_bins = 1024;
	s->spec.decimation = is_qmx ? 1 : 2;
	s->spec.valid_min_hz = (int32_t)min_hz;
	s->spec.valid_max_hz = (int32_t)max_hz;
	s->spec.sample_end_ms = now_ms;
	s->spec.is_tx = s->state.tx;
	s->spec.is_cw = (!strcmp(s->state.mode, "CW") || !strcmp(s->state.mode, "CWR"));

	for (int i = 0; i < n; i++) {
		double rel_hz = min_hz + step_hz * i;
		double rf_hz = (double)s->state.freq_hz + rel_hz;
		float db = floor_db + (sim_randf(s) - 0.5f) * 3.2f;

		if (s->state.tx) {
			/* Quiet floor + clean narrow carrier/sideband during TX */
			if (s->state.tune || s->spec.is_cw) {
				double d = rel_hz / 280.0;
				float tx_sig = -48.0f - (float)(d * d * 24.0);
				if (tx_sig > db) db = tx_sig;
			} else {
				if (rel_hz >= 200.0 && rel_hz <= 2900.0) {
					double m = 0.5 + 0.5 * sin(t * 9.0 + rel_hz * 0.015);
					float ssb = -68.0f + (float)(14.0 * m);
					if (ssb > db) db = ssb;
				}
			}
		} else {
			/* Add realistic HF signals with slow QSB and CW keying */
			for (size_t k = 0; k < sizeof(g_sim_signals) / sizeof(g_sim_signals[0]); k++) {
				const sim_signal_t *sig = &g_sim_signals[k];
				double dist = rf_hz - (double)sig->freq_hz;
				if (fabs(dist) > sig->width_hz * 3.5) continue;
				double qsb = 0.7 + 0.3 * sin(t * (0.4 + 0.13 * (double)k) + (double)k);
				double key = 1.0;
				if (sig->cw_key) {
					int slot = (int)((now_ms / 95ULL + k * 7ULL) % 10ULL);
					key = (slot == 1 || slot == 4 || slot == 8) ? 0.12 : 1.0;
				}
				double norm = dist / sig->width_hz;
				double env = exp(-norm * norm * 1.4);
				float sig_db = sig->power_db + gain_ofs + (float)(10.0 * log10(qsb * key * env + 1e-4));
				if (sig_db > db) db = sig_db;
			}
			/* Always place a lively reference beacon inside FT8/CW dial neighborhood if none visible */
			double dial_beacon = rel_hz - (s->spec.is_cw ? 0.0 : 1200.0);
			if (fabs(dial_beacon) < 420.0) {
				double norm = dial_beacon / 95.0;
				double w = 0.65 + 0.35 * sin(t * 2.1);
				float b_db = -67.0f + gain_ofs + (float)(10.0 * log10(w * exp(-norm * norm * 1.2) + 1e-4));
				if (b_db > db) db = b_db;
			}
		}

		/* Clamp to instrument range */
		if (db < -120.0f) db = -120.0f;
		if (db > -35.0f) db = -35.0f;

		/* Smooth EMA against previous frame to match real panadapter feel */
		if (s->last_spec_ms > 0 && s->spec.bins_db[i] < -10.0f) {
			s->spec.bins_db[i] = s->spec.bins_db[i] * 0.55f + db * 0.45f;
		} else {
			s->spec.bins_db[i] = db;
		}

		if (rel_hz >= (double)s->state.bw_low_hz && rel_hz <= (double)s->state.bw_high_hz) {
			if (s->spec.bins_db[i] > peak_passband_db) peak_passband_db = s->spec.bins_db[i];
		}
	}

	/* Update damped S-meter / TX power meter */
	if (s->state.tx) {
		float max_w = is_qmx ? 5.0f : 35.0f;
		float pwr = is_qmx ? (float)s->state.pwr_w : (max_w * (float)s->state.drive / 100.0f);
		if (s->state.tune) pwr *= 0.7f;
		s->meter.tx = true;
		s->meter.fwd_w = pwr;
		s->meter.vswr = 1.25f + 0.18f * (float)fabs(sin(t * 0.5));
		s->meter.alc = 0.25f + 0.2f * (float)sin(t * 4.0);
		s->meter.amps = 0.65f + (pwr / max_w) * (is_qmx ? 0.55f : 4.2f);
		s->meter.volts = is_qmx ? 12.1f : 13.4f;
		s->meter.s_dbm = -73.0f;
		s->meter.s_units = 9.0f;
		s->meter.s_over_db = 0.0f;
	} else {
		float s_dbm = peak_passband_db;
		float s_val = (s_dbm + 127.0f) / 6.0f;
		if (s_val < 0.0f) s_val = 0.0f;
		s->meter.tx = false;
		s->meter.fwd_w = 0.0f;
		s->meter.vswr = 1.0f;
		s->meter.alc = 0.0f;
		s->meter.amps = is_qmx ? 0.09f : 0.72f;
		s->meter.volts = is_qmx ? 12.3f : 13.6f;
		s->meter.s_dbm = s_dbm;
		if (s_val <= 9.0f) {
			s->meter.s_units = s_val;
			s->meter.s_over_db = 0.0f;
		} else {
			s->meter.s_units = 9.0f;
			s->meter.s_over_db = s_dbm + 73.0f;
			if (s->meter.s_over_db > 40.0f) s->meter.s_over_db = 40.0f;
		}
		s->meter.voip_dbfs = -42.0f + (float)(12.0 * sin(t * 2.5));
	}
	s->meter.temp_c = s->state.tx ? 41.5f : 31.2f;
	s->last_spec_ms = now_ms;
}

static void sim_append_log_internal(sim_ctx_t *s, const char *call, const char *rst_s,
                                    const char *rst_r, const char *grid, const char *comments)
{
	if (!call || !call[0]) return;
	if (s->log_count < RIG_MAX_LOGS) {
		memmove(&s->logs[1], &s->logs[0], (size_t)s->log_count * sizeof(rig_qso_row_t));
		s->log_count++;
	} else {
		memmove(&s->logs[1], &s->logs[0], (size_t)(RIG_MAX_LOGS - 1) * sizeof(rig_qso_row_t));
	}
	rig_qso_row_t *r = &s->logs[0];
	memset(r, 0, sizeof(*r));
	r->id = s->next_log_id++;
	snprintf(r->date, sizeof(r->date), "2026-12-28");
	snprintf(r->time_utc, sizeof(r->time_utc), "1545");
	snprintf(r->freq_khz, sizeof(r->freq_khz), "%.1f", (double)s->state.freq_hz / 1000.0);
	snprintf(r->mode, sizeof(r->mode), "%s", s->state.mode);
	snprintf(r->call, sizeof(r->call), "%s", call);
	snprintf(r->rst_sent, sizeof(r->rst_sent), "%s", rst_s && rst_s[0] ? rst_s : "599");
	snprintf(r->rst_rcvd, sizeof(r->rst_rcvd), "%s", rst_r && rst_r[0] ? rst_r : "599");
	snprintf(r->grid, sizeof(r->grid), "%s", grid ? grid : "");
	snprintf(r->comments, sizeof(r->comments), "%s", comments ? comments : "");
}

static void sim_seed_data(sim_ctx_t *s)
{
	static const struct {
		const char *utc;
		int snr;
		int hz;
		const char *call;
		const char *grid;
		const char *txt;
		bool cq;
	} seed_dec[] = {
		{ "154430",  -6, 1120, "K7ABC",  "DN70", "CQ K7ABC DN70",       true  },
		{ "154430", -12, 1485, "W1AW",   "FN31", "CQ POTA W1AW FN31",   true  },
		{ "154430",  -3, 1890, "VE3XYZ", "FN03", "K7ABC VE3XYZ -04",    false },
		{ "154445",  -9,  760, "JA1TEST","PM95", "CQ DX JA1TEST PM95",  true  },
		{ "154445", -14, 2240, "DL4QRP", "JO31", "CQ DL4QRP JO31",      true  },
		{ "154500",  -4,  700, "K6CW",   "CM87", "CQ POTA DE K6CW K",   true  },
	};
	s->decode_count = (int)(sizeof(seed_dec) / sizeof(seed_dec[0]));
	for (int i = 0; i < s->decode_count; i++) {
		rig_decode_row_t *d = &s->decodes[i];
		d->row_id = (uint32_t)(i + 1);
		snprintf(d->utc, sizeof(d->utc), "%s", seed_dec[i].utc);
		d->snr_db = seed_dec[i].snr;
		d->freq_hz = seed_dec[i].hz;
		snprintf(d->call, sizeof(d->call), "%s", seed_dec[i].call);
		snprintf(d->grid, sizeof(d->grid), "%s", seed_dec[i].grid);
		snprintf(d->text, sizeof(d->text), "%s", seed_dec[i].txt);
		d->is_cq = seed_dec[i].cq;
		d->is_tx = false;
	}

	s->next_log_id = 1;
	sim_append_log_internal(s, "W1AW",   "599", "599", "FN31", "40m QRP test");
	sim_append_log_internal(s, "K7POTA", "-05", "-08", "DN70", "US-3141");
	snprintf(s->last_cmd_reply, sizeof(s->last_cmd_reply), "SIM ready (%s)", s->caps.rig_label);
}

static int sim_poll(rig_backend_t *b, uint64_t now_ms)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	s->last_poll_ms = now_ms;
	/* Enforce TX dead-man watchdog */
	if (s->state.tx && s->state.watchdog_ms > 0 && now_ms - s->last_hb_ms > s->state.watchdog_ms) {
		s->state.tx = false;
		s->state.tune = false;
		snprintf(s->state.tx_source, sizeof(s->state.tx_source), "none");
		snprintf(s->last_cmd_reply, sizeof(s->last_cmd_reply), "WATCHDOG TRIP: TX dropped");
		s->state.state_version++;
	}
	if (s->last_spec_ms == 0 || now_ms - s->last_spec_ms >= (uint64_t)(s->pan_cfg.refresh_ms > 0 ? s->pan_cfg.refresh_ms : 50)) {
		sim_synth_spectrum(s, now_ms);
	}
	return 0;
}

static void sim_destroy(rig_backend_t *b)
{
	if (!b) return;
	free(b->ctx);
	free(b);
}

static void sim_get_caps(rig_backend_t *b, rig_caps_t *out) { *out = ((sim_ctx_t *)b->ctx)->caps; }
static void sim_get_state(rig_backend_t *b, rig_state_t *out) { *out = ((sim_ctx_t *)b->ctx)->state; }
static void sim_get_meter(rig_backend_t *b, rig_meter_t *out) { *out = ((sim_ctx_t *)b->ctx)->meter; }

static bool sim_get_spectrum(rig_backend_t *b, rig_spectrum_frame_t *out)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (s->spec.count <= 0) return false;
	*out = s->spec;
	return true;
}

static int sim_set_freq(rig_backend_t *b, uint64_t freq_hz)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (s->state.vfo_lock) return 0;
	if (freq_hz < 1800000ULL) freq_hz = 1800000ULL;
	if (freq_hz > 54000000ULL) freq_hz = 54000000ULL;
	s->state.freq_hz = freq_hz;
	if (s->state.vfo_active == 'A') s->state.vfo_a_hz = freq_hz;
	else s->state.vfo_b_hz = freq_hz;
	snprintf(s->state.band, sizeof(s->state.band), "%s", freq_to_band(freq_hz));
	s->state.state_version++;
	return 0;
}

static int sim_set_mode(rig_backend_t *b, const char *mode)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (!mode || !mode[0]) return -1;
	snprintf(s->state.mode, sizeof(s->state.mode), "%s", mode);
	if (s->state.vfo_active == 'A') snprintf(s->state.vfo_a_mode, sizeof(s->state.vfo_a_mode), "%s", mode);
	else snprintf(s->state.vfo_b_mode, sizeof(s->state.vfo_b_mode), "%s", mode);
	if (!strcmp(mode, "CW") || !strcmp(mode, "CWR")) {
		s->state.bw_low_hz = 400;
		s->state.bw_high_hz = 900;
	} else if (!strcmp(mode, "LSB")) {
		s->state.bw_low_hz = -2900;
		s->state.bw_high_hz = -200;
	} else {
		s->state.bw_low_hz = 200;
		s->state.bw_high_hz = 3000;
	}
	s->state.state_version++;
	return 0;
}

static int sim_set_band(rig_backend_t *b, const char *band)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (s->state.vfo_lock || !band) return 0;
	const char *mode = NULL;
	uint64_t f = band_default_freq(band, &mode);
	sim_set_freq(b, f);
	if (mode) sim_set_mode(b, mode);
	return 0;
}

static int sim_vfo_swap(rig_backend_t *b)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (s->state.vfo_active == 'A') {
		s->state.vfo_active = 'B';
		s->state.freq_hz = s->state.vfo_b_hz;
		snprintf(s->state.mode, sizeof(s->state.mode), "%s", s->state.vfo_b_mode);
	} else {
		s->state.vfo_active = 'A';
		s->state.freq_hz = s->state.vfo_a_hz;
		snprintf(s->state.mode, sizeof(s->state.mode), "%s", s->state.vfo_a_mode);
	}
	snprintf(s->state.band, sizeof(s->state.band), "%s", freq_to_band(s->state.freq_hz));
	s->state.state_version++;
	return 0;
}

static int sim_set_vfo_lock(rig_backend_t *b, bool locked) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.vfo_lock = locked; s->state.state_version++; return 0; }
static int sim_set_step(rig_backend_t *b, int32_t step_hz) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.step_hz = clamp_i32(step_hz, 1, 100000); s->state.state_version++; return 0; }
static int sim_set_bw(rig_backend_t *b, int32_t lo, int32_t hi) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.bw_low_hz = lo; s->state.bw_high_hz = hi; s->state.state_version++; return 0; }
static int sim_set_af_gain(rig_backend_t *b, int32_t pct) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.af_gain = clamp_i32(pct, 0, 100); s->state.state_version++; return 0; }
static int sim_set_mute(rig_backend_t *b, bool mute) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.mute = mute; s->state.state_version++; return 0; }
static int sim_set_if_gain(rig_backend_t *b, int32_t pct) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.if_gain = clamp_i32(pct, 0, 100); s->state.state_version++; return 0; }
static int sim_set_rf_gain(rig_backend_t *b, int32_t db) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.rf_gain_db = clamp_i32(db, 0, 80); s->state.state_version++; return 0; }
static int sim_set_att(rig_backend_t *b, int32_t db) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.att_db = db <= -15 ? -20 : (db <= -5 ? -10 : 0); s->state.state_version++; return 0; }
static int sim_set_agc(rig_backend_t *b, const char *agc) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; if (agc) snprintf(s->state.agc, sizeof(s->state.agc), "%s", agc); s->state.state_version++; return 0; }
static int sim_set_drive(rig_backend_t *b, int32_t pct) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.drive = clamp_i32(pct, 1, 100); s->state.state_version++; return 0; }
static int sim_set_pwr_w(rig_backend_t *b, int32_t w) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.pwr_w = clamp_i32(w, 1, 5); s->state.state_version++; return 0; }
static int sim_set_mic(rig_backend_t *b, int32_t pct) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.mic_gain = clamp_i32(pct, 0, 100); s->state.state_version++; return 0; }
static int sim_set_comp(rig_backend_t *b, int32_t lvl) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.comp = clamp_i32(lvl, 0, 10); s->state.state_version++; return 0; }
static int sim_set_cessb(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.cessb = on; s->state.state_version++; return 0; }
static int sim_set_qsk(rig_backend_t *b, bool full) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.qsk_full = full; s->state.state_version++; return 0; }
static int sim_set_iq_mode(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.iq_mode = on; s->caps.iq_streaming = on; s->state.state_version++; return 0; }
static int sim_set_rit(rig_backend_t *b, bool on, int32_t hz) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.rit_on = on; s->state.rit_hz = clamp_i32(hz, -5000, 5000); s->state.state_version++; return 0; }
static int sim_set_split(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.split = on; s->state.state_version++; return 0; }
static int sim_set_nr(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.nr = on; s->state.state_version++; return 0; }
static int sim_set_nb(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.nb = on; s->state.state_version++; return 0; }
static int sim_set_apf(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.apf = on; s->state.state_version++; return 0; }
static int sim_set_notch(rig_backend_t *b, bool on, int32_t hz) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.notch_on = on; s->state.notch_hz = clamp_i32(hz, 200, 4000); s->state.state_version++; return 0; }
static int sim_set_squelch(rig_backend_t *b, int32_t lvl) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.squelch = clamp_i32(lvl, 0, 20); s->state.state_version++; return 0; }
static int sim_set_wpm(rig_backend_t *b, int32_t wpm) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.wpm = clamp_i32(wpm, 5, 50); s->state.state_version++; return 0; }
static int sim_set_pitch(rig_backend_t *b, int32_t hz) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.pitch_hz = clamp_i32(hz, 300, 1200); s->state.state_version++; return 0; }
static int sim_set_sidetone(rig_backend_t *b, int32_t pct) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.sidetone = clamp_i32(pct, 0, 100); s->state.state_version++; return 0; }
static int sim_set_txmon(rig_backend_t *b, int32_t pct) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.txmon = clamp_i32(pct, 0, 100); s->state.state_version++; return 0; }
static int sim_set_tx_eq(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.tx_eq = on; s->state.state_version++; return 0; }
static int sim_set_rx_eq(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.rx_eq = on; s->state.state_version++; return 0; }
static int sim_set_cw_decode(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.cw_decode = on; s->state.state_version++; return 0; }
static int sim_set_rec(rig_backend_t *b, bool on) { sim_ctx_t *s = (sim_ctx_t *)b->ctx; s->state.rec = on; s->state.state_version++; return 0; }

static int sim_set_station(rig_backend_t *b, const char *call, const char *grid,
                           const char *pota, const char *sota, const char *iota)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (call) snprintf(s->state.mycall, sizeof(s->state.mycall), "%s", call);
	if (grid) snprintf(s->state.mygrid, sizeof(s->state.mygrid), "%s", grid);
	if (pota) snprintf(s->state.pota_ref, sizeof(s->state.pota_ref), "%s", pota);
	if (sota) snprintf(s->state.sota_ref, sizeof(s->state.sota_ref), "%s", sota);
	if (iota) snprintf(s->state.iota_ref, sizeof(s->state.iota_ref), "%s", iota);
	s->state.state_version++;
	return 0;
}

static int sim_set_watchdog_ms(rig_backend_t *b, uint32_t ms)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (ms < 1000) ms = 1000;
	if (ms > 15000) ms = 15000;
	s->state.watchdog_ms = ms;
	s->state.state_version++;
	return 0;
}

static int sim_set_mfk_target(rig_backend_t *b, const char *control_id)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	char norm[24] = "AF";
	if (control_id && control_id[0]) {
		size_t i = 0;
		for (; i < sizeof(norm) - 1 && control_id[i]; i++)
			norm[i] = (char)toupper((unsigned char)control_id[i]);
		norm[i] = '\0';
	}
	snprintf(s->state.mfk_target, sizeof(s->state.mfk_target), "%s", norm);
	s->state.state_version++;
	return 0;
}

static int sim_apply_mfk_delta(rig_backend_t *b, int32_t ticks)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	const char *t = s->state.mfk_target[0] ? s->state.mfk_target : "AF";
	if (!strcmp(t, "IF")) return sim_set_if_gain(b, s->state.if_gain + ticks * 2);
	if (!strcmp(t, "RF_GAIN") || !strcmp(t, "RF")) return sim_set_rf_gain(b, s->state.rf_gain_db + ticks * 2);
	if (!strcmp(t, "DRIVE")) return sim_set_drive(b, s->state.drive + ticks * 2);
	if (!strcmp(t, "PWR")) return sim_set_pwr_w(b, s->state.pwr_w + ticks);
	if (!strcmp(t, "MIC")) return sim_set_mic(b, s->state.mic_gain + ticks * 2);
	if (!strcmp(t, "COMP")) return sim_set_comp(b, s->state.comp + ticks);
	if (!strcmp(t, "RIT")) return sim_set_rit(b, true, s->state.rit_hz + ticks * 10);
	if (!strcmp(t, "WPM")) return sim_set_wpm(b, s->state.wpm + ticks);
	if (!strcmp(t, "PITCH")) return sim_set_pitch(b, s->state.pitch_hz + ticks * 10);
	if (!strcmp(t, "SQ") || !strcmp(t, "SQUELCH")) return sim_set_squelch(b, s->state.squelch + ticks);
	return sim_set_af_gain(b, s->state.af_gain + ticks * 2);
}

static int sim_mfk_press(rig_backend_t *b)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	const char *t = s->state.mfk_target[0] ? s->state.mfk_target : "AF";
	if (!strcmp(t, "AF")) return sim_set_mute(b, !s->state.mute);
	if (!strcmp(t, "RIT")) return sim_set_rit(b, !s->state.rit_on, s->state.rit_hz);
	if (!strcmp(t, "NOTCH")) return sim_set_notch(b, !s->state.notch_on, s->state.notch_hz);
	return sim_set_mfk_target(b, "AF");
}

static int sim_ptt_set(rig_backend_t *b, bool tx_on, bool is_tune)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	s->state.tx = tx_on;
	s->state.tune = tx_on && is_tune;
	snprintf(s->state.tx_source, sizeof(s->state.tx_source), "%s", tx_on ? (is_tune ? "tune" : "ui") : "none");
	if (tx_on) s->last_hb_ms = s->last_poll_ms;
	s->state.state_version++;
	return 0;
}

static int sim_ptt_heartbeat(rig_backend_t *b)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	s->last_hb_ms = s->last_poll_ms;
	return 0;
}

static int sim_tx_abort(rig_backend_t *b)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	s->state.tx = false;
	s->state.tune = false;
	snprintf(s->state.tx_source, sizeof(s->state.tx_source), "none");
	snprintf(s->last_cmd_reply, sizeof(s->last_cmd_reply), "TX ABORTED");
	s->state.state_version++;
	return 0;
}

static int sim_pan_configure(rig_backend_t *b, const rig_pan_config_t *cfg)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (cfg) s->pan_cfg = *cfg;
	return 0;
}

static int sim_cw_send(rig_backend_t *b, const char *text)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	snprintf(s->last_cmd_reply, sizeof(s->last_cmd_reply), "CW TX> %s", text ? text : "");
	return 0;
}

static int sim_digi_send(rig_backend_t *b, const char *text)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (!text) return -1;
	while (*text == ' ' || *text == '\t') text++;
	if (!text[0]) return -1;
	int keep = (s->decode_count < 8) ? s->decode_count : 7;
	if (keep > 0)
		memmove(&s->decodes[1], &s->decodes[0], (size_t)keep * sizeof(rig_decode_row_t));
	if (s->decode_count < 8) s->decode_count++;
	rig_decode_row_t *r = &s->decodes[0];
	memset(r, 0, sizeof(*r));
	r->row_id = (uint32_t)(s->state.state_version + 100);
	snprintf(r->utc, sizeof(r->utc), "NOW");
	r->snr_db = 0;
	r->freq_hz = s->state.pitch_hz > 0 ? s->state.pitch_hz : 1000;
	snprintf(r->call, sizeof(r->call), "%s", s->state.mycall[0] ? s->state.mycall : "TX");
	snprintf(r->grid, sizeof(r->grid), "%s", s->state.mygrid);
	snprintf(r->text, sizeof(r->text), "TX: %s", text);
	r->is_cq = false;
	r->is_tx = true;
	snprintf(s->last_cmd_reply, sizeof(s->last_cmd_reply), "DIGI TX> %s", text);
	s->state.state_version++;
	return 0;
}

static int sim_cmd_exec(rig_backend_t *b, const char *cmd, char *reply, size_t reply_sz)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (!cmd) return -1;
	if (!strncmp(cmd, "freq ", 5)) {
		uint64_t hz = strtoull(cmd + 5, NULL, 10);
		if (hz > 0) sim_set_freq(b, hz);
		snprintf(s->last_cmd_reply, sizeof(s->last_cmd_reply), "FREQ=%llu Hz", (unsigned long long)s->state.freq_hz);
	} else if (!strcasecmp(cmd, "id") || !strcasecmp(cmd, "ID;")) {
		snprintf(s->last_cmd_reply, sizeof(s->last_cmd_reply), "%s (%s)", s->caps.rig_label, s->caps.rig_id);
	} else {
		snprintf(s->last_cmd_reply, sizeof(s->last_cmd_reply), "OK: %s", cmd);
	}
	if (reply && reply_sz > 0)
		snprintf(reply, reply_sz, "%s", s->last_cmd_reply);
	return 0;
}

static int sim_get_decodes(rig_backend_t *b, rig_decode_row_t *out, int max_rows)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	int n = s->decode_count < max_rows ? s->decode_count : max_rows;
	for (int i = 0; i < n; i++) out[i] = s->decodes[i];
	return n;
}

static int sim_get_logs(rig_backend_t *b, rig_qso_row_t *out, int max_rows)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	int n = s->log_count < max_rows ? s->log_count : max_rows;
	for (int i = 0; i < n; i++) out[i] = s->logs[i];
	return n;
}

static int sim_log_add(rig_backend_t *b, const char *call, const char *rst_s,
                       const char *rst_r, const char *grid, const char *comments)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	sim_append_log_internal(s, call, rst_s, rst_r, grid, comments);
	s->state.state_version++;
	return 0;
}

static int sim_log_update(rig_backend_t *b, int32_t id, const char *call, const char *rst_s,
                          const char *rst_r, const char *grid, const char *comments)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	for (int i = 0; i < s->log_count; i++) {
		if (s->logs[i].id == id) {
			if (call)     snprintf(s->logs[i].call,     sizeof(s->logs[i].call),     "%s", call);
			if (rst_s)    snprintf(s->logs[i].rst_sent, sizeof(s->logs[i].rst_sent), "%s", rst_s);
			if (rst_r)    snprintf(s->logs[i].rst_rcvd, sizeof(s->logs[i].rst_rcvd), "%s", rst_r);
			if (grid)     snprintf(s->logs[i].grid,     sizeof(s->logs[i].grid),     "%s", grid);
			if (comments) snprintf(s->logs[i].comments, sizeof(s->logs[i].comments), "%s", comments);
			s->state.state_version++;
			return 0;
		}
	}
	return -1;
}

static int sim_log_delete(rig_backend_t *b, int32_t id)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	for (int i = 0; i < s->log_count; i++) {
		if (s->logs[i].id == id) {
			if (i + 1 < s->log_count) {
				memmove(&s->logs[i], &s->logs[i + 1],
				        (size_t)(s->log_count - i - 1) * sizeof(rig_qso_row_t));
			}
			s->log_count--;
			s->state.state_version++;
			return 0;
		}
	}
	return -1;
}

static int sim_swr_sweep(rig_backend_t *b, uint64_t start_hz, uint64_t stop_hz,
                         int steps, rig_swr_point_t *out, int max_pts)
{
	sim_ctx_t *s = (sim_ctx_t *)b->ctx;
	if (!out || max_pts <= 0 || stop_hz <= start_hz) return 0;
	int n = steps;
	if (n < 7) n = 7;
	if (n > 41) n = 41;
	if (n > max_pts) n = max_pts;
	double bw = (double)(stop_hz - start_hz);
	/* Band-dependent dip offset so different bands show distinct curves */
	double band_skew = 0.0;
	if (start_hz >= 13500000ULL && start_hz < 15000000ULL) band_skew = -0.10;
	else if (start_hz >= 20500000ULL) band_skew = 0.14;
	else if (start_hz < 4500000ULL) band_skew = -0.06;
	double jitter_ctr = (double)(sim_randf(s) - 0.5f) * 0.06;
	double mid = 0.5 * (double)(start_hz + stop_hz) + bw * (band_skew + jitter_ctr);
	double hb = bw * 0.28;
	if (hb < 20000.0) hb = 20000.0;
	for (int i = 0; i < n; i++) {
		double f = (double)start_hz + ((double)i / (double)(n - 1)) * bw;
		double d = (f - mid) / hb;
		float noise = (sim_randf(s) - 0.5f) * 0.08f;
		float swr = 1.12f + (float)(1.65 * d * d) + noise;
		if (swr < 1.02f) swr = 1.02f;
		if (swr > 6.0f) swr = 6.0f;
		out[i].freq_hz = (uint64_t)(f + 0.5);
		out[i].vswr = swr;
		out[i].fwd_w = 5.0f;
	}
	return n;
}

static const rig_backend_ops_t g_sim_ops = {
	.poll = sim_poll,
	.destroy = sim_destroy,
	.get_caps = sim_get_caps,
	.get_state = sim_get_state,
	.get_meter = sim_get_meter,
	.get_spectrum = sim_get_spectrum,
	.set_freq = sim_set_freq,
	.set_mode = sim_set_mode,
	.set_band = sim_set_band,
	.vfo_swap = sim_vfo_swap,
	.set_vfo_lock = sim_set_vfo_lock,
	.set_step = sim_set_step,
	.set_bw = sim_set_bw,
	.set_af_gain = sim_set_af_gain,
	.set_mute = sim_set_mute,
	.set_if_gain = sim_set_if_gain,
	.set_rf_gain = sim_set_rf_gain,
	.set_att = sim_set_att,
	.set_agc = sim_set_agc,
	.set_drive = sim_set_drive,
	.set_pwr_w = sim_set_pwr_w,
	.set_mic_gain = sim_set_mic,
	.set_comp = sim_set_comp,
	.set_cessb = sim_set_cessb,
	.set_qsk = sim_set_qsk,
	.set_iq_mode = sim_set_iq_mode,
	.set_rit = sim_set_rit,
	.set_split = sim_set_split,
	.set_nr = sim_set_nr,
	.set_nb = sim_set_nb,
	.set_apf = sim_set_apf,
	.set_notch = sim_set_notch,
	.set_squelch = sim_set_squelch,
	.set_wpm = sim_set_wpm,
	.set_pitch = sim_set_pitch,
	.set_sidetone = sim_set_sidetone,
	.set_txmon = sim_set_txmon,
	.set_tx_eq = sim_set_tx_eq,
	.set_rx_eq = sim_set_rx_eq,
	.set_cw_decode = sim_set_cw_decode,
	.set_rec = sim_set_rec,
	.set_station = sim_set_station,
	.set_watchdog_ms = sim_set_watchdog_ms,
	.set_mfk_target = sim_set_mfk_target,
	.apply_mfk_delta = sim_apply_mfk_delta,
	.mfk_press = sim_mfk_press,
	.ptt_set = sim_ptt_set,
	.ptt_heartbeat = sim_ptt_heartbeat,
	.tx_abort = sim_tx_abort,
	.pan_configure = sim_pan_configure,
	.cw_send = sim_cw_send,
	.digi_send = sim_digi_send,
	.cmd_exec = sim_cmd_exec,
	.get_decodes = sim_get_decodes,
	.get_logs = sim_get_logs,
	.log_add = sim_log_add,
	.log_update = sim_log_update,
	.log_delete = sim_log_delete,
	.swr_sweep = sim_swr_sweep,
};

rig_backend_t *sim_backend_create(rig_profile_t profile)
{
	rig_backend_t *b = (rig_backend_t *)calloc(1, sizeof(*b));
	sim_ctx_t *s = (sim_ctx_t *)calloc(1, sizeof(*s));
	if (!b || !s) {
		free(b);
		free(s);
		return NULL;
	}
	b->ops = &g_sim_ops;
	b->ctx = s;
	s->rng = 0x51B174u;

	s->caps.profile = profile;
	s->caps.rx_panadapter = true;
	s->caps.tx_panadapter = (profile == RIG_PROFILE_SBITX);
	s->caps.ftx_queue = true;
	s->caps.cat_connected = true;
	s->caps.iq_streaming = true;

	if (profile == RIG_PROFILE_QMX) {
		snprintf(s->caps.rig_id, sizeof(s->caps.rig_id), "qmx+");
		snprintf(s->caps.rig_label, sizeof(s->caps.rig_label), "QMX+ USB (Sim)");
		s->caps.native_span_hz = 48000;
		s->caps.iq_if_offset_hz = 12000;
		s->caps.control_mask = rig_caps_mask_qmx();
		s->state.freq_hz = 7030000ULL;
		s->state.vfo_a_hz = 7030000ULL;
		s->state.vfo_b_hz = 14060000ULL;
		snprintf(s->state.mode, sizeof(s->state.mode), "CW");
		snprintf(s->state.vfo_a_mode, sizeof(s->state.vfo_a_mode), "CW");
		snprintf(s->state.vfo_b_mode, sizeof(s->state.vfo_b_mode), "CW");
		snprintf(s->state.band, sizeof(s->state.band), "40M");
		s->state.bw_low_hz = 400;
		s->state.bw_high_hz = 900;
		s->state.step_hz = 100;
		s->state.rf_gain_db = 63;
		s->state.pwr_w = 5;
		s->state.iq_mode = true;
		s->state.qsk_full = true;
	} else {
		snprintf(s->caps.rig_id, sizeof(s->caps.rig_id), "sbitx");
		snprintf(s->caps.rig_label, sizeof(s->caps.rig_label), "sBitx v5 (Sim)");
		s->caps.native_span_hz = 96000;
		s->caps.iq_if_offset_hz = 0;
		s->caps.control_mask = rig_caps_mask_sbitx();
		s->state.freq_hz = 14074000ULL;
		s->state.vfo_a_hz = 14074000ULL;
		s->state.vfo_b_hz = 7074000ULL;
		snprintf(s->state.mode, sizeof(s->state.mode), "FT8");
		snprintf(s->state.vfo_a_mode, sizeof(s->state.vfo_a_mode), "FT8");
		snprintf(s->state.vfo_b_mode, sizeof(s->state.vfo_b_mode), "CW");
		snprintf(s->state.band, sizeof(s->state.band), "20M");
		s->state.bw_low_hz = 200;
		s->state.bw_high_hz = 3000;
		s->state.step_hz = 100;
		s->state.if_gain = 60;
		s->state.drive = 40;
		s->state.mic_gain = 30;
	}

	s->state.vfo_active = 'A';
	s->state.af_gain = 60;
	snprintf(s->state.agc, sizeof(s->state.agc), "SLOW");
	s->state.wpm = 18;
	s->state.pitch_hz = 700;
	s->state.sidetone = 40;
	s->state.tx_pitch_hz = 1500;
	s->state.notch_hz = 1000;
	s->state.watchdog_ms = 5000;
	snprintf(s->state.tx_source, sizeof(s->state.tx_source), "none");
	snprintf(s->state.mfk_target, sizeof(s->state.mfk_target), "AF");
	snprintf(s->state.mycall, sizeof(s->state.mycall), "N0CALL");
	snprintf(s->state.mygrid, sizeof(s->state.mygrid), "DN70");
	s->state.state_version = 1;

	s->pan_cfg.enabled = true;
	s->pan_cfg.display_span_hz = s->caps.native_span_hz;
	s->pan_cfg.center_hz = 0;
	s->pan_cfg.display_width_px = 640;
	s->pan_cfg.refresh_ms = 50;

	sim_seed_data(s);
	sim_synth_spectrum(s, 1);
	return b;
}
