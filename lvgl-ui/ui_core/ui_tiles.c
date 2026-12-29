#include "ui_tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const OPT_BANDS[] = { "80M", "60M", "40M", "30M", "20M", "17M", "15M", "12M", "10M" };
static const char *const OPT_MODES[] = { "USB", "LSB", "CW", "CWR", "FT8", "FT4", "DIGI", "AM", "FM" };
static const char *const OPT_STEPS[] = { "10", "100", "500", "1000", "10000" };
static const char *const OPT_AGC[]   = { "OFF", "SLOW", "MED", "FAST" };
static const char *const OPT_ONOFF[] = { "OFF", "ON" };
static const char *const OPT_ATT[]   = { "0dB", "-10dB", "-20dB" };
static const char *const OPT_QSK[]   = { "SEMI", "FULL" };

static const ui_tile_def_t g_tiles[] = {
	/* Shared MAIN deck */
	{ "BAND",    "BAND",    UI_TILE_PICKER, UI_DECK_MAIN, RIG_CAP_BAND,      0, 0, 0, "", OPT_BANDS, 9 },
	{ "MODE",    "MODE",    UI_TILE_PICKER, UI_DECK_MAIN, RIG_CAP_MODE,      0, 0, 0, "", OPT_MODES, 9 },
	{ "STEP",    "STEP",    UI_TILE_PICKER, UI_DECK_MAIN, RIG_CAP_STEP,      0, 0, 0, "", OPT_STEPS, 5 },
	{ "PAD",     "FREQ PAD",UI_TILE_ACTION, UI_DECK_MAIN, RIG_CAP_PAD,       0, 0, 0, "", NULL, 0 },
	{ "VFOLK",   "VFO LK",  UI_TILE_CYCLE,  UI_DECK_MAIN, RIG_CAP_VFO_LOCK,  0, 0, 0, "", OPT_ONOFF, 2 },
	{ "BW",      "BW",      UI_TILE_FOCUS,  UI_DECK_MAIN | UI_DECK_DSPCW, RIG_CAP_BW, 100, 5000, 50, "Hz", NULL, 0 },
	{ "AF",      "AF",      UI_TILE_FOCUS,  UI_DECK_MAIN, RIG_CAP_AF,        0, 100, 1, "%", NULL, 0 },
	{ "MUTE",    "MUTE",    UI_TILE_CYCLE,  UI_DECK_MAIN, RIG_CAP_MUTE,      0, 0, 0, "", OPT_ONOFF, 2 },
	{ "AGC",     "AGC",     UI_TILE_PICKER, UI_DECK_MAIN | UI_DECK_DSPCW, RIG_CAP_AGC, 0, 0, 0, "", OPT_AGC, 4 },
	{ "RIT",     "RIT",     UI_TILE_FOCUS,  UI_DECK_MAIN, RIG_CAP_RIT,      -5000, 5000, 10, "Hz", NULL, 0 },
	{ "SPLIT",   "SPLIT",   UI_TILE_CYCLE,  UI_DECK_MAIN, RIG_CAP_SPLIT,     0, 0, 0, "", OPT_ONOFF, 2 },
	{ "A/B",     "VFO A/B", UI_TILE_ACTION, UI_DECK_MAIN, RIG_CAP_AB_SWAP,   0, 0, 0, "", NULL, 0 },
	{ "TX",      "TX",      UI_TILE_ACTION, UI_DECK_MAIN, RIG_CAP_TUNE,      0, 0, 0, "", NULL, 0 },
	{ "TUNE",    "TUNE",    UI_TILE_ACTION, UI_DECK_MAIN, RIG_CAP_TUNE,      0, 0, 0, "", NULL, 0 },
	{ "DASH",    "DASH",    UI_TILE_ACTION, UI_DECK_MAIN, RIG_CAP_PAD,       0, 0, 0, "", NULL, 0 },

	/* sBitx-specific */
	{ "IF",      "IF",      UI_TILE_FOCUS,  UI_DECK_MAIN, RIG_CAP_IF_GAIN,   0, 100, 1, "%", NULL, 0 },
	{ "DRIVE",   "DRIVE",   UI_TILE_FOCUS,  UI_DECK_MAIN, RIG_CAP_DRIVE,     1, 100, 1, "%", NULL, 0 },
	{ "MIC",     "MIC",     UI_TILE_FOCUS,  UI_DECK_MAIN, RIG_CAP_MIC,       0, 100, 1, "%", NULL, 0 },
	{ "COMP",    "COMP",    UI_TILE_FOCUS,  UI_DECK_MAIN | UI_DECK_DSPCW, RIG_CAP_COMP, 0, 10, 1, "", NULL, 0 },
	{ "REC",     "REC",     UI_TILE_CYCLE,  UI_DECK_MAIN, RIG_CAP_REC,       0, 0, 0, "", OPT_ONOFF, 2 },

	/* QMX / QMX+-specific */
	{ "RF_GAIN", "RF GAIN", UI_TILE_FOCUS,  UI_DECK_MAIN, RIG_CAP_RF_GAIN,   0, 80, 1, "dB", NULL, 0 },
	{ "ATT",     "ATT",     UI_TILE_PICKER, UI_DECK_MAIN, RIG_CAP_ATT,       0, 0, 0, "", OPT_ATT, 3 },
	{ "PWR",     "PWR",     UI_TILE_FOCUS,  UI_DECK_MAIN, RIG_CAP_PWR_W,     1, 5, 1, "W", NULL, 0 },
	{ "QSK",     "QSK",     UI_TILE_CYCLE,  UI_DECK_DSPCW, RIG_CAP_QSK,      0, 0, 0, "", OPT_QSK, 2 },
	{ "IQ_MODE", "IQ MODE", UI_TILE_CYCLE,  UI_DECK_MAIN | UI_DECK_DSPCW, RIG_CAP_IQ_MODE, 0, 0, 0, "", OPT_ONOFF, 2 },

	/* Shared + sBitx DSP/CW deck */
	{ "WPM",     "WPM",     UI_TILE_FOCUS,  UI_DECK_DSPCW, RIG_CAP_WPM,      5, 50, 1, "wpm", NULL, 0 },
	{ "PITCH",   "PITCH",   UI_TILE_FOCUS,  UI_DECK_DSPCW, RIG_CAP_PITCH,    300, 1200, 10, "Hz", NULL, 0 },
	{ "NR",      "NR",      UI_TILE_CYCLE,  UI_DECK_DSPCW, RIG_CAP_NR,       0, 0, 0, "", OPT_ONOFF, 2 },
	{ "NB",      "NB",      UI_TILE_CYCLE,  UI_DECK_DSPCW, RIG_CAP_NB,       0, 0, 0, "", OPT_ONOFF, 2 },
	{ "NOTCH",   "NOTCH",   UI_TILE_FOCUS,  UI_DECK_DSPCW, RIG_CAP_NOTCH,    200, 4000, 25, "Hz", NULL, 0 },
	{ "APF",     "APF",     UI_TILE_CYCLE,  UI_DECK_DSPCW, RIG_CAP_APF,      0, 0, 0, "", OPT_ONOFF, 2 },
	{ "CESSB",   "CESSB",   UI_TILE_CYCLE,  UI_DECK_DSPCW, RIG_CAP_CESSB,    0, 0, 0, "", OPT_ONOFF, 2 },
	{ "SQ",      "SQL",     UI_TILE_FOCUS,  UI_DECK_DSPCW, RIG_CAP_SQUELCH,  0, 20, 1, "", NULL, 0 },
	{ "SIDETONE","STONE",   UI_TILE_FOCUS,  UI_DECK_DSPCW, RIG_CAP_SIDETONE, 0, 100, 2, "%", NULL, 0 },
	{ "TXMON",   "TXMON",   UI_TILE_FOCUS,  UI_DECK_DSPCW, RIG_CAP_TXMON,    0, 100, 5, "%", NULL, 0 },
	{ "TXEQ",    "TX EQ",   UI_TILE_CYCLE,  UI_DECK_DSPCW, RIG_CAP_TX_EQ,    0, 0, 0, "", OPT_ONOFF, 2 },
	{ "RXEQ",    "RX EQ",   UI_TILE_CYCLE,  UI_DECK_DSPCW, RIG_CAP_RX_EQ,    0, 0, 0, "", OPT_ONOFF, 2 },
	{ "DECODE",  "CW DEC",  UI_TILE_CYCLE,  UI_DECK_DSPCW, RIG_CAP_CW_DECODE,0, 0, 0, "", OPT_ONOFF, 2 },
};

