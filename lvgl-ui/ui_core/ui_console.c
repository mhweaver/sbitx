#include "ui_console.h"
#include "ui_panadapter.h"
#include "ui_smeter.h"
#include "ui_tiles.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const g_mod_names[UI_MOD_COUNT] = {
	"PAN", "DIGI", "MAIN", "DSP/CW", "ALL", "LOG", "CMD", "SET", "EXT"
};

static const struct { const char *label; uint64_t hz; const char *mode; } g_spots[] = {
	{ "80M FT8", 3573000,  "FT8" },
	{ "40M CW",  7030000,  "CW"  },
	{ "40M FT8", 7074000,  "FT8" },
	{ "40M SSB", 7185000,  "LSB" },
	{ "20M CW",  14060000, "CW"  },
	{ "20M FT8", 14074000, "FT8" },
	{ "20M SSB", 14200000, "USB" },
	{ "10M CW",  28060000, "CW"  },
};

struct ui_console {
	lv_obj_t *screen;
	rig_backend_t *backend;
	int32_t w;
	int32_t h;
	int32_t base_w;
	int32_t base_h;
	bool hidpi;
	ui_style_id_t style_id;
	const ui_palette_t *pal;
	ui_metrics_t met;

	rig_caps_t caps;
	rig_state_t state;
	rig_meter_t meter;
	rig_spectrum_frame_t spec;
	uint64_t last_state_ver;
	uint64_t last_rig_profile;

	ui_profile_switch_cb_t on_profile_switch;
	void *profile_ud;
	ui_hidpi_cb_t on_hidpi_change;
	void *hidpi_ud;

	/* Dock assignment state */
	int8_t mod_side[UI_MOD_COUNT]; /* 0 = left dock, 1 = right dock */
	bool left_open;
	bool right_open;
	ui_module_id_t left_active;
	ui_module_id_t right_active;
	bool dash_cards[UI_MOD_COUNT];

	/* Focus & picker state */
	const ui_tile_def_t *armed_tile;
	const ui_tile_def_t *picker_tile;
	bool keypad_open;
	char keypad_buf[20];
	int32_t min_tile_h_observed;
	int active_deck_tiles;

	/* Top cluster widgets */
	lv_obj_t *top_bar;
	lv_obj_t *vfo_well;
	lv_obj_t *vfo_a_lbl;
	lv_obj_t *vfo_b_btn;
	lv_obj_t *vfo_b_lbl;
	lv_obj_t *vfo_flags_lbl;
	ui_smeter_t *smeter;
	lv_obj_t *top_strip;
	lv_obj_t *btn_dock_l;
	lv_obj_t *btn_dock_r;
	lv_obj_t *btn_dash;
	lv_obj_t *btn_tune;
	lv_obj_t *btn_tx;
	lv_obj_t *btn_mute;
	lv_obj_t *btn_af;
	lv_obj_t *btn_gain; /* IF on sBitx, RF on QMX */

	/* Body & docks */
	lv_obj_t *body;
	lv_obj_t *dock_left;
	lv_obj_t *dock_right;
	lv_obj_t *tabs_left;
	lv_obj_t *tabs_right;
	lv_obj_t *cont_left;
	lv_obj_t *cont_right;
	lv_obj_t *dashboard;
	lv_obj_t *dash_grid;

	/* Persistent module widgets */
	lv_obj_t *pan_wrap;
	lv_obj_t *pan_toolbar;
	lv_obj_t *pan_info_lbl;
	ui_panadapter_t *pan;
	lv_obj_t *pan_spots;

	lv_obj_t *digi_wrap;
	lv_obj_t *digi_list;
	lv_obj_t *digi_sel_lbl;

	lv_obj_t *deck_wrap[3]; /* MAIN, DSPCW, ALL */
	lv_obj_t *deck_picker_bar[3];
	lv_obj_t *deck_grid[3];

	lv_obj_t *log_wrap;
	lv_obj_t *log_table;

	lv_obj_t *cmd_wrap;
	lv_obj_t *cmd_ta;
	lv_obj_t *cmd_log_lbl;
	char cmd_hist[512];

	lv_obj_t *set_wrap;
	lv_obj_t *ext_wrap;
	lv_obj_t *ext_swr_canvas;
	uint32_t *ext_swr_buf;
	lv_obj_t *ext_diag_lbl;

	/* Overlays (zero layout reflow!) */
	lv_obj_t *focus_overlay;
	lv_obj_t *focus_lbl;
	lv_obj_t *focus_val_lbl;
	lv_obj_t *focus_slider;
	lv_obj_t *focus_tog_btn;
	lv_obj_t *focus_tog_lbl;

	lv_obj_t *keypad_overlay;
	lv_obj_t *keypad_disp;

	/* Small user_data records for callbacks */
	int mod_indices[UI_MOD_COUNT];
	int style_indices[3];
};

static void rebuild_layout(ui_console_t *ui);
static void refresh_dynamic_labels(ui_console_t *ui);
static void populate_deck(ui_console_t *ui, int deck_idx);
static void refresh_focus_overlay(ui_console_t *ui);
static void refresh_logs(ui_console_t *ui);
static void refresh_digis(ui_console_t *ui);
static void draw_swr_sweep(ui_console_t *ui);

static void fmt_freq(uint64_t hz, char *out, size_t sz)
{
	uint64_t mhz = hz / 1000000ULL;
	uint64_t khz = (hz % 1000000ULL) / 1000ULL;
	uint64_t rem = hz % 1000ULL;
	snprintf(out, sz, "%02llu.%03llu.%03llu",
	         (unsigned long long)mhz, (unsigned long long)khz, (unsigned long long)rem);
}

static void style_clean_box(lv_obj_t *o, uint32_t bg, uint32_t border, int32_t bw, int32_t pad)
{
	lv_obj_set_style_bg_color(o, ui_col(bg), 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(o, ui_col(border), 0);
	lv_obj_set_style_border_width(o, bw, 0);
	lv_obj_set_style_radius(o, 2, 0);
	lv_obj_set_style_pad_all(o, pad, 0);
	lv_obj_set_style_pad_gap(o, 2, 0);
	lv_obj_set_style_shadow_width(o, 0, 0);
}

static lv_obj_t *make_hw_btn(lv_obj_t *parent, const char *legend, const char *val,
                             int32_t w, int32_t h, const ui_console_t *ui,
                             bool active, lv_event_cb_t cb, void *ud)
{
	const ui_palette_t *p = ui->pal;
	lv_obj_t *btn = lv_button_create(parent);
	lv_obj_set_size(btn, w, h);
	style_clean_box(btn, active ? p->bg_softkey_active : p->bg_softkey,
	                active ? p->border_focus : p->border_softkey, 1, ui->hidpi ? 4 : 2);
	lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

	if (legend && legend[0]) {
		lv_obj_t *l = lv_label_create(btn);
		lv_label_set_text(l, legend);
		lv_obj_set_style_text_font(l, ui->met.font_label, 0);
		uint32_t leg_col = active ? (p->id == UI_STYLE_NIGHT_OPS ? 0xFFD0A8u : 0xCBE3FFu) : p->fg_legend;
		lv_obj_set_style_text_color(l, ui_col(leg_col), 0);
	}
	lv_obj_t *v = lv_label_create(btn);
	lv_label_set_text(v, val ? val : "");
	lv_obj_set_style_text_font(v, (ui->hidpi && w >= 120) ? ui->met.font_value : ui->met.font_small, 0);
	lv_obj_set_style_text_color(v, ui_col(active ? 0xFFFFFFu : p->fg_primary), 0);

	/* Flush hardware LED indicator strip along bottom edge */
	lv_obj_t *led = lv_obj_create(btn);
	lv_obj_set_size(led, LV_PCT(82), ui->hidpi ? 5 : 3);
	lv_obj_set_style_bg_color(led, ui_col(active ? p->led_active : p->led_off), 0);
	lv_obj_set_style_bg_opa(led, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(led, 0, 0);
	lv_obj_set_style_radius(led, 0, 0);
	lv_obj_clear_flag(led, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

	if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);
	return btn;
}

static void on_pan_tune(void *ud, uint64_t new_hz)
{
	ui_console_t *ui = (ui_console_t *)ud;
	if (ui->backend && ui->backend->ops->set_freq && !ui->state.vfo_lock) {
		ui->backend->ops->set_freq(ui->backend, new_hz);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		refresh_dynamic_labels(ui);
	}
}

/* --- Event handlers --- */
static void on_vfo_tap(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui_console_disarm_focus(ui);
	ui_console_show_keypad(ui, true);
}

static void on_vfo_swap(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->backend && ui->backend->ops->vfo_swap) {
		ui->backend->ops->vfo_swap(ui->backend);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		refresh_dynamic_labels(ui);
	}
}

static void on_toggle_dock_l(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui_console_set_dock_open(ui, true, !ui->left_open);
}

static void on_toggle_dock_r(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui_console_set_dock_open(ui, false, !ui->right_open);
}

static void on_toggle_dash(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->left_open || ui->right_open) {
		ui->left_open = false;
		ui->right_open = false;
	} else {
		ui->left_open = true;
		ui->right_open = true;
	}
	rebuild_layout(ui);
}

static void on_tx_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->backend && ui->backend->ops->ptt_set) {
		bool next = !(ui->state.tx && !ui->state.tune);
		ui->backend->ops->ptt_set(ui->backend, next, false);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		refresh_dynamic_labels(ui);
	}
}

static void on_tune_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->backend && ui->backend->ops->ptt_set) {
		bool next = !ui->state.tune;
		ui->backend->ops->ptt_set(ui->backend, next, true);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		refresh_dynamic_labels(ui);
	}
}

static void on_mute_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->backend && ui->backend->ops->set_mute) {
		ui->backend->ops->set_mute(ui->backend, !ui->state.mute);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		refresh_dynamic_labels(ui);
	}
}

static void on_af_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui_console_arm_tile_by_id(ui, "AF");
}

static void on_gain_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	const char *id = rig_has_cap(&ui->caps, RIG_CAP_RF_GAIN) ? "RF_GAIN" : "IF";
	ui_console_arm_tile_by_id(ui, id);
}

static void on_move_left(lv_event_t *e) { ui_console_move_active_tab((ui_console_t *)lv_event_get_user_data(e), false); }
static void on_move_right(lv_event_t *e) { ui_console_move_active_tab((ui_console_t *)lv_event_get_user_data(e), true); }
static void on_close_left(lv_event_t *e) { ui_console_set_dock_open((ui_console_t *)lv_event_get_user_data(e), true, false); }
static void on_close_right(lv_event_t *e) { ui_console_set_dock_open((ui_console_t *)lv_event_get_user_data(e), false, false); }

static void on_tab_click(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	intptr_t mod = (intptr_t)lv_obj_get_user_data(btn);
	ui_console_open_tab(ui, (ui_module_id_t)mod);
}

static void on_spot_click(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	int idx = (int)(intptr_t)lv_obj_get_user_data(btn);
	if (idx >= 0 && idx < (int)(sizeof(g_spots) / sizeof(g_spots[0])) && ui->backend) {
		if (ui->backend->ops->set_freq) ui->backend->ops->set_freq(ui->backend, g_spots[idx].hz);
		if (ui->backend->ops->set_mode) ui->backend->ops->set_mode(ui->backend, g_spots[idx].mode);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		refresh_dynamic_labels(ui);
	}
}

static void on_pan_ctrl(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	intptr_t act = (intptr_t)lv_obj_get_user_data(btn);
	int32_t cur_span = ui_panadapter_get_span(ui->pan);
	int32_t pan_step = cur_span / 5;
	if (pan_step < 1000) pan_step = 1000;
	if (act == 1) ui_panadapter_pan_center(ui->pan, -pan_step);
	else if (act == 2) ui_panadapter_pan_center(ui->pan, pan_step);
	else if (act == 0) ui_panadapter_center_dial(ui->pan);
	else if (act == 4) ui_panadapter_reset_view(ui->pan, &ui->caps);
	else if (act == 3) ui_panadapter_zoom_factor(ui->pan, 1.35f, -1);
	else if (act == 5) ui_panadapter_zoom_factor(ui->pan, 1.0f / 1.35f, -1);
	refresh_dynamic_labels(ui);
}

static void on_tile_click(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	const ui_tile_def_t *t = (const ui_tile_def_t *)lv_obj_get_user_data(btn);
	if (!t || !ui->backend) return;

	if (t->kind == UI_TILE_ACTION) {
		if (!strcmp(t->id, "PAD")) ui_console_show_keypad(ui, true);
		else if (!strcmp(t->id, "A/B") && ui->backend->ops->vfo_swap) ui->backend->ops->vfo_swap(ui->backend);
	} else if (t->kind == UI_TILE_CYCLE) {
		ui_tile_cycle(t, ui->backend, &ui->state);
	} else if (t->kind == UI_TILE_PICKER) {
		ui->picker_tile = (ui->picker_tile == t) ? NULL : t;
	} else if (t->kind == UI_TILE_FOCUS) {
		ui_console_arm_tile_by_id(ui, t->id);
	}
	ui->backend->ops->get_state(ui->backend, &ui->state);
	for (int d = 0; d < 3; d++) populate_deck(ui, d);
	refresh_dynamic_labels(ui);
}

static void on_picker_opt(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	const char *opt = (const char *)lv_obj_get_user_data(btn);
	if (ui->picker_tile && opt && ui->backend) {
		ui_tile_set_option(ui->picker_tile, ui->backend, opt);
		ui->picker_tile = NULL;
		ui->backend->ops->get_state(ui->backend, &ui->state);
		for (int d = 0; d < 3; d++) populate_deck(ui, d);
		refresh_dynamic_labels(ui);
	}
}

static void on_focus_slider(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui->armed_tile || !ui->backend) return;
	int32_t v = lv_slider_get_value(ui->focus_slider);
	ui_tile_set_scalar(ui->armed_tile, ui->backend, &ui->state, v);
	ui->backend->ops->get_state(ui->backend, &ui->state);
	refresh_focus_overlay(ui);
	refresh_dynamic_labels(ui);
}

static void on_focus_step(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui->armed_tile || !ui->backend) return;
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	intptr_t dir = (intptr_t)lv_obj_get_user_data(btn);
	int32_t cur = ui_tile_get_scalar(ui->armed_tile, &ui->state);
	ui_tile_set_scalar(ui->armed_tile, ui->backend, &ui->state, cur + (int32_t)dir * ui->armed_tile->step);
	ui->backend->ops->get_state(ui->backend, &ui->state);
	refresh_focus_overlay(ui);
	refresh_dynamic_labels(ui);
}

static void on_focus_toggle(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui->armed_tile || !ui->backend) return;
	ui_tile_toggle(ui->armed_tile, ui->backend, &ui->state);
	ui->backend->ops->get_state(ui->backend, &ui->state);
	refresh_focus_overlay(ui);
	refresh_dynamic_labels(ui);
}

static void on_focus_close(lv_event_t *e)
{
	ui_console_disarm_focus((ui_console_t *)lv_event_get_user_data(e));
}

static void on_style_pick(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	intptr_t st = (intptr_t)lv_obj_get_user_data(btn);
	ui_console_set_style(ui, (ui_style_id_t)st);
}

static void on_rig_pick(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	intptr_t code = (intptr_t)lv_obj_get_user_data(btn);
	if (ui->on_profile_switch) {
		if (code == 0) ui->on_profile_switch(ui->profile_ud, RIG_PROFILE_QMX, false);
		else if (code == 1) ui->on_profile_switch(ui->profile_ud, RIG_PROFILE_SBITX, false);
		else if (code == 2) ui->on_profile_switch(ui->profile_ud, RIG_PROFILE_SBITX, true);
	}
}

static void on_hidpi_toggle(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui_console_set_hidpi(ui, !ui->hidpi);
}

static void on_cmd_send(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui->backend || !ui->backend->ops->cmd_exec) return;
	const char *txt = lv_textarea_get_text(ui->cmd_ta);
	if (!txt || !txt[0]) return;
	char reply[128] = "";
	ui->backend->ops->cmd_exec(ui->backend, txt, reply, sizeof(reply));
	char line[192];
	snprintf(line, sizeof(line), "> %s\n%s\n", txt, reply);
	size_t cur = strlen(ui->cmd_hist);
	size_t add = strlen(line);
	if (cur + add >= sizeof(ui->cmd_hist)) {
		ui->cmd_hist[0] = '\0';
	}
	strncat(ui->cmd_hist, line, sizeof(ui->cmd_hist) - strlen(ui->cmd_hist) - 1);
	if (ui->cmd_log_lbl) lv_label_set_text(ui->cmd_log_lbl, ui->cmd_hist);
	lv_textarea_set_text(ui->cmd_ta, "");
}

static void on_log_quick(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->backend && ui->backend->ops->log_add) {
		ui->backend->ops->log_add(ui->backend, "K7DEMO", "599", "599", "DN70", "LVGL quick log");
		refresh_logs(ui);
	}
}

static void on_swr_btn(lv_event_t *e)
{
	draw_swr_sweep((ui_console_t *)lv_event_get_user_data(e));
}

static void on_keypad_key(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	const char *k = (const char *)lv_obj_get_user_data(btn);
	if (!k) return;
	size_t n = strlen(ui->keypad_buf);
	if (!strcmp(k, "X")) {
		ui_console_show_keypad(ui, false);
		return;
	} else if (!strcmp(k, "CLR")) {
		ui->keypad_buf[0] = '\0';
	} else if (!strcmp(k, "ENT")) {
		double val = atof(ui->keypad_buf);
		uint64_t hz = (val > 100.0) ? (uint64_t)(val * 1000.0) : (uint64_t)(val * 1000000.0);
		if (hz >= 1800000ULL && hz <= 54000000ULL && ui->backend && ui->backend->ops->set_freq) {
			ui->backend->ops->set_freq(ui->backend, hz);
			ui->backend->ops->get_state(ui->backend, &ui->state);
		}
		ui_console_show_keypad(ui, false);
		refresh_dynamic_labels(ui);
		return;
	} else if (n + 1 < sizeof(ui->keypad_buf)) {
		ui->keypad_buf[n] = k[0];
		ui->keypad_buf[n + 1] = '\0';
	}
	if (ui->keypad_disp)
		lv_label_set_text(ui->keypad_disp, ui->keypad_buf[0] ? ui->keypad_buf : "Enter kHz / MHz");
}

static void on_dash_toggle_card(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	int idx = (int)(intptr_t)lv_obj_get_user_data(btn);
	if (idx >= 0 && idx < UI_MOD_COUNT) {
		ui->dash_cards[idx] = !ui->dash_cards[idx];
		rebuild_layout(ui);
	}
}