const ui_tile_def_t *ui_tiles_all(int *out_count)
{
	if (out_count) *out_count = (int)(sizeof(g_tiles) / sizeof(g_tiles[0]));
	return g_tiles;
}

const ui_tile_def_t *ui_tiles_find(const char *id)
{
	if (!id) return NULL;
	int n = 0;
	const ui_tile_def_t *arr = ui_tiles_all(&n);
	for (int i = 0; i < n; i++) {
		if (!strcmp(arr[i].id, id)) return &arr[i];
	}
	return NULL;
}

int ui_tiles_for_deck(uint8_t deck_bit, const rig_caps_t *caps,
                      const ui_tile_def_t **out_arr, int max_out)
{
	int n = 0, out_n = 0;
	const ui_tile_def_t *arr = ui_tiles_all(&n);
	for (int i = 0; i < n && out_n < max_out; i++) {
		if ((arr[i].deck_mask & deck_bit) == 0) continue;
		if (!rig_has_cap(caps, arr[i].cap)) continue;
		out_arr[out_n++] = &arr[i];
	}
	return out_n;
}

int32_t ui_tile_get_scalar(const ui_tile_def_t *t, const rig_state_t *st)
{
	if (!t || !st) return 0;
	if (!strcmp(t->id, "BW"))       return abs(st->bw_high_hz - st->bw_low_hz);
	if (!strcmp(t->id, "AF"))       return st->af_gain;
	if (!strcmp(t->id, "IF"))       return st->if_gain;
	if (!strcmp(t->id, "RF_GAIN"))  return st->rf_gain_db;
	if (!strcmp(t->id, "DRIVE"))    return st->drive;
	if (!strcmp(t->id, "PWR"))      return st->pwr_w;
	if (!strcmp(t->id, "MIC"))      return st->mic_gain;
	if (!strcmp(t->id, "COMP"))     return st->comp;
	if (!strcmp(t->id, "RIT"))      return st->rit_hz;
	if (!strcmp(t->id, "NOTCH"))    return st->notch_hz;
	if (!strcmp(t->id, "SQ"))       return st->squelch;
	if (!strcmp(t->id, "WPM"))      return st->wpm;
	if (!strcmp(t->id, "PITCH"))    return st->pitch_hz;
	if (!strcmp(t->id, "SIDETONE")) return st->sidetone;
	if (!strcmp(t->id, "TXMON"))    return st->txmon;
	return 0;
}

void ui_tile_format_value(const ui_tile_def_t *t, const rig_state_t *st, char *out, size_t out_sz)
{
	if (!t || !st || !out || out_sz == 0) return;
	if (!strcmp(t->id, "BAND"))     snprintf(out, out_sz, "%s", st->band);
	else if (!strcmp(t->id, "MODE"))  snprintf(out, out_sz, "%s", st->mode);
	else if (!strcmp(t->id, "STEP"))  snprintf(out, out_sz, st->step_hz >= 1000 ? "%dk" : "%dHz", st->step_hz >= 1000 ? st->step_hz / 1000 : st->step_hz);
	else if (!strcmp(t->id, "PAD"))   snprintf(out, out_sz, "KEYPAD");
	else if (!strcmp(t->id, "VFOLK")) snprintf(out, out_sz, "%s", st->vfo_lock ? "LOCK" : "OFF");
	else if (!strcmp(t->id, "MUTE"))  snprintf(out, out_sz, "%s", st->mute ? "ON" : "OFF");
	else if (!strcmp(t->id, "AGC"))   snprintf(out, out_sz, "%s", st->agc);
	else if (!strcmp(t->id, "SPLIT")) snprintf(out, out_sz, "%s", st->split ? "ON" : "OFF");
	else if (!strcmp(t->id, "A/B"))   snprintf(out, out_sz, "VFO %c", st->vfo_active);
	else if (!strcmp(t->id, "TX"))    snprintf(out, out_sz, (st->tx && !st->tune) ? "ON AIR" : "RX");
	else if (!strcmp(t->id, "TUNE"))  snprintf(out, out_sz, st->tune ? "TUNING" : "OFF");
	else if (!strcmp(t->id, "DASH"))  snprintf(out, out_sz, "VIEW");
	else if (!strcmp(t->id, "REC"))   snprintf(out, out_sz, "%s", st->rec ? "REC" : "OFF");
	else if (!strcmp(t->id, "ATT"))   snprintf(out, out_sz, "%ddB", st->att_db);
	else if (!strcmp(t->id, "QSK"))   snprintf(out, out_sz, "%s", st->qsk_full ? "FULL" : "SEMI");
	else if (!strcmp(t->id, "IQ_MODE")) snprintf(out, out_sz, "%s", st->iq_mode ? "ON" : "OFF");
	else if (!strcmp(t->id, "NR"))    snprintf(out, out_sz, "%s", st->nr ? "ON" : "OFF");
	else if (!strcmp(t->id, "NB"))    snprintf(out, out_sz, "%s", st->nb ? "ON" : "OFF");
	else if (!strcmp(t->id, "APF"))   snprintf(out, out_sz, "%s", st->apf ? "ON" : "OFF");
	else if (!strcmp(t->id, "CESSB")) snprintf(out, out_sz, "%s", st->cessb ? "ON" : "OFF");
	else if (!strcmp(t->id, "TXEQ"))  snprintf(out, out_sz, "%s", st->tx_eq ? "ON" : "OFF");
	else if (!strcmp(t->id, "RXEQ"))  snprintf(out, out_sz, "%s", st->rx_eq ? "ON" : "OFF");
	else if (!strcmp(t->id, "DECODE"))snprintf(out, out_sz, "%s", st->cw_decode ? "ON" : "OFF");
	else {
		int32_t v = ui_tile_get_scalar(t, st);
		if (t->unit && t->unit[0]) snprintf(out, out_sz, "%d%s", (int)v, t->unit);
		else snprintf(out, out_sz, "%d", (int)v);
	}
}