/* --- Module builders --- */
static void build_modules(ui_console_t *ui)
{
	const ui_palette_t *p = ui->pal;

	/* PAN */
	ui->pan_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->pan_wrap, p->bg_panel, p->border_bezel, 0, 2);
	lv_obj_set_flex_flow(ui->pan_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_clear_flag(ui->pan_wrap, LV_OBJ_FLAG_SCROLLABLE);

	ui->pan_toolbar = lv_obj_create(ui->pan_wrap);
	lv_obj_set_size(ui->pan_toolbar, LV_PCT(100), ui->met.pan_bar_h);
	style_clean_box(ui->pan_toolbar, p->bg_dock_hdr, p->border_bezel, 1, 2);
	lv_obj_set_flex_flow(ui->pan_toolbar, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->pan_toolbar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(ui->pan_toolbar, LV_OBJ_FLAG_SCROLLABLE);

	ui->pan_info_lbl = lv_label_create(ui->pan_toolbar);
	lv_obj_set_style_text_font(ui->pan_info_lbl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(ui->pan_info_lbl, ui_col(p->fg_primary), 0);
	lv_label_set_text(ui->pan_info_lbl, "SPAN 48k");

	static const struct { const char *lbl; intptr_t act; } pbtns[] = {
		{ "<", 1 }, { "CTR", 0 }, { ">", 2 }, { "-", 3 }, { "+", 5 }, { "FULL", 4 }
	};
	for (int i = 0; i < 6; i++) {
		lv_obj_t *b = lv_button_create(ui->pan_toolbar);
		lv_obj_set_size(b, ui->met.pan_btn_w, ui->met.pan_btn_h);
		style_clean_box(b, p->bg_softkey, p->border_softkey, 1, 0);
		lv_obj_t *l = lv_label_create(b);
		lv_label_set_text(l, pbtns[i].lbl);
		lv_obj_set_style_text_font(l, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
		lv_obj_set_style_text_color(l, ui_col(p->fg_primary), 0);
		lv_obj_center(l);
		lv_obj_set_user_data(b, (void *)pbtns[i].act);
		lv_obj_add_event_cb(b, on_pan_ctrl, LV_EVENT_CLICKED, ui);
	}

	ui->pan = ui_panadapter_create(ui->pan_wrap, 480, 260, p, on_pan_tune, ui);
	ui_panadapter_reset_view(ui->pan, &ui->caps);

	ui->pan_spots = lv_obj_create(ui->pan_wrap);
	lv_obj_set_size(ui->pan_spots, LV_PCT(100), ui->met.pan_spots_h);
	style_clean_box(ui->pan_spots, p->bg_recessed, p->border_bezel, 1, 2);
	lv_obj_set_flex_flow(ui->pan_spots, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->pan_spots, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scroll_dir(ui->pan_spots, LV_DIR_HOR);
	for (int i = 0; i < (int)(sizeof(g_spots) / sizeof(g_spots[0])); i++) {
		lv_obj_t *sb = lv_button_create(ui->pan_spots);
		lv_obj_set_size(sb, LV_SIZE_CONTENT, ui->met.pan_spot_btn_h);
		style_clean_box(sb, p->bg_softkey, p->border_softkey, 1, ui->hidpi ? 12 : 4);
		lv_obj_t *sl = lv_label_create(sb);
		lv_label_set_text(sl, g_spots[i].label);
		lv_obj_set_style_text_font(sl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
		lv_obj_set_style_text_color(sl, ui_col(p->fg_primary), 0);
		lv_obj_center(sl);
		lv_obj_set_user_data(sb, (void *)(intptr_t)i);
		lv_obj_add_event_cb(sb, on_spot_click, LV_EVENT_CLICKED, ui);
	}

	/* DIGI */
	ui->digi_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->digi_wrap, p->bg_panel, p->border_bezel, 0, 4);
	lv_obj_set_flex_flow(ui->digi_wrap, LV_FLEX_FLOW_COLUMN);
	ui->digi_sel_lbl = lv_label_create(ui->digi_wrap);
	lv_obj_set_style_text_font(ui->digi_sel_lbl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->digi_sel_lbl, ui_col(p->accent), 0);
	lv_label_set_text(ui->digi_sel_lbl, "FT8 / CW DECODES");
	ui->digi_list = lv_obj_create(ui->digi_wrap);
	lv_obj_set_size(ui->digi_list, LV_PCT(100), LV_PCT(84));
	style_clean_box(ui->digi_list, p->bg_recessed, p->border_bezel, 1, 4);
	lv_obj_set_flex_flow(ui->digi_list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scroll_dir(ui->digi_list, LV_DIR_VER);

	/* Softkey decks: MAIN (0), DSP/CW (1), ALL (2) */
	for (int d = 0; d < 3; d++) {
		ui->deck_wrap[d] = lv_obj_create(ui->screen);
		style_clean_box(ui->deck_wrap[d], p->bg_panel, p->border_bezel, 0, 3);
		lv_obj_set_flex_flow(ui->deck_wrap[d], LV_FLEX_FLOW_COLUMN);
		lv_obj_set_scroll_dir(ui->deck_wrap[d], LV_DIR_VER);

		ui->deck_picker_bar[d] = lv_obj_create(ui->deck_wrap[d]);
		lv_obj_set_size(ui->deck_picker_bar[d], LV_PCT(100), LV_SIZE_CONTENT);
		style_clean_box(ui->deck_picker_bar[d], p->bg_dock_hdr, p->border_focus, 1, 4);
		lv_obj_set_flex_flow(ui->deck_picker_bar[d], LV_FLEX_FLOW_ROW_WRAP);
		lv_obj_add_flag(ui->deck_picker_bar[d], LV_OBJ_FLAG_HIDDEN);

		ui->deck_grid[d] = lv_obj_create(ui->deck_wrap[d]);
		lv_obj_set_size(ui->deck_grid[d], LV_PCT(100), LV_SIZE_CONTENT);
		style_clean_box(ui->deck_grid[d], p->bg_panel, p->border_bezel, 0, 2);
		lv_obj_set_flex_flow(ui->deck_grid[d], LV_FLEX_FLOW_ROW_WRAP);
		lv_obj_set_style_pad_gap(ui->deck_grid[d], ui->met.gap, 0);
	}

	/* LOG */
	ui->log_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->log_wrap, p->bg_panel, p->border_bezel, 0, 4);
	lv_obj_set_flex_flow(ui->log_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_t *log_bar = lv_obj_create(ui->log_wrap);
	lv_obj_set_size(log_bar, LV_PCT(100), ui->hidpi ? 64 : 32);
	style_clean_box(log_bar, p->bg_dock_hdr, p->border_bezel, 1, 2);
	lv_obj_set_flex_flow(log_bar, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(log_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_t *ql = lv_button_create(log_bar);
	lv_obj_set_size(ql, ui->hidpi ? 180 : 108, ui->hidpi ? 54 : 24);
	style_clean_box(ql, p->bg_softkey_active, p->border_focus, 1, 2);
	lv_obj_t *qll = lv_label_create(ql);
	lv_label_set_text(qll, "+ LOG QSO");
	lv_obj_set_style_text_font(qll, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(qll, ui_col(0xFFFFFFu), 0);
	lv_obj_center(qll);
	lv_obj_add_event_cb(ql, on_log_quick, LV_EVENT_CLICKED, ui);

	ui->log_table = lv_table_create(ui->log_wrap);
	lv_obj_set_size(ui->log_table, LV_PCT(100), LV_PCT(86));
	lv_table_set_column_count(ui->log_table, 5);
	lv_obj_set_style_text_font(ui->log_table, ui->met.font_label, 0);
	lv_obj_set_style_bg_color(ui->log_table, ui_col(p->bg_recessed), 0);
	lv_obj_set_style_text_color(ui->log_table, ui_col(p->fg_primary), 0);

	/* CMD */
	ui->cmd_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->cmd_wrap, p->bg_panel, p->border_bezel, 0, 4);
	lv_obj_set_flex_flow(ui->cmd_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_t *crow = lv_obj_create(ui->cmd_wrap);
	lv_obj_set_size(crow, LV_PCT(100), ui->hidpi ? 66 : 36);
	style_clean_box(crow, p->bg_dock_hdr, p->border_bezel, 1, 2);
	lv_obj_set_flex_flow(crow, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(crow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	ui->cmd_ta = lv_textarea_create(crow);
	lv_obj_set_size(ui->cmd_ta, LV_PCT(74), ui->hidpi ? 54 : 28);
	lv_textarea_set_one_line(ui->cmd_ta, true);
	lv_textarea_set_placeholder_text(ui->cmd_ta, "Command or CAT (e.g. ID;)");
	lv_obj_t *cb = lv_button_create(crow);
	lv_obj_set_size(cb, ui->hidpi ? 112 : 68, ui->hidpi ? 54 : 28);
	style_clean_box(cb, p->bg_softkey_active, p->border_focus, 1, 2);
	lv_obj_t *cbl = lv_label_create(cb);
	lv_label_set_text(cbl, "SEND");
	lv_obj_set_style_text_font(cbl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(cbl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(cbl);
	lv_obj_add_event_cb(cb, on_cmd_send, LV_EVENT_CLICKED, ui);

	ui->cmd_log_lbl = lv_label_create(ui->cmd_wrap);
	lv_obj_set_width(ui->cmd_log_lbl, LV_PCT(100));
	lv_obj_set_style_text_font(ui->cmd_log_lbl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->cmd_log_lbl, ui_col(p->fg_primary), 0);
	lv_label_set_text(ui->cmd_log_lbl, "Console ready. Watchdog armed (5000 ms).");

	/* SET — the ONLY place faceplate STYLE lives! */
	ui->set_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->set_wrap, p->bg_panel, p->border_bezel, 0, 6);
	lv_obj_set_flex_flow(ui->set_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scroll_dir(ui->set_wrap, LV_DIR_VER);

	lv_obj_t *st_hdr = lv_label_create(ui->set_wrap);
	lv_label_set_text(st_hdr, "FACEPLATE STYLE");
	lv_obj_set_style_text_font(st_hdr, ui->met.font_label, 0);
	lv_obj_set_style_text_color(st_hdr, ui_col(p->fg_legend), 0);

	lv_obj_t *st_row = lv_obj_create(ui->set_wrap);
	lv_obj_set_size(st_row, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(st_row, p->bg_panel, p->border_bezel, 0, 2);
	lv_obj_set_flex_flow(st_row, LV_FLEX_FLOW_ROW_WRAP);
	static const char *st_names[3] = { "Icom TFT", "Daylight Field", "Night Ops" };
	for (int i = 0; i < 3; i++) {
		lv_obj_t *b = make_hw_btn(st_row, "STYLE", st_names[i], ui->hidpi ? 186 : 122, ui->met.tile_min_h, ui,
		                          ui->style_id == (ui_style_id_t)i, on_style_pick, ui);
		lv_obj_set_user_data(b, (void *)(intptr_t)i);
	}

	lv_obj_t *rig_hdr = lv_label_create(ui->set_wrap);
	lv_label_set_text(rig_hdr, "RIG BACKEND PROFILE");
	lv_obj_set_style_text_font(rig_hdr, ui->met.font_label, 0);
	lv_obj_set_style_text_color(rig_hdr, ui_col(p->fg_legend), 0);

	lv_obj_t *rig_row = lv_obj_create(ui->set_wrap);
	lv_obj_set_size(rig_row, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(rig_row, p->bg_panel, p->border_bezel, 0, 2);
	lv_obj_set_flex_flow(rig_row, LV_FLEX_FLOW_ROW_WRAP);
	static const char *r_names[3] = { "Sim QMX+", "Sim sBitx", "sBitx WS" };
	for (int i = 0; i < 3; i++) {
		bool act = (i == 0 && ui->caps.profile == RIG_PROFILE_QMX) ||
		           (i == 1 && ui->caps.profile == RIG_PROFILE_SBITX);
		lv_obj_t *b = make_hw_btn(rig_row, "RIG", r_names[i], ui->hidpi ? 186 : 122, ui->met.tile_min_h, ui,
		                          act, on_rig_pick, ui);
		lv_obj_set_user_data(b, (void *)(intptr_t)i);
	}

	lv_obj_t *dp_hdr = lv_label_create(ui->set_wrap);
	lv_label_set_text(dp_hdr, "DISPLAY ERGONOMICS");
	lv_obj_set_style_text_font(dp_hdr, ui->met.font_label, 0);
	lv_obj_set_style_text_color(dp_hdr, ui_col(p->fg_legend), 0);
	make_hw_btn(ui->set_wrap, "TAB5 HI-DPI", ui->hidpi ? "ON (1280x720)" : "OFF (STD)",
	            ui->hidpi ? 260 : 196, ui->met.tile_min_h, ui, ui->hidpi, on_hidpi_toggle, ui);

	/* EXT — SWR Sweep & Diagnostics */
	ui->ext_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->ext_wrap, p->bg_panel, p->border_bezel, 0, 6);
	lv_obj_set_flex_flow(ui->ext_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_t *swb = make_hw_btn(ui->ext_wrap, "ANTENNA", "RUN SWR SWEEP",
	                            ui->hidpi ? 240 : 160, ui->hidpi ? 80 : 40, ui, false, on_swr_btn, ui);
	(void)swb;
	ui->ext_swr_buf = (uint32_t *)calloc(360 * 140, sizeof(uint32_t));
	ui->ext_swr_canvas = lv_canvas_create(ui->ext_wrap);
	lv_canvas_set_buffer(ui->ext_swr_canvas, ui->ext_swr_buf, 360, 140, LV_COLOR_FORMAT_XRGB8888);
	lv_obj_set_size(ui->ext_swr_canvas, 360, 140);
	ui->ext_diag_lbl = lv_label_create(ui->ext_wrap);
	lv_obj_set_style_text_font(ui->ext_diag_lbl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->ext_diag_lbl, ui_col(p->fg_primary), 0);
	draw_swr_sweep(ui);
}

static lv_obj_t *mod_widget(ui_console_t *ui, ui_module_id_t mod)
{
	switch (mod) {
	case UI_MOD_PAN:   return ui->pan_wrap;
	case UI_MOD_DIGI:  return ui->digi_wrap;
	case UI_MOD_MAIN:  return ui->deck_wrap[0];
	case UI_MOD_DSPCW: return ui->deck_wrap[1];
	case UI_MOD_ALL:   return ui->deck_wrap[2];
	case UI_MOD_LOG:   return ui->log_wrap;
	case UI_MOD_CMD:   return ui->cmd_wrap;
	case UI_MOD_SET:   return ui->set_wrap;
	case UI_MOD_EXT:   return ui->ext_wrap;
	default:           return ui->pan_wrap;
	}
}

static void populate_deck(ui_console_t *ui, int deck_idx)
{
	if (!ui->deck_grid[deck_idx]) return;
	lv_obj_clean(ui->deck_grid[deck_idx]);
	lv_obj_clean(ui->deck_picker_bar[deck_idx]);

	uint8_t bit = (deck_idx == 0) ? UI_DECK_MAIN : ((deck_idx == 1) ? UI_DECK_DSPCW : UI_DECK_ALL);
	const ui_tile_def_t *tiles[40];
	int n = ui_tiles_for_deck(bit, &ui->caps, tiles, 40);
	if (deck_idx == 0) ui->active_deck_tiles = n;

	/* Inline flat picker options bar (no nested drawers!) */
	if (ui->picker_tile && (ui->picker_tile->deck_mask & bit)) {
		lv_obj_clear_flag(ui->deck_picker_bar[deck_idx], LV_OBJ_FLAG_HIDDEN);
		for (int i = 0; i < ui->picker_tile->option_count; i++) {
			const char *opt = ui->picker_tile->options[i];
			lv_obj_t *ob = lv_button_create(ui->deck_picker_bar[deck_idx]);
			lv_obj_set_size(ob, LV_SIZE_CONTENT, ui->met.picker_btn_h);
			style_clean_box(ob, ui->pal->bg_softkey_active, ui->pal->border_focus, 1, ui->hidpi ? 12 : 6);
			lv_obj_t *ol = lv_label_create(ob);
			lv_label_set_text(ol, opt);
			lv_obj_set_style_text_font(ol, ui->hidpi ? ui->met.font_value : ui->met.font_small, 0);
			lv_obj_set_style_text_color(ol, ui_col(0xFFFFFFu), 0);
			lv_obj_center(ol);
			lv_obj_set_user_data(ob, (void *)opt);
			lv_obj_add_event_cb(ob, on_picker_opt, LV_EVENT_CLICKED, ui);
		}
	} else {
		lv_obj_add_flag(ui->deck_picker_bar[deck_idx], LV_OBJ_FLAG_HIDDEN);
	}

	int32_t tile_w = ui->met.tile_w;
	int32_t tile_h = ui->met.tile_min_h;
	if (ui->min_tile_h_observed == 0 || tile_h < ui->min_tile_h_observed)
		ui->min_tile_h_observed = tile_h;

	for (int i = 0; i < n; i++) {
		const ui_tile_def_t *t = tiles[i];
		char val[32];
		ui_tile_format_value(t, &ui->state, val, sizeof(val));
		bool act = ui_tile_is_active(t, &ui->state) || (ui->armed_tile == t);
		lv_obj_t *btn = make_hw_btn(ui->deck_grid[deck_idx], t->label, val,
		                            tile_w, tile_h, ui, act, on_tile_click, ui);
		lv_obj_set_user_data(btn, (void *)t);
	}
}

static void refresh_logs(ui_console_t *ui)
{
	if (!ui->log_table || !ui->backend || !ui->backend->ops->get_logs) return;
	rig_qso_row_t rows[16];
	int n = ui->backend->ops->get_logs(ui->backend, rows, 16);
	lv_table_set_row_count(ui->log_table, (uint32_t)(n + 1));
	lv_table_set_cell_value(ui->log_table, 0, 0, "CALL");
	lv_table_set_cell_value(ui->log_table, 0, 1, "kHz");
	lv_table_set_cell_value(ui->log_table, 0, 2, "MODE");
	lv_table_set_cell_value(ui->log_table, 0, 3, "RST");
	lv_table_set_cell_value(ui->log_table, 0, 4, "GRID");
	for (int i = 0; i < n; i++) {
		lv_table_set_cell_value(ui->log_table, (uint32_t)(i + 1), 0, rows[i].call);
		lv_table_set_cell_value(ui->log_table, (uint32_t)(i + 1), 1, rows[i].freq_khz);
		lv_table_set_cell_value(ui->log_table, (uint32_t)(i + 1), 2, rows[i].mode);
		lv_table_set_cell_value(ui->log_table, (uint32_t)(i + 1), 3, rows[i].rst_sent);
		lv_table_set_cell_value(ui->log_table, (uint32_t)(i + 1), 4, rows[i].grid);
	}
}

static void refresh_digis(ui_console_t *ui)
{
	if (!ui->digi_list) return;
	lv_obj_clean(ui->digi_list);
	if (!ui->backend || !ui->backend->ops->get_decodes) {
		lv_obj_t *l = lv_label_create(ui->digi_list);
		lv_label_set_text(l, "Live RX decodes appear here when connected.");
		lv_obj_set_style_text_font(l, ui->met.font_small, 0);
		lv_obj_set_style_text_color(l, ui_col(ui->pal->fg_legend), 0);
		return;
	}
	rig_decode_row_t dec[12];
	int n = ui->backend->ops->get_decodes(ui->backend, dec, 12);
	for (int i = 0; i < n; i++) {
		char line[96];
		snprintf(line, sizeof(line), "%s  %+3d  %4d  %s", dec[i].utc, (int)dec[i].snr_db, (int)dec[i].freq_hz, dec[i].text);
		lv_obj_t *l = lv_label_create(ui->digi_list);
		lv_label_set_text(l, line);
		lv_obj_set_style_text_font(l, ui->met.font_small, 0);
		lv_obj_set_style_text_color(l, ui_col(dec[i].is_cq ? ui->pal->led_active : ui->pal->fg_primary), 0);
	}
}

static void draw_swr_sweep(ui_console_t *ui)
{
	if (!ui->ext_swr_buf) return;
	const int w = 360, h = 140;
	const ui_palette_t *p = ui->pal;
	uint32_t bg = 0xFF000000u | (p->pan_bg & 0xFFFFFFu);
	uint32_t gr = 0xFF000000u | (p->pan_grid & 0xFFFFFFu);
	uint32_t tr = 0xFF000000u | (p->pan_trace & 0xFFFFFFu);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) ui->ext_swr_buf[y * w + x] = bg;
	for (int g = 1; g < 5; g++) {
		int gy = g * h / 5;
		for (int x = 0; x < w; x++) ui->ext_swr_buf[gy * w + x] = gr;
	}
	rig_swr_point_t pts[41];
	int n = (ui->backend && ui->backend->ops->swr_sweep)
		? ui->backend->ops->swr_sweep(ui->backend, 7000000ULL, 7300000ULL, 21, pts, 41) : 0;
	if (n >= 2) {
		for (int i = 0; i < n - 1; i++) {
			int x0 = i * (w - 1) / (n - 1);
			int x1 = (i + 1) * (w - 1) / (n - 1);
			int y0 = h - 10 - (int)((pts[i].vswr - 1.0f) / 4.0f * (float)(h - 20));
			int y1 = h - 10 - (int)((pts[i + 1].vswr - 1.0f) / 4.0f * (float)(h - 20));
			if (y0 < 2) y0 = 2; if (y0 > h - 3) y0 = h - 3;
			if (y1 < 2) y1 = 2; if (y1 > h - 3) y1 = h - 3;
			int steps = x1 - x0; if (steps < 1) steps = 1;
			for (int s = 0; s <= steps; s++) {
				int x = x0 + s;
				int y = y0 + (y1 - y0) * s / steps;
				ui->ext_swr_buf[y * w + x] = tr;
				if (y + 1 < h) ui->ext_swr_buf[(y + 1) * w + x] = tr;
			}
		}
	}
	if (ui->ext_swr_canvas) lv_obj_invalidate(ui->ext_swr_canvas);
	if (ui->ext_diag_lbl) {
		char diag[160];
		snprintf(diag, sizeof(diag), "RIG: %s | CAT: %s | IQ: %s | SPAN: %d kHz | WD: %u ms",
		         ui->caps.rig_label,
		         ui->caps.cat_connected ? "OK" : "WAIT",
		         ui->caps.iq_streaming ? "LIVE" : "IDLE",
		         (int)(ui->caps.native_span_hz / 1000),
		         ui->state.watchdog_ms);
		lv_label_set_text(ui->ext_diag_lbl, diag);
	}
}

static void refresh_focus_overlay(ui_console_t *ui)
{
	if (!ui->focus_overlay) return;
	if (!ui->armed_tile) {
		lv_obj_add_flag(ui->focus_overlay, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	const ui_tile_def_t *t = ui->armed_tile;
	lv_obj_clear_flag(ui->focus_overlay, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground(ui->focus_overlay);
	int32_t v = ui_tile_get_scalar(t, &ui->state);
	char buf[32];
	snprintf(buf, sizeof(buf), "%d%s", (int)v, t->unit ? t->unit : "");
	lv_label_set_text(ui->focus_lbl, t->label);
	lv_label_set_text(ui->focus_val_lbl, buf);
	lv_slider_set_range(ui->focus_slider, t->min_val, t->max_val);
	lv_slider_set_value(ui->focus_slider, v, LV_ANIM_OFF);
	if (!strcmp(t->id, "RIT") || !strcmp(t->id, "NOTCH")) {
		lv_obj_clear_flag(ui->focus_tog_btn, LV_OBJ_FLAG_HIDDEN);
		bool on = !strcmp(t->id, "RIT") ? ui->state.rit_on : ui->state.notch_on;
		lv_label_set_text(ui->focus_tog_lbl, on ? "ON" : "OFF");
	} else {
		lv_obj_add_flag(ui->focus_tog_btn, LV_OBJ_FLAG_HIDDEN);
	}
}

static void refresh_dynamic_labels(ui_console_t *ui)
{
	char fbuf[24];
	fmt_freq(ui->state.freq_hz, fbuf, sizeof(fbuf));
	lv_label_set_text(ui->vfo_a_lbl, fbuf);

	uint64_t other_hz = (ui->state.vfo_active == 'A') ? ui->state.vfo_b_hz : ui->state.vfo_a_hz;
	char fb[24], btxt[32];
	fmt_freq(other_hz, fb, sizeof(fb));
	snprintf(btxt, sizeof(btxt), "VFO %c  %s", (ui->state.vfo_active == 'A') ? 'B' : 'A', fb);
	lv_label_set_text(ui->vfo_b_lbl, btxt);

	char flg[64];
	snprintf(flg, sizeof(flg), "%s  %s%s%s", ui->caps.rig_id,
	         ui->state.mode, ui->state.rit_on ? " RIT" : "", ui->state.vfo_lock ? " LOCK" : "");
	lv_label_set_text(ui->vfo_flags_lbl, flg);

	if (ui->pan_info_lbl) {
		char pinfo[48];
		float span_khz = ui->pan ? (ui_panadapter_get_span(ui->pan) / 1000.0f) : 48.0f;
		snprintf(pinfo, sizeof(pinfo), "%s  %dHz  %.1fk",
		         ui->state.mode, (int)abs(ui->state.bw_high_hz - ui->state.bw_low_hz),
		         span_khz);
		lv_label_set_text(ui->pan_info_lbl, pinfo);
	}

	/* Update TX / TUNE / MUTE LEDs & backgrounds */
	lv_obj_set_style_bg_color(ui->btn_tx, ui_col(ui->state.tx && !ui->state.tune ? ui->pal->tx_bg : ui->pal->bg_softkey), 0);
	lv_obj_set_style_bg_color(ui->btn_tune, ui_col(ui->state.tune ? ui->pal->tune_bg : ui->pal->bg_softkey), 0);
	lv_obj_set_style_bg_color(ui->btn_mute, ui_col(ui->state.mute ? ui->pal->bg_softkey_active : ui->pal->bg_softkey), 0);
	lv_obj_set_style_bg_color(ui->btn_dock_l, ui_col(ui->left_open ? ui->pal->bg_softkey_active : ui->pal->bg_softkey), 0);
	lv_obj_set_style_bg_color(ui->btn_dock_r, ui_col(ui->right_open ? ui->pal->bg_softkey_active : ui->pal->bg_softkey), 0);
	lv_obj_set_style_bg_color(ui->btn_dash, ui_col((!ui->left_open && !ui->right_open) ? ui->pal->bg_softkey_active : ui->pal->bg_softkey), 0);
}

static void build_dock_tabs(ui_console_t *ui, lv_obj_t *bar, bool is_left)
{
	lv_obj_clean(bar);
	int8_t side = is_left ? 0 : 1;
	ui_module_id_t active = is_left ? ui->left_active : ui->right_active;

	for (int i = 0; i < UI_MOD_COUNT; i++) {
		if (ui->mod_side[i] != side) continue;
		bool act = ((ui_module_id_t)i == active);
		lv_obj_t *tb = lv_button_create(bar);
		lv_obj_set_size(tb, LV_SIZE_CONTENT, ui->met.tab_h - 8);
		style_clean_box(tb, act ? ui->pal->bg_tab_active : ui->pal->bg_tab,
		                act ? ui->pal->border_focus : ui->pal->border_bezel, 1, ui->hidpi ? 12 : 6);
		lv_obj_t *tl = lv_label_create(tb);
		lv_label_set_text(tl, g_mod_names[i]);
		lv_obj_set_style_text_font(tl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
		lv_obj_set_style_text_color(tl, ui_col(act ? 0xFFFFFFu : ui->pal->fg_primary), 0);
		lv_obj_center(tl);
		lv_obj_set_user_data(tb, (void *)(intptr_t)i);
		lv_obj_add_event_cb(tb, on_tab_click, LV_EVENT_CLICKED, ui);
	}

	/* MOVE & CLOSE controls */
	lv_obj_t *mv = lv_button_create(bar);
	lv_obj_set_size(mv, LV_SIZE_CONTENT, ui->met.tab_h - 8);
	style_clean_box(mv, ui->pal->bg_softkey, ui->pal->border_softkey, 1, ui->hidpi ? 10 : 5);
	lv_obj_t *ml = lv_label_create(mv);
	lv_label_set_text(ml, is_left ? "MOVE>" : "<MOVE");
	lv_obj_set_style_text_font(ml, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(ml, ui_col(ui->pal->fg_legend), 0);
	lv_obj_center(ml);
	lv_obj_add_event_cb(mv, is_left ? on_move_right : on_move_left, LV_EVENT_CLICKED, ui);

	lv_obj_t *cl = lv_button_create(bar);
	lv_obj_set_size(cl, ui->met.tab_h - 8, ui->met.tab_h - 8);
	style_clean_box(cl, ui->pal->bg_softkey, ui->pal->border_softkey, 1, 0);
	lv_obj_t *xl = lv_label_create(cl);
	lv_label_set_text(xl, "X");
	lv_obj_set_style_text_font(xl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(xl, ui_col(ui->pal->fg_primary), 0);
	lv_obj_center(xl);
	lv_obj_add_event_cb(cl, is_left ? on_close_left : on_close_right, LV_EVENT_CLICKED, ui);
}

static void rebuild_layout(ui_console_t *ui)
{
	/* Park all module roots hidden on screen before re-parenting cleanly */
	for (int i = 0; i < UI_MOD_COUNT; i++) {
		lv_obj_t *mw = mod_widget(ui, (ui_module_id_t)i);
		lv_obj_set_parent(mw, ui->screen);
		lv_obj_add_flag(mw, LV_OBJ_FLAG_HIDDEN);
	}

	int32_t body_h = ui->h - ui->met.top_bar_h - ui->met.pad * 2;
	lv_obj_set_pos(ui->body, ui->met.pad, ui->met.top_bar_h + ui->met.pad);
	lv_obj_set_size(ui->body, ui->w - ui->met.pad * 2, body_h);

	bool show_dash = (!ui->left_open && !ui->right_open);
	if (show_dash) {
		lv_obj_add_flag(ui->dock_left, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(ui->dock_right, LV_OBJ_FLAG_HIDDEN);
		lv_obj_clear_flag(ui->dashboard, LV_OBJ_FLAG_HIDDEN);
		lv_obj_set_size(ui->dashboard, ui->w - ui->met.pad * 2, body_h);
		lv_obj_clean(ui->dash_grid);
		for (int i = 0; i < UI_MOD_COUNT; i++) {
			lv_obj_t *cb = make_hw_btn(ui->dash_grid, "CARD", g_mod_names[i], ui->hidpi ? 164 : 106, ui->met.tile_min_h,
			                           ui, ui->dash_cards[i], on_dash_toggle_card, ui);
			lv_obj_set_user_data(cb, (void *)(intptr_t)i);
		}
		refresh_dynamic_labels(ui);
		return;
	}

	lv_obj_add_flag(ui->dashboard, LV_OBJ_FLAG_HIDDEN);
	int32_t avail_w = ui->w - ui->met.pad * 2;
	int32_t lw = 0, rw = 0;
	if (ui->left_open && ui->right_open) {
		float split = ui->hidpi ? 0.50f : 0.56f;
		lw = (int32_t)((float)avail_w * split) - ui->met.gap / 2;
		rw = avail_w - lw - ui->met.gap;
	} else if (ui->left_open) {
		lw = avail_w;
	} else {
		rw = avail_w;
	}
	int32_t pan_chrome_h = ui->met.pan_bar_h + ui->met.pan_spots_h + 12;

	if (ui->left_open) {
		lv_obj_clear_flag(ui->dock_left, LV_OBJ_FLAG_HIDDEN);
		lv_obj_set_size(ui->dock_left, lw, body_h);
		build_dock_tabs(ui, ui->tabs_left, true);
		lv_obj_t *aw = mod_widget(ui, ui->left_active);
		lv_obj_set_parent(aw, ui->cont_left);
		lv_obj_clear_flag(aw, LV_OBJ_FLAG_HIDDEN);
		int32_t ch = body_h - ui->met.tab_h - 6;
		lv_obj_set_size(ui->cont_left, lw - 2, ch);
		lv_obj_set_size(aw, lw - 4, ch - 2);
		if (ui->left_active == UI_MOD_PAN && ui->pan)
			ui_panadapter_resize(ui->pan, lw - 10, ch - pan_chrome_h);
	} else {
		lv_obj_add_flag(ui->dock_left, LV_OBJ_FLAG_HIDDEN);
	}

	if (ui->right_open) {
		lv_obj_clear_flag(ui->dock_right, LV_OBJ_FLAG_HIDDEN);
		lv_obj_set_size(ui->dock_right, rw, body_h);
		build_dock_tabs(ui, ui->tabs_right, false);
		lv_obj_t *aw = mod_widget(ui, ui->right_active);
		lv_obj_set_parent(aw, ui->cont_right);
		lv_obj_clear_flag(aw, LV_OBJ_FLAG_HIDDEN);
		int32_t ch = body_h - ui->met.tab_h - 6;
		lv_obj_set_size(ui->cont_right, rw - 2, ch);
		lv_obj_set_size(aw, rw - 4, ch - 2);
		if (ui->right_active == UI_MOD_PAN && ui->pan)
			ui_panadapter_resize(ui->pan, rw - 10, ch - pan_chrome_h);
	} else {
		lv_obj_add_flag(ui->dock_right, LV_OBJ_FLAG_HIDDEN);
	}

	for (int d = 0; d < 3; d++) populate_deck(ui, d);
	refresh_logs(ui);
	refresh_digis(ui);
	refresh_dynamic_labels(ui);
	lv_obj_move_foreground(ui->focus_overlay);
	lv_obj_move_foreground(ui->keypad_overlay);
}

static void build_chrome(ui_console_t *ui)
{
	lv_obj_clean(ui->screen);
	ui->pal = ui_theme_get(ui->style_id);
	ui_metrics_compute(&ui->met, ui->w, ui->h, ui->hidpi);

	lv_obj_set_style_bg_color(ui->screen, ui_col(ui->pal->bg_panel), 0);
	lv_obj_set_style_bg_opa(ui->screen, LV_OPA_COVER, 0);
	lv_obj_clear_flag(ui->screen, LV_OBJ_FLAG_SCROLLABLE);

	/* TOP TRANSCEIVER CLUSTER (NO STYLE button in top bar!) */
	ui->top_bar = lv_obj_create(ui->screen);
	lv_obj_set_pos(ui->top_bar, 0, 0);
	lv_obj_set_size(ui->top_bar, ui->w, ui->met.top_bar_h);
	style_clean_box(ui->top_bar, ui->pal->bg_dock_hdr, ui->pal->border_bezel, 1, ui->met.pad);
	lv_obj_set_flex_flow(ui->top_bar, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->top_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(ui->top_bar, LV_OBJ_FLAG_SCROLLABLE);

	/* Recessed VFO Well */
	ui->vfo_well = lv_obj_create(ui->top_bar);
	lv_obj_set_size(ui->vfo_well, ui->met.vfo_w, ui->met.top_bar_h - ui->met.pad * 2);
	style_clean_box(ui->vfo_well, ui->pal->bg_recessed, ui->pal->border_bezel, 2, 3);
	lv_obj_set_flex_flow(ui->vfo_well, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(ui->vfo_well, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(ui->vfo_well, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(ui->vfo_well, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(ui->vfo_well, on_vfo_tap, LV_EVENT_CLICKED, ui);

	ui->vfo_a_lbl = lv_label_create(ui->vfo_well);
	lv_obj_set_style_text_font(ui->vfo_a_lbl, ui->met.font_vfo, 0);
	lv_obj_set_style_text_color(ui->vfo_a_lbl, ui_col(ui->pal->fg_vfo), 0);
	lv_label_set_text(ui->vfo_a_lbl, "07.030.000");

	lv_obj_t *vfo_sub = lv_obj_create(ui->vfo_well);
	lv_obj_set_size(vfo_sub, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(vfo_sub, ui->pal->bg_recessed, ui->pal->bg_recessed, 0, 0);
	lv_obj_set_flex_flow(vfo_sub, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(vfo_sub, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	ui->vfo_b_btn = lv_button_create(vfo_sub);
	style_clean_box(ui->vfo_b_btn, ui->pal->bg_recessed, ui->pal->bg_recessed, 0, 0);
	ui->vfo_b_lbl = lv_label_create(ui->vfo_b_btn);
	lv_obj_set_style_text_font(ui->vfo_b_lbl, ui->met.font_label, 0);
	lv_obj_set_style_text_color(ui->vfo_b_lbl, ui_col(ui->pal->fg_vfo_b), 0);
	lv_obj_add_event_cb(ui->vfo_b_btn, on_vfo_swap, LV_EVENT_CLICKED, ui);
	ui->vfo_flags_lbl = lv_label_create(vfo_sub);
	lv_obj_set_style_text_font(ui->vfo_flags_lbl, ui->met.font_label, 0);
	lv_obj_set_style_text_color(ui->vfo_flags_lbl, ui_col(ui->pal->accent), 0);

	/* Sweeping-needle Analog S-Meter */
	ui->smeter = ui_smeter_create(ui->top_bar, ui->met.smeter_w, ui->met.smeter_h, ui->pal);

	/* Compact customizable top strip (L, R, DASH, TUNE, TX, MUTE, AF, IF/RF) */
	ui->top_strip = lv_obj_create(ui->top_bar);
	int32_t strip_w = ui->w - ui->met.vfo_w - ui->met.smeter_w - ui->met.pad * 6;
	lv_obj_set_size(ui->top_strip, strip_w, ui->met.top_bar_h - ui->met.pad * 2);
	style_clean_box(ui->top_strip, ui->pal->bg_dock_hdr, ui->pal->bg_dock_hdr, 0, 0);
	lv_obj_set_flex_flow(ui->top_strip, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->top_strip, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scroll_dir(ui->top_strip, LV_DIR_HOR);
	lv_obj_set_style_pad_gap(ui->top_strip, ui->hidpi ? 4 : 3, 0);

	int32_t bw = ui->met.top_btn_w;
	int32_t bh = ui->met.top_btn_h;
	int32_t w_dk = ui->hidpi ? 74 : (bw * 3) / 4;
	int32_t w_vr = ui->hidpi ? 82 : (bw * 5) / 6;
	ui->btn_dock_l = make_hw_btn(ui->top_strip, "DK", "L",    w_dk, bh, ui, ui->left_open, on_toggle_dock_l, ui);
	ui->btn_dock_r = make_hw_btn(ui->top_strip, "DK", "R",    w_dk, bh, ui, ui->right_open, on_toggle_dock_r, ui);
	ui->btn_dash   = make_hw_btn(ui->top_strip, "VW", "DASH", bw,   bh, ui, false, on_toggle_dash, ui);
	ui->btn_tune   = make_hw_btn(ui->top_strip, "CW", "TUNE", bw,   bh, ui, false, on_tune_btn, ui);
	ui->btn_tx     = make_hw_btn(ui->top_strip, "RF", "TX",   bw,   bh, ui, false, on_tx_btn, ui);
	ui->btn_mute   = make_hw_btn(ui->top_strip, "SP", "MUTE", bw,   bh, ui, false, on_mute_btn, ui);
	ui->btn_af     = make_hw_btn(ui->top_strip, "VR", "AF",   w_vr, bh, ui, false, on_af_btn, ui);
	const char *gain_lbl = rig_has_cap(&ui->caps, RIG_CAP_RF_GAIN) ? "RF" : "IF";
	ui->btn_gain   = make_hw_btn(ui->top_strip, "GN", gain_lbl, w_vr, bh, ui, false, on_gain_btn, ui);

	/* Body holding Left/Right IDE docks & Custom Dashboard */
	ui->body = lv_obj_create(ui->screen);
	style_clean_box(ui->body, ui->pal->bg_panel, ui->pal->bg_panel, 0, 0);
	lv_obj_set_flex_flow(ui->body, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_gap(ui->body, ui->met.gap, 0);
	lv_obj_clear_flag(ui->body, LV_OBJ_FLAG_SCROLLABLE);

	ui->dock_left = lv_obj_create(ui->body);
	style_clean_box(ui->dock_left, ui->pal->bg_panel, ui->pal->border_bezel, 1, 0);
	lv_obj_set_flex_flow(ui->dock_left, LV_FLEX_FLOW_COLUMN);
	lv_obj_clear_flag(ui->dock_left, LV_OBJ_FLAG_SCROLLABLE);
	ui->tabs_left = lv_obj_create(ui->dock_left);
	lv_obj_set_size(ui->tabs_left, LV_PCT(100), ui->met.tab_h);
	style_clean_box(ui->tabs_left, ui->pal->bg_dock_hdr, ui->pal->border_bezel, 1, 2);
	lv_obj_set_flex_flow(ui->tabs_left, LV_FLEX_FLOW_ROW);
	lv_obj_set_scroll_dir(ui->tabs_left, LV_DIR_HOR);
	ui->cont_left = lv_obj_create(ui->dock_left);
	style_clean_box(ui->cont_left, ui->pal->bg_panel, ui->pal->bg_panel, 0, 0);
	lv_obj_clear_flag(ui->cont_left, LV_OBJ_FLAG_SCROLLABLE);

	ui->dock_right = lv_obj_create(ui->body);
	style_clean_box(ui->dock_right, ui->pal->bg_panel, ui->pal->border_bezel, 1, 0);
	lv_obj_set_flex_flow(ui->dock_right, LV_FLEX_FLOW_COLUMN);
	lv_obj_clear_flag(ui->dock_right, LV_OBJ_FLAG_SCROLLABLE);
	ui->tabs_right = lv_obj_create(ui->dock_right);
	lv_obj_set_size(ui->tabs_right, LV_PCT(100), ui->met.tab_h);
	style_clean_box(ui->tabs_right, ui->pal->bg_dock_hdr, ui->pal->border_bezel, 1, 2);
	lv_obj_set_flex_flow(ui->tabs_right, LV_FLEX_FLOW_ROW);
	lv_obj_set_scroll_dir(ui->tabs_right, LV_DIR_HOR);
	ui->cont_right = lv_obj_create(ui->dock_right);
	style_clean_box(ui->cont_right, ui->pal->bg_panel, ui->pal->bg_panel, 0, 0);
	lv_obj_clear_flag(ui->cont_right, LV_OBJ_FLAG_SCROLLABLE);

	ui->dashboard = lv_obj_create(ui->body);
	style_clean_box(ui->dashboard, ui->pal->bg_panel, ui->pal->border_bezel, 1, 8);
	lv_obj_set_flex_flow(ui->dashboard, LV_FLEX_FLOW_COLUMN);
	lv_obj_t *dh = lv_label_create(ui->dashboard);
	lv_label_set_text(dh, "CUSTOM WIDGET DASHBOARD  (Toggle cards or reopen L / R docks)");
	lv_obj_set_style_text_font(dh, ui->met.font_small, 0);
	lv_obj_set_style_text_color(dh, ui_col(ui->pal->fg_legend), 0);
	ui->dash_grid = lv_obj_create(ui->dashboard);
	lv_obj_set_size(ui->dash_grid, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(ui->dash_grid, ui->pal->bg_recessed, ui->pal->border_bezel, 1, 6);
	lv_obj_set_flex_flow(ui->dash_grid, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_add_flag(ui->dashboard, LV_OBJ_FLAG_HIDDEN);

	/* Modules */
	build_modules(ui);

	/* Contextual Overlay FOCUS Strip (floats cleanly with ZERO reflow!) */
	ui->focus_overlay = lv_obj_create(ui->screen);
	lv_obj_set_pos(ui->focus_overlay, 12, ui->h - ui->met.focus_h - 8);
	lv_obj_set_size(ui->focus_overlay, ui->w - 24, ui->met.focus_h);
	style_clean_box(ui->focus_overlay, ui->pal->bg_dock_hdr, ui->pal->border_focus, 2, 6);
	lv_obj_set_flex_flow(ui->focus_overlay, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->focus_overlay, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_add_flag(ui->focus_overlay, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_FLOATING);

	ui->focus_lbl = lv_label_create(ui->focus_overlay);
	lv_obj_set_style_text_font(ui->focus_lbl, ui->met.font_value, 0);
	lv_obj_set_style_text_color(ui->focus_lbl, ui_col(ui->pal->led_active), 0);
	lv_label_set_text(ui->focus_lbl, "AF");

	int32_t fbtn_h = ui->met.focus_h - 16;

	lv_obj_t *dec_b = lv_button_create(ui->focus_overlay);
	lv_obj_set_size(dec_b, ui->hidpi ? 82 : 40, fbtn_h);
	style_clean_box(dec_b, ui->pal->bg_softkey, ui->pal->border_softkey, 1, 0);
	lv_obj_t *dl = lv_label_create(dec_b);
	lv_label_set_text(dl, "-");
	lv_obj_set_style_text_font(dl, ui->met.font_value, 0);
	lv_obj_set_style_text_color(dl, ui_col(ui->pal->fg_primary), 0);
	lv_obj_center(dl);
	lv_obj_set_user_data(dec_b, (void *)(intptr_t)-1);
	lv_obj_add_event_cb(dec_b, on_focus_step, LV_EVENT_CLICKED, ui);

	ui->focus_slider = lv_slider_create(ui->focus_overlay);
	lv_obj_set_height(ui->focus_slider, ui->hidpi ? 32 : 20);
	lv_obj_set_flex_grow(ui->focus_slider, 1);
	lv_obj_set_style_bg_color(ui->focus_slider, ui_col(ui->pal->bg_recessed), LV_PART_MAIN);
	lv_obj_set_style_bg_color(ui->focus_slider, ui_col(ui->pal->led_active), LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(ui->focus_slider, ui_col(ui->pal->fg_primary), LV_PART_KNOB);
	lv_obj_add_event_cb(ui->focus_slider, on_focus_slider, LV_EVENT_VALUE_CHANGED, ui);

	lv_obj_t *inc_b = lv_button_create(ui->focus_overlay);
	lv_obj_set_size(inc_b, ui->hidpi ? 82 : 40, fbtn_h);
	style_clean_box(inc_b, ui->pal->bg_softkey, ui->pal->border_softkey, 1, 0);
	lv_obj_t *il = lv_label_create(inc_b);
	lv_label_set_text(il, "+");
	lv_obj_set_style_text_font(il, ui->met.font_value, 0);
	lv_obj_set_style_text_color(il, ui_col(ui->pal->fg_primary), 0);
	lv_obj_center(il);
	lv_obj_set_user_data(inc_b, (void *)(intptr_t)1);
	lv_obj_add_event_cb(inc_b, on_focus_step, LV_EVENT_CLICKED, ui);

	ui->focus_val_lbl = lv_label_create(ui->focus_overlay);
	lv_obj_set_width(ui->focus_val_lbl, ui->hidpi ? 104 : 68);
	lv_obj_set_style_text_font(ui->focus_val_lbl, ui->met.font_value, 0);
	lv_obj_set_style_text_color(ui->focus_val_lbl, ui_col(ui->pal->fg_primary), 0);

	ui->focus_tog_btn = lv_button_create(ui->focus_overlay);
	lv_obj_set_size(ui->focus_tog_btn, ui->hidpi ? 92 : 46, fbtn_h);
	style_clean_box(ui->focus_tog_btn, ui->pal->bg_softkey_active, ui->pal->border_focus, 1, 0);
	ui->focus_tog_lbl = lv_label_create(ui->focus_tog_btn);
	lv_obj_set_style_text_font(ui->focus_tog_lbl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(ui->focus_tog_lbl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(ui->focus_tog_lbl);
	lv_obj_add_event_cb(ui->focus_tog_btn, on_focus_toggle, LV_EVENT_CLICKED, ui);

	lv_obj_t *xb = lv_button_create(ui->focus_overlay);
	lv_obj_set_size(xb, ui->hidpi ? 78 : 38, fbtn_h);
	style_clean_box(xb, ui->pal->tx_bg, ui->pal->border_softkey, 1, 0);
	lv_obj_t *xl = lv_label_create(xb);
	lv_label_set_text(xl, "X");
	lv_obj_set_style_text_font(xl, ui->hidpi ? ui->met.font_value : ui->met.font_small, 0);
	lv_obj_set_style_text_color(xl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(xl);
	lv_obj_add_event_cb(xb, on_focus_close, LV_EVENT_CLICKED, ui);

	/* Direct Frequency Keypad Overlay */
	ui->keypad_overlay = lv_obj_create(ui->screen);
	lv_obj_set_size(ui->keypad_overlay, ui->hidpi ? 430 : 260, ui->hidpi ? 460 : 290);
	lv_obj_center(ui->keypad_overlay);
	style_clean_box(ui->keypad_overlay, ui->pal->bg_dock_hdr, ui->pal->border_focus, 2, 8);
	lv_obj_set_flex_flow(ui->keypad_overlay, LV_FLEX_FLOW_COLUMN);
	lv_obj_add_flag(ui->keypad_overlay, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_FLOATING);

	ui->keypad_disp = lv_label_create(ui->keypad_overlay);
	lv_obj_set_width(ui->keypad_disp, LV_PCT(100));
	lv_label_set_text(ui->keypad_disp, "Enter kHz / MHz");
	lv_obj_set_style_text_font(ui->keypad_disp, ui->met.font_value, 0);
	lv_obj_set_style_text_color(ui->keypad_disp, ui_col(ui->pal->fg_vfo), 0);

	lv_obj_t *kg = lv_obj_create(ui->keypad_overlay);
	lv_obj_set_size(kg, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(kg, ui->pal->bg_panel, ui->pal->border_bezel, 1, ui->hidpi ? 6 : 4);
	lv_obj_set_style_pad_gap(kg, ui->hidpi ? 6 : 2, 0);
	lv_obj_set_flex_flow(kg, LV_FLEX_FLOW_ROW_WRAP);
	static const char *keys[] = { "7","8","9","CLR","4","5","6","X","1","2","3",".","0","00","ENT" };
	for (int i = 0; i < 15; i++) {
		lv_obj_t *kb = lv_button_create(kg);
		int32_t kw = ui->hidpi ? (!strcmp(keys[i], "ENT") ? 194 : 94) : (!strcmp(keys[i], "ENT") ? 110 : 52);
		int32_t kh = ui->hidpi ? 82 : 42;
		lv_obj_set_size(kb, kw, kh);
		style_clean_box(kb, !strcmp(keys[i], "ENT") ? ui->pal->bg_softkey_active : ui->pal->bg_softkey,
		                ui->pal->border_softkey, 1, 0);
		lv_obj_t *kl = lv_label_create(kb);
		lv_label_set_text(kl, keys[i]);
		if (ui->hidpi) lv_obj_set_style_text_font(kl, ui->met.font_value, 0);
		lv_obj_set_style_text_color(kl, ui_col(ui->pal->fg_primary), 0);
		lv_obj_center(kl);
		lv_obj_set_user_data(kb, (void *)keys[i]);
		lv_obj_add_event_cb(kb, on_keypad_key, LV_EVENT_CLICKED, ui);
	}

	rebuild_layout(ui);
	refresh_focus_overlay(ui);
}

/* --- Public API --- */
ui_console_t *ui_console_create(lv_obj_t *screen, rig_backend_t *backend,
                                int32_t width, int32_t height, bool hidpi,
                                ui_style_id_t initial_style)
{
	ui_console_t *ui = (ui_console_t *)calloc(1, sizeof(*ui));
	if (!ui) return NULL;
	ui->screen = screen;
	ui->backend = backend;
	ui->base_w = width;
	ui->base_h = height;
	ui->w = hidpi ? UI_TAB5_WIDTH : width;
	ui->h = hidpi ? UI_TAB5_HEIGHT : height;
	ui->hidpi = hidpi;
	ui->style_id = initial_style;
	ui->left_open = true;
	ui->right_open = true;
	ui->left_active = UI_MOD_PAN;
	ui->right_active = UI_MOD_MAIN;

	/* Default dock assignments */
	ui->mod_side[UI_MOD_PAN]   = 0;
	ui->mod_side[UI_MOD_DIGI]  = 0;
	ui->mod_side[UI_MOD_LOG]   = 0;
	ui->mod_side[UI_MOD_MAIN]  = 1;
	ui->mod_side[UI_MOD_DSPCW] = 1;
	ui->mod_side[UI_MOD_ALL]   = 1;
	ui->mod_side[UI_MOD_CMD]   = 1;
	ui->mod_side[UI_MOD_SET]   = 1;
	ui->mod_side[UI_MOD_EXT]   = 1;

	ui->dash_cards[UI_MOD_PAN] = true;
	ui->dash_cards[UI_MOD_MAIN] = true;

	if (backend && backend->ops) {
		backend->ops->get_caps(backend, &ui->caps);
		backend->ops->get_state(backend, &ui->state);
		backend->ops->get_meter(backend, &ui->meter);
		ui->last_state_ver = ui->state.state_version;
	}
	build_chrome(ui);
	return ui;
}

void ui_console_destroy(ui_console_t *ui)
{
	if (!ui) return;
	if (ui->pan) ui_panadapter_destroy(ui->pan);
	if (ui->smeter) ui_smeter_destroy(ui->smeter);
	free(ui->ext_swr_buf);
	free(ui);
}

void ui_console_set_profile_cb(ui_console_t *ui, ui_profile_switch_cb_t cb, void *user_data)
{
	if (!ui) return;
	ui->on_profile_switch = cb;
	ui->profile_ud = user_data;
}

void ui_console_set_hidpi_cb(ui_console_t *ui, ui_hidpi_cb_t cb, void *user_data)
{
	if (!ui) return;
	ui->on_hidpi_change = cb;
	ui->hidpi_ud = user_data;
}

static void free_child_drivers(ui_console_t *ui)
{
	if (ui->pan) { ui_panadapter_destroy(ui->pan); ui->pan = NULL; }
	if (ui->smeter) { ui_smeter_destroy(ui->smeter); ui->smeter = NULL; }
	free(ui->ext_swr_buf);
	ui->ext_swr_buf = NULL;
}

void ui_console_set_backend(ui_console_t *ui, rig_backend_t *backend)
{
	if (!ui || !backend) return;
	ui->backend = backend;
	ui->armed_tile = NULL;
	ui->picker_tile = NULL;
	backend->ops->get_caps(backend, &ui->caps);
	backend->ops->get_state(backend, &ui->state);
	backend->ops->get_meter(backend, &ui->meter);
	ui->last_state_ver = ui->state.state_version;
	free_child_drivers(ui);
	build_chrome(ui);
}

void ui_console_set_style(ui_console_t *ui, ui_style_id_t style)
{
	if (!ui || ui->style_id == style) return;
	ui->style_id = style;
	free_child_drivers(ui);
	build_chrome(ui);
}

ui_style_id_t ui_console_get_style(const ui_console_t *ui)
{
	return ui ? ui->style_id : UI_STYLE_ICOM_TFT;
}

void ui_console_set_hidpi(ui_console_t *ui, bool hidpi)
{
	if (!ui || ui->hidpi == hidpi) return;
	ui->hidpi = hidpi;
	ui->w = hidpi ? UI_TAB5_WIDTH : ui->base_w;
	ui->h = hidpi ? UI_TAB5_HEIGHT : ui->base_h;
	ui->min_tile_h_observed = 0;
	if (ui->on_hidpi_change)
		ui->on_hidpi_change(ui->hidpi_ud, ui->hidpi, ui->w, ui->h);
	free_child_drivers(ui);
	build_chrome(ui);
}

bool ui_console_get_hidpi(const ui_console_t *ui) { return ui ? ui->hidpi : false; }
int32_t ui_console_get_width(const ui_console_t *ui) { return ui ? ui->w : 0; }
int32_t ui_console_get_height(const ui_console_t *ui) { return ui ? ui->h : 0; }

void ui_console_set_dock_open(ui_console_t *ui, bool is_left, bool open)
{
	if (!ui) return;
	if (is_left) ui->left_open = open;
	else ui->right_open = open;
	rebuild_layout(ui);
}

void ui_console_move_active_tab(ui_console_t *ui, bool from_left)
{
	if (!ui) return;
	ui_module_id_t mod = from_left ? ui->left_active : ui->right_active;
	int8_t dst = from_left ? 1 : 0;
	ui->mod_side[mod] = dst;
	if (from_left) {
		ui->right_active = mod;
		ui->right_open = true;
		for (int i = 0; i < UI_MOD_COUNT; i++) {
			if (ui->mod_side[i] == 0) { ui->left_active = (ui_module_id_t)i; break; }
		}
	} else {
		ui->left_active = mod;
		ui->left_open = true;
		for (int i = 0; i < UI_MOD_COUNT; i++) {
			if (ui->mod_side[i] == 1) { ui->right_active = (ui_module_id_t)i; break; }
		}
	}
	rebuild_layout(ui);
}

void ui_console_open_tab(ui_console_t *ui, ui_module_id_t mod)
{
	if (!ui || mod < 0 || mod >= UI_MOD_COUNT) return;
	if (ui->mod_side[mod] == 0) {
		ui->left_active = mod;
		ui->left_open = true;
	} else {
		ui->right_active = mod;
		ui->right_open = true;
	}
	rebuild_layout(ui);
}

void ui_console_arm_tile_by_id(ui_console_t *ui, const char *tile_id)
{
	if (!ui || !tile_id) return;
	const ui_tile_def_t *t = ui_tiles_find(tile_id);
	if (!t || t->kind != UI_TILE_FOCUS) return;
	if (ui->armed_tile == t) {
		ui_console_disarm_focus(ui);
		return;
	}
	ui->armed_tile = t;
	if (ui->backend && ui->backend->ops->set_mfk_target)
		ui->backend->ops->set_mfk_target(ui->backend, t->id);
	refresh_focus_overlay(ui);
}

void ui_console_disarm_focus(ui_console_t *ui)
{
	if (!ui) return;
	bool was = (ui->armed_tile != NULL);
	ui->armed_tile = NULL;
	if (was && ui->backend && ui->backend->ops->set_mfk_target)
		ui->backend->ops->set_mfk_target(ui->backend, "AF");
	refresh_focus_overlay(ui);
}

void ui_console_show_keypad(ui_console_t *ui, bool show)
{
	if (!ui) return;
	ui->keypad_open = show;
	if (show) {
		ui->keypad_buf[0] = '\0';
		lv_label_set_text(ui->keypad_disp, "Enter kHz / MHz");
		lv_obj_clear_flag(ui->keypad_overlay, LV_OBJ_FLAG_HIDDEN);
		lv_obj_move_foreground(ui->keypad_overlay);
	} else {
		lv_obj_add_flag(ui->keypad_overlay, LV_OBJ_FLAG_HIDDEN);
	}
}

void ui_console_tick(ui_console_t *ui, uint64_t now_ms)
{
	if (!ui || !ui->backend) return;
	ui->backend->ops->poll(ui->backend, now_ms);
	ui->backend->ops->get_caps(ui->backend, &ui->caps);
	ui->backend->ops->get_state(ui->backend, &ui->state);
	ui->backend->ops->get_meter(ui->backend, &ui->meter);

	if (ui->smeter)
		ui_smeter_update(ui->smeter, &ui->meter, ui->caps.profile == RIG_PROFILE_QMX, now_ms);

	bool pan_visible = (ui->left_open && ui->left_active == UI_MOD_PAN) ||
	                   (ui->right_open && ui->right_active == UI_MOD_PAN);
	if (pan_visible && ui->pan) {
		ui->backend->ops->get_spectrum(ui->backend, &ui->spec);
		ui_panadapter_render(ui->pan, &ui->caps, &ui->state, &ui->spec);
	}

	if (ui->state.state_version != ui->last_state_ver) {
		ui->last_state_ver = ui->state.state_version;
		refresh_dynamic_labels(ui);
		refresh_focus_overlay(ui);
		for (int d = 0; d < 3; d++) {
			bool vis = (ui->left_open && ui->left_active == (ui_module_id_t)(UI_MOD_MAIN + d)) ||
			           (ui->right_open && ui->right_active == (ui_module_id_t)(UI_MOD_MAIN + d));
			if (vis) populate_deck(ui, d);
		}
	}
}

const char *ui_console_get_rig_id(const ui_console_t *ui) { return ui ? ui->caps.rig_id : ""; }
uint64_t ui_console_get_freq_hz(const ui_console_t *ui) { return ui ? ui->state.freq_hz : 0; }

int32_t ui_console_get_pan_span(const ui_console_t *ui)
{
	return (ui && ui->pan) ? ui_panadapter_get_span(ui->pan) : 0;
}

void ui_console_pan_reset(ui_console_t *ui)
{
	if (!ui || !ui->pan) return;
	ui_panadapter_reset_view(ui->pan, &ui->caps);
	refresh_dynamic_labels(ui);
}

void ui_console_handle_wheel(ui_console_t *ui, int32_t x, int32_t y, int32_t delta_y)
{
	if (!ui || delta_y == 0) return;

	bool pan_visible = (ui->left_open && ui->left_active == UI_MOD_PAN) ||
	                   (ui->right_open && ui->right_active == UI_MOD_PAN);
	if (pan_visible && ui->pan) {
		lv_obj_t *po = ui_panadapter_obj(ui->pan);
		if (po) {
			lv_obj_update_layout(ui->screen);
			lv_area_t pc;
			lv_obj_get_coords(po, &pc);
			if (x >= pc.x1 && x <= pc.x2 && y >= pc.y1 && y <= pc.y2) {
				float factor = (delta_y < 0) ? 0.80f : 1.25f;
				ui_panadapter_zoom_factor(ui->pan, factor, x - pc.x1);
				refresh_dynamic_labels(ui);
				return;
			}
		}
	}

	if (!ui->state.vfo_lock && ui->backend && ui->backend->ops->set_freq) {
		int64_t step = (ui->state.step_hz > 0) ? (int64_t)ui->state.step_hz : 100;
		int64_t delta = (delta_y < 0) ? step : -step;
		int64_t next_f = (int64_t)ui->state.freq_hz + delta;
		if (next_f < 100000) next_f = 100000;
		ui->backend->ops->set_freq(ui->backend, (uint64_t)next_f);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		refresh_dynamic_labels(ui);
	}
}

void ui_console_get_layout_stats(const ui_console_t *ui, ui_layout_stats_t *out)
{
	memset(out, 0, sizeof(*out));
	if (!ui) return;
	lv_obj_update_layout(ui->screen);

	out->left_dock_open = ui->left_open;
	out->right_dock_open = ui->right_open;
	out->dashboard_visible = !lv_obj_has_flag(ui->dashboard, LV_OBJ_FLAG_HIDDEN);
	out->focus_overlay_visible = !lv_obj_has_flag(ui->focus_overlay, LV_OBJ_FLAG_HIDDEN);
	out->min_softkey_h = (int)ui->min_tile_h_observed;
	out->active_deck_tile_count = ui->active_deck_tiles;

	/* Check top bar children for clipping / overlaps / forbidden STYLE button */
	lv_area_t bar_c;
	lv_obj_get_coords(ui->top_bar, &bar_c);
	uint32_t nb = lv_obj_get_child_count(ui->top_strip);
	lv_area_t rects[16];
	int rc = 0;
	for (uint32_t i = 0; i < nb && rc < 16; i++) {
		lv_obj_t *ch = lv_obj_get_child(ui->top_strip, i);
		lv_obj_get_coords(ch, &rects[rc]);
		if (rects[rc].x2 > bar_c.x2 + 2 || rects[rc].y2 > bar_c.y2 + 2)
			out->top_bar_clipped++;
		/* Check labels inside top bar button for "STYLE" */
		uint32_t nsub = lv_obj_get_child_count(ch);
		for (uint32_t j = 0; j < nsub; j++) {
			lv_obj_t *s = lv_obj_get_child(ch, j);
			if (lv_obj_check_type(s, &lv_label_class)) {
				const char *t = lv_label_get_text(s);
				if (t && strstr(t, "STYLE")) out->top_bar_has_style_btn = true;
			}
		}
		rc++;
	}
	out->visible_top_buttons = rc;
	for (int i = 0; i < rc; i++) {
		for (int j = i + 1; j < rc; j++) {
			bool ox = (rects[i].x1 < rects[j].x2) && (rects[j].x1 < rects[i].x2);
			bool oy = (rects[i].y1 < rects[j].y2) && (rects[j].y1 < rects[i].y2);
			if (ox && oy) out->top_bar_overlaps++;
		}
	}
}