bool ui_tile_is_active(const ui_tile_def_t *t, const rig_state_t *st)
{
	if (!t || !st) return false;
	if (!strcmp(t->id, "VFOLK"))   return st->vfo_lock;
	if (!strcmp(t->id, "MUTE"))    return st->mute;
	if (!strcmp(t->id, "AGC"))     return strcmp(st->agc, "OFF") != 0;
	if (!strcmp(t->id, "RIT"))     return st->rit_on;
	if (!strcmp(t->id, "SPLIT"))   return st->split;
	if (!strcmp(t->id, "TX"))      return st->tx && !st->tune;
	if (!strcmp(t->id, "TUNE"))    return st->tune;
	if (!strcmp(t->id, "REC"))     return st->rec;
	if (!strcmp(t->id, "ATT"))     return st->att_db != 0;
	if (!strcmp(t->id, "QSK"))     return st->qsk_full;
	if (!strcmp(t->id, "IQ_MODE")) return st->iq_mode;
	if (!strcmp(t->id, "NR"))      return st->nr;
	if (!strcmp(t->id, "NB"))      return st->nb;
	if (!strcmp(t->id, "NOTCH"))   return st->notch_on;
	if (!strcmp(t->id, "APF"))     return st->apf;
	if (!strcmp(t->id, "CESSB"))   return st->cessb;
	if (!strcmp(t->id, "TXEQ"))    return st->tx_eq;
	if (!strcmp(t->id, "RXEQ"))    return st->rx_eq;
	if (!strcmp(t->id, "DECODE"))  return st->cw_decode;
	if (!strcmp(t->id, "COMP"))    return st->comp > 0;
	if (!strcmp(t->id, "SQ"))      return st->squelch > 0;
	if (!strcmp(t->id, "TXMON"))   return st->txmon > 0;
	return false;
}

void ui_tile_set_scalar(const ui_tile_def_t *t, rig_backend_t *b, const rig_state_t *st, int32_t val)
{
	if (!t || !b || !b->ops) return;
	if (val < t->min_val) val = t->min_val;
	if (val > t->max_val) val = t->max_val;
	if (!strcmp(t->id, "BW") && b->ops->set_bw)          b->ops->set_bw(b, st->bw_low_hz, st->bw_low_hz + val);
	else if (!strcmp(t->id, "AF") && b->ops->set_af_gain) b->ops->set_af_gain(b, val);
	else if (!strcmp(t->id, "IF") && b->ops->set_if_gain) b->ops->set_if_gain(b, val);
	else if (!strcmp(t->id, "RF_GAIN") && b->ops->set_rf_gain) b->ops->set_rf_gain(b, val);
	else if (!strcmp(t->id, "DRIVE") && b->ops->set_drive) b->ops->set_drive(b, val);
	else if (!strcmp(t->id, "PWR") && b->ops->set_pwr_w)  b->ops->set_pwr_w(b, val);
	else if (!strcmp(t->id, "MIC") && b->ops->set_mic_gain) b->ops->set_mic_gain(b, val);
	else if (!strcmp(t->id, "COMP") && b->ops->set_comp)  b->ops->set_comp(b, val);
	else if (!strcmp(t->id, "RIT") && b->ops->set_rit)    b->ops->set_rit(b, true, val);
	else if (!strcmp(t->id, "NOTCH") && b->ops->set_notch) b->ops->set_notch(b, true, val);
	else if (!strcmp(t->id, "SQ") && b->ops->set_squelch) b->ops->set_squelch(b, val);
	else if (!strcmp(t->id, "WPM") && b->ops->set_wpm)    b->ops->set_wpm(b, val);
	else if (!strcmp(t->id, "PITCH") && b->ops->set_pitch) b->ops->set_pitch(b, val);
	else if (!strcmp(t->id, "SIDETONE") && b->ops->set_sidetone) b->ops->set_sidetone(b, val);
	else if (!strcmp(t->id, "TXMON") && b->ops->set_txmon) b->ops->set_txmon(b, val);
}

void ui_tile_toggle(const ui_tile_def_t *t, rig_backend_t *b, const rig_state_t *st)
{
	if (!t || !b || !b->ops) return;
	if (!strcmp(t->id, "RIT") && b->ops->set_rit) b->ops->set_rit(b, !st->rit_on, st->rit_hz);
	else if (!strcmp(t->id, "NOTCH") && b->ops->set_notch) b->ops->set_notch(b, !st->notch_on, st->notch_hz);
}

void ui_tile_set_option(const ui_tile_def_t *t, rig_backend_t *b, const char *opt)
{
	if (!t || !b || !b->ops || !opt) return;
	if (!strcmp(t->id, "BAND") && b->ops->set_band) b->ops->set_band(b, opt);
	else if (!strcmp(t->id, "MODE") && b->ops->set_mode) b->ops->set_mode(b, opt);
	else if (!strcmp(t->id, "STEP") && b->ops->set_step) b->ops->set_step(b, atoi(opt));
	else if (!strcmp(t->id, "AGC") && b->ops->set_agc) b->ops->set_agc(b, opt);
	else if (!strcmp(t->id, "ATT") && b->ops->set_att) b->ops->set_att(b, atoi(opt));
	else if (!strcmp(t->id, "QSK") && b->ops->set_qsk) b->ops->set_qsk(b, !strcmp(opt, "FULL"));
	else if (!strcmp(t->id, "IQ_MODE") && b->ops->set_iq_mode) b->ops->set_iq_mode(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "VFOLK") && b->ops->set_vfo_lock) b->ops->set_vfo_lock(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "MUTE") && b->ops->set_mute) b->ops->set_mute(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "SPLIT") && b->ops->set_split) b->ops->set_split(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "REC") && b->ops->set_rec) b->ops->set_rec(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "NR") && b->ops->set_nr) b->ops->set_nr(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "NB") && b->ops->set_nb) b->ops->set_nb(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "APF") && b->ops->set_apf) b->ops->set_apf(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "CESSB") && b->ops->set_cessb) b->ops->set_cessb(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "TXEQ") && b->ops->set_tx_eq) b->ops->set_tx_eq(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "RXEQ") && b->ops->set_rx_eq) b->ops->set_rx_eq(b, !strcmp(opt, "ON"));
	else if (!strcmp(t->id, "DECODE") && b->ops->set_cw_decode) b->ops->set_cw_decode(b, !strcmp(opt, "ON"));
}

void ui_tile_cycle(const ui_tile_def_t *t, rig_backend_t *b, const rig_state_t *st)
{
	if (!t || !b || !st || !t->options || t->option_count <= 0) return;
	char cur[32];
	ui_tile_format_value(t, st, cur, sizeof(cur));
	int idx = 0;
	for (int i = 0; i < t->option_count; i++) {
		if (!strcmp(t->options[i], cur) || (!strcmp(cur, "LOCK") && !strcmp(t->options[i], "ON")) ||
		    (!strcmp(cur, "REC") && !strcmp(t->options[i], "ON"))) {
			idx = (i + 1) % t->option_count;
			break;
		}
	}
	ui_tile_set_option(t, b, t->options[idx]);
}
