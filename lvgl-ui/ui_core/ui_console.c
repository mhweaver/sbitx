#include "ui_console.h"
#include "ui_osk.h"
#include "ui_panadapter.h"
#include "ui_smeter.h"
#include "ui_tiles.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UI_MAX_TOP_ITEMS  16
#define UI_MAX_DECK_TILES 40
#define UI_ID_SZ          16
#define UI_SWR_W          360
#define UI_SWR_H          140
#define UI_MAX_OSK_BINDS  24

static const char *const g_mod_names[UI_MOD_COUNT] = {
	"PAN", "DIGI", "MAIN", "DSP/CW", "LOG", "CMD", "SET", "EXT"
};

static const ui_module_id_t g_default_mod_order[UI_MOD_COUNT] = {
	UI_MOD_PAN, UI_MOD_LOG,
	UI_MOD_MAIN, UI_MOD_DSPCW, UI_MOD_DIGI, UI_MOD_CMD, UI_MOD_SET, UI_MOD_EXT
};

static const char *const g_default_top_items[] = {
	"DASH", "TUNE", "TX", "MUTE", "AF", "GAIN"
};

static const struct { const char *lbl; const char *tmpl; } g_digi_macros[] = {
	{ "CQ",      "CQ {CALL} {GRID}" },
	{ "CQ POTA", "CQ POTA {CALL} {POTA} {GRID}" },
	{ "CQ SOTA", "CQ SOTA {CALL} {SOTA}" },
	{ "CQ IOTA", "CQ IOTA {CALL} {IOTA}" },
	{ "73",      "73 DE {CALL} TU" },
};

typedef enum {
	UI_DRAG_NONE = 0,
	UI_DRAG_DECK_TILE,
	UI_DRAG_TOP_ITEM,
	UI_DRAG_DOCK_TAB,
} ui_drag_kind_t;

typedef struct {
	lv_obj_t *ta;
	const char *title;
	lv_keyboard_mode_t mode;
	bool keep_open;
	ui_osk_submit_cb_t on_submit;
} osk_bind_t;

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

	ui_profile_switch_cb_t on_profile_switch;
	void *profile_ud;
	ui_hidpi_cb_t on_hidpi_change;
	void *hidpi_ud;

	/* Wi-Fi state (pluggable Tab5 ESP32-C6 ops + built-in sim fallback) */
	const ui_wifi_ops_t *wifi_ops;
	void *wifi_ctx;
	ui_wifi_status_t sim_wifi_st;
	ui_wifi_ap_t wifi_aps[UI_WIFI_MAX_APS];
	int wifi_ap_count;
	bool wifi_show_pw;
	char wifi_ssid_buf[36];
	char wifi_pass_buf[64];

	/* Station settings feedback */
	char station_status[96];

	/* Dock layout & module visibility state */
	int8_t mod_side[UI_MOD_COUNT];
	ui_module_id_t mod_order[UI_MOD_COUNT];
	bool mod_hidden[UI_MOD_COUNT];
	bool show_move_btns;
	bool left_open;
	bool right_open;
	ui_module_id_t left_active;
	ui_module_id_t right_active;
	bool dash_cards[UI_MOD_COUNT];

	/* Configurable top-bar shortcuts (after pinned L and R) */
	char top_items[UI_MAX_TOP_ITEMS][UI_ID_SZ];
	int top_item_count;

	/* User-reorderable deck tile lists */
	char deck_order[2][UI_MAX_DECK_TILES][UI_ID_SZ];
	int deck_order_count[2];

	/* Deferred rebuild flags */
	bool dirty_layout;
	bool dirty_top;
	bool dirty_decks;
	bool dirty_logs;
	bool dirty_digis;
	bool dirty_set;

	/* Focus & picker state */
	const ui_tile_def_t *armed_tile;
	const ui_tile_def_t *picker_tile;
	bool keypad_open;
	char keypad_buf[20];
	int32_t min_tile_h_observed;
	int active_deck_tiles;

	/* LOG selection & edit modal state */
	int32_t selected_log_id;
	int32_t modal_log_id;
	bool modal_is_edit;
	rig_qso_row_t log_rows[32];
	int log_row_count;

	/* Live SWR sweep state */
	bool swr_sweeping;
	int swr_step;
	int swr_count;
	int swr_run_num;
	uint64_t swr_start_hz;
	uint64_t swr_stop_hz;
	char swr_band[8];
	rig_swr_point_t swr_pts[RIG_MAX_SWR_POINTS];

	/* Drag-and-drop long-press state with real-time reflow */
	lv_indev_t *ptr_indev;
	ui_drag_kind_t drag_kind;
	bool drag_suppress_click;
	int drag_deck_idx;
	int drag_from_idx;
	int32_t drag_grab_dx;
	int32_t drag_grab_dy;
	char drag_id[UI_ID_SZ];
	char drag_label[24];
	ui_module_id_t drag_mod;
	lv_obj_t *drag_src_obj;
	lv_obj_t *drag_top_placeholder;
	lv_obj_t *drag_ghost;
	lv_obj_t *drag_ghost_lbl;
	lv_obj_t *drag_trash;
	lv_obj_t *drag_trash_lbl;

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
	lv_obj_t *top_item_btns[UI_MAX_TOP_ITEMS];

	/* Body & docks */
	lv_obj_t *body;
	lv_obj_t *dock_left;
	lv_obj_t *dock_splitter;
	lv_obj_t *dock_splitter_grip;
	float dock_split;
	bool dock_splitting;
	lv_obj_t *tabs_left;
	lv_obj_t *cont_left;
	lv_obj_t *dock_right;
	lv_obj_t *tabs_right;
	lv_obj_t *cont_right;

	lv_obj_t *dashboard;
	lv_obj_t *dash_bar;
	lv_obj_t *dash_stage;

	/* Module roots */
	lv_obj_t *pan_wrap;
	lv_obj_t *pan_toolbar;
	lv_obj_t *pan_info_lbl;
	ui_panadapter_t *pan;

	lv_obj_t *digi_wrap;
	lv_obj_t *digi_list;
	lv_obj_t *digi_sel_lbl;
	lv_obj_t *digi_ta;

	lv_obj_t *deck_wrap[2];
	lv_obj_t *deck_grid[2];

	lv_obj_t *log_wrap;
	lv_obj_t *log_list;
	lv_obj_t *log_edit_btn;
	lv_obj_t *log_del_btn;

	lv_obj_t *cmd_wrap;
	lv_obj_t *cmd_ta;
	lv_obj_t *cmd_log_lbl;
	char cmd_hist[512];

	lv_obj_t *set_wrap;
	lv_obj_t *st_ta_call;
	lv_obj_t *st_ta_grid;
	lv_obj_t *st_ta_pota;
	lv_obj_t *st_ta_sota;
	lv_obj_t *st_ta_iota;
	lv_obj_t *st_status_lbl;
	lv_obj_t *wifi_status_lbl;
	lv_obj_t *wifi_ap_list;
	lv_obj_t *wifi_ta_ssid;
	lv_obj_t *wifi_ta_pass;

	lv_obj_t *ext_wrap;
	lv_obj_t *ext_swr_canvas;
	uint32_t *ext_swr_buf;
	lv_obj_t *ext_diag_lbl;

	/* Overlays */
	lv_obj_t *focus_overlay;
	lv_obj_t *focus_lbl;
	lv_obj_t *focus_val_lbl;
	lv_obj_t *focus_slider;
	lv_obj_t *focus_tog_btn;
	lv_obj_t *focus_tog_lbl;

	lv_obj_t *picker_overlay;
	lv_obj_t *picker_lbl;
	lv_obj_t *picker_opts_row;
	lv_obj_t *picker_close_btn;

	lv_obj_t *keypad_overlay;
	lv_obj_t *keypad_disp;

	lv_obj_t *log_modal;
	lv_obj_t *log_modal_title;
	lv_obj_t *log_ta_call;
	lv_obj_t *log_ta_rst_s;
	lv_obj_t *log_ta_rst_r;
	lv_obj_t *log_ta_grid;
	lv_obj_t *log_ta_notes;
	lv_obj_t *log_modal_del;

	ui_osk_t *osk;
	bool osk_enabled;
	lv_obj_t *focused_ta;
	lv_obj_t *ta_press_obj;
	lv_point_t ta_press_pt;
	osk_bind_t osk_binds[UI_MAX_OSK_BINDS];
	int osk_bind_count;
};

static void rebuild_layout(ui_console_t *ui);
static void rebuild_top_strip(ui_console_t *ui);
static void rebuild_set_tab(ui_console_t *ui);
static void refresh_dynamic_labels(ui_console_t *ui);
static void refresh_wifi_widgets(ui_console_t *ui);
static void populate_deck(ui_console_t *ui, int deck_idx);
static void refresh_focus_overlay(ui_console_t *ui);
static void refresh_picker_overlay(ui_console_t *ui);
static void refresh_logs(ui_console_t *ui);
static void refresh_digis(ui_console_t *ui);
static void draw_swr_sweep(ui_console_t *ui, int draw_count);
static void on_global_indev(lv_event_t *e);
static void build_chrome(ui_console_t *ui);
static void free_child_drivers(ui_console_t *ui);

/* --- Built-in simulated Wi-Fi fallback (used on WASM/desktop/tests) --- */
static int sim_wifi_scan(void *ctx, ui_wifi_ap_t *out, int max_aps)
{
	(void)ctx;
	static const ui_wifi_ap_t aps[] = {
		{ "ShackNet-5G",  -48, true  },
		{ "POTA-Hotspot", -57, true  },
		{ "FieldDay-AP",  -66, false },
		{ "QMX-Phone",    -72, true  },
	};
	int n = (int)(sizeof(aps) / sizeof(aps[0]));
	if (n > max_aps) n = max_aps;
	for (int i = 0; i < n; i++) out[i] = aps[i];
	return n;
}

static int sim_wifi_connect(void *ctx, const char *ssid, const char *password)
{
	ui_console_t *ui = (ui_console_t *)ctx;
	(void)password;
	if (!ssid || !ssid[0]) {
		snprintf(ui->sim_wifi_st.message, sizeof(ui->sim_wifi_st.message), "SSID required");
		return -1;
	}
	ui->sim_wifi_st.connected = true;
	snprintf(ui->sim_wifi_st.ssid, sizeof(ui->sim_wifi_st.ssid), "%s", ssid);
	snprintf(ui->sim_wifi_st.ip, sizeof(ui->sim_wifi_st.ip), "192.168.4.42");
	ui->sim_wifi_st.rssi_dbm = -54;
	snprintf(ui->sim_wifi_st.message, sizeof(ui->sim_wifi_st.message), "Connected (sim)");
	return 0;
}

static void sim_wifi_disconnect(void *ctx)
{
	ui_console_t *ui = (ui_console_t *)ctx;
	ui->sim_wifi_st.connected = false;
	ui->sim_wifi_st.ssid[0] = '\0';
	ui->sim_wifi_st.ip[0] = '\0';
	ui->sim_wifi_st.rssi_dbm = 0;
	snprintf(ui->sim_wifi_st.message, sizeof(ui->sim_wifi_st.message), "Disconnected");
}

static void sim_wifi_get_status(void *ctx, ui_wifi_status_t *out)
{
	ui_console_t *ui = (ui_console_t *)ctx;
	if (out) *out = ui->sim_wifi_st;
}

/* --- Helpers --- */
static void fmt_freq(uint64_t hz, char *out, size_t sz)
{
	uint64_t mhz = hz / 1000000ULL;
	uint64_t khz = (hz % 1000000ULL) / 1000ULL;
	uint64_t rem = hz % 1000ULL;
	snprintf(out, sz, "%02llu.%03llu.%03llu",
	         (unsigned long long)mhz, (unsigned long long)khz, (unsigned long long)rem);
}

static bool point_in_obj(lv_obj_t *o, int32_t x, int32_t y)
{
	if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
	lv_area_t a;
	lv_obj_get_coords(o, &a);
	return (x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2);
}

static bool obj_is_or_in_textarea(lv_obj_t *obj)
{
	lv_obj_t *cur = obj;
	while (cur) {
		if (lv_obj_check_type(cur, &lv_textarea_class)) return true;
		cur = lv_obj_get_parent(cur);
	}
	return false;
}

static bool obj_is_inside(lv_obj_t *parent, lv_obj_t *obj)
{
	if (!parent || !obj) return false;
	lv_obj_t *cur = obj;
	while (cur) {
		if (cur == parent) return true;
		cur = lv_obj_get_parent(cur);
	}
	return false;
}

static void expand_station_macros(const rig_state_t *st, const char *in, char *out, size_t sz)
{
	if (!out || sz == 0) return;
	out[0] = '\0';
	if (!in) return;
	size_t w = 0;
	const char *p = in;
	while (*p && w + 1 < sz) {
		const char *rep = NULL;
		size_t tok_len = 0;
		if (!strncmp(p, "{CALL}", 6))      { rep = (st && st->mycall[0])   ? st->mycall   : "N0CALL"; tok_len = 6; }
		else if (!strncmp(p, "{GRID}", 6)) { rep = (st && st->mygrid[0])   ? st->mygrid   : "AA00";   tok_len = 6; }
		else if (!strncmp(p, "{POTA}", 6)) { rep = (st && st->pota_ref[0]) ? st->pota_ref : "";       tok_len = 6; }
		else if (!strncmp(p, "{SOTA}", 6)) { rep = (st && st->sota_ref[0]) ? st->sota_ref : "";       tok_len = 6; }
		else if (!strncmp(p, "{IOTA}", 6)) { rep = (st && st->iota_ref[0]) ? st->iota_ref : "";       tok_len = 6; }
		if (tok_len > 0) {
			if (rep && rep[0]) {
				size_t rlen = strlen(rep);
				if (w + rlen >= sz) rlen = sz - w - 1;
				memcpy(out + w, rep, rlen);
				w += rlen;
			}
			p += tok_len;
			/* Collapse double space left behind by empty award token */
			if ((!rep || !rep[0]) && *p == ' ' && w > 0 && out[w - 1] == ' ') p++;
		} else {
			out[w++] = *p++;
		}
	}
	/* Trim trailing space */
	while (w > 0 && out[w - 1] == ' ') w--;
	out[w] = '\0';
}

static void apply_btn_press_style(lv_obj_t *btn, uint32_t bg)
{
	if (!btn) return;
	uint32_t r = (bg >> 16) & 0xFFu;
	uint32_t g = (bg >> 8) & 0xFFu;
	uint32_t b = bg & 0xFFu;
	uint32_t lum = (r * 299u + g * 587u + b * 114u) / 1000u;
	lv_color_t press_bg = (lum > 155u) ? lv_color_darken(ui_col(bg), LV_OPA_20)
	                                   : lv_color_lighten(ui_col(bg), LV_OPA_30);
	uint32_t press_bd = (lum > 155u) ? 0x0B5ED7u : 0xFFFFFFu;
	lv_obj_set_style_bg_color(btn, press_bg, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_PRESSED);
	lv_obj_set_style_border_color(btn, ui_col(press_bd), LV_STATE_PRESSED);
	lv_obj_set_style_border_width(btn, 2, LV_STATE_PRESSED);
	lv_obj_set_style_translate_y(btn, 1, LV_STATE_PRESSED);
}

static int32_t save_scroll_y(lv_obj_t *o)
{
	return (o && lv_obj_is_valid(o)) ? lv_obj_get_scroll_y(o) : 0;
}

static void restore_scroll_y(lv_obj_t *o, int32_t sy)
{
	if (sy > 0 && o && lv_obj_is_valid(o)) {
		lv_obj_update_layout(o);
		lv_obj_scroll_to_y(o, sy, LV_ANIM_OFF);
	}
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
	if (lv_obj_check_type(o, &lv_button_class)) apply_btn_press_style(o, bg);
}

static void style_textarea(lv_obj_t *ta, const ui_console_t *ui, int32_t h)
{
	const ui_palette_t *p = ui->pal;
	lv_obj_set_height(ta, h);
	lv_textarea_set_one_line(ta, true);
	lv_obj_set_style_bg_color(ta, ui_col(p->bg_recessed), 0);
	lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(ta, ui_col(p->border_bezel), 0);
	lv_obj_set_style_border_color(ta, ui_col(p->border_focus), LV_STATE_FOCUSED);
	lv_obj_set_style_border_width(ta, 1, 0);
	lv_obj_set_style_radius(ta, 2, 0);
	lv_obj_set_style_text_color(ta, ui_col(p->fg_primary), 0);
	lv_obj_set_style_text_font(ta, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(ta, ui_col(p->fg_legend), LV_PART_TEXTAREA_PLACEHOLDER);
	lv_obj_set_style_pad_hor(ta, 6, 0);
	lv_obj_set_style_pad_ver(ta, ui->hidpi ? 10 : 4, 0);
}

static lv_obj_t *make_hw_btn(lv_obj_t *parent, const char *legend, const char *val,
                             int32_t w, int32_t h, const ui_console_t *ui,
                             bool active, lv_event_cb_t cb, void *ud)
{
	const ui_palette_t *p = ui->pal;
	bool has_legend = (legend && legend[0] != '\0');
	lv_obj_t *btn = lv_button_create(parent);
	lv_obj_set_size(btn, w, h);
	style_clean_box(btn, active ? p->bg_softkey_active : p->bg_softkey,
	                active ? p->border_focus : p->border_softkey, 1, ui->hidpi ? 4 : 2);
	lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

	if (has_legend) {
		lv_obj_t *l = lv_label_create(btn);
		lv_label_set_text(l, legend);
		lv_obj_set_style_text_font(l, ui->met.font_label, 0);
		uint32_t leg_col = active ? (p->id == UI_STYLE_NIGHT_OPS ? 0xFFD0A8u : 0xCBE3FFu) : p->fg_legend;
		lv_obj_set_style_text_color(l, ui_col(leg_col), 0);
	} else {
		lv_obj_t *sp = lv_obj_create(btn);
		lv_obj_set_size(sp, 1, ui->hidpi ? 5 : 3);
		lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, 0);
		lv_obj_set_style_border_width(sp, 0, 0);
		lv_obj_set_style_pad_all(sp, 0, 0);
		lv_obj_clear_flag(sp, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
	}

	lv_obj_t *v = lv_label_create(btn);
	lv_label_set_text(v, val ? val : "");
	lv_obj_set_style_text_font(v, (ui->hidpi && w >= 120) ? ui->met.font_value : ui->met.font_small, 0);
	lv_obj_set_style_text_color(v, ui_col(active ? 0xFFFFFFu : p->fg_primary), 0);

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

static void band_edges_for_freq(uint64_t hz, uint64_t *start_hz, uint64_t *stop_hz, const char **band_name)
{
	if (hz < 4500000ULL)       { *start_hz = 3500000ULL;  *stop_hz = 4000000ULL;  *band_name = "80M"; }
	else if (hz < 6000000ULL)  { *start_hz = 5330000ULL;  *stop_hz = 5405000ULL;  *band_name = "60M"; }
	else if (hz < 8500000ULL)  { *start_hz = 7000000ULL;  *stop_hz = 7300000ULL;  *band_name = "40M"; }
	else if (hz < 12000000ULL) { *start_hz = 10100000ULL; *stop_hz = 10150000ULL; *band_name = "30M"; }
	else if (hz < 16000000ULL) { *start_hz = 14000000ULL; *stop_hz = 14350000ULL; *band_name = "20M"; }
	else if (hz < 19500000ULL) { *start_hz = 18068000ULL; *stop_hz = 18168000ULL; *band_name = "17M"; }
	else if (hz < 23000000ULL) { *start_hz = 21000000ULL; *stop_hz = 21450000ULL; *band_name = "15M"; }
	else if (hz < 26500000ULL) { *start_hz = 24890000ULL; *stop_hz = 24990000ULL; *band_name = "12M"; }
	else                       { *start_hz = 28000000ULL; *stop_hz = 29700000ULL; *band_name = "10M"; }
}

static const char *resolve_top_item_tile_id(const ui_console_t *ui, const char *id)
{
	if (!id) return "";
	if (!strcmp(id, "GAIN"))
		return rig_has_cap(&ui->caps, RIG_CAP_RF_GAIN) ? "RF_GAIN" : "IF";
	return id;
}

static const char *top_item_label(const ui_console_t *ui, const char *id)
{
	if (!strcmp(id, "DASH")) return "DASH";
	if (!strcmp(id, "TUNE")) return "TUNE";
	if (!strcmp(id, "TX"))   return "TX";
	if (!strcmp(id, "GAIN")) return rig_has_cap(&ui->caps, RIG_CAP_RF_GAIN) ? "RF" : "IF";
	const char *tid = resolve_top_item_tile_id(ui, id);
	const ui_tile_def_t *t = ui_tiles_find(tid);
	return t ? t->label : id;
}

static int32_t top_item_width(const ui_console_t *ui, const char *id)
{
	int32_t bw = ui->met.top_btn_w;
	if (ui->hidpi) {
		if (!strcmp(id, "AF") || !strcmp(id, "GAIN") || !strcmp(id, "RF_GAIN") || !strcmp(id, "IF"))
			return 82;
		return bw;
	}
	if (!strcmp(id, "AF") || !strcmp(id, "GAIN") || !strcmp(id, "RF_GAIN") || !strcmp(id, "IF"))
		return (bw * 5) / 6;
	return bw;
}

static void init_default_deck_orders(ui_console_t *ui)
{
	int total = 0;
	const ui_tile_def_t *all = ui_tiles_all(&total);
	for (int d = 0; d < 2; d++) {
		uint8_t bit = (d == 0) ? UI_DECK_MAIN : UI_DECK_DSPCW;
		int cnt = 0;
		for (int i = 0; i < total && cnt < UI_MAX_DECK_TILES; i++) {
			if (all[i].deck_mask & bit) {
				snprintf(ui->deck_order[d][cnt], UI_ID_SZ, "%s", all[i].id);
				cnt++;
			}
		}
		ui->deck_order_count[d] = cnt;
	}
}

static void reset_default_layout_state(ui_console_t *ui)
{
	ui->left_open = true;
	ui->right_open = true;
	ui->left_active = UI_MOD_PAN;
	ui->right_active = UI_MOD_MAIN;
	ui->show_move_btns = false;
	ui->dock_split = ui->hidpi ? 0.50f : 0.56f;

	for (int i = 0; i < UI_MOD_COUNT; i++) {
		ui->mod_order[i] = g_default_mod_order[i];
		ui->mod_hidden[i] = false;
		ui->mod_side[i] = 1;
		ui->dash_cards[i] = false;
	}
	ui->mod_side[UI_MOD_PAN] = 0;
	ui->mod_side[UI_MOD_LOG] = 0;
	ui->dash_cards[UI_MOD_PAN] = true;
	ui->dash_cards[UI_MOD_MAIN] = true;

	ui->top_item_count = (int)(sizeof(g_default_top_items) / sizeof(g_default_top_items[0]));
	for (int i = 0; i < ui->top_item_count; i++)
		snprintf(ui->top_items[i], UI_ID_SZ, "%s", g_default_top_items[i]);

	init_default_deck_orders(ui);
}

static void ensure_active_dock_valid(ui_console_t *ui, bool is_left)
{
	int8_t side = is_left ? 0 : 1;
	ui_module_id_t *act = is_left ? &ui->left_active : &ui->right_active;
	if (ui->mod_side[*act] == side && !ui->mod_hidden[*act]) return;
	for (int i = 0; i < UI_MOD_COUNT; i++) {
		ui_module_id_t m = ui->mod_order[i];
		if (ui->mod_side[m] == side && !ui->mod_hidden[m]) { *act = m; return; }
	}
	if (is_left) ui->left_open = false;
	else ui->right_open = false;
}

static void set_btn_active_visual(lv_obj_t *btn, uint32_t bg, uint32_t border, uint32_t led_col, uint32_t fg)
{
	if (!btn) return;
	lv_obj_set_style_bg_color(btn, ui_col(bg), 0);
	lv_obj_set_style_border_color(btn, ui_col(border), 0);
	apply_btn_press_style(btn, bg);
	uint32_t nc = lv_obj_get_child_count(btn);
	for (uint32_t i = 0; i < nc; i++) {
		lv_obj_t *ch = lv_obj_get_child(btn, i);
		if (lv_obj_check_type(ch, &lv_label_class)) lv_obj_set_style_text_color(ch, ui_col(fg), 0);
		else if (i == nc - 1) lv_obj_set_style_bg_color(ch, ui_col(led_col), 0);
	}
}

/* --- OSK binding & textarea focus management --- */
static void unfocus_ta(ui_console_t *ui)
{
	if (!ui || !ui->focused_ta) return;
	if (lv_obj_is_valid(ui->focused_ta)) {
		lv_obj_remove_state(ui->focused_ta, LV_STATE_FOCUSED);
		lv_obj_set_style_border_color(ui->focused_ta, ui_col(ui->pal->border_bezel), 0);
		lv_obj_set_style_border_width(ui->focused_ta, 1, 0);
	}
	ui->focused_ta = NULL;
}

static void prune_osk_binds_in(ui_console_t *ui, lv_obj_t *container)
{
	if (ui->focused_ta && (!lv_obj_is_valid(ui->focused_ta) || (container && obj_is_inside(container, ui->focused_ta)))) {
		ui->focused_ta = NULL;
	}
	if (ui->ta_press_obj && (!lv_obj_is_valid(ui->ta_press_obj) || (container && obj_is_inside(container, ui->ta_press_obj)))) {
		ui->ta_press_obj = NULL;
	}
	int w = 0;
	for (int i = 0; i < ui->osk_bind_count; i++) {
		lv_obj_t *ta = ui->osk_binds[i].ta;
		if (!ta || !lv_obj_is_valid(ta) || (container && obj_is_inside(container, ta))) continue;
		ui->osk_binds[w++] = ui->osk_binds[i];
	}
	ui->osk_bind_count = w;
}

static void focus_ta(ui_console_t *ui, lv_obj_t *ta, bool allow_osk)
{
	if (!ui || !ta || !lv_obj_is_valid(ta)) return;
	if (ui->focused_ta && ui->focused_ta != ta) unfocus_ta(ui);
	ui->focused_ta = ta;
	lv_obj_add_state(ta, LV_STATE_FOCUSED);
	lv_obj_set_style_border_color(ta, ui_col(ui->pal->border_focus), 0);
	lv_obj_set_style_border_width(ta, 2, 0);

	if (ui->picker_tile) { ui->picker_tile = NULL; refresh_picker_overlay(ui); }
	if (ui->armed_tile) ui_console_disarm_focus(ui);

	if (allow_osk && ui->osk_enabled && ui->osk) {
		for (int i = 0; i < ui->osk_bind_count; i++) {
			if (ui->osk_binds[i].ta == ta) {
				ui_osk_open(ui->osk, ta, ui->osk_binds[i].title,
				            ui->osk_binds[i].mode, ui->osk_binds[i].keep_open,
				            ui->osk_binds[i].on_submit, ui);
				return;
			}
		}
	} else if (ui->osk && ui_osk_is_open(ui->osk)) {
		ui_osk_close(ui->osk);
	}
}

static void on_ta_pressed(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui) return;
	lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(e);
	ui->ta_press_obj = ta;
	lv_indev_t *indev = lv_indev_active();
	if (!indev) indev = ui->ptr_indev;
	if (indev) lv_indev_get_point(indev, &ui->ta_press_pt);
}

static void on_ta_short_clicked(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui) return;
	lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(e);
	lv_indev_t *indev = lv_indev_active();
	if (!indev) indev = ui->ptr_indev;
	if (indev) {
		lv_point_t pt;
		lv_indev_get_point(indev, &pt);
		if (ui->ta_press_obj != ta) return;
		int32_t dist = abs(pt.x - ui->ta_press_pt.x) + abs(pt.y - ui->ta_press_pt.y);
		if (dist > 12) return;
	}
	ui->ta_press_obj = NULL;
	focus_ta(ui, ta, true);
}

static void bind_ta_osk(ui_console_t *ui, lv_obj_t *ta, const char *title,
                        lv_keyboard_mode_t mode, bool keep_open,
                        ui_osk_submit_cb_t on_submit)
{
	if (!ui || !ta) return;
	prune_osk_binds_in(ui, NULL);
	if (ui->osk_bind_count >= UI_MAX_OSK_BINDS) return;
	osk_bind_t *b = &ui->osk_binds[ui->osk_bind_count++];
	b->ta = ta;
	b->title = title;
	b->mode = mode;
	b->keep_open = keep_open;
	b->on_submit = on_submit;
	lv_obj_add_event_cb(ta, on_ta_pressed, LV_EVENT_PRESSED, ui);
	lv_obj_add_event_cb(ta, on_ta_short_clicked, LV_EVENT_SHORT_CLICKED, ui);
}

/* --- Submit callbacks --- */
static void submit_cmd_text(void *ud, lv_obj_t *ta)
{
	ui_console_t *ui = (ui_console_t *)ud;
	(void)ta;
	if (!ui || !ui->cmd_ta || !ui->backend || !ui->backend->ops->cmd_exec) return;
	const char *txt = lv_textarea_get_text(ui->cmd_ta);
	if (!txt || !txt[0]) return;
	char reply[128] = "";
	ui->backend->ops->cmd_exec(ui->backend, txt, reply, sizeof(reply));
	char line[192];
	snprintf(line, sizeof(line), "> %s\n%s\n", txt, reply);
	if (strlen(ui->cmd_hist) + strlen(line) >= sizeof(ui->cmd_hist)) ui->cmd_hist[0] = '\0';
	strncat(ui->cmd_hist, line, sizeof(ui->cmd_hist) - strlen(ui->cmd_hist) - 1);
	if (ui->cmd_log_lbl) lv_label_set_text(ui->cmd_log_lbl, ui->cmd_hist);
	lv_textarea_set_text(ui->cmd_ta, "");
}

static void submit_digi_text(void *ud, lv_obj_t *ta)
{
	ui_console_t *ui = (ui_console_t *)ud;
	(void)ta;
	if (!ui || !ui->digi_ta || !ui->backend) return;
	const char *raw = lv_textarea_get_text(ui->digi_ta);
	if (!raw || !raw[0]) return;
	char expanded[160];
	expand_station_macros(&ui->state, raw, expanded, sizeof(expanded));
	if (!expanded[0]) return;
	if (ui->backend->ops->digi_send) ui->backend->ops->digi_send(ui->backend, expanded);
	else if (ui->backend->ops->cw_send) ui->backend->ops->cw_send(ui->backend, expanded);
	lv_textarea_set_text(ui->digi_ta, "");
	ui->dirty_digis = true;
	refresh_digis(ui);
}

static void save_station_fields(ui_console_t *ui)
{
	if (!ui || !ui->backend || !ui->backend->ops->set_station) return;
	const char *call = ui->st_ta_call ? lv_textarea_get_text(ui->st_ta_call) : ui->state.mycall;
	const char *grid = ui->st_ta_grid ? lv_textarea_get_text(ui->st_ta_grid) : ui->state.mygrid;
	const char *pota = ui->st_ta_pota ? lv_textarea_get_text(ui->st_ta_pota) : ui->state.pota_ref;
	const char *sota = ui->st_ta_sota ? lv_textarea_get_text(ui->st_ta_sota) : ui->state.sota_ref;
	const char *iota = ui->st_ta_iota ? lv_textarea_get_text(ui->st_ta_iota) : ui->state.iota_ref;
	ui->backend->ops->set_station(ui->backend, call, grid, pota, sota, iota);
	ui->backend->ops->get_state(ui->backend, &ui->state);
	snprintf(ui->station_status, sizeof(ui->station_status), "Saved: %s %s%s%s%s%s%s%s",
	         ui->state.mycall, ui->state.mygrid,
	         ui->state.pota_ref[0] ? " POTA:" : "", ui->state.pota_ref,
	         ui->state.sota_ref[0] ? " SOTA:" : "", ui->state.sota_ref,
	         ui->state.iota_ref[0] ? " IOTA:" : "", ui->state.iota_ref);
	if (ui->st_status_lbl) lv_label_set_text(ui->st_status_lbl, ui->station_status);
}

static void submit_station_ta(void *ud, lv_obj_t *ta) { (void)ta; save_station_fields((ui_console_t *)ud); }
static void on_station_save_btn(lv_event_t *e) { save_station_fields((ui_console_t *)lv_event_get_user_data(e)); }

static void sync_wifi_buffers_from_tas(ui_console_t *ui)
{
	if (ui->wifi_ta_ssid)
		snprintf(ui->wifi_ssid_buf, sizeof(ui->wifi_ssid_buf), "%s", lv_textarea_get_text(ui->wifi_ta_ssid));
	if (ui->wifi_ta_pass)
		snprintf(ui->wifi_pass_buf, sizeof(ui->wifi_pass_buf), "%s", lv_textarea_get_text(ui->wifi_ta_pass));
}

static void on_wifi_scan_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	sync_wifi_buffers_from_tas(ui);
	ui_console_wifi_scan(ui);
	refresh_wifi_widgets(ui);
}

static void on_wifi_ap_pick(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	int idx = (int)(intptr_t)lv_obj_get_user_data(btn);
	if (idx >= 0 && idx < ui->wifi_ap_count) {
		snprintf(ui->wifi_ssid_buf, sizeof(ui->wifi_ssid_buf), "%s", ui->wifi_aps[idx].ssid);
		if (ui->wifi_ta_ssid) lv_textarea_set_text(ui->wifi_ta_ssid, ui->wifi_ssid_buf);
	}
}

static void on_wifi_pw_vis_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui->wifi_show_pw = !ui->wifi_show_pw;
	if (ui->wifi_ta_pass) lv_textarea_set_password_mode(ui->wifi_ta_pass, !ui->wifi_show_pw);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	lv_obj_t *lbl = lv_obj_get_child(btn, 0);
	if (lbl && lv_obj_check_type(lbl, &lv_label_class))
		lv_label_set_text(lbl, ui->wifi_show_pw ? "HIDE" : "SHOW");
}

static void on_wifi_connect_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	sync_wifi_buffers_from_tas(ui);
	ui_console_wifi_connect(ui, ui->wifi_ssid_buf, ui->wifi_pass_buf);
	refresh_wifi_widgets(ui);
}

static void on_wifi_disconnect_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui_console_wifi_disconnect(ui);
	refresh_wifi_widgets(ui);
}

static void submit_wifi_ta(void *ud, lv_obj_t *ta)
{
	ui_console_t *ui = (ui_console_t *)ud;
	(void)ta;
	sync_wifi_buffers_from_tas(ui);
	ui_console_wifi_connect(ui, ui->wifi_ssid_buf, ui->wifi_pass_buf);
	refresh_wifi_widgets(ui);
}

static void on_digi_macro_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	int idx = (int)(intptr_t)lv_obj_get_user_data(btn);
	if (idx < 0 || idx >= (int)(sizeof(g_digi_macros) / sizeof(g_digi_macros[0]))) return;
	char expanded[128];
	expand_station_macros(&ui->state, g_digi_macros[idx].tmpl, expanded, sizeof(expanded));
	if (ui->digi_ta) lv_textarea_set_text(ui->digi_ta, expanded);
}

static void close_log_modal(ui_console_t *ui)
{
	if (ui->osk && ui_osk_is_open(ui->osk)) ui_osk_close(ui->osk);
	if (ui->log_modal) lv_obj_add_flag(ui->log_modal, LV_OBJ_FLAG_HIDDEN);
}

static void save_log_modal(ui_console_t *ui)
{
	if (!ui || !ui->backend) return;
	const char *call = lv_textarea_get_text(ui->log_ta_call);
	const char *rst_s = lv_textarea_get_text(ui->log_ta_rst_s);
	const char *rst_r = lv_textarea_get_text(ui->log_ta_rst_r);
	const char *grid = lv_textarea_get_text(ui->log_ta_grid);
	const char *notes = lv_textarea_get_text(ui->log_ta_notes);
	if (!call || !call[0]) return;
	if (ui->modal_is_edit && ui->backend->ops->log_update) {
		ui->backend->ops->log_update(ui->backend, ui->modal_log_id,
		                             call, rst_s ? rst_s : "", rst_r ? rst_r : "",
		                             grid ? grid : "", notes ? notes : "");
	} else if (ui->backend->ops->log_add) {
		ui->backend->ops->log_add(ui->backend, call,
		                          rst_s && rst_s[0] ? rst_s : "599",
		                          rst_r && rst_r[0] ? rst_r : "599",
		                          grid ? grid : "", notes ? notes : "");
	}
	close_log_modal(ui);
	refresh_logs(ui);
}

static void open_log_modal(ui_console_t *ui, bool is_edit)
{
	if (!ui || !ui->log_modal) return;
	ui->modal_is_edit = is_edit;
	if (is_edit) {
		const rig_qso_row_t *sel = NULL;
		for (int i = 0; i < ui->log_row_count; i++) {
			if (ui->log_rows[i].id == ui->selected_log_id) { sel = &ui->log_rows[i]; break; }
		}
		if (!sel) return;
		ui->modal_log_id = sel->id;
		lv_label_set_text(ui->log_modal_title, "EDIT QSO");
		lv_textarea_set_text(ui->log_ta_call, sel->call);
		lv_textarea_set_text(ui->log_ta_rst_s, sel->rst_sent);
		lv_textarea_set_text(ui->log_ta_rst_r, sel->rst_rcvd);
		lv_textarea_set_text(ui->log_ta_grid, sel->grid);
		lv_textarea_set_text(ui->log_ta_notes, sel->comments);
		lv_obj_clear_flag(ui->log_modal_del, LV_OBJ_FLAG_HIDDEN);
	} else {
		ui->modal_log_id = -1;
		lv_label_set_text(ui->log_modal_title, "NEW QSO");
		lv_textarea_set_text(ui->log_ta_call, "");
		lv_textarea_set_text(ui->log_ta_rst_s, "599");
		lv_textarea_set_text(ui->log_ta_rst_r, "599");
		lv_textarea_set_text(ui->log_ta_grid, ui->state.mygrid);
		lv_textarea_set_text(ui->log_ta_notes, "");
		lv_obj_add_flag(ui->log_modal_del, LV_OBJ_FLAG_HIDDEN);
	}
	lv_obj_clear_flag(ui->log_modal, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground(ui->log_modal);
}

static void submit_log_field(void *ud, lv_obj_t *ta) { (void)ta; save_log_modal((ui_console_t *)ud); }

/* --- Real-time animated drag-and-drop with dynamic sibling reflow --- */
static void remove_top_placeholder(ui_console_t *ui)
{
	if (ui->drag_top_placeholder && lv_obj_is_valid(ui->drag_top_placeholder)) {
		lv_obj_delete(ui->drag_top_placeholder);
	}
	ui->drag_top_placeholder = NULL;
}

static void style_src_as_slot(ui_console_t *ui, lv_obj_t *obj, bool is_slot)
{
	if (!obj || !lv_obj_is_valid(obj)) return;
	if (is_slot) {
		lv_obj_set_style_opa(obj, LV_OPA_30, 0);
		lv_obj_set_style_border_color(obj, ui_col(ui->pal->border_focus), 0);
		lv_obj_set_style_border_width(obj, 2, 0);
	} else {
		lv_obj_set_style_opa(obj, LV_OPA_COVER, 0);
		lv_obj_set_style_border_width(obj, 1, 0);
	}
}

static void on_drag_src_event(lv_event_t *e);

static void position_drag_ghost(ui_console_t *ui, int32_t x, int32_t y)
{
	if (!ui || !ui->drag_ghost) return;
	int32_t gw = lv_obj_get_width(ui->drag_ghost);
	int32_t gh = lv_obj_get_height(ui->drag_ghost);
	int32_t gx = x - ui->drag_grab_dx - gw / 2;
	int32_t gy = y - ui->drag_grab_dy - gh / 2 - 8;
	if (gx < 0) gx = 0;
	if (gy < 0) gy = 0;
	if (ui->w > gw && gx > ui->w - gw) gx = ui->w - gw;
	if (ui->h > gh && gy > ui->h - gh) gy = ui->h - gh;
	lv_obj_set_pos(ui->drag_ghost, gx, gy);
}

static void start_drag(ui_console_t *ui, ui_drag_kind_t kind, lv_obj_t *src_obj,
                       const char *label, int deck_idx, int from_idx,
                       const char *id, ui_module_id_t mod)
{
	if (!ui || !ui->drag_ghost || !src_obj) return;
	ui->drag_kind = kind;
	ui->drag_suppress_click = true;
	ui->drag_deck_idx = deck_idx;
	ui->drag_from_idx = from_idx;
	ui->drag_mod = mod;
	ui->drag_src_obj = src_obj;
	snprintf(ui->drag_id, sizeof(ui->drag_id), "%s", id ? id : "");
	snprintf(ui->drag_label, sizeof(ui->drag_label), "%s", label ? label : "");

	/* Prevent scrollable ancestors from hijacking the drag gesture */
	lv_obj_clear_flag(src_obj, LV_OBJ_FLAG_SCROLL_CHAIN);
	/* LVGL v9.2.2 only delivers LV_EVENT_PRESSING to the pressed widget, not indev callbacks */
	lv_obj_add_event_cb(src_obj, on_drag_src_event, LV_EVENT_PRESSING, ui);
	lv_obj_add_event_cb(src_obj, on_drag_src_event, LV_EVENT_RELEASED, ui);
	lv_obj_add_event_cb(src_obj, on_drag_src_event, LV_EVENT_PRESS_LOST, ui);

	lv_area_t sa;
	lv_obj_get_coords(src_obj, &sa);
	int32_t sw = lv_obj_get_width(src_obj);
	int32_t sh = lv_obj_get_height(src_obj);
	if (sw < 64) sw = 64;
	if (sh < 34) sh = 34;
	lv_obj_set_size(ui->drag_ghost, sw + 6, sh + 6);
	lv_obj_set_style_bg_color(ui->drag_ghost, ui_col(ui->pal->bg_softkey_active), 0);
	lv_obj_set_style_border_color(ui->drag_ghost, ui_col(ui->pal->border_focus), 0);
	lv_label_set_text(ui->drag_ghost_lbl, ui->drag_label);

	/* Compute grab offset relative to source center so ghost lifts cleanly without jumping */
	lv_point_t pt;
	lv_indev_t *indev = lv_indev_active();
	if (!indev) indev = ui->ptr_indev;
	if (indev) {
		lv_indev_get_point(indev, &pt);
	} else {
		pt.x = (sa.x1 + sa.x2) / 2;
		pt.y = (sa.y1 + sa.y2) / 2;
	}
	int32_t dx = pt.x - (sa.x1 + sa.x2) / 2;
	int32_t dy = pt.y - (sa.y1 + sa.y2) / 2;
	if (dx < -sw / 2) dx = -sw / 2;
	if (dx >  sw / 2) dx =  sw / 2;
	if (dy < -sh / 2) dy = -sh / 2;
	if (dy >  sh / 2) dy =  sh / 2;
	ui->drag_grab_dx = dx;
	ui->drag_grab_dy = dy;

	position_drag_ghost(ui, pt.x, pt.y);
	lv_obj_clear_flag(ui->drag_ghost, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground(ui->drag_ghost);

	/* Dim original slot so user clearly sees the drop gap */
	style_src_as_slot(ui, src_obj, true);

	if (kind == UI_DRAG_TOP_ITEM && ui->drag_trash) {
		lv_obj_clear_flag(ui->drag_trash, LV_OBJ_FLAG_HIDDEN);
		lv_obj_move_foreground(ui->drag_trash);
	}
	if (ui->osk && ui_osk_is_open(ui->osk)) ui_osk_close(ui->osk);
}

static int32_t find_insert_idx_hor(lv_obj_t *bar, lv_obj_t *skip, int32_t x, int32_t min_idx, bool stop_at_neg_ud)
{
	uint32_t nc = lv_obj_get_child_count(bar);
	int32_t idx = min_idx;
	for (uint32_t i = (uint32_t)min_idx; i < nc; i++) {
		lv_obj_t *ch = lv_obj_get_child(bar, i);
		if (stop_at_neg_ud && (intptr_t)lv_obj_get_user_data(ch) < 0) break;
		if (ch == skip) continue;
		lv_area_t a;
		lv_obj_get_coords(ch, &a);
		if (x < (a.x1 + a.x2) / 2) return idx;
		idx++;
	}
	return idx;
}

static void update_drag_visual(ui_console_t *ui, int32_t x, int32_t y)
{
	if (!ui || ui->drag_kind == UI_DRAG_NONE || !ui->drag_ghost) return;
	position_drag_ghost(ui, x, y);
	lv_obj_move_foreground(ui->drag_ghost);

	if (ui->drag_kind == UI_DRAG_DECK_TILE) {
		if (y <= ui->met.top_bar_h + 18 && ui->top_strip) {
			/* Hovering top bar: show live glowing placeholder so top buttons part cleanly */
			char gtxt[40];
			snprintf(gtxt, sizeof(gtxt), "+ %s", ui->drag_label);
			lv_label_set_text(ui->drag_ghost_lbl, gtxt);
			lv_obj_set_style_bg_color(ui->drag_ghost, ui_col(ui->pal->bg_softkey_active), 0);

			bool created = false;
			if (!ui->drag_top_placeholder || !lv_obj_is_valid(ui->drag_top_placeholder)) {
				ui->drag_top_placeholder = lv_obj_create(ui->top_strip);
				lv_obj_set_size(ui->drag_top_placeholder, ui->met.top_btn_w, ui->met.top_btn_h);
				style_clean_box(ui->drag_top_placeholder, ui->pal->bg_softkey_active, ui->pal->border_focus, 2, 0);
				lv_obj_set_style_bg_opa(ui->drag_top_placeholder, LV_OPA_40, 0);
				lv_obj_clear_flag(ui->drag_top_placeholder, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
				created = true;
			}
			int32_t target = find_insert_idx_hor(ui->top_strip, ui->drag_top_placeholder, x, 2, false);
			if (created || lv_obj_get_index(ui->drag_top_placeholder) != target) {
				lv_obj_move_to_index(ui->drag_top_placeholder, target);
				lv_obj_update_layout(ui->top_strip);
			}
		} else {
			if (ui->drag_top_placeholder && lv_obj_is_valid(ui->drag_top_placeholder)) {
				remove_top_placeholder(ui);
				if (ui->top_strip) lv_obj_update_layout(ui->top_strip);
			}
			lv_label_set_text(ui->drag_ghost_lbl, ui->drag_label);
			/* Dynamically reorder sibling deck tiles as finger moves */
			int d = ui->drag_deck_idx;
			if (d >= 0 && d < 2 && ui->deck_grid[d] && ui->drag_src_obj && lv_obj_is_valid(ui->drag_src_obj)) {
				uint32_t cnt = lv_obj_get_child_count(ui->deck_grid[d]);
				bool matched = false;
				for (uint32_t i = 0; i < cnt; i++) {
					lv_obj_t *ch = lv_obj_get_child(ui->deck_grid[d], i);
					if (ch == ui->drag_src_obj) continue;
					lv_area_t a;
					lv_obj_get_coords(ch, &a);
					if (x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2) {
						if (lv_obj_get_index(ui->drag_src_obj) != (int32_t)i) {
							lv_obj_move_to_index(ui->drag_src_obj, (int32_t)i);
							lv_obj_update_layout(ui->deck_grid[d]);
						}
						matched = true;
						break;
					}
				}
				if (!matched && cnt > 0 && point_in_obj(ui->deck_grid[d], x, y)) {
					lv_obj_t *last = lv_obj_get_child(ui->deck_grid[d], cnt - 1);
					lv_area_t la;
					lv_obj_get_coords(last, &la);
					if (y > la.y2 || (y >= la.y1 && x > la.x2)) {
						if (lv_obj_get_index(ui->drag_src_obj) != (int32_t)(cnt - 1)) {
							lv_obj_move_to_index(ui->drag_src_obj, (int32_t)(cnt - 1));
							lv_obj_update_layout(ui->deck_grid[d]);
						}
					}
				}
			}
		}
	} else if (ui->drag_kind == UI_DRAG_TOP_ITEM) {
		bool over_trash = (ui->drag_trash && point_in_obj(ui->drag_trash, x, y)) || (y > ui->met.top_bar_h + 24);
		if (ui->drag_trash) {
			lv_obj_set_style_border_color(ui->drag_trash,
			                              ui_col(over_trash ? 0xFFFFFFu : ui->pal->border_focus), 0);
		}
		if (over_trash) {
			if (ui->drag_src_obj && lv_obj_is_valid(ui->drag_src_obj) &&
			    !lv_obj_has_flag(ui->drag_src_obj, LV_OBJ_FLAG_HIDDEN)) {
				lv_obj_add_flag(ui->drag_src_obj, LV_OBJ_FLAG_HIDDEN);
				if (ui->top_strip) lv_obj_update_layout(ui->top_strip);
			}
			char gtxt[40];
			snprintf(gtxt, sizeof(gtxt), LV_SYMBOL_TRASH " %s", ui->drag_label);
			lv_label_set_text(ui->drag_ghost_lbl, gtxt);
			lv_obj_set_style_bg_color(ui->drag_ghost, ui_col(ui->pal->tx_bg), 0);
		} else {
			if (ui->drag_src_obj && lv_obj_is_valid(ui->drag_src_obj)) {
				bool unhid = false;
				if (lv_obj_has_flag(ui->drag_src_obj, LV_OBJ_FLAG_HIDDEN)) {
					lv_obj_clear_flag(ui->drag_src_obj, LV_OBJ_FLAG_HIDDEN);
					unhid = true;
				}
				int32_t target = find_insert_idx_hor(ui->top_strip, ui->drag_src_obj, x, 2, false);
				if (unhid || lv_obj_get_index(ui->drag_src_obj) != target) {
					lv_obj_move_to_index(ui->drag_src_obj, target);
					lv_obj_update_layout(ui->top_strip);
				}
			}
			lv_label_set_text(ui->drag_ghost_lbl, ui->drag_label);
			lv_obj_set_style_bg_color(ui->drag_ghost, ui_col(ui->pal->bg_softkey_active), 0);
		}
	} else if (ui->drag_kind == UI_DRAG_DOCK_TAB && ui->drag_src_obj && lv_obj_is_valid(ui->drag_src_obj)) {
		lv_obj_t *old_bar = lv_obj_get_parent(ui->drag_src_obj);
		lv_obj_t *dst_bar = old_bar;
		if (point_in_obj(ui->dock_left, x, y) || point_in_obj(ui->tabs_left, x, y)) dst_bar = ui->tabs_left;
		else if (point_in_obj(ui->dock_right, x, y) || point_in_obj(ui->tabs_right, x, y)) dst_bar = ui->tabs_right;
		if (dst_bar && dst_bar != old_bar) {
			lv_obj_set_parent(ui->drag_src_obj, dst_bar);
			if (old_bar) lv_obj_update_layout(old_bar);
			lv_obj_update_layout(dst_bar);
		}
		if (dst_bar) {
			int32_t target = find_insert_idx_hor(dst_bar, ui->drag_src_obj, x, 0, true);
			if (lv_obj_get_index(ui->drag_src_obj) != target) {
				lv_obj_move_to_index(ui->drag_src_obj, target);
				lv_obj_update_layout(dst_bar);
			}
		}
	}
}

static void finish_drag(ui_console_t *ui, int32_t x, int32_t y)
{
	if (!ui || ui->drag_kind == UI_DRAG_NONE) return;
	ui_drag_kind_t kind = ui->drag_kind;
	ui->drag_kind = UI_DRAG_NONE;

	if (ui->drag_ghost) lv_obj_add_flag(ui->drag_ghost, LV_OBJ_FLAG_HIDDEN);
	if (ui->drag_trash) lv_obj_add_flag(ui->drag_trash, LV_OBJ_FLAG_HIDDEN);

	if (ui->drag_src_obj && lv_obj_is_valid(ui->drag_src_obj)) {
		lv_obj_remove_event_cb_with_user_data(ui->drag_src_obj, on_drag_src_event, ui);
		lv_obj_add_flag(ui->drag_src_obj, LV_OBJ_FLAG_SCROLL_CHAIN);
		lv_obj_clear_flag(ui->drag_src_obj, LV_OBJ_FLAG_HIDDEN);
		style_src_as_slot(ui, ui->drag_src_obj, false);
	}

	if (kind == UI_DRAG_DECK_TILE) {
		if (ui->drag_top_placeholder && lv_obj_is_valid(ui->drag_top_placeholder)) {
			int32_t p_idx = lv_obj_get_index(ui->drag_top_placeholder) - 2;
			if (p_idx < 0) p_idx = 0;
			remove_top_placeholder(ui);
			const char *tid = ui->drag_id;
			if (!strcmp(tid, "RF_GAIN") || !strcmp(tid, "IF")) tid = "GAIN";
			ui_console_top_bar_add(ui, tid, p_idx);
		} else {
			/* Commit WYSIWYG order from live deck_grid children */
			int d = ui->drag_deck_idx;
			if (d >= 0 && d < 2 && ui->deck_grid[d]) {
				char vis_ids[UI_MAX_DECK_TILES][UI_ID_SZ];
				int vn = 0;
				uint32_t cnt = lv_obj_get_child_count(ui->deck_grid[d]);
				for (uint32_t i = 0; i < cnt && vn < UI_MAX_DECK_TILES; i++) {
					const ui_tile_def_t *t = (const ui_tile_def_t *)lv_obj_get_user_data(lv_obj_get_child(ui->deck_grid[d], i));
					if (t) snprintf(vis_ids[vn++], UI_ID_SZ, "%s", t->id);
				}
				/* Append any deck tiles currently hidden by rig capability mask */
				for (int i = 0; i < ui->deck_order_count[d] && vn < UI_MAX_DECK_TILES; i++) {
					bool seen = false;
					for (int k = 0; k < vn; k++) {
						if (!strcmp(vis_ids[k], ui->deck_order[d][i])) { seen = true; break; }
					}
					if (!seen) snprintf(vis_ids[vn++], UI_ID_SZ, "%s", ui->deck_order[d][i]);
				}
				for (int i = 0; i < vn; i++) snprintf(ui->deck_order[d][i], UI_ID_SZ, "%s", vis_ids[i]);
				ui->deck_order_count[d] = vn;
				ui->dirty_decks = true;
			}
		}
	} else if (kind == UI_DRAG_TOP_ITEM) {
		bool drop_trash = (ui->drag_trash && point_in_obj(ui->drag_trash, x, y)) || (y > ui->met.top_bar_h + 24);
		if (drop_trash) {
			ui_console_top_bar_remove(ui, ui->drag_id);
		} else if (ui->top_strip) {
			/* Commit WYSIWYG order from live top_strip children (index >= 2) */
			char new_items[UI_MAX_TOP_ITEMS][UI_ID_SZ];
			int nn = 0;
			uint32_t nc = lv_obj_get_child_count(ui->top_strip);
			for (uint32_t i = 2; i < nc && nn < UI_MAX_TOP_ITEMS; i++) {
				int oi = (int)(intptr_t)lv_obj_get_user_data(lv_obj_get_child(ui->top_strip, i));
				if (oi >= 0 && oi < ui->top_item_count)
					snprintf(new_items[nn++], UI_ID_SZ, "%s", ui->top_items[oi]);
			}
			for (int i = 0; i < nn; i++) snprintf(ui->top_items[i], UI_ID_SZ, "%s", new_items[i]);
			ui->top_item_count = nn;
			ui->dirty_top = true;
		}
	} else if (kind == UI_DRAG_DOCK_TAB && ui->drag_src_obj && lv_obj_is_valid(ui->drag_src_obj)) {
		lv_obj_t *bar = lv_obj_get_parent(ui->drag_src_obj);
		int8_t dst_side = (bar == ui->tabs_left) ? 0 : 1;
		ui_module_id_t m = ui->drag_mod;
		if (m >= 0 && m < UI_MOD_COUNT) {
			ui->mod_side[m] = dst_side;
			if (dst_side == 0) { ui->left_active = m; ui->left_open = true; ensure_active_dock_valid(ui, false); }
			else { ui->right_active = m; ui->right_open = true; ensure_active_dock_valid(ui, true); }
		}
		/* Commit tab order from both bars + preserve hidden modules */
		ui_module_id_t new_ord[UI_MOD_COUNT];
		int on = 0;
		for (int s = 0; s < 2; s++) {
			lv_obj_t *b = (s == 0) ? ui->tabs_left : ui->tabs_right;
			if (!b) continue;
			uint32_t nc = lv_obj_get_child_count(b);
			for (uint32_t i = 0; i < nc && on < UI_MOD_COUNT; i++) {
				intptr_t cid = (intptr_t)lv_obj_get_user_data(lv_obj_get_child(b, i));
				if (cid >= 0 && cid < UI_MOD_COUNT) new_ord[on++] = (ui_module_id_t)cid;
			}
		}
		for (int i = 0; i < UI_MOD_COUNT && on < UI_MOD_COUNT; i++) {
			bool seen = false;
			for (int k = 0; k < on; k++) if (new_ord[k] == ui->mod_order[i]) { seen = true; break; }
			if (!seen) new_ord[on++] = ui->mod_order[i];
		}
		for (int i = 0; i < on; i++) ui->mod_order[i] = new_ord[i];
		ui->dirty_layout = true;
	}

	ui->drag_src_obj = NULL;
}

static void on_drag_src_event(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui || ui->drag_kind == UI_DRAG_NONE) return;
	lv_indev_t *indev = lv_indev_active();
	if (!indev) indev = ui->ptr_indev;
	lv_point_t pt = {0, 0};
	if (indev) lv_indev_get_point(indev, &pt);
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_PRESSING) {
		update_drag_visual(ui, pt.x, pt.y);
	} else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		finish_drag(ui, pt.x, pt.y);
	}
}

static void on_global_indev(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui) return;
	lv_indev_t *indev = (lv_indev_t *)lv_event_get_target(e);
	lv_event_code_t code = lv_event_get_code(e);
	lv_point_t pt;
	lv_indev_get_point(indev, &pt);

	if (code == LV_EVENT_PRESSED) {
		ui->drag_suppress_click = false;
		lv_obj_t *hit = lv_indev_search_obj(ui->screen, &pt);
		bool in_osk = (ui->osk && ui_osk_is_open(ui->osk) && ui_osk_contains_obj(ui->osk, hit));
		if (!in_osk && !obj_is_or_in_textarea(hit)) {
			if (ui->osk && ui_osk_is_open(ui->osk)) ui_osk_close(ui->osk);
			unfocus_ta(ui);
		}
	} else if (code == LV_EVENT_RELEASED) {
		if (ui->drag_kind != UI_DRAG_NONE) finish_drag(ui, pt.x, pt.y);
	}
}

/* --- Event handlers --- */
static void on_pan_tune(void *ud, uint64_t new_hz)
{
	ui_console_t *ui = (ui_console_t *)ud;
	if (ui->backend && ui->backend->ops->set_freq && !ui->state.vfo_lock) {
		ui->backend->ops->set_freq(ui->backend, new_hz);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		refresh_dynamic_labels(ui);
	}
}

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

static void activate_tile(ui_console_t *ui, const ui_tile_def_t *t)
{
	if (!t || !ui->backend) return;
	if (t->kind == UI_TILE_ACTION) {
		if (!strcmp(t->id, "PAD")) ui_console_show_keypad(ui, true);
		else if (!strcmp(t->id, "A/B") && ui->backend->ops->vfo_swap) ui->backend->ops->vfo_swap(ui->backend);
		else if (!strcmp(t->id, "DASH")) {
			if (ui->left_open || ui->right_open) { ui->left_open = false; ui->right_open = false; }
			else { ui->left_open = true; ui->right_open = true; }
			rebuild_layout(ui);
		} else if (!strcmp(t->id, "TUNE") && ui->backend->ops->ptt_set) {
			ui->backend->ops->ptt_set(ui->backend, !ui->state.tune, true);
		} else if (!strcmp(t->id, "TX") && ui->backend->ops->ptt_set) {
			bool next = !(ui->state.tx && !ui->state.tune);
			ui->backend->ops->ptt_set(ui->backend, next, false);
		}
	} else if (t->kind == UI_TILE_CYCLE) {
		ui_tile_cycle(t, ui->backend, &ui->state);
	} else if (t->kind == UI_TILE_PICKER) {
		ui->picker_tile = (ui->picker_tile == t) ? NULL : t;
		if (ui->picker_tile) {
			ui_console_disarm_focus(ui);
			if (ui->osk && ui_osk_is_open(ui->osk)) ui_osk_close(ui->osk);
		}
		refresh_picker_overlay(ui);
	} else if (t->kind == UI_TILE_FOCUS) {
		ui_console_arm_tile_by_id(ui, t->id);
	}
	ui->backend->ops->get_state(ui->backend, &ui->state);
	ui->dirty_decks = true;
	refresh_dynamic_labels(ui);
}

static void on_top_item_click(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->drag_suppress_click) { ui->drag_suppress_click = false; return; }
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	int idx = (int)(intptr_t)lv_obj_get_user_data(btn);
	if (idx < 0 || idx >= ui->top_item_count) return;
	const char *id = ui->top_items[idx];
	if (!strcmp(id, "DASH")) {
		if (ui->left_open || ui->right_open) { ui->left_open = false; ui->right_open = false; }
		else { ui->left_open = true; ui->right_open = true; }
		rebuild_layout(ui);
	} else if (!strcmp(id, "TUNE")) {
		if (ui->backend && ui->backend->ops->ptt_set) {
			ui->backend->ops->ptt_set(ui->backend, !ui->state.tune, true);
			ui->backend->ops->get_state(ui->backend, &ui->state);
			refresh_dynamic_labels(ui);
		}
	} else if (!strcmp(id, "TX")) {
		if (ui->backend && ui->backend->ops->ptt_set) {
			bool next = !(ui->state.tx && !ui->state.tune);
			ui->backend->ops->ptt_set(ui->backend, next, false);
			ui->backend->ops->get_state(ui->backend, &ui->state);
			refresh_dynamic_labels(ui);
		}
	} else {
		activate_tile(ui, ui_tiles_find(resolve_top_item_tile_id(ui, id)));
	}
}

static void on_top_item_long_press(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	int idx = (int)(intptr_t)lv_obj_get_user_data(btn);
	if (idx < 0 || idx >= ui->top_item_count) return;
	const char *id = ui->top_items[idx];
	start_drag(ui, UI_DRAG_TOP_ITEM, btn, top_item_label(ui, id), -1, idx, id, UI_MOD_COUNT);
}

static void on_move_left(lv_event_t *e) { ui_console_move_active_tab((ui_console_t *)lv_event_get_user_data(e), false); }
static void on_move_right(lv_event_t *e) { ui_console_move_active_tab((ui_console_t *)lv_event_get_user_data(e), true); }
static void on_close_left(lv_event_t *e) { ui_console_set_dock_open((ui_console_t *)lv_event_get_user_data(e), true, false); }
static void on_close_right(lv_event_t *e) { ui_console_set_dock_open((ui_console_t *)lv_event_get_user_data(e), false, false); }

static void on_tab_click(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->drag_suppress_click) { ui->drag_suppress_click = false; return; }
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	ui_console_open_tab(ui, (ui_module_id_t)(intptr_t)lv_obj_get_user_data(btn));
}

static void on_tab_long_press(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	intptr_t mod = (intptr_t)lv_obj_get_user_data(btn);
	if (mod >= 0 && mod < UI_MOD_COUNT)
		start_drag(ui, UI_DRAG_DOCK_TAB, btn, g_mod_names[mod], -1, -1, "", (ui_module_id_t)mod);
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
	if (ui->drag_suppress_click) { ui->drag_suppress_click = false; return; }
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	const ui_tile_def_t *t = (const ui_tile_def_t *)lv_obj_get_user_data(btn);
	activate_tile(ui, t);
	for (int d = 0; d < 2; d++) populate_deck(ui, d);
}

static void on_tile_long_press(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	const ui_tile_def_t *t = (const ui_tile_def_t *)lv_obj_get_user_data(btn);
	if (!t) return;
	lv_obj_t *grid = lv_obj_get_parent(btn);
	int d_idx = 0;
	for (int d = 0; d < 2; d++) if (ui->deck_grid[d] == grid) d_idx = d;
	start_drag(ui, UI_DRAG_DECK_TILE, btn, t->label, d_idx, -1, t->id, UI_MOD_COUNT);
}

static void on_picker_close(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui) return;
	ui->picker_tile = NULL;
	refresh_picker_overlay(ui);
}

static void on_picker_opt(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
	const char *opt = (const char *)lv_obj_get_user_data(btn);
	if (ui->picker_tile && opt && ui->backend) {
		ui_tile_set_option(ui->picker_tile, ui->backend, opt);
		ui->picker_tile = NULL;
		refresh_picker_overlay(ui);
		ui->backend->ops->get_state(ui->backend, &ui->state);
		for (int d = 0; d < 2; d++) populate_deck(ui, d);
		refresh_dynamic_labels(ui);
	}
}

static void on_focus_slider(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui->armed_tile || !ui->backend) return;
	ui_tile_set_scalar(ui->armed_tile, ui->backend, &ui->state, lv_slider_get_value(ui->focus_slider));
	ui->backend->ops->get_state(ui->backend, &ui->state);
	refresh_focus_overlay(ui);
	refresh_dynamic_labels(ui);
}

static void on_focus_step(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui->armed_tile || !ui->backend) return;
	intptr_t dir = (intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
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

static void on_focus_close(lv_event_t *e) { ui_console_disarm_focus((ui_console_t *)lv_event_get_user_data(e)); }

static void on_style_pick(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui_console_set_style(ui, (ui_style_id_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e)));
}

static void on_rig_pick(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	intptr_t code = (intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
	if (ui->on_profile_switch) {
		if (code == 0) ui->on_profile_switch(ui->profile_ud, RIG_PROFILE_QMX, false);
		else if (code == 1) ui->on_profile_switch(ui->profile_ud, RIG_PROFILE_SBITX, false);
		else if (code == 2) ui->on_profile_switch(ui->profile_ud, RIG_PROFILE_SBITX, true);
	}
}

static void on_hidpi_toggle(lv_event_t *e) { ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e); ui_console_set_hidpi(ui, !ui->hidpi); }
static void on_move_btns_toggle(lv_event_t *e) { ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e); ui_console_set_show_move_btns(ui, !ui->show_move_btns); }
static void on_reset_layout_btn(lv_event_t *e) { ui_console_reset_layout((ui_console_t *)lv_event_get_user_data(e)); }

static void on_mod_vis_toggle(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui_module_id_t mod = (ui_module_id_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
	if (mod == UI_MOD_SET) return;
	ui_console_set_module_hidden(ui, mod, !ui->mod_hidden[mod]);
}

static void on_osk_toggle(lv_event_t *e) { ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e); ui_console_set_osk_enabled(ui, !ui->osk_enabled); }

static void on_cmd_send(lv_event_t *e) { submit_cmd_text(lv_event_get_user_data(e), NULL); }
static void on_digi_send(lv_event_t *e) { submit_digi_text(lv_event_get_user_data(e), NULL); }

static void on_log_row_click(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	ui->selected_log_id = (int32_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
	refresh_logs(ui);
}

static void on_log_new_btn(lv_event_t *e) { open_log_modal((ui_console_t *)lv_event_get_user_data(e), false); }
static void on_log_edit_btn(lv_event_t *e) { open_log_modal((ui_console_t *)lv_event_get_user_data(e), true); }

static void on_log_del_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (ui->selected_log_id >= 0 && ui->backend && ui->backend->ops->log_delete) {
		ui->backend->ops->log_delete(ui->backend, ui->selected_log_id);
		ui->selected_log_id = -1;
		close_log_modal(ui);
		refresh_logs(ui);
	}
}

static void on_log_modal_save(lv_event_t *e) { save_log_modal((ui_console_t *)lv_event_get_user_data(e)); }
static void on_log_modal_cancel(lv_event_t *e) { close_log_modal((ui_console_t *)lv_event_get_user_data(e)); }

static void on_swr_btn(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui || !ui->backend || !ui->backend->ops->swr_sweep) return;
	const char *bname = "40M";
	band_edges_for_freq(ui->state.freq_hz, &ui->swr_start_hz, &ui->swr_stop_hz, &bname);
	snprintf(ui->swr_band, sizeof(ui->swr_band), "%s", bname);
	ui->swr_count = ui->backend->ops->swr_sweep(ui->backend, ui->swr_start_hz, ui->swr_stop_hz,
	                                            25, ui->swr_pts, RIG_MAX_SWR_POINTS);
	ui->swr_run_num++;
	ui->swr_step = 2;
	ui->swr_sweeping = (ui->swr_count >= 2);
	draw_swr_sweep(ui, ui->swr_step);
}

static void on_keypad_close(lv_event_t *e) { ui_console_show_keypad((ui_console_t *)lv_event_get_user_data(e), false); }

static void keypad_commit(ui_console_t *ui)
{
	if (!ui) return;
	double val = atof(ui->keypad_buf);
	uint64_t hz = (val > 100.0) ? (uint64_t)(val * 1000.0) : (uint64_t)(val * 1000000.0);
	if (hz >= 1800000ULL && hz <= 54000000ULL && ui->backend && ui->backend->ops->set_freq) {
		ui->backend->ops->set_freq(ui->backend, hz);
		ui->backend->ops->get_state(ui->backend, &ui->state);
	}
	ui_console_show_keypad(ui, false);
	refresh_dynamic_labels(ui);
}

static void on_keypad_key(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	const char *k = (const char *)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
	if (!k) return;
	size_t n = strlen(ui->keypad_buf);
	if (!strcmp(k, "CANCEL") || !strcmp(k, "X")) {
		ui_console_show_keypad(ui, false);
		return;
	} else if (!strcmp(k, "CLR")) {
		ui->keypad_buf[0] = '\0';
	} else if (!strcmp(k, "BS")) {
		if (n > 0) ui->keypad_buf[n - 1] = '\0';
	} else if (!strcmp(k, "ENT")) {
		keypad_commit(ui);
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
	int idx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
	if (idx >= 0 && idx < UI_MOD_COUNT) {
		ui->dash_cards[idx] = !ui->dash_cards[idx];
		rebuild_layout(ui);
	}
}

/* --- Wi-Fi & SET tab builders --- */
static void refresh_wifi_widgets(ui_console_t *ui)
{
	if (!ui) return;
	ui_wifi_status_t st;
	ui_console_get_wifi_status(ui, &st);
	if (ui->wifi_status_lbl) {
		char buf[160];
		if (st.connected) {
			snprintf(buf, sizeof(buf), "Wi-Fi: CONNECTED  %s  (%s, %d dBm)",
			         st.ssid, st.ip[0] ? st.ip : "DHCP", (int)st.rssi_dbm);
		} else {
			snprintf(buf, sizeof(buf), "Wi-Fi: DISCONNECTED  %s", st.message);
		}
		lv_label_set_text(ui->wifi_status_lbl, buf);
		lv_obj_set_style_text_color(ui->wifi_status_lbl,
		                            ui_col(st.connected ? ui->pal->led_active : ui->pal->fg_legend), 0);
	}
	if (ui->wifi_ap_list) {
		int32_t sy = save_scroll_y(ui->wifi_ap_list);
		lv_obj_clean(ui->wifi_ap_list);
		if (ui->wifi_ap_count == 0) {
			lv_obj_t *l = lv_label_create(ui->wifi_ap_list);
			lv_label_set_text(l, "Tap SCAN to search for networks.");
			lv_obj_set_style_text_font(l, ui->met.font_label, 0);
			lv_obj_set_style_text_color(l, ui_col(ui->pal->fg_legend), 0);
		} else {
			for (int i = 0; i < ui->wifi_ap_count; i++) {
				char txt[64];
				snprintf(txt, sizeof(txt), "%s  (%d dBm)%s",
				         ui->wifi_aps[i].ssid, (int)ui->wifi_aps[i].rssi_dbm,
				         ui->wifi_aps[i].secured ? " *" : "");
				lv_obj_t *b = lv_button_create(ui->wifi_ap_list);
				lv_obj_set_size(b, LV_PCT(100), ui->hidpi ? 46 : 28);
				style_clean_box(b, ui->pal->bg_softkey, ui->pal->border_softkey, 1, 4);
				lv_obj_t *l = lv_label_create(b);
				lv_label_set_text(l, txt);
				lv_obj_set_style_text_font(l, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
				lv_obj_set_style_text_color(l, ui_col(ui->pal->fg_primary), 0);
				lv_obj_set_user_data(b, (void *)(intptr_t)i);
				lv_obj_add_event_cb(b, on_wifi_ap_pick, LV_EVENT_CLICKED, ui);
			}
		}
		restore_scroll_y(ui->wifi_ap_list, sy);
	}
}

static lv_obj_t *make_labeled_ta_row(lv_obj_t *parent, const char *label, const char *value,
                                     const ui_console_t *ui, int32_t fh)
{
	lv_obj_t *row = lv_obj_create(parent);
	lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(row, ui->pal->bg_panel, ui->pal->bg_panel, 0, 0);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_gap(row, 6, 0);
	lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

	lv_obj_t *lbl = lv_label_create(row);
	lv_label_set_text(lbl, label);
	lv_obj_set_width(lbl, ui->hidpi ? 96 : 68);
	lv_obj_set_style_text_font(lbl, ui->met.font_label, 0);
	lv_obj_set_style_text_color(lbl, ui_col(ui->pal->fg_legend), 0);

	lv_obj_t *ta = lv_textarea_create(row);
	lv_obj_set_flex_grow(ta, 1);
	style_textarea(ta, ui, fh);
	lv_textarea_set_text(ta, value ? value : "");
	return ta;
}

static void rebuild_set_tab(ui_console_t *ui)
{
	if (!ui || !ui->set_wrap) return;
	int32_t saved_set_sy = save_scroll_y(ui->set_wrap);
	const ui_palette_t *p = ui->pal;
	if (ui->osk && ui_osk_is_open(ui->osk) && ui_osk_active_ta(ui->osk) &&
	    obj_is_inside(ui->set_wrap, ui_osk_active_ta(ui->osk))) {
		ui_osk_close(ui->osk);
	}
	prune_osk_binds_in(ui, ui->set_wrap);
	lv_obj_clean(ui->set_wrap);
	ui->st_ta_call = ui->st_ta_grid = ui->st_ta_pota = ui->st_ta_sota = ui->st_ta_iota = NULL;
	ui->st_status_lbl = NULL;
	ui->wifi_status_lbl = ui->wifi_ap_list = ui->wifi_ta_ssid = ui->wifi_ta_pass = NULL;

	int32_t fh = ui->hidpi ? 48 : 30;

	/* 1. Faceplate Style */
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
		lv_obj_t *b = make_hw_btn(st_row, NULL, st_names[i], ui->hidpi ? 186 : 122,
		                          ui->hidpi ? 64 : 40, ui, ui->style_id == (ui_style_id_t)i, on_style_pick, ui);
		lv_obj_set_user_data(b, (void *)(intptr_t)i);
	}

	/* 2. Rig Backend Profile */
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
		lv_obj_t *b = make_hw_btn(rig_row, NULL, r_names[i], ui->hidpi ? 186 : 122,
		                          ui->hidpi ? 64 : 40, ui, act, on_rig_pick, ui);
		lv_obj_set_user_data(b, (void *)(intptr_t)i);
	}

	/* 3. Station & Awards (FT8 / Macros) */
	lv_obj_t *sa_hdr = lv_label_create(ui->set_wrap);
	lv_label_set_text(sa_hdr, "STATION & AWARDS (FT8 / MACROS)");
	lv_obj_set_style_text_font(sa_hdr, ui->met.font_label, 0);
	lv_obj_set_style_text_color(sa_hdr, ui_col(p->fg_legend), 0);

	lv_obj_t *sa_box = lv_obj_create(ui->set_wrap);
	lv_obj_set_size(sa_box, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(sa_box, p->bg_panel, p->border_bezel, 1, 6);
	lv_obj_set_flex_flow(sa_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_gap(sa_box, 4, 0);

	ui->st_ta_call = make_labeled_ta_row(sa_box, "CALLSIGN", ui->state.mycall, ui, fh);
	ui->st_ta_grid = make_labeled_ta_row(sa_box, "GRID",     ui->state.mygrid, ui, fh);
	ui->st_ta_pota = make_labeled_ta_row(sa_box, "POTA ID",  ui->state.pota_ref, ui, fh);
	ui->st_ta_sota = make_labeled_ta_row(sa_box, "SOTA ID",  ui->state.sota_ref, ui, fh);
	ui->st_ta_iota = make_labeled_ta_row(sa_box, "IOTA ID",  ui->state.iota_ref, ui, fh);
	bind_ta_osk(ui, ui->st_ta_call, "STATION: CALLSIGN", LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_station_ta);
	bind_ta_osk(ui, ui->st_ta_grid, "STATION: GRID",     LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_station_ta);
	bind_ta_osk(ui, ui->st_ta_pota, "STATION: POTA ID",  LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_station_ta);
	bind_ta_osk(ui, ui->st_ta_sota, "STATION: SOTA ID",  LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_station_ta);
	bind_ta_osk(ui, ui->st_ta_iota, "STATION: IOTA ID",  LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_station_ta);

	lv_obj_t *sa_save_row = lv_obj_create(sa_box);
	lv_obj_set_size(sa_save_row, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(sa_save_row, p->bg_panel, p->bg_panel, 0, 0);
	lv_obj_set_flex_flow(sa_save_row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(sa_save_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_gap(sa_save_row, 8, 0);

	make_hw_btn(sa_save_row, NULL, "SAVE STATION", ui->hidpi ? 176 : 124,
	            ui->hidpi ? 52 : 34, ui, true, on_station_save_btn, ui);
	ui->st_status_lbl = lv_label_create(sa_save_row);
	lv_label_set_text(ui->st_status_lbl, ui->station_status[0] ? ui->station_status : "Used by FT8 & DIGI macros.");
	lv_obj_set_style_text_font(ui->st_status_lbl, ui->met.font_label, 0);
	lv_obj_set_style_text_color(ui->st_status_lbl, ui_col(p->fg_legend), 0);

	/* 4. Wi-Fi Setup (Tab5 ESP32-C6) */
	lv_obj_t *wf_hdr = lv_label_create(ui->set_wrap);
	lv_label_set_text(wf_hdr, "WI-FI (TAB5)");
	lv_obj_set_style_text_font(wf_hdr, ui->met.font_label, 0);
	lv_obj_set_style_text_color(wf_hdr, ui_col(p->fg_legend), 0);

	lv_obj_t *wf_box = lv_obj_create(ui->set_wrap);
	lv_obj_set_size(wf_box, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(wf_box, p->bg_panel, p->border_bezel, 1, 6);
	lv_obj_set_flex_flow(wf_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_gap(wf_box, 4, 0);

	ui->wifi_status_lbl = lv_label_create(wf_box);
	lv_obj_set_width(ui->wifi_status_lbl, LV_PCT(100));
	lv_obj_set_style_text_font(ui->wifi_status_lbl, ui->met.font_small, 0);

	lv_obj_t *wf_top = lv_obj_create(wf_box);
	lv_obj_set_size(wf_top, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(wf_top, p->bg_panel, p->bg_panel, 0, 0);
	lv_obj_set_flex_flow(wf_top, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_gap(wf_top, 6, 0);
	make_hw_btn(wf_top, NULL, "SCAN", ui->hidpi ? 110 : 80, ui->hidpi ? 50 : 32, ui, false, on_wifi_scan_btn, ui);
	make_hw_btn(wf_top, NULL, "CONNECT", ui->hidpi ? 130 : 96, ui->hidpi ? 50 : 32, ui, true, on_wifi_connect_btn, ui);
	make_hw_btn(wf_top, NULL, "DISCONNECT", ui->hidpi ? 150 : 108, ui->hidpi ? 50 : 32, ui, false, on_wifi_disconnect_btn, ui);

	ui->wifi_ap_list = lv_obj_create(wf_box);
	lv_obj_set_size(ui->wifi_ap_list, LV_PCT(100), ui->hidpi ? 130 : 92);
	style_clean_box(ui->wifi_ap_list, p->bg_recessed, p->border_bezel, 1, 4);
	lv_obj_set_flex_flow(ui->wifi_ap_list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scroll_dir(ui->wifi_ap_list, LV_DIR_VER);

	ui->wifi_ta_ssid = make_labeled_ta_row(wf_box, "SSID", ui->wifi_ssid_buf, ui, fh);
	bind_ta_osk(ui, ui->wifi_ta_ssid, "WI-FI: SSID", LV_KEYBOARD_MODE_TEXT_LOWER, false, submit_wifi_ta);

	lv_obj_t *pw_row = lv_obj_create(wf_box);
	lv_obj_set_size(pw_row, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(pw_row, p->bg_panel, p->bg_panel, 0, 0);
	lv_obj_set_flex_flow(pw_row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(pw_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_gap(pw_row, 6, 0);
	lv_obj_t *pw_lbl = lv_label_create(pw_row);
	lv_label_set_text(pw_lbl, "PASS");
	lv_obj_set_width(pw_lbl, ui->hidpi ? 96 : 68);
	lv_obj_set_style_text_font(pw_lbl, ui->met.font_label, 0);
	lv_obj_set_style_text_color(pw_lbl, ui_col(p->fg_legend), 0);
	ui->wifi_ta_pass = lv_textarea_create(pw_row);
	lv_obj_set_flex_grow(ui->wifi_ta_pass, 1);
	style_textarea(ui->wifi_ta_pass, ui, fh);
	lv_textarea_set_password_mode(ui->wifi_ta_pass, !ui->wifi_show_pw);
	lv_textarea_set_text(ui->wifi_ta_pass, ui->wifi_pass_buf);
	bind_ta_osk(ui, ui->wifi_ta_pass, "WI-FI: PASSWORD", LV_KEYBOARD_MODE_TEXT_LOWER, false, submit_wifi_ta);

	lv_obj_t *pw_tog = lv_button_create(pw_row);
	lv_obj_set_size(pw_tog, ui->hidpi ? 80 : 56, fh);
	style_clean_box(pw_tog, p->bg_softkey, p->border_softkey, 1, 2);
	lv_obj_t *ptl = lv_label_create(pw_tog);
	lv_label_set_text(ptl, ui->wifi_show_pw ? "HIDE" : "SHOW");
	lv_obj_set_style_text_font(ptl, ui->met.font_label, 0);
	lv_obj_set_style_text_color(ptl, ui_col(p->fg_primary), 0);
	lv_obj_center(ptl);
	lv_obj_add_event_cb(pw_tog, on_wifi_pw_vis_btn, LV_EVENT_CLICKED, ui);

	refresh_wifi_widgets(ui);

	/* 5. Display & Docks */
	lv_obj_t *dp_hdr = lv_label_create(ui->set_wrap);
	lv_label_set_text(dp_hdr, "DISPLAY & DOCKS");
	lv_obj_set_style_text_font(dp_hdr, ui->met.font_label, 0);
	lv_obj_set_style_text_color(dp_hdr, ui_col(p->fg_legend), 0);

	lv_obj_t *dp_row = lv_obj_create(ui->set_wrap);
	lv_obj_set_size(dp_row, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(dp_row, p->bg_panel, p->border_bezel, 0, 2);
	lv_obj_set_flex_flow(dp_row, LV_FLEX_FLOW_ROW_WRAP);
	make_hw_btn(dp_row, "TAB5 HI-DPI", ui->hidpi ? "ON (1280x720)" : "OFF (STD)",
	            ui->hidpi ? 220 : 158, ui->hidpi ? 72 : 46, ui, ui->hidpi, on_hidpi_toggle, ui);
	make_hw_btn(dp_row, "MOVE BTNS", ui->show_move_btns ? "ON" : "OFF",
	            ui->hidpi ? 150 : 112, ui->hidpi ? 72 : 46, ui, ui->show_move_btns, on_move_btns_toggle, ui);
	make_hw_btn(dp_row, "ON-SCREEN KB", ui->osk_enabled ? "ON" : "OFF",
	            ui->hidpi ? 176 : 126, ui->hidpi ? 72 : 46, ui, ui->osk_enabled, on_osk_toggle, ui);
	make_hw_btn(dp_row, "LAYOUT", "DEFAULTS",
	            ui->hidpi ? 160 : 118, ui->hidpi ? 72 : 46, ui, false, on_reset_layout_btn, ui);

	/* 6. Visible Modules */
	lv_obj_t *mv_hdr = lv_label_create(ui->set_wrap);
	lv_label_set_text(mv_hdr, "VISIBLE MODULES");
	lv_obj_set_style_text_font(mv_hdr, ui->met.font_label, 0);
	lv_obj_set_style_text_color(mv_hdr, ui_col(p->fg_legend), 0);

	lv_obj_t *mv_row = lv_obj_create(ui->set_wrap);
	lv_obj_set_size(mv_row, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(mv_row, p->bg_panel, p->border_bezel, 0, 2);
	lv_obj_set_flex_flow(mv_row, LV_FLEX_FLOW_ROW_WRAP);
	for (int i = 0; i < UI_MOD_COUNT; i++) {
		if (i == UI_MOD_SET) continue;
		lv_obj_t *b = make_hw_btn(mv_row, NULL, g_mod_names[i], ui->hidpi ? 124 : 84,
		                          ui->hidpi ? 60 : 38, ui, !ui->mod_hidden[i], on_mod_vis_toggle, ui);
		lv_obj_set_user_data(b, (void *)(intptr_t)i);
	}

	lv_obj_t *tip = lv_label_create(ui->set_wrap);
	lv_obj_set_width(tip, LV_PCT(100));
	lv_obj_set_style_text_font(tip, ui->met.font_label, 0);
	lv_obj_set_style_text_color(tip, ui_col(p->fg_legend), 0);
	lv_label_set_text(tip, "Tip: Long-press any tile (incl. TX/TUNE/DASH), tab, or top-bar button to drag & customize.");
	restore_scroll_y(ui->set_wrap, saved_set_sy);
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

	/* DIGI (Macro bar + TX bar at TOP so bottom OSK NEVER obscures typing!) */
	ui->digi_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->digi_wrap, p->bg_panel, p->border_bezel, 0, 4);
	lv_obj_set_flex_flow(ui->digi_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_clear_flag(ui->digi_wrap, LV_OBJ_FLAG_SCROLLABLE);

	ui->digi_sel_lbl = lv_label_create(ui->digi_wrap);
	lv_obj_set_style_text_font(ui->digi_sel_lbl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->digi_sel_lbl, ui_col(p->accent), 0);
	lv_label_set_text(ui->digi_sel_lbl, "FT8 / CW DECODES & TX");

	lv_obj_t *digi_bar = lv_obj_create(ui->digi_wrap);
	lv_obj_set_size(digi_bar, LV_PCT(100), ui->hidpi ? 64 : 36);
	style_clean_box(digi_bar, p->bg_dock_hdr, p->border_bezel, 1, 2);
	lv_obj_set_flex_flow(digi_bar, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(digi_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(digi_bar, LV_OBJ_FLAG_SCROLLABLE);

	ui->digi_ta = lv_textarea_create(digi_bar);
	lv_obj_set_flex_grow(ui->digi_ta, 1);
	style_textarea(ui->digi_ta, ui, ui->hidpi ? 52 : 28);
	lv_textarea_set_placeholder_text(ui->digi_ta, "Type message (supports {CALL} {GRID} {POTA} {SOTA} {IOTA})");
	bind_ta_osk(ui, ui->digi_ta, "DIGI TX", LV_KEYBOARD_MODE_TEXT_UPPER, true, submit_digi_text);

	lv_obj_t *dsend = lv_button_create(digi_bar);
	lv_obj_set_size(dsend, ui->hidpi ? 108 : 66, ui->hidpi ? 52 : 28);
	style_clean_box(dsend, p->bg_softkey_active, p->border_focus, 1, 2);
	lv_obj_t *dsl = lv_label_create(dsend);
	lv_label_set_text(dsl, "SEND");
	lv_obj_set_style_text_font(dsl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(dsl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(dsl);
	lv_obj_add_event_cb(dsend, on_digi_send, LV_EVENT_CLICKED, ui);

	lv_obj_t *mbar = lv_obj_create(ui->digi_wrap);
	lv_obj_set_size(mbar, LV_PCT(100), ui->hidpi ? 46 : 28);
	style_clean_box(mbar, p->bg_panel, p->border_bezel, 0, 1);
	lv_obj_set_flex_flow(mbar, LV_FLEX_FLOW_ROW);
	lv_obj_set_scroll_dir(mbar, LV_DIR_HOR);
	lv_obj_set_style_pad_gap(mbar, 4, 0);
	for (int i = 0; i < (int)(sizeof(g_digi_macros) / sizeof(g_digi_macros[0])); i++) {
		lv_obj_t *mb = lv_button_create(mbar);
		lv_obj_set_size(mb, LV_SIZE_CONTENT, ui->hidpi ? 40 : 24);
		style_clean_box(mb, p->bg_softkey, p->border_softkey, 1, ui->hidpi ? 10 : 6);
		lv_obj_t *ml = lv_label_create(mb);
		lv_label_set_text(ml, g_digi_macros[i].lbl);
		lv_obj_set_style_text_font(ml, ui->hidpi ? ui->met.font_label : ui->met.font_label, 0);
		lv_obj_set_style_text_color(ml, ui_col(p->fg_primary), 0);
		lv_obj_center(ml);
		lv_obj_set_user_data(mb, (void *)(intptr_t)i);
		lv_obj_add_event_cb(mb, on_digi_macro_btn, LV_EVENT_CLICKED, ui);
	}

	ui->digi_list = lv_obj_create(ui->digi_wrap);
	lv_obj_set_width(ui->digi_list, LV_PCT(100));
	lv_obj_set_flex_grow(ui->digi_list, 1);
	style_clean_box(ui->digi_list, p->bg_recessed, p->border_bezel, 1, 4);
	lv_obj_set_flex_flow(ui->digi_list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scroll_dir(ui->digi_list, LV_DIR_VER);

	/* Softkey decks: MAIN (0), DSP/CW (1) */
	for (int d = 0; d < 2; d++) {
		ui->deck_wrap[d] = lv_obj_create(ui->screen);
		style_clean_box(ui->deck_wrap[d], p->bg_panel, p->border_bezel, 0, 3);
		lv_obj_set_flex_flow(ui->deck_wrap[d], LV_FLEX_FLOW_COLUMN);
		lv_obj_set_scroll_dir(ui->deck_wrap[d], LV_DIR_VER);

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
	lv_obj_clear_flag(ui->log_wrap, LV_OBJ_FLAG_SCROLLABLE);

	lv_obj_t *log_bar = lv_obj_create(ui->log_wrap);
	lv_obj_set_size(log_bar, LV_PCT(100), ui->hidpi ? 64 : 34);
	style_clean_box(log_bar, p->bg_dock_hdr, p->border_bezel, 1, 2);
	lv_obj_set_flex_flow(log_bar, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(log_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_gap(log_bar, 4, 0);
	lv_obj_clear_flag(log_bar, LV_OBJ_FLAG_SCROLLABLE);

	int32_t lbh = ui->hidpi ? 52 : 26;
	lv_obj_t *bn = lv_button_create(log_bar);
	lv_obj_set_size(bn, ui->hidpi ? 116 : 74, lbh);
	style_clean_box(bn, p->bg_softkey_active, p->border_focus, 1, 2);
	lv_obj_t *bnl = lv_label_create(bn);
	lv_label_set_text(bnl, "+ NEW");
	lv_obj_set_style_text_font(bnl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(bnl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(bnl);
	lv_obj_add_event_cb(bn, on_log_new_btn, LV_EVENT_CLICKED, ui);

	ui->log_edit_btn = lv_button_create(log_bar);
	lv_obj_set_size(ui->log_edit_btn, ui->hidpi ? 96 : 62, lbh);
	style_clean_box(ui->log_edit_btn, p->bg_softkey, p->border_softkey, 1, 2);
	lv_obj_t *bel = lv_label_create(ui->log_edit_btn);
	lv_label_set_text(bel, "EDIT");
	lv_obj_set_style_text_font(bel, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(bel, ui_col(p->fg_primary), 0);
	lv_obj_center(bel);
	lv_obj_add_event_cb(ui->log_edit_btn, on_log_edit_btn, LV_EVENT_CLICKED, ui);

	ui->log_del_btn = lv_button_create(log_bar);
	lv_obj_set_size(ui->log_del_btn, ui->hidpi ? 96 : 62, lbh);
	style_clean_box(ui->log_del_btn, p->tx_bg, p->border_softkey, 1, 2);
	lv_obj_t *bdl = lv_label_create(ui->log_del_btn);
	lv_label_set_text(bdl, "DEL");
	lv_obj_set_style_text_font(bdl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(bdl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(bdl);
	lv_obj_add_event_cb(ui->log_del_btn, on_log_del_btn, LV_EVENT_CLICKED, ui);

	ui->log_list = lv_obj_create(ui->log_wrap);
	lv_obj_set_width(ui->log_list, LV_PCT(100));
	lv_obj_set_flex_grow(ui->log_list, 1);
	style_clean_box(ui->log_list, p->bg_recessed, p->border_bezel, 1, 4);
	lv_obj_set_flex_flow(ui->log_list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scroll_dir(ui->log_list, LV_DIR_VER);

	/* CMD */
	ui->cmd_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->cmd_wrap, p->bg_panel, p->border_bezel, 0, 4);
	lv_obj_set_flex_flow(ui->cmd_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_clear_flag(ui->cmd_wrap, LV_OBJ_FLAG_SCROLLABLE);

	lv_obj_t *crow = lv_obj_create(ui->cmd_wrap);
	lv_obj_set_size(crow, LV_PCT(100), ui->hidpi ? 66 : 36);
	style_clean_box(crow, p->bg_dock_hdr, p->border_bezel, 1, 2);
	lv_obj_set_flex_flow(crow, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(crow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(crow, LV_OBJ_FLAG_SCROLLABLE);

	ui->cmd_ta = lv_textarea_create(crow);
	lv_obj_set_flex_grow(ui->cmd_ta, 1);
	style_textarea(ui->cmd_ta, ui, ui->hidpi ? 54 : 28);
	lv_textarea_set_placeholder_text(ui->cmd_ta, "Command or CAT (e.g. ID;)");
	bind_ta_osk(ui, ui->cmd_ta, "COMMAND / CAT", LV_KEYBOARD_MODE_TEXT_LOWER, true, submit_cmd_text);

	lv_obj_t *cb = lv_button_create(crow);
	lv_obj_set_size(cb, ui->hidpi ? 112 : 68, ui->hidpi ? 54 : 28);
	style_clean_box(cb, p->bg_softkey_active, p->border_focus, 1, 2);
	lv_obj_t *cbl = lv_label_create(cb);
	lv_label_set_text(cbl, "SEND");
	lv_obj_set_style_text_font(cbl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(cbl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(cbl);
	lv_obj_add_event_cb(cb, on_cmd_send, LV_EVENT_CLICKED, ui);

	lv_obj_t *cmd_scroll = lv_obj_create(ui->cmd_wrap);
	lv_obj_set_width(cmd_scroll, LV_PCT(100));
	lv_obj_set_flex_grow(cmd_scroll, 1);
	style_clean_box(cmd_scroll, p->bg_recessed, p->border_bezel, 1, 4);
	lv_obj_set_scroll_dir(cmd_scroll, LV_DIR_VER);
	ui->cmd_log_lbl = lv_label_create(cmd_scroll);
	lv_obj_set_width(ui->cmd_log_lbl, LV_PCT(100));
	lv_obj_set_style_text_font(ui->cmd_log_lbl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->cmd_log_lbl, ui_col(p->fg_primary), 0);
	lv_label_set_text(ui->cmd_log_lbl, ui->cmd_hist[0] ? ui->cmd_hist : "Console ready. Watchdog armed (5000 ms).");

	/* SET */
	ui->set_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->set_wrap, p->bg_panel, p->border_bezel, 0, 6);
	lv_obj_set_flex_flow(ui->set_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scroll_dir(ui->set_wrap, LV_DIR_VER);
	rebuild_set_tab(ui);

	/* EXT */
	ui->ext_wrap = lv_obj_create(ui->screen);
	style_clean_box(ui->ext_wrap, p->bg_panel, p->border_bezel, 0, 6);
	lv_obj_set_flex_flow(ui->ext_wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scroll_dir(ui->ext_wrap, LV_DIR_VER);

	make_hw_btn(ui->ext_wrap, NULL, "RUN SWR SWEEP",
	            ui->hidpi ? 240 : 160, ui->hidpi ? 72 : 38, ui, false, on_swr_btn, ui);

	ui->ext_swr_buf = (uint32_t *)calloc(UI_SWR_W * UI_SWR_H, sizeof(uint32_t));
	ui->ext_swr_canvas = lv_canvas_create(ui->ext_wrap);
	lv_canvas_set_buffer(ui->ext_swr_canvas, ui->ext_swr_buf, UI_SWR_W, UI_SWR_H, LV_COLOR_FORMAT_XRGB8888);
	lv_obj_set_size(ui->ext_swr_canvas, UI_SWR_W, UI_SWR_H);

	ui->ext_diag_lbl = lv_label_create(ui->ext_wrap);
	lv_obj_set_width(ui->ext_diag_lbl, LV_PCT(100));
	lv_obj_set_style_text_font(ui->ext_diag_lbl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->ext_diag_lbl, ui_col(p->fg_primary), 0);
	draw_swr_sweep(ui, ui->swr_count > 0 ? ui->swr_count : 0);
}

static lv_obj_t *mod_widget(ui_console_t *ui, ui_module_id_t mod)
{
	switch (mod) {
	case UI_MOD_PAN:   return ui->pan_wrap;
	case UI_MOD_DIGI:  return ui->digi_wrap;
	case UI_MOD_MAIN:  return ui->deck_wrap[0];
	case UI_MOD_DSPCW: return ui->deck_wrap[1];
	case UI_MOD_LOG:   return ui->log_wrap;
	case UI_MOD_CMD:   return ui->cmd_wrap;
	case UI_MOD_SET:   return ui->set_wrap;
	case UI_MOD_EXT:   return ui->ext_wrap;
	default:           return ui->pan_wrap;
	}
}

static void populate_deck(ui_console_t *ui, int deck_idx)
{
	if (!ui || deck_idx < 0 || deck_idx >= 2 || !ui->deck_grid[deck_idx]) return;
	int32_t saved_sy = save_scroll_y(ui->deck_wrap[deck_idx]);
	lv_obj_clean(ui->deck_grid[deck_idx]);

	uint8_t bit = (deck_idx == 0) ? UI_DECK_MAIN : UI_DECK_DSPCW;
	const ui_tile_def_t *tiles[UI_MAX_DECK_TILES];
	int n = 0;
	for (int i = 0; i < ui->deck_order_count[deck_idx] && n < UI_MAX_DECK_TILES; i++) {
		const ui_tile_def_t *t = ui_tiles_find(ui->deck_order[deck_idx][i]);
		if (t && (t->deck_mask & bit) && rig_has_cap(&ui->caps, t->cap)) tiles[n++] = t;
	}
	if (deck_idx == 0) ui->active_deck_tiles = n;

	int32_t tile_w = ui->met.tile_w;
	int32_t tile_h = ui->met.tile_min_h;
	if (ui->min_tile_h_observed == 0 || tile_h < ui->min_tile_h_observed) ui->min_tile_h_observed = tile_h;

	for (int i = 0; i < n; i++) {
		const ui_tile_def_t *t = tiles[i];
		char val[32];
		ui_tile_format_value(t, &ui->state, val, sizeof(val));
		bool is_dash = !strcmp(t->id, "DASH") && (!ui->left_open && !ui->right_open);
		bool act = ui_tile_is_active(t, &ui->state) || (ui->armed_tile == t) || (ui->picker_tile == t) || is_dash;
		lv_obj_t *btn = make_hw_btn(ui->deck_grid[deck_idx], t->label, val,
		                            tile_w, tile_h, ui, act, on_tile_click, ui);
		if (!strcmp(t->id, "TX") && ui->state.tx && !ui->state.tune) {
			set_btn_active_visual(btn, ui->pal->tx_bg, ui->pal->border_focus, 0xFFFFFFu, 0xFFFFFFu);
		} else if (!strcmp(t->id, "TUNE") && ui->state.tune) {
			set_btn_active_visual(btn, ui->pal->tune_bg, ui->pal->border_focus, 0xFFFFFFu, 0xFFFFFFu);
		}
		lv_obj_set_user_data(btn, (void *)t);
		lv_obj_add_event_cb(btn, on_tile_long_press, LV_EVENT_LONG_PRESSED, ui);
	}
	restore_scroll_y(ui->deck_wrap[deck_idx], saved_sy);
}

static void refresh_logs(ui_console_t *ui)
{
	if (!ui || !ui->log_list) return;
	int32_t saved_sy = save_scroll_y(ui->log_list);
	const ui_palette_t *p = ui->pal;
	lv_obj_clean(ui->log_list);
	ui->log_row_count = 0;
	if (!ui->backend || !ui->backend->ops->get_logs) {
		lv_obj_t *l = lv_label_create(ui->log_list);
		lv_label_set_text(l, "Logbook unavailable on this backend.");
		lv_obj_set_style_text_font(l, ui->met.font_small, 0);
		lv_obj_set_style_text_color(l, ui_col(p->fg_legend), 0);
		return;
	}
	ui->log_row_count = ui->backend->ops->get_logs(ui->backend, ui->log_rows, 32);
	if (ui->log_row_count == 0) {
		lv_obj_t *l = lv_label_create(ui->log_list);
		lv_label_set_text(l, "No QSOs logged. Tap + NEW to add one.");
		lv_obj_set_style_text_font(l, ui->met.font_small, 0);
		lv_obj_set_style_text_color(l, ui_col(p->fg_legend), 0);
		return;
	}
	bool found_sel = false;
	for (int i = 0; i < ui->log_row_count; i++) if (ui->log_rows[i].id == ui->selected_log_id) found_sel = true;
	if (!found_sel) ui->selected_log_id = ui->log_rows[0].id;

	for (int i = 0; i < ui->log_row_count; i++) {
		const rig_qso_row_t *r = &ui->log_rows[i];
		bool sel = (r->id == ui->selected_log_id);
		lv_obj_t *row = lv_button_create(ui->log_list);
		lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
		style_clean_box(row, sel ? p->bg_softkey_active : p->bg_recessed,
		                sel ? p->border_focus : p->border_bezel, sel ? 1 : 0, ui->hidpi ? 8 : 4);
		lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

		char line[160];
		snprintf(line, sizeof(line), "%-8s  %8s  %-4s  %s/%s  %-4s  %s",
		         r->call, r->freq_khz, r->mode, r->rst_sent, r->rst_rcvd, r->grid, r->comments);
		lv_obj_t *l = lv_label_create(row);
		lv_label_set_text(l, line);
		lv_obj_set_style_text_font(l, ui->met.font_small, 0);
		lv_obj_set_style_text_color(l, ui_col(sel ? 0xFFFFFFu : p->fg_primary), 0);
		lv_obj_set_user_data(row, (void *)(intptr_t)r->id);
		lv_obj_add_event_cb(row, on_log_row_click, LV_EVENT_CLICKED, ui);
	}
	restore_scroll_y(ui->log_list, saved_sy);
}

static void refresh_digis(ui_console_t *ui)
{
	if (!ui || !ui->digi_list) return;
	int32_t saved_sy = save_scroll_y(ui->digi_list);
	lv_obj_clean(ui->digi_list);
	if (!ui->backend || !ui->backend->ops->get_decodes) {
		lv_obj_t *l = lv_label_create(ui->digi_list);
		lv_label_set_text(l, "Live RX decodes appear here when connected.");
		lv_obj_set_style_text_font(l, ui->met.font_small, 0);
		lv_obj_set_style_text_color(l, ui_col(ui->pal->fg_legend), 0);
		return;
	}
	rig_decode_row_t dec[16];
	int n = ui->backend->ops->get_decodes(ui->backend, dec, 16);
	for (int i = 0; i < n; i++) {
		char line[112];
		snprintf(line, sizeof(line), "%s  %+3d  %4d  %s",
		         dec[i].utc, (int)dec[i].snr_db, (int)dec[i].freq_hz, dec[i].text);
		lv_obj_t *l = lv_label_create(ui->digi_list);
		lv_label_set_text(l, line);
		lv_obj_set_style_text_font(l, ui->met.font_small, 0);
		uint32_t col = dec[i].is_tx ? ui->pal->accent : (dec[i].is_cq ? ui->pal->led_active : ui->pal->fg_primary);
		lv_obj_set_style_text_color(l, ui_col(col), 0);
	}
	restore_scroll_y(ui->digi_list, saved_sy);
}

static void draw_swr_sweep(ui_console_t *ui, int draw_count)
{
	if (!ui || !ui->ext_swr_buf) return;
	const int w = UI_SWR_W, h = UI_SWR_H;
	const ui_palette_t *p = ui->pal;
	uint32_t bg = 0xFF000000u | (p->pan_bg & 0xFFFFFFu);
	uint32_t gr = 0xFF000000u | (p->pan_grid & 0xFFFFFFu);
	uint32_t tr = 0xFF000000u | (p->pan_trace & 0xFFFFFFu);
	uint32_t mk = 0xFF000000u | (p->led_active & 0xFFFFFFu);
	uint32_t warn = 0xFF000000u | (p->meter_over_s9 & 0xFFFFFFu);

	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) ui->ext_swr_buf[y * w + x] = bg;

	for (int swr_i = 1; swr_i <= 5; swr_i++) {
		int gy = h - 14 - (int)(((float)(swr_i - 1) / 4.0f) * (float)(h - 24));
		if (gy < 0 || gy >= h) continue;
		uint32_t gc = (swr_i == 3) ? warn : gr;
		for (int x = 0; x < w; x++) {
			if (swr_i == 3 && (x & 4)) continue;
			ui->ext_swr_buf[gy * w + x] = gc;
		}
	}

	int n = draw_count > ui->swr_count ? ui->swr_count : draw_count;
	int min_idx = -1;
	float min_swr = 99.0f;
	if (ui->swr_count >= 2 && n >= 2) {
		for (int i = 0; i < n; i++) {
			if (ui->swr_pts[i].vswr < min_swr) { min_swr = ui->swr_pts[i].vswr; min_idx = i; }
		}
		for (int i = 0; i < n - 1; i++) {
			int x0 = 10 + i * (w - 20) / (ui->swr_count - 1);
			int x1 = 10 + (i + 1) * (w - 20) / (ui->swr_count - 1);
			int y0 = h - 14 - (int)((ui->swr_pts[i].vswr - 1.0f) / 4.0f * (float)(h - 24));
			int y1 = h - 14 - (int)((ui->swr_pts[i + 1].vswr - 1.0f) / 4.0f * (float)(h - 24));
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
		if (min_idx >= 0) {
			int mx = 10 + min_idx * (w - 20) / (ui->swr_count - 1);
			int my = h - 14 - (int)((min_swr - 1.0f) / 4.0f * (float)(h - 24));
			if (my < 4) my = 4; if (my > h - 5) my = h - 5;
			for (int dy = -4; dy <= 4; dy++)
				for (int dx = -4; dx <= 4; dx++)
					if (dx * dx + dy * dy <= 16) ui->ext_swr_buf[(my + dy) * w + (mx + dx)] = mk;
		}
	}

	if (ui->ext_swr_canvas) lv_obj_invalidate(ui->ext_swr_canvas);
	if (ui->ext_diag_lbl) {
		char diag[192];
		if (ui->swr_run_num > 0 && min_idx >= 0) {
			snprintf(diag, sizeof(diag),
			         "%s #%d (%s %.2f-%.2fM): Min %.2f:1 @ %.3f MHz\nRIG: %s | CAT: %s | IQ: %s | WD: %u ms",
			         ui->swr_sweeping ? "SWEEPING" : "SWEEP",
			         ui->swr_run_num, ui->swr_band, (double)ui->swr_start_hz / 1e6,
			         (double)ui->swr_stop_hz / 1e6, min_swr, (double)ui->swr_pts[min_idx].freq_hz / 1e6,
			         ui->caps.rig_label, ui->caps.cat_connected ? "OK" : "WAIT",
			         ui->caps.iq_streaming ? "LIVE" : "IDLE", ui->state.watchdog_ms);
		} else {
			snprintf(diag, sizeof(diag),
			         "Tap RUN SWR SWEEP to scan current band.\nRIG: %s | CAT: %s | IQ: %s | SPAN: %d kHz | WD: %u ms",
			         ui->caps.rig_label, ui->caps.cat_connected ? "OK" : "WAIT",
			         ui->caps.iq_streaming ? "LIVE" : "IDLE",
			         (int)(ui->caps.native_span_hz / 1000), ui->state.watchdog_ms);
		}
		lv_label_set_text(ui->ext_diag_lbl, diag);
	}
}

static void refresh_focus_overlay(ui_console_t *ui)
{
	if (!ui->focus_overlay) return;
	if (!ui->armed_tile) { lv_obj_add_flag(ui->focus_overlay, LV_OBJ_FLAG_HIDDEN); return; }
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
		lv_label_set_text(ui->focus_tog_lbl, (!strcmp(t->id, "RIT") ? ui->state.rit_on : ui->state.notch_on) ? "ON" : "OFF");
	} else {
		lv_obj_add_flag(ui->focus_tog_btn, LV_OBJ_FLAG_HIDDEN);
	}
}

static void refresh_picker_overlay(ui_console_t *ui)
{
	if (!ui || !ui->picker_overlay || !ui->picker_opts_row) return;
	if (!ui->picker_tile) {
		lv_obj_add_flag(ui->picker_overlay, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	const ui_tile_def_t *t = ui->picker_tile;
	lv_obj_clear_flag(ui->picker_overlay, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground(ui->picker_overlay);
	lv_label_set_text(ui->picker_lbl, t->label);
	lv_obj_clean(ui->picker_opts_row);

	char cur_val[32];
	ui_tile_format_value(t, &ui->state, cur_val, sizeof(cur_val));

	int32_t ob_h = ui->met.focus_h - 16;
	int32_t ob_min_w = ui->hidpi ? 92 : 60;
	for (int i = 0; i < t->option_count; i++) {
		const char *opt = t->options[i];
		char disp[24];
		if (!strcmp(t->id, "STEP")) {
			int s = atoi(opt);
			if (s >= 1000) snprintf(disp, sizeof(disp), "%dk", s / 1000);
			else snprintf(disp, sizeof(disp), "%dHz", s);
		} else {
			snprintf(disp, sizeof(disp), "%s", opt);
		}
		bool active = (!strcmp(opt, cur_val) || !strcmp(disp, cur_val));
		lv_obj_t *ob = lv_button_create(ui->picker_opts_row);
		lv_obj_set_size(ob, LV_SIZE_CONTENT, ob_h);
		lv_obj_set_style_min_width(ob, ob_min_w, 0);
		style_clean_box(ob, active ? ui->pal->bg_softkey_active : ui->pal->bg_softkey,
		                active ? ui->pal->border_focus : ui->pal->border_softkey, active ? 2 : 1, 0);
		lv_obj_set_style_pad_hor(ob, ui->hidpi ? 14 : 10, 0);
		lv_obj_t *ol = lv_label_create(ob);
		lv_label_set_text(ol, disp);
		lv_obj_set_style_text_font(ol, ui->hidpi ? ui->met.font_value : ui->met.font_small, 0);
		lv_obj_set_style_text_color(ol, ui_col(active ? 0xFFFFFFu : ui->pal->fg_primary), 0);
		lv_obj_center(ol);
		lv_obj_set_user_data(ob, (void *)opt);
		lv_obj_add_event_cb(ob, on_picker_opt, LV_EVENT_CLICKED, ui);
	}
}

static void refresh_dynamic_labels(ui_console_t *ui)
{
	if (!ui) return;
	if (ui->vfo_a_lbl && lv_obj_is_valid(ui->vfo_a_lbl)) {
		char fbuf[24];
		fmt_freq(ui->state.freq_hz, fbuf, sizeof(fbuf));
		lv_label_set_text(ui->vfo_a_lbl, fbuf);
	}
	if (ui->vfo_b_lbl && lv_obj_is_valid(ui->vfo_b_lbl)) {
		uint64_t other_hz = (ui->state.vfo_active == 'A') ? ui->state.vfo_b_hz : ui->state.vfo_a_hz;
		char fb[24], btxt[32];
		fmt_freq(other_hz, fb, sizeof(fb));
		snprintf(btxt, sizeof(btxt), "VFO %c  %s", (ui->state.vfo_active == 'A') ? 'B' : 'A', fb);
		lv_label_set_text(ui->vfo_b_lbl, btxt);
	}
	if (ui->vfo_flags_lbl && lv_obj_is_valid(ui->vfo_flags_lbl)) {
		char flg[64];
		snprintf(flg, sizeof(flg), "%s  %s%s%s", ui->caps.rig_id,
		         ui->state.mode, ui->state.rit_on ? " RIT" : "", ui->state.vfo_lock ? " LOCK" : "");
		lv_label_set_text(ui->vfo_flags_lbl, flg);
	}
	if (ui->pan_info_lbl && lv_obj_is_valid(ui->pan_info_lbl)) {
		char pinfo[48];
		float span_khz = ui->pan ? (ui_panadapter_get_span(ui->pan) / 1000.0f) : 48.0f;
		snprintf(pinfo, sizeof(pinfo), "%s  %dHz  %.1fk",
		         ui->state.mode, (int)abs(ui->state.bw_high_hz - ui->state.bw_low_hz), span_khz);
		lv_label_set_text(ui->pan_info_lbl, pinfo);
	}

	const ui_palette_t *p = ui->pal;
	set_btn_active_visual(ui->btn_dock_l,
	                      ui->left_open ? p->bg_softkey_active : p->bg_softkey,
	                      ui->left_open ? p->border_focus : p->border_softkey,
	                      ui->left_open ? p->led_active : p->led_off,
	                      ui->left_open ? 0xFFFFFFu : p->fg_primary);
	set_btn_active_visual(ui->btn_dock_r,
	                      ui->right_open ? p->bg_softkey_active : p->bg_softkey,
	                      ui->right_open ? p->border_focus : p->border_softkey,
	                      ui->right_open ? p->led_active : p->led_off,
	                      ui->right_open ? 0xFFFFFFu : p->fg_primary);

	for (int i = 0; i < ui->top_item_count; i++) {
		lv_obj_t *b = ui->top_item_btns[i];
		if (!b || !lv_obj_is_valid(b)) continue;
		const char *id = ui->top_items[i];
		bool act = false;
		uint32_t bg = p->bg_softkey, bd = p->border_softkey, led = p->led_off, fg = p->fg_primary;
		if (!strcmp(id, "DASH")) act = (!ui->left_open && !ui->right_open);
		else if (!strcmp(id, "TX")) { if (ui->state.tx && !ui->state.tune) { bg = p->tx_bg; bd = p->border_focus; led = 0xFFFFFFu; fg = 0xFFFFFFu; } }
		else if (!strcmp(id, "TUNE")) { if (ui->state.tune) { bg = p->tune_bg; bd = p->border_focus; led = 0xFFFFFFu; fg = 0xFFFFFFu; } }
		else {
			const ui_tile_def_t *t = ui_tiles_find(resolve_top_item_tile_id(ui, id));
			if (t) act = ui_tile_is_active(t, &ui->state) || (ui->armed_tile == t) || (ui->picker_tile == t);
		}
		if (act) { bg = p->bg_softkey_active; bd = p->border_focus; led = p->led_active; fg = 0xFFFFFFu; }
		set_btn_active_visual(b, bg, bd, led, fg);
	}
}

static void rebuild_top_strip(ui_console_t *ui)
{
	if (!ui || !ui->top_strip) return;
	remove_top_placeholder(ui);
	lv_obj_clean(ui->top_strip);
	memset(ui->top_item_btns, 0, sizeof(ui->top_item_btns));

	int32_t bw = ui->met.top_btn_w;
	int32_t bh = ui->met.top_btn_h;
	int32_t w_dk = ui->hidpi ? 74 : (bw * 3) / 4;

	ui->btn_dock_l = make_hw_btn(ui->top_strip, NULL, "L", w_dk, bh, ui, ui->left_open, on_toggle_dock_l, ui);
	ui->btn_dock_r = make_hw_btn(ui->top_strip, NULL, "R", w_dk, bh, ui, ui->right_open, on_toggle_dock_r, ui);

	for (int i = 0; i < ui->top_item_count; i++) {
		const char *id = ui->top_items[i];
		lv_obj_t *b = make_hw_btn(ui->top_strip, NULL, top_item_label(ui, id),
		                          top_item_width(ui, id), bh, ui, false, on_top_item_click, ui);
		lv_obj_set_user_data(b, (void *)(intptr_t)i);
		lv_obj_add_event_cb(b, on_top_item_long_press, LV_EVENT_LONG_PRESSED, ui);
		ui->top_item_btns[i] = b;
	}
	refresh_dynamic_labels(ui);
}

static void build_dock_tabs(ui_console_t *ui, lv_obj_t *bar, bool is_left)
{
	lv_obj_clean(bar);
	int8_t side = is_left ? 0 : 1;
	ui_module_id_t active = is_left ? ui->left_active : ui->right_active;

	for (int idx = 0; idx < UI_MOD_COUNT; idx++) {
		ui_module_id_t m = ui->mod_order[idx];
		if (ui->mod_side[m] != side || ui->mod_hidden[m]) continue;
		bool act = (m == active);
		lv_obj_t *tb = lv_button_create(bar);
		lv_obj_set_size(tb, LV_SIZE_CONTENT, ui->met.tab_h - 8);
		style_clean_box(tb, act ? ui->pal->bg_tab_active : ui->pal->bg_tab,
		                act ? ui->pal->border_focus : ui->pal->border_bezel, 1, ui->hidpi ? 12 : 6);
		lv_obj_t *tl = lv_label_create(tb);
		lv_label_set_text(tl, g_mod_names[m]);
		lv_obj_set_style_text_font(tl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
		lv_obj_set_style_text_color(tl, ui_col(act ? 0xFFFFFFu : ui->pal->fg_primary), 0);
		lv_obj_center(tl);
		lv_obj_set_user_data(tb, (void *)(intptr_t)m);
		lv_obj_add_event_cb(tb, on_tab_click, LV_EVENT_CLICKED, ui);
		lv_obj_add_event_cb(tb, on_tab_long_press, LV_EVENT_LONG_PRESSED, ui);
	}

	if (ui->show_move_btns) {
		lv_obj_t *mv = lv_button_create(bar);
		lv_obj_set_size(mv, LV_SIZE_CONTENT, ui->met.tab_h - 8);
		style_clean_box(mv, ui->pal->bg_softkey, ui->pal->border_softkey, 1, ui->hidpi ? 10 : 5);
		lv_obj_t *ml = lv_label_create(mv);
		lv_label_set_text(ml, is_left ? "MOVE>" : "<MOVE");
		lv_obj_set_style_text_font(ml, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
		lv_obj_set_style_text_color(ml, ui_col(ui->pal->fg_legend), 0);
		lv_obj_center(ml);
		lv_obj_set_user_data(mv, (void *)(intptr_t)-1);
		lv_obj_add_event_cb(mv, is_left ? on_move_right : on_move_left, LV_EVENT_CLICKED, ui);
	}

	lv_obj_t *cl = lv_button_create(bar);
	lv_obj_set_size(cl, ui->met.tab_h - 8, ui->met.tab_h - 8);
	style_clean_box(cl, ui->pal->bg_softkey, ui->pal->border_softkey, 1, 0);
	lv_obj_t *xl = lv_label_create(cl);
	lv_label_set_text(xl, "X");
	lv_obj_set_style_text_font(xl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(xl, ui_col(ui->pal->fg_primary), 0);
	lv_obj_center(xl);
	lv_obj_set_user_data(cl, (void *)(intptr_t)-1);
	lv_obj_add_event_cb(cl, is_left ? on_close_left : on_close_right, LV_EVENT_CLICKED, ui);
}

static void apply_dock_widths(ui_console_t *ui)
{
	if (!ui || (!ui->left_open && !ui->right_open)) return;
	int32_t body_h = ui->h - ui->met.top_bar_h - ui->met.pad * 2;
	int32_t ch = body_h - ui->met.tab_h - 6;
	int32_t pan_chrome_h = ui->met.pan_bar_h + 8;
	int32_t avail_w = ui->w - ui->met.pad * 2;
	int32_t splitter_w = ui->hidpi ? 16 : 10;

	int32_t lw = 0, rw = 0;
	if (ui->left_open && ui->right_open) {
		if (ui->dock_split < 0.22f) ui->dock_split = 0.22f;
		if (ui->dock_split > 0.78f) ui->dock_split = 0.78f;
		int32_t usable_w = avail_w - splitter_w - ui->met.gap * 2;
		if (usable_w < 200) usable_w = 200;
		lw = (int32_t)((float)usable_w * ui->dock_split);
		rw = usable_w - lw;
		if (ui->dock_splitter) {
			lv_obj_clear_flag(ui->dock_splitter, LV_OBJ_FLAG_HIDDEN);
			lv_obj_set_size(ui->dock_splitter, splitter_w, body_h);
		}
	} else {
		if (ui->dock_splitter) lv_obj_add_flag(ui->dock_splitter, LV_OBJ_FLAG_HIDDEN);
		if (ui->left_open) lw = avail_w;
		else rw = avail_w;
	}

	if (ui->left_open) {
		lv_obj_set_size(ui->dock_left, lw, body_h);
		lv_obj_t *aw = mod_widget(ui, ui->left_active);
		lv_obj_set_size(ui->cont_left, lw - 2, ch);
		lv_obj_set_size(aw, lw - 4, ch - 2);
		if (ui->left_active == UI_MOD_PAN && ui->pan)
			ui_panadapter_resize(ui->pan, lw - 10, ch - pan_chrome_h);
	}
	if (ui->right_open) {
		lv_obj_set_size(ui->dock_right, rw, body_h);
		lv_obj_t *aw = mod_widget(ui, ui->right_active);
		lv_obj_set_size(ui->cont_right, rw - 2, ch);
		lv_obj_set_size(aw, rw - 4, ch - 2);
		if (ui->right_active == UI_MOD_PAN && ui->pan)
			ui_panadapter_resize(ui->pan, rw - 10, ch - pan_chrome_h);
	}
}

static void on_dock_splitter_event(lv_event_t *e)
{
	ui_console_t *ui = (ui_console_t *)lv_event_get_user_data(e);
	if (!ui || !ui->left_open || !ui->right_open || !ui->dock_splitter) return;
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_PRESSED) {
		ui->dock_splitting = true;
		lv_obj_set_style_border_color(ui->dock_splitter, ui_col(ui->pal->border_focus), 0);
		if (ui->dock_splitter_grip)
			lv_obj_set_style_bg_color(ui->dock_splitter_grip, ui_col(ui->pal->led_active), 0);
	} else if (code == LV_EVENT_PRESSING && ui->dock_splitting) {
		lv_indev_t *indev = lv_indev_active();
		if (!indev) indev = ui->ptr_indev;
		if (!indev) return;
		lv_point_t pt;
		lv_indev_get_point(indev, &pt);
		int32_t avail_w = ui->w - ui->met.pad * 2;
		float ratio = (avail_w > 0) ? ((float)(pt.x - ui->met.pad) / (float)avail_w) : 0.5f;
		if (ratio < 0.22f) ratio = 0.22f;
		if (ratio > 0.78f) ratio = 0.78f;
		ui->dock_split = ratio;
		apply_dock_widths(ui);
	} else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		ui->dock_splitting = false;
		lv_obj_set_style_border_color(ui->dock_splitter, ui_col(ui->pal->border_bezel), 0);
		if (ui->dock_splitter_grip)
			lv_obj_set_style_bg_color(ui->dock_splitter_grip, ui_col(ui->pal->border_softkey), 0);
	}
}

static void rebuild_layout(ui_console_t *ui)
{
	int32_t sy_set = save_scroll_y(ui->set_wrap);
	int32_t sy_deck0 = save_scroll_y(ui->deck_wrap[0]);
	int32_t sy_deck1 = save_scroll_y(ui->deck_wrap[1]);
	int32_t sy_log = save_scroll_y(ui->log_list);
	int32_t sy_digi = save_scroll_y(ui->digi_list);

	for (int i = 0; i < UI_MOD_COUNT; i++) {
		lv_obj_t *mw = mod_widget(ui, (ui_module_id_t)i);
		lv_obj_set_parent(mw, ui->screen);
		lv_obj_add_flag(mw, LV_OBJ_FLAG_HIDDEN);
	}

	int32_t body_h = ui->h - ui->met.top_bar_h - ui->met.pad * 2;
	lv_obj_set_pos(ui->body, ui->met.pad, ui->met.top_bar_h + ui->met.pad);
	lv_obj_set_size(ui->body, ui->w - ui->met.pad * 2, body_h);
	int32_t pan_chrome_h = ui->met.pan_bar_h + 8;

	bool show_dash = (!ui->left_open && !ui->right_open);
	if (show_dash) {
		lv_obj_add_flag(ui->dock_left, LV_OBJ_FLAG_HIDDEN);
		if (ui->dock_splitter) lv_obj_add_flag(ui->dock_splitter, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(ui->dock_right, LV_OBJ_FLAG_HIDDEN);
		lv_obj_clear_flag(ui->dashboard, LV_OBJ_FLAG_HIDDEN);
		int32_t dw = ui->w - ui->met.pad * 2;
		lv_obj_set_size(ui->dashboard, dw, body_h);

		lv_obj_clean(ui->dash_bar);
		int32_t bar_h = ui->hidpi ? 58 : 34;
		lv_obj_set_size(ui->dash_bar, LV_PCT(100), bar_h);

		int active_n = 0;
		ui_module_id_t active_mods[UI_MOD_COUNT];
		for (int i = 0; i < UI_MOD_COUNT; i++) {
			ui_module_id_t m = ui->mod_order[i];
			if (ui->mod_hidden[m]) continue;
			lv_obj_t *cb = make_hw_btn(ui->dash_bar, NULL, g_mod_names[m],
			                           ui->hidpi ? 116 : 76, bar_h - 6, ui,
			                           ui->dash_cards[m], on_dash_toggle_card, ui);
			lv_obj_set_user_data(cb, (void *)(intptr_t)m);
			if (ui->dash_cards[m]) active_mods[active_n++] = m;
		}

		lv_obj_clean(ui->dash_stage);
		int32_t stage_w = dw - 10;
		int32_t stage_h = body_h - bar_h - 14;
		lv_obj_set_size(ui->dash_stage, stage_w, stage_h);

		if (active_n == 0) {
			lv_obj_t *hint = lv_label_create(ui->dash_stage);
			lv_label_set_text(hint, "Select one or more widgets above, or tap L / R to reopen docks.");
			lv_obj_set_style_text_font(hint, ui->met.font_small, 0);
			lv_obj_set_style_text_color(hint, ui_col(ui->pal->fg_legend), 0);
		} else {
			int cols = (active_n == 1) ? 1 : 2;
			int rows = (active_n + cols - 1) / cols;
			int vis_rows = (rows > 2) ? 2 : rows;
			int32_t cw = (cols == 1) ? (stage_w - 4) : ((stage_w - ui->met.gap - 4) / 2);
			int32_t ch = (stage_h - ui->met.gap * (vis_rows - 1) - 4) / vis_rows;
			if (ch < 160) ch = 160;
			for (int i = 0; i < active_n; i++) {
				ui_module_id_t m = active_mods[i];
				lv_obj_t *mw = mod_widget(ui, m);
				lv_obj_set_parent(mw, ui->dash_stage);
				lv_obj_clear_flag(mw, LV_OBJ_FLAG_HIDDEN);
				lv_obj_set_size(mw, cw, ch);
				lv_obj_set_style_border_width(mw, 1, 0);
				if (m == UI_MOD_PAN && ui->pan)
					ui_panadapter_resize(ui->pan, cw - 10, ch - pan_chrome_h);
			}
		}

		for (int d = 0; d < 2; d++) populate_deck(ui, d);
		refresh_logs(ui);
		refresh_digis(ui);
		refresh_dynamic_labels(ui);
		lv_obj_update_layout(ui->body);
		restore_scroll_y(ui->set_wrap, sy_set);
		restore_scroll_y(ui->deck_wrap[0], sy_deck0);
		restore_scroll_y(ui->deck_wrap[1], sy_deck1);
		restore_scroll_y(ui->log_list, sy_log);
		restore_scroll_y(ui->digi_list, sy_digi);
		lv_obj_move_foreground(ui->focus_overlay);
		lv_obj_move_foreground(ui->picker_overlay);
		lv_obj_move_foreground(ui->keypad_overlay);
		lv_obj_move_foreground(ui->log_modal);
		return;
	}

	lv_obj_add_flag(ui->dashboard, LV_OBJ_FLAG_HIDDEN);
	if (ui->left_open) ensure_active_dock_valid(ui, true);
	if (ui->right_open) ensure_active_dock_valid(ui, false);

	if (ui->left_open) {
		lv_obj_clear_flag(ui->dock_left, LV_OBJ_FLAG_HIDDEN);
		build_dock_tabs(ui, ui->tabs_left, true);
		lv_obj_t *aw = mod_widget(ui, ui->left_active);
		lv_obj_set_parent(aw, ui->cont_left);
		lv_obj_clear_flag(aw, LV_OBJ_FLAG_HIDDEN);
		lv_obj_set_style_border_width(aw, 0, 0);
	} else {
		lv_obj_add_flag(ui->dock_left, LV_OBJ_FLAG_HIDDEN);
	}

	if (ui->right_open) {
		lv_obj_clear_flag(ui->dock_right, LV_OBJ_FLAG_HIDDEN);
		build_dock_tabs(ui, ui->tabs_right, false);
		lv_obj_t *aw = mod_widget(ui, ui->right_active);
		lv_obj_set_parent(aw, ui->cont_right);
		lv_obj_clear_flag(aw, LV_OBJ_FLAG_HIDDEN);
		lv_obj_set_style_border_width(aw, 0, 0);
	} else {
		lv_obj_add_flag(ui->dock_right, LV_OBJ_FLAG_HIDDEN);
	}

	apply_dock_widths(ui);

	for (int d = 0; d < 2; d++) populate_deck(ui, d);
	refresh_logs(ui);
	refresh_digis(ui);
	refresh_dynamic_labels(ui);
	lv_obj_update_layout(ui->body);
	restore_scroll_y(ui->set_wrap, sy_set);
	restore_scroll_y(ui->deck_wrap[0], sy_deck0);
	restore_scroll_y(ui->deck_wrap[1], sy_deck1);
	restore_scroll_y(ui->log_list, sy_log);
	restore_scroll_y(ui->digi_list, sy_digi);
	lv_obj_move_foreground(ui->focus_overlay);
	lv_obj_move_foreground(ui->picker_overlay);
	lv_obj_move_foreground(ui->keypad_overlay);
	lv_obj_move_foreground(ui->log_modal);
	if (ui->osk && ui_osk_is_open(ui->osk))
		lv_obj_move_foreground(ui_osk_root(ui->osk));
}

static void build_log_modal(ui_console_t *ui)
{
	const ui_palette_t *p = ui->pal;
	int32_t mw = ui->hidpi ? 460 : 320;
	int32_t fh = ui->hidpi ? 48 : 28;

	ui->log_modal = lv_obj_create(ui->screen);
	lv_obj_set_size(ui->log_modal, mw, LV_SIZE_CONTENT);
	lv_obj_center(ui->log_modal);
	style_clean_box(ui->log_modal, p->bg_dock_hdr, p->border_focus, 2, 6);
	lv_obj_set_flex_flow(ui->log_modal, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_gap(ui->log_modal, 4, 0);
	lv_obj_clear_flag(ui->log_modal, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(ui->log_modal, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_FLOATING);

	lv_obj_t *hdr = lv_obj_create(ui->log_modal);
	lv_obj_set_size(hdr, LV_PCT(100), ui->hidpi ? 44 : 28);
	style_clean_box(hdr, p->bg_panel, p->border_bezel, 1, 4);
	lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
	ui->log_modal_title = lv_label_create(hdr);
	lv_label_set_text(ui->log_modal_title, "NEW QSO");
	lv_obj_set_style_text_font(ui->log_modal_title, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->log_modal_title, ui_col(p->accent), 0);

	lv_obj_t *xb = lv_button_create(hdr);
	lv_obj_set_size(xb, ui->hidpi ? 44 : 28, ui->hidpi ? 36 : 22);
	style_clean_box(xb, p->tx_bg, p->border_softkey, 1, 0);
	lv_obj_t *xl = lv_label_create(xb);
	lv_label_set_text(xl, LV_SYMBOL_CLOSE);
	lv_obj_set_style_text_color(xl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(xl);
	lv_obj_add_event_cb(xb, on_log_modal_cancel, LV_EVENT_CLICKED, ui);

	ui->log_ta_call = lv_textarea_create(ui->log_modal);
	lv_obj_set_width(ui->log_ta_call, LV_PCT(100));
	style_textarea(ui->log_ta_call, ui, fh);
	lv_textarea_set_placeholder_text(ui->log_ta_call, "Callsign (e.g. K7ABC)");
	bind_ta_osk(ui, ui->log_ta_call, "LOG: CALLSIGN", LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_log_field);

	lv_obj_t *rst_row = lv_obj_create(ui->log_modal);
	lv_obj_set_size(rst_row, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(rst_row, p->bg_dock_hdr, p->bg_dock_hdr, 0, 0);
	lv_obj_set_flex_flow(rst_row, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_gap(rst_row, 4, 0);

	ui->log_ta_rst_s = lv_textarea_create(rst_row);
	lv_obj_set_flex_grow(ui->log_ta_rst_s, 1);
	style_textarea(ui->log_ta_rst_s, ui, fh);
	lv_textarea_set_placeholder_text(ui->log_ta_rst_s, "RST S");
	bind_ta_osk(ui, ui->log_ta_rst_s, "LOG: RST SENT", LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_log_field);

	ui->log_ta_rst_r = lv_textarea_create(rst_row);
	lv_obj_set_flex_grow(ui->log_ta_rst_r, 1);
	style_textarea(ui->log_ta_rst_r, ui, fh);
	lv_textarea_set_placeholder_text(ui->log_ta_rst_r, "RST R");
	bind_ta_osk(ui, ui->log_ta_rst_r, "LOG: RST RCVD", LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_log_field);

	ui->log_ta_grid = lv_textarea_create(rst_row);
	lv_obj_set_flex_grow(ui->log_ta_grid, 1);
	style_textarea(ui->log_ta_grid, ui, fh);
	lv_textarea_set_placeholder_text(ui->log_ta_grid, "Grid");
	bind_ta_osk(ui, ui->log_ta_grid, "LOG: GRID", LV_KEYBOARD_MODE_TEXT_UPPER, false, submit_log_field);

	ui->log_ta_notes = lv_textarea_create(ui->log_modal);
	lv_obj_set_width(ui->log_ta_notes, LV_PCT(100));
	style_textarea(ui->log_ta_notes, ui, fh);
	lv_textarea_set_placeholder_text(ui->log_ta_notes, "Notes / comments");
	bind_ta_osk(ui, ui->log_ta_notes, "LOG: NOTES", LV_KEYBOARD_MODE_TEXT_LOWER, false, submit_log_field);

	lv_obj_t *btns = lv_obj_create(ui->log_modal);
	lv_obj_set_size(btns, LV_PCT(100), ui->hidpi ? 52 : 32);
	style_clean_box(btns, p->bg_dock_hdr, p->bg_dock_hdr, 0, 0);
	lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(btns, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_gap(btns, 6, 0);

	int32_t bh = ui->hidpi ? 46 : 28;
	lv_obj_t *bsave = lv_button_create(btns);
	lv_obj_set_flex_grow(bsave, 1);
	lv_obj_set_height(bsave, bh);
	style_clean_box(bsave, p->bg_softkey_active, p->border_focus, 1, 2);
	lv_obj_t *bsl = lv_label_create(bsave);
	lv_label_set_text(bsl, "SAVE");
	lv_obj_set_style_text_font(bsl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(bsl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(bsl);
	lv_obj_add_event_cb(bsave, on_log_modal_save, LV_EVENT_CLICKED, ui);

	ui->log_modal_del = lv_button_create(btns);
	lv_obj_set_size(ui->log_modal_del, ui->hidpi ? 100 : 68, bh);
	style_clean_box(ui->log_modal_del, p->tx_bg, p->border_softkey, 1, 2);
	lv_obj_t *bdl = lv_label_create(ui->log_modal_del);
	lv_label_set_text(bdl, "DELETE");
	lv_obj_set_style_text_font(bdl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(bdl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(bdl);
	lv_obj_add_event_cb(ui->log_modal_del, on_log_del_btn, LV_EVENT_CLICKED, ui);

	lv_obj_t *bcanc = lv_button_create(btns);
	lv_obj_set_flex_grow(bcanc, 1);
	lv_obj_set_height(bcanc, bh);
	style_clean_box(bcanc, p->bg_softkey, p->border_softkey, 1, 2);
	lv_obj_t *bcl = lv_label_create(bcanc);
	lv_label_set_text(bcl, "CANCEL");
	lv_obj_set_style_text_font(bcl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(bcl, ui_col(p->fg_primary), 0);
	lv_obj_center(bcl);
	lv_obj_add_event_cb(bcanc, on_log_modal_cancel, LV_EVENT_CLICKED, ui);
}

static void build_chrome(ui_console_t *ui)
{
	lv_obj_clean(ui->screen);
	ui->pan_info_lbl = NULL;
	ui->pan_wrap = NULL;
	ui->pan_toolbar = NULL;
	ui->digi_list = NULL;
	ui->digi_ta = NULL;
	ui->log_list = NULL;
	ui->cmd_ta = NULL;
	ui->cmd_log_lbl = NULL;
	ui->set_wrap = NULL;
	ui->st_ta_call = ui->st_ta_grid = ui->st_ta_pota = ui->st_ta_sota = ui->st_ta_iota = NULL;
	ui->st_status_lbl = NULL;
	ui->wifi_status_lbl = ui->wifi_ap_list = ui->wifi_ta_ssid = ui->wifi_ta_pass = NULL;
	ui->ext_swr_canvas = NULL;
	ui->ext_diag_lbl = NULL;
	ui->focus_overlay = NULL;
	ui->picker_overlay = NULL;
	ui->picker_lbl = NULL;
	ui->picker_opts_row = NULL;
	ui->picker_close_btn = NULL;
	ui->focused_ta = NULL;
	ui->ta_press_obj = NULL;
	ui->keypad_overlay = NULL;
	ui->log_modal = NULL;
	ui->drag_ghost = NULL;
	ui->drag_trash = NULL;
	ui->drag_src_obj = NULL;
	ui->drag_top_placeholder = NULL;
	ui->dock_splitter = NULL;
	ui->dock_splitter_grip = NULL;
	ui->dock_splitting = false;
	memset(ui->top_item_btns, 0, sizeof(ui->top_item_btns));
	ui->osk_bind_count = 0;

	ui->pal = ui_theme_get(ui->style_id);
	ui_metrics_compute(&ui->met, ui->w, ui->h, ui->hidpi);

	lv_obj_set_style_bg_color(ui->screen, ui_col(ui->pal->bg_panel), 0);
	lv_obj_set_style_bg_opa(ui->screen, LV_OPA_COVER, 0);
	lv_obj_clear_flag(ui->screen, LV_OBJ_FLAG_SCROLLABLE);

	/* TOP TRANSCEIVER CLUSTER */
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
	apply_btn_press_style(ui->vfo_well, ui->pal->bg_recessed);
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

	ui->smeter = ui_smeter_create(ui->top_bar, ui->met.smeter_w, ui->met.smeter_h, ui->pal);

	ui->top_strip = lv_obj_create(ui->top_bar);
	int32_t strip_w = ui->w - ui->met.vfo_w - ui->met.smeter_w - ui->met.pad * 6;
	lv_obj_set_size(ui->top_strip, strip_w, ui->met.top_bar_h - ui->met.pad * 2);
	style_clean_box(ui->top_strip, ui->pal->bg_dock_hdr, ui->pal->bg_dock_hdr, 0, 0);
	lv_obj_set_flex_flow(ui->top_strip, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->top_strip, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scroll_dir(ui->top_strip, LV_DIR_HOR);
	lv_obj_set_style_pad_gap(ui->top_strip, ui->hidpi ? 4 : 3, 0);
	rebuild_top_strip(ui);

	/* Body holding Left/Right docks & Live Custom Dashboard */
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

	ui->dock_splitter = lv_obj_create(ui->body);
	lv_obj_set_width(ui->dock_splitter, ui->hidpi ? 16 : 10);
	style_clean_box(ui->dock_splitter, ui->pal->bg_dock_hdr, ui->pal->border_bezel, 1, 0);
	lv_obj_clear_flag(ui->dock_splitter, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
	lv_obj_add_flag(ui->dock_splitter, LV_OBJ_FLAG_CLICKABLE);
	ui->dock_splitter_grip = lv_obj_create(ui->dock_splitter);
	lv_obj_set_size(ui->dock_splitter_grip, 4, ui->hidpi ? 64 : 44);
	lv_obj_set_style_bg_color(ui->dock_splitter_grip, ui_col(ui->pal->border_softkey), 0);
	lv_obj_set_style_bg_opa(ui->dock_splitter_grip, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(ui->dock_splitter_grip, 0, 0);
	lv_obj_set_style_radius(ui->dock_splitter_grip, 2, 0);
	lv_obj_clear_flag(ui->dock_splitter_grip, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_center(ui->dock_splitter_grip);
	lv_obj_add_event_cb(ui->dock_splitter, on_dock_splitter_event, LV_EVENT_PRESSED, ui);
	lv_obj_add_event_cb(ui->dock_splitter, on_dock_splitter_event, LV_EVENT_PRESSING, ui);
	lv_obj_add_event_cb(ui->dock_splitter, on_dock_splitter_event, LV_EVENT_RELEASED, ui);
	lv_obj_add_event_cb(ui->dock_splitter, on_dock_splitter_event, LV_EVENT_PRESS_LOST, ui);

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
	style_clean_box(ui->dashboard, ui->pal->bg_panel, ui->pal->border_bezel, 1, 4);
	lv_obj_set_flex_flow(ui->dashboard, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_gap(ui->dashboard, 4, 0);
	lv_obj_clear_flag(ui->dashboard, LV_OBJ_FLAG_SCROLLABLE);

	ui->dash_bar = lv_obj_create(ui->dashboard);
	style_clean_box(ui->dash_bar, ui->pal->bg_dock_hdr, ui->pal->border_bezel, 1, 2);
	lv_obj_set_flex_flow(ui->dash_bar, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->dash_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scroll_dir(ui->dash_bar, LV_DIR_HOR);
	lv_obj_set_style_pad_gap(ui->dash_bar, 4, 0);

	ui->dash_stage = lv_obj_create(ui->dashboard);
	style_clean_box(ui->dash_stage, ui->pal->bg_recessed, ui->pal->border_bezel, 0, 2);
	lv_obj_set_flex_flow(ui->dash_stage, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_gap(ui->dash_stage, ui->met.gap, 0);
	lv_obj_set_scroll_dir(ui->dash_stage, LV_DIR_VER);
	lv_obj_add_flag(ui->dashboard, LV_OBJ_FLAG_HIDDEN);

	build_modules(ui);

	/* Contextual Overlay FOCUS Strip */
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
	lv_label_set_text(xl, LV_SYMBOL_CLOSE);
	lv_obj_set_style_text_font(xl, ui->hidpi ? ui->met.font_value : ui->met.font_small, 0);
	lv_obj_set_style_text_color(xl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(xl);
	lv_obj_add_event_cb(xb, on_focus_close, LV_EVENT_CLICKED, ui);

	/* Contextual Bottom Overlay Option-Picker Bar (BAND, MODE, STEP, AGC, ATT) */
	ui->picker_overlay = lv_obj_create(ui->screen);
	lv_obj_set_pos(ui->picker_overlay, 12, ui->h - ui->met.focus_h - 8);
	lv_obj_set_size(ui->picker_overlay, ui->w - 24, ui->met.focus_h);
	style_clean_box(ui->picker_overlay, ui->pal->bg_dock_hdr, ui->pal->border_focus, 2, 6);
	lv_obj_set_flex_flow(ui->picker_overlay, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->picker_overlay, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_gap(ui->picker_overlay, ui->hidpi ? 10 : 6, 0);
	lv_obj_clear_flag(ui->picker_overlay, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(ui->picker_overlay, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_FLOATING);

	ui->picker_lbl = lv_label_create(ui->picker_overlay);
	lv_obj_set_style_text_font(ui->picker_lbl, ui->met.font_value, 0);
	lv_obj_set_style_text_color(ui->picker_lbl, ui_col(ui->pal->led_active), 0);
	lv_label_set_text(ui->picker_lbl, "BAND");

	ui->picker_opts_row = lv_obj_create(ui->picker_overlay);
	lv_obj_set_height(ui->picker_opts_row, fbtn_h + 4);
	lv_obj_set_flex_grow(ui->picker_opts_row, 1);
	style_clean_box(ui->picker_opts_row, ui->pal->bg_dock_hdr, ui->pal->bg_dock_hdr, 0, 0);
	lv_obj_set_flex_flow(ui->picker_opts_row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ui->picker_opts_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_gap(ui->picker_opts_row, ui->hidpi ? 8 : 5, 0);
	lv_obj_set_scroll_dir(ui->picker_opts_row, LV_DIR_HOR);

	ui->picker_close_btn = lv_button_create(ui->picker_overlay);
	lv_obj_set_size(ui->picker_close_btn, ui->hidpi ? 104 : 66, fbtn_h);
	style_clean_box(ui->picker_close_btn, ui->pal->tx_bg, ui->pal->border_softkey, 1, 0);
	lv_obj_t *pl = lv_label_create(ui->picker_close_btn);
	lv_label_set_text(pl, "DONE");
	lv_obj_set_style_text_font(pl, ui->hidpi ? ui->met.font_small : ui->met.font_label, 0);
	lv_obj_set_style_text_color(pl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(pl);
	lv_obj_add_event_cb(ui->picker_close_btn, on_picker_close, LV_EVENT_CLICKED, ui);

	/* Direct Frequency Keypad Overlay */
	ui->keypad_overlay = lv_obj_create(ui->screen);
	lv_obj_set_size(ui->keypad_overlay, ui->hidpi ? 430 : 272, ui->hidpi ? 490 : 316);
	lv_obj_center(ui->keypad_overlay);
	style_clean_box(ui->keypad_overlay, ui->pal->bg_dock_hdr, ui->pal->border_focus, 2, 8);
	lv_obj_set_flex_flow(ui->keypad_overlay, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_gap(ui->keypad_overlay, 6, 0);
	lv_obj_clear_flag(ui->keypad_overlay, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(ui->keypad_overlay, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_FLOATING);

	lv_obj_t *kp_hdr = lv_obj_create(ui->keypad_overlay);
	lv_obj_set_size(kp_hdr, LV_PCT(100), ui->hidpi ? 52 : 34);
	style_clean_box(kp_hdr, ui->pal->bg_recessed, ui->pal->border_bezel, 1, 4);
	lv_obj_set_flex_flow(kp_hdr, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(kp_hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(kp_hdr, LV_OBJ_FLAG_SCROLLABLE);

	ui->keypad_disp = lv_label_create(kp_hdr);
	lv_obj_set_flex_grow(ui->keypad_disp, 1);
	lv_label_set_text(ui->keypad_disp, "Enter kHz / MHz");
	lv_obj_set_style_text_font(ui->keypad_disp, ui->met.font_value, 0);
	lv_obj_set_style_text_color(ui->keypad_disp, ui_col(ui->pal->fg_vfo), 0);

	lv_obj_t *kp_x = lv_button_create(kp_hdr);
	lv_obj_set_size(kp_x, ui->hidpi ? 48 : 30, ui->hidpi ? 42 : 26);
	style_clean_box(kp_x, ui->pal->tx_bg, ui->pal->border_softkey, 1, 0);
	lv_obj_t *kpxl = lv_label_create(kp_x);
	lv_label_set_text(kpxl, LV_SYMBOL_CLOSE);
	lv_obj_set_style_text_color(kpxl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(kpxl);
	lv_obj_add_event_cb(kp_x, on_keypad_close, LV_EVENT_CLICKED, ui);

	lv_obj_t *kg = lv_obj_create(ui->keypad_overlay);
	lv_obj_set_size(kg, LV_PCT(100), LV_SIZE_CONTENT);
	style_clean_box(kg, ui->pal->bg_panel, ui->pal->border_bezel, 1, ui->hidpi ? 6 : 4);
	lv_obj_set_style_pad_gap(kg, ui->hidpi ? 6 : 3, 0);
	lv_obj_set_flex_flow(kg, LV_FLEX_FLOW_ROW_WRAP);
	static const char *keys[] = {
		"7","8","9","CLR", "4","5","6","BS", "1","2","3",".", "0","00","CANCEL","ENT"
	};
	for (int i = 0; i < 16; i++) {
		lv_obj_t *kb = lv_button_create(kg);
		bool is_ent = !strcmp(keys[i], "ENT");
		bool is_canc = !strcmp(keys[i], "CANCEL");
		lv_obj_set_size(kb, ui->hidpi ? 94 : 58, ui->hidpi ? 76 : 44);
		uint32_t kbg = is_ent ? ui->pal->bg_softkey_active : (is_canc ? ui->pal->tx_bg : ui->pal->bg_softkey);
		style_clean_box(kb, kbg, is_ent ? ui->pal->border_focus : ui->pal->border_softkey, 1, 0);
		lv_obj_t *kl = lv_label_create(kb);
		lv_label_set_text(kl, keys[i]);
		lv_obj_set_style_text_font(kl, ui->hidpi ? (is_canc ? ui->met.font_small : ui->met.font_value)
		                                         : (is_canc ? ui->met.font_label : ui->met.font_small), 0);
		lv_obj_set_style_text_color(kl, ui_col((is_ent || is_canc) ? 0xFFFFFFu : ui->pal->fg_primary), 0);
		lv_obj_center(kl);
		lv_obj_set_user_data(kb, (void *)keys[i]);
		lv_obj_add_event_cb(kb, on_keypad_key, LV_EVENT_CLICKED, ui);
	}

	build_log_modal(ui);

	/* Drag trash drop zone */
	ui->drag_trash = lv_obj_create(ui->screen);
	lv_obj_set_size(ui->drag_trash, ui->hidpi ? 320 : 220, ui->hidpi ? 80 : 52);
	lv_obj_set_pos(ui->drag_trash, (ui->w - (ui->hidpi ? 320 : 220)) / 2, ui->met.top_bar_h + 10);
	style_clean_box(ui->drag_trash, ui->pal->tx_bg, ui->pal->border_focus, 2, 4);
	lv_obj_clear_flag(ui->drag_trash, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_flag(ui->drag_trash, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_FLOATING);
	ui->drag_trash_lbl = lv_label_create(ui->drag_trash);
	lv_label_set_text(ui->drag_trash_lbl, LV_SYMBOL_TRASH "  DROP TO REMOVE");
	lv_obj_set_style_text_font(ui->drag_trash_lbl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->drag_trash_lbl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(ui->drag_trash_lbl);

	/* Elevated floating drag ghost with drop shadow */
	ui->drag_ghost = lv_obj_create(ui->screen);
	lv_obj_set_size(ui->drag_ghost, ui->hidpi ? 132 : 96, ui->hidpi ? 60 : 40);
	style_clean_box(ui->drag_ghost, ui->pal->bg_softkey_active, ui->pal->border_focus, 3, 4);
	lv_obj_set_style_bg_opa(ui->drag_ghost, LV_OPA_90, 0);
	lv_obj_set_style_shadow_width(ui->drag_ghost, 22, 0);
	lv_obj_set_style_shadow_offset_y(ui->drag_ghost, 6, 0);
	lv_obj_set_style_shadow_opa(ui->drag_ghost, LV_OPA_70, 0);
	lv_obj_set_style_shadow_color(ui->drag_ghost, ui_col(0x000000u), 0);
	lv_obj_clear_flag(ui->drag_ghost, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_flag(ui->drag_ghost, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_FLOATING);
	ui->drag_ghost_lbl = lv_label_create(ui->drag_ghost);
	lv_label_set_text(ui->drag_ghost_lbl, "");
	lv_obj_set_style_text_font(ui->drag_ghost_lbl, ui->met.font_small, 0);
	lv_obj_set_style_text_color(ui->drag_ghost_lbl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(ui->drag_ghost_lbl);

	ui->osk = ui_osk_create(ui->screen, ui->w, ui->h, ui->pal, &ui->met);

	rebuild_layout(ui);
	refresh_focus_overlay(ui);
	refresh_picker_overlay(ui);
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
	ui->osk_enabled = true;
	ui->selected_log_id = -1;
	ui->modal_log_id = -1;
	snprintf(ui->sim_wifi_st.message, sizeof(ui->sim_wifi_st.message), "Ready (simulated)");

	reset_default_layout_state(ui);

	if (backend && backend->ops) {
		backend->ops->get_caps(backend, &ui->caps);
		backend->ops->get_state(backend, &ui->state);
		backend->ops->get_meter(backend, &ui->meter);
		ui->last_state_ver = ui->state.state_version;
	}

	lv_indev_t *indev = lv_indev_get_next(NULL);
	while (indev) {
		if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
			ui->ptr_indev = indev;
			lv_indev_set_long_press_time(indev, 700);
			lv_indev_add_event_cb(indev, on_global_indev, LV_EVENT_PRESSED, ui);
			lv_indev_add_event_cb(indev, on_global_indev, LV_EVENT_RELEASED, ui);
			break;
		}
		indev = lv_indev_get_next(indev);
	}

	build_chrome(ui);
	return ui;
}

static void free_child_drivers(ui_console_t *ui)
{
	if (ui->osk) { ui_osk_destroy(ui->osk); ui->osk = NULL; }
	if (ui->pan) { ui_panadapter_destroy(ui->pan); ui->pan = NULL; }
	if (ui->smeter) { ui_smeter_destroy(ui->smeter); ui->smeter = NULL; }
	free(ui->ext_swr_buf);
	ui->ext_swr_buf = NULL;
}

void ui_console_destroy(ui_console_t *ui)
{
	if (!ui) return;
	if (ui->ptr_indev) {
		lv_indev_remove_event_cb_with_user_data(ui->ptr_indev, on_global_indev, ui);
		ui->ptr_indev = NULL;
	}
	free_child_drivers(ui);
	free(ui);
}

void ui_console_set_profile_cb(ui_console_t *ui, ui_profile_switch_cb_t cb, void *ud) { if (ui) { ui->on_profile_switch = cb; ui->profile_ud = ud; } }
void ui_console_set_hidpi_cb(ui_console_t *ui, ui_hidpi_cb_t cb, void *ud) { if (ui) { ui->on_hidpi_change = cb; ui->hidpi_ud = ud; } }

void ui_console_set_wifi_ops(ui_console_t *ui, const ui_wifi_ops_t *ops, void *ctx)
{
	if (!ui) return;
	ui->wifi_ops = ops;
	ui->wifi_ctx = ctx;
	refresh_wifi_widgets(ui);
}

void ui_console_get_wifi_status(const ui_console_t *ui, ui_wifi_status_t *out)
{
	if (!out) return;
	memset(out, 0, sizeof(*out));
	if (!ui) return;
	if (ui->wifi_ops && ui->wifi_ops->get_status) ui->wifi_ops->get_status(ui->wifi_ctx, out);
	else sim_wifi_get_status((void *)ui, out);
}

int ui_console_wifi_scan(ui_console_t *ui)
{
	if (!ui) return 0;
	if (ui->wifi_ops && ui->wifi_ops->scan)
		ui->wifi_ap_count = ui->wifi_ops->scan(ui->wifi_ctx, ui->wifi_aps, UI_WIFI_MAX_APS);
	else
		ui->wifi_ap_count = sim_wifi_scan(ui, ui->wifi_aps, UI_WIFI_MAX_APS);
	if (ui->wifi_ap_count < 0) ui->wifi_ap_count = 0;
	return ui->wifi_ap_count;
}

bool ui_console_wifi_connect(ui_console_t *ui, const char *ssid, const char *password)
{
	if (!ui) return false;
	if (ssid) snprintf(ui->wifi_ssid_buf, sizeof(ui->wifi_ssid_buf), "%s", ssid);
	if (password) snprintf(ui->wifi_pass_buf, sizeof(ui->wifi_pass_buf), "%s", password);
	int rc = (ui->wifi_ops && ui->wifi_ops->connect)
		? ui->wifi_ops->connect(ui->wifi_ctx, ui->wifi_ssid_buf, ui->wifi_pass_buf)
		: sim_wifi_connect(ui, ui->wifi_ssid_buf, ui->wifi_pass_buf);
	refresh_wifi_widgets(ui);
	return (rc == 0);
}

void ui_console_wifi_disconnect(ui_console_t *ui)
{
	if (!ui) return;
	if (ui->wifi_ops && ui->wifi_ops->disconnect) ui->wifi_ops->disconnect(ui->wifi_ctx);
	else sim_wifi_disconnect(ui);
	refresh_wifi_widgets(ui);
}

void ui_console_set_backend(ui_console_t *ui, rig_backend_t *backend)
{
	if (!ui || !backend) return;
	ui->backend = backend;
	ui->armed_tile = NULL;
	ui->picker_tile = NULL;
	ui->swr_sweeping = false;
	ui->swr_count = 0;
	ui->selected_log_id = -1;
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

ui_style_id_t ui_console_get_style(const ui_console_t *ui) { return ui ? ui->style_id : UI_STYLE_ICOM_TFT; }

void ui_console_set_hidpi(ui_console_t *ui, bool hidpi)
{
	if (!ui || ui->hidpi == hidpi) return;
	float prev_def = ui->hidpi ? 0.50f : 0.56f;
	float next_def = hidpi ? 0.50f : 0.56f;
	if (fabsf(ui->dock_split - prev_def) < 0.005f) ui->dock_split = next_def;
	ui->hidpi = hidpi;
	ui->w = hidpi ? UI_TAB5_WIDTH : ui->base_w;
	ui->h = hidpi ? UI_TAB5_HEIGHT : ui->base_h;
	ui->min_tile_h_observed = 0;
	if (ui->on_hidpi_change) ui->on_hidpi_change(ui->hidpi_ud, ui->hidpi, ui->w, ui->h);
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
	if (from_left) { ui->right_active = mod; ui->right_open = true; ensure_active_dock_valid(ui, true); }
	else { ui->left_active = mod; ui->left_open = true; ensure_active_dock_valid(ui, false); }
	rebuild_layout(ui);
}

void ui_console_open_tab(ui_console_t *ui, ui_module_id_t mod)
{
	if (!ui || mod < 0 || mod >= UI_MOD_COUNT || ui->mod_hidden[mod]) return;
	if (ui->mod_side[mod] == 0) { ui->left_active = mod; ui->left_open = true; }
	else { ui->right_active = mod; ui->right_open = true; }
	rebuild_layout(ui);
}

void ui_console_set_module_hidden(ui_console_t *ui, ui_module_id_t mod, bool hidden)
{
	if (!ui || mod < 0 || mod >= UI_MOD_COUNT || mod == UI_MOD_SET) return;
	ui->mod_hidden[mod] = hidden;
	if (hidden) ui->dash_cards[mod] = false;
	ensure_active_dock_valid(ui, true);
	ensure_active_dock_valid(ui, false);
	rebuild_layout(ui);
	rebuild_set_tab(ui);
}

bool ui_console_is_module_hidden(const ui_console_t *ui, ui_module_id_t mod) { return (ui && mod >= 0 && mod < UI_MOD_COUNT) ? ui->mod_hidden[mod] : false; }
int ui_console_get_module_side(const ui_console_t *ui, ui_module_id_t mod) { return (ui && mod >= 0 && mod < UI_MOD_COUNT) ? (int)ui->mod_side[mod] : 1; }

void ui_console_set_show_move_btns(ui_console_t *ui, bool show)
{
	if (!ui) return;
	ui->show_move_btns = show;
	rebuild_layout(ui);
	rebuild_set_tab(ui);
}

bool ui_console_top_bar_add(ui_console_t *ui, const char *item_id, int insert_idx)
{
	if (!ui || !item_id || !item_id[0] || ui->top_item_count >= UI_MAX_TOP_ITEMS) return false;
	for (int i = 0; i < ui->top_item_count; i++) if (!strcmp(ui->top_items[i], item_id)) return false;
	if (insert_idx < 0) insert_idx = 0;
	if (insert_idx > ui->top_item_count) insert_idx = ui->top_item_count;
	if (insert_idx < ui->top_item_count)
		memmove(&ui->top_items[insert_idx + 1], &ui->top_items[insert_idx], (size_t)(ui->top_item_count - insert_idx) * UI_ID_SZ);
	snprintf(ui->top_items[insert_idx], UI_ID_SZ, "%s", item_id);
	ui->top_item_count++;
	ui->dirty_top = true;
	ui->dirty_set = true;
	return true;
}

bool ui_console_top_bar_remove(ui_console_t *ui, const char *item_id)
{
	if (!ui || !item_id || !item_id[0]) return false;
	for (int i = 0; i < ui->top_item_count; i++) {
		if (!strcmp(ui->top_items[i], item_id)) {
			if (i + 1 < ui->top_item_count)
				memmove(&ui->top_items[i], &ui->top_items[i + 1], (size_t)(ui->top_item_count - i - 1) * UI_ID_SZ);
			ui->top_item_count--;
			ui->dirty_top = true;
			ui->dirty_set = true;
			return true;
		}
	}
	return false;
}

bool ui_console_top_bar_move(ui_console_t *ui, int from_idx, int to_idx)
{
	if (!ui || from_idx < 0 || from_idx >= ui->top_item_count) return false;
	if (to_idx < 0) to_idx = 0;
	if (to_idx >= ui->top_item_count) to_idx = ui->top_item_count - 1;
	if (from_idx == to_idx) return true;
	char tmp[UI_ID_SZ];
	snprintf(tmp, sizeof(tmp), "%s", ui->top_items[from_idx]);
	if (from_idx < to_idx) memmove(&ui->top_items[from_idx], &ui->top_items[from_idx + 1], (size_t)(to_idx - from_idx) * UI_ID_SZ);
	else memmove(&ui->top_items[to_idx + 1], &ui->top_items[to_idx], (size_t)(from_idx - to_idx) * UI_ID_SZ);
	snprintf(ui->top_items[to_idx], UI_ID_SZ, "%s", tmp);
	ui->dirty_top = true;
	return true;
}

int ui_console_top_bar_count(const ui_console_t *ui) { return ui ? (2 + ui->top_item_count) : 0; }

bool ui_console_deck_reorder(ui_console_t *ui, int deck_idx, const char *tile_id, int to_idx)
{
	if (!ui || deck_idx < 0 || deck_idx >= 2 || !tile_id || !tile_id[0]) return false;
	int cnt = ui->deck_order_count[deck_idx], from_idx = -1;
	for (int i = 0; i < cnt; i++) if (!strcmp(ui->deck_order[deck_idx][i], tile_id)) { from_idx = i; break; }
	if (from_idx < 0) return false;
	if (to_idx < 0) to_idx = 0;
	if (to_idx >= cnt) to_idx = cnt - 1;
	if (from_idx == to_idx) return true;
	char tmp[UI_ID_SZ];
	snprintf(tmp, sizeof(tmp), "%s", ui->deck_order[deck_idx][from_idx]);
	if (from_idx < to_idx) memmove(&ui->deck_order[deck_idx][from_idx], &ui->deck_order[deck_idx][from_idx + 1], (size_t)(to_idx - from_idx) * UI_ID_SZ);
	else memmove(&ui->deck_order[deck_idx][to_idx + 1], &ui->deck_order[deck_idx][to_idx], (size_t)(from_idx - to_idx) * UI_ID_SZ);
	snprintf(ui->deck_order[deck_idx][to_idx], UI_ID_SZ, "%s", tmp);
	ui->dirty_decks = true;
	return true;
}

void ui_console_reset_layout(ui_console_t *ui)
{
	if (!ui) return;
	reset_default_layout_state(ui);
	rebuild_top_strip(ui);
	rebuild_layout(ui);
	rebuild_set_tab(ui);
}

bool ui_console_is_osk_visible(const ui_console_t *ui) { return ui && ui->osk && ui_osk_is_open(ui->osk); }

bool ui_console_verify_osk_no_overlap(ui_console_t *ui, int field_idx)
{
	if (!ui || !ui->osk) return false;
	lv_obj_t *ta = NULL;
	const char *title = "";
	lv_keyboard_mode_t mode = LV_KEYBOARD_MODE_TEXT_LOWER;
	bool keep = false;
	ui_osk_submit_cb_t cb = NULL;
	bool close_modal = false;

	if (field_idx == 0) {
		ui_console_open_tab(ui, UI_MOD_CMD);
		ta = ui->cmd_ta; title = "COMMAND / CAT"; keep = true; cb = submit_cmd_text;
	} else if (field_idx == 1) {
		ui_console_open_tab(ui, UI_MOD_DIGI);
		ta = ui->digi_ta; title = "DIGI TX"; mode = LV_KEYBOARD_MODE_TEXT_UPPER; keep = true; cb = submit_digi_text;
	} else if (field_idx == 2) {
		ui_console_open_tab(ui, UI_MOD_LOG);
		open_log_modal(ui, false);
		ta = ui->log_ta_notes; title = "LOG: NOTES"; cb = submit_log_field;
		close_modal = true;
	} else if (field_idx == 3) {
		ui_console_open_tab(ui, UI_MOD_SET);
		ta = ui->wifi_ta_pass; title = "WI-FI: PASSWORD"; cb = submit_wifi_ta;
	} else {
		return false;
	}
	if (!ta) return false;

	ui_osk_open(ui->osk, ta, title, mode, keep, cb, ui);
	lv_obj_update_layout(ui->screen);
	lv_area_t tc, kc;
	lv_obj_get_coords(ta, &tc);
	lv_obj_get_coords(ui_osk_root(ui->osk), &kc);

	bool overlap_y = (tc.y1 < kc.y2) && (kc.y1 < tc.y2);
	bool ok = ui_osk_is_open(ui->osk) && !overlap_y && tc.y1 >= 0 && tc.y2 <= ui->h;

	ui_osk_close(ui->osk);
	if (close_modal) close_log_modal(ui);
	return ok;
}

void ui_console_arm_tile_by_id(ui_console_t *ui, const char *tile_id)
{
	if (!ui || !tile_id) return;
	const ui_tile_def_t *t = ui_tiles_find(tile_id);
	if (!t || t->kind != UI_TILE_FOCUS) return;
	if (ui->armed_tile == t) { ui_console_disarm_focus(ui); return; }
	if (ui->picker_tile) { ui->picker_tile = NULL; refresh_picker_overlay(ui); }
	ui->armed_tile = t;
	if (ui->backend && ui->backend->ops->set_mfk_target) ui->backend->ops->set_mfk_target(ui->backend, t->id);
	refresh_focus_overlay(ui);
}

void ui_console_disarm_focus(ui_console_t *ui)
{
	if (!ui) return;
	bool was = (ui->armed_tile != NULL);
	ui->armed_tile = NULL;
	if (was && ui->backend && ui->backend->ops->set_mfk_target) ui->backend->ops->set_mfk_target(ui->backend, "AF");
	refresh_focus_overlay(ui);
}

void ui_console_show_keypad(ui_console_t *ui, bool show)
{
	if (!ui) return;
	ui->keypad_open = show;
	if (show) {
		if (ui->osk && ui_osk_is_open(ui->osk)) ui_osk_close(ui->osk);
		if (ui->picker_tile) { ui->picker_tile = NULL; refresh_picker_overlay(ui); }
		unfocus_ta(ui);
		ui->keypad_buf[0] = '\0';
		lv_label_set_text(ui->keypad_disp, "Enter kHz / MHz");
		lv_obj_clear_flag(ui->keypad_overlay, LV_OBJ_FLAG_HIDDEN);
		lv_obj_move_foreground(ui->keypad_overlay);
	} else {
		lv_obj_add_flag(ui->keypad_overlay, LV_OBJ_FLAG_HIDDEN);
	}
}

static bool is_module_visible(const ui_console_t *ui, ui_module_id_t mod)
{
	if (!ui || ui->mod_hidden[mod]) return false;
	if (!ui->left_open && !ui->right_open) return ui->dash_cards[mod];
	return (ui->left_open && ui->left_active == mod) || (ui->right_open && ui->right_active == mod);
}

void ui_console_tick(ui_console_t *ui, uint64_t now_ms)
{
	if (!ui || !ui->backend) return;
	ui->backend->ops->poll(ui->backend, now_ms);
	ui->backend->ops->get_caps(ui->backend, &ui->caps);
	ui->backend->ops->get_state(ui->backend, &ui->state);
	ui->backend->ops->get_meter(ui->backend, &ui->meter);

	/* Belt-and-suspenders active drag tracking in case an input event was dropped */
	if (ui->drag_kind != UI_DRAG_NONE && ui->ptr_indev) {
		lv_point_t pt;
		lv_indev_get_point(ui->ptr_indev, &pt);
		if (lv_indev_get_state(ui->ptr_indev) == LV_INDEV_STATE_PRESSED) {
			update_drag_visual(ui, pt.x, pt.y);
		} else {
			finish_drag(ui, pt.x, pt.y);
		}
	}

	/* Never tear down or rebuild widgets while an active long-press drag owns drag_src_obj */
	if (ui->drag_kind == UI_DRAG_NONE) {
		if (ui->dirty_top) { ui->dirty_top = false; rebuild_top_strip(ui); }
		if (ui->dirty_layout) { ui->dirty_layout = false; rebuild_layout(ui); }
		if (ui->dirty_set) { ui->dirty_set = false; rebuild_set_tab(ui); }
		if (ui->dirty_decks) {
			ui->dirty_decks = false;
			for (int d = 0; d < 2; d++) populate_deck(ui, d);
		}
		if (ui->dirty_logs) { ui->dirty_logs = false; refresh_logs(ui); }
		if (ui->dirty_digis) { ui->dirty_digis = false; refresh_digis(ui); }
	}

	if (ui->smeter) ui_smeter_update(ui->smeter, &ui->meter, ui->caps.profile == RIG_PROFILE_QMX, now_ms);

	if (is_module_visible(ui, UI_MOD_PAN) && ui->pan) {
		ui->backend->ops->get_spectrum(ui->backend, &ui->spec);
		ui_panadapter_render(ui->pan, &ui->caps, &ui->state, &ui->spec);
	}

	if (ui->swr_sweeping) {
		ui->swr_step += 2;
		if (ui->swr_step >= ui->swr_count) { ui->swr_step = ui->swr_count; ui->swr_sweeping = false; }
		draw_swr_sweep(ui, ui->swr_step);
	}

	if (ui->drag_kind == UI_DRAG_NONE && ui->state.state_version != ui->last_state_ver) {
		ui->last_state_ver = ui->state.state_version;
		refresh_dynamic_labels(ui);
		refresh_focus_overlay(ui);
		if (ui->picker_tile) refresh_picker_overlay(ui);
		for (int d = 0; d < 2; d++) {
			if (is_module_visible(ui, (ui_module_id_t)(UI_MOD_MAIN + d))) populate_deck(ui, d);
		}
		if (is_module_visible(ui, UI_MOD_LOG)) refresh_logs(ui);
		if (is_module_visible(ui, UI_MOD_DIGI)) refresh_digis(ui);
	}
}

const char *ui_console_get_rig_id(const ui_console_t *ui) { return ui ? ui->caps.rig_id : ""; }
uint64_t ui_console_get_freq_hz(const ui_console_t *ui) { return ui ? ui->state.freq_hz : 0; }
int32_t ui_console_get_pan_span(const ui_console_t *ui) { return (ui && ui->pan) ? ui_panadapter_get_span(ui->pan) : 0; }

void ui_console_pan_reset(ui_console_t *ui)
{
	if (!ui || !ui->pan) return;
	ui_panadapter_reset_view(ui->pan, &ui->caps);
	refresh_dynamic_labels(ui);
}

void ui_console_handle_wheel(ui_console_t *ui, int32_t x, int32_t y, int32_t delta_y)
{
	if (!ui || delta_y == 0) return;
	lv_obj_update_layout(ui->screen);

	if (is_module_visible(ui, UI_MOD_PAN) && ui->pan) {
		lv_obj_t *po = ui_panadapter_obj(ui->pan);
		if (po && point_in_obj(po, x, y)) {
			lv_area_t pc;
			lv_obj_get_coords(po, &pc);
			ui_panadapter_zoom_factor(ui->pan, (delta_y < 0) ? 0.80f : 1.25f, x - pc.x1);
			refresh_dynamic_labels(ui);
			return;
		}
	}

	if (ui->vfo_well && point_in_obj(ui->vfo_well, x, y)) {
		if (!ui->state.vfo_lock && ui->backend && ui->backend->ops->set_freq) {
			int64_t step = (ui->state.step_hz > 0) ? (int64_t)ui->state.step_hz : 100;
			int64_t next_f = (int64_t)ui->state.freq_hz + ((delta_y < 0) ? step : -step);
			if (next_f < 100000) next_f = 100000;
			ui->backend->ops->set_freq(ui->backend, (uint64_t)next_f);
			ui->backend->ops->get_state(ui->backend, &ui->state);
			refresh_dynamic_labels(ui);
		}
		return;
	}

	/* Otherwise vertically scroll the nearest scrollable container under the cursor */
	int32_t step = (delta_y * 48) / 120;
	if (step == 0) step = (delta_y > 0) ? 8 : -8;
	if (step > 180) step = 180;
	if (step < -180) step = -180;

	lv_point_t pt = { x, y };
	lv_obj_t *cur = lv_indev_search_obj(ui->screen, &pt);
	while (cur && cur != ui->screen) {
		if (lv_obj_has_flag(cur, LV_OBJ_FLAG_SCROLLABLE) &&
		    (lv_obj_get_scroll_dir(cur) & LV_DIR_VER)) {
			int32_t sb = lv_obj_get_scroll_bottom(cur);
			int32_t st = lv_obj_get_scroll_top(cur);
			if (step > 0 && sb > 0) {
				int32_t dy = (step > sb) ? sb : step;
				lv_obj_scroll_by(cur, 0, -dy, LV_ANIM_OFF);
				return;
			}
			if (step < 0 && st > 0) {
				int32_t up = (-step > st) ? st : -step;
				lv_obj_scroll_by(cur, 0, up, LV_ANIM_OFF);
				return;
			}
		}
		cur = lv_obj_get_parent(cur);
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
	out->picker_overlay_visible = ui->picker_overlay && !lv_obj_has_flag(ui->picker_overlay, LV_OBJ_FLAG_HIDDEN);
	out->min_softkey_h = (int)ui->min_tile_h_observed;
	out->active_deck_tile_count = ui->active_deck_tiles;

	lv_area_t bar_c;
	lv_obj_get_coords(ui->top_bar, &bar_c);
	uint32_t nb = lv_obj_get_child_count(ui->top_strip);
	lv_area_t rects[20];
	int rc = 0;
	for (uint32_t i = 0; i < nb && rc < 20; i++) {
		lv_obj_t *ch = lv_obj_get_child(ui->top_strip, i);
		lv_obj_get_coords(ch, &rects[rc]);
		if (rects[rc].x2 > bar_c.x2 + 2 || rects[rc].y2 > bar_c.y2 + 2) out->top_bar_clipped++;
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

static bool get_obj_rect(const ui_console_t *ui, lv_obj_t *obj, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
	if (!ui || !obj || !lv_obj_is_valid(obj)) return false;
	lv_obj_update_layout(ui->screen);
	if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return false;
	lv_area_t a;
	lv_obj_get_coords(obj, &a);
	if (x) *x = a.x1;
	if (y) *y = a.y1;
	if (w) *w = a.x2 - a.x1 + 1;
	if (h) *h = a.y2 - a.y1 + 1;
	return true;
}

bool ui_console_is_dragging(const ui_console_t *ui)
{
	return ui && (ui->drag_kind != UI_DRAG_NONE);
}

bool ui_console_get_drag_ghost_rect(const ui_console_t *ui, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
	if (!ui || ui->drag_kind == UI_DRAG_NONE) return false;
	return get_obj_rect(ui, ui->drag_ghost, x, y, w, h);
}

bool ui_console_get_deck_tile_rect(const ui_console_t *ui, int deck_idx, int slot_idx, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
	if (!ui || deck_idx < 0 || deck_idx >= 2 || slot_idx < 0 || !ui->deck_grid[deck_idx]) return false;
	uint32_t cnt = lv_obj_get_child_count(ui->deck_grid[deck_idx]);
	if ((uint32_t)slot_idx >= cnt) return false;
	return get_obj_rect(ui, lv_obj_get_child(ui->deck_grid[deck_idx], (uint32_t)slot_idx), x, y, w, h);
}

bool ui_console_get_deck_tile_id(const ui_console_t *ui, int deck_idx, int slot_idx, char *out, size_t out_sz)
{
	if (!ui || !out || out_sz == 0 || deck_idx < 0 || deck_idx >= 2 || slot_idx < 0 || !ui->deck_grid[deck_idx]) return false;
	out[0] = '\0';
	uint32_t cnt = lv_obj_get_child_count(ui->deck_grid[deck_idx]);
	if ((uint32_t)slot_idx >= cnt) return false;
	lv_obj_t *ch = lv_obj_get_child(ui->deck_grid[deck_idx], (uint32_t)slot_idx);
	const ui_tile_def_t *t = (const ui_tile_def_t *)lv_obj_get_user_data(ch);
	if (!t || !t->id) return false;
	snprintf(out, out_sz, "%s", t->id);
	return true;
}

bool ui_console_get_top_bar_item_rect(const ui_console_t *ui, int slot_idx, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
	if (!ui || slot_idx < 0 || !ui->top_strip) return false;
	uint32_t child_idx = (uint32_t)(slot_idx + 2);
	if (child_idx >= lv_obj_get_child_count(ui->top_strip)) return false;
	return get_obj_rect(ui, lv_obj_get_child(ui->top_strip, child_idx), x, y, w, h);
}

bool ui_console_get_top_bar_id(const ui_console_t *ui, int slot_idx, char *out, size_t out_sz)
{
	if (!ui || !out || out_sz == 0 || slot_idx < 0 || !ui->top_strip) return false;
	out[0] = '\0';
	uint32_t child_idx = (uint32_t)(slot_idx + 2);
	if (child_idx >= lv_obj_get_child_count(ui->top_strip)) return false;
	lv_obj_t *ch = lv_obj_get_child(ui->top_strip, child_idx);
	if (ch == ui->drag_top_placeholder) { snprintf(out, out_sz, "_PLACEHOLDER"); return true; }
	int oi = (int)(intptr_t)lv_obj_get_user_data(ch);
	if (oi < 0 || oi >= ui->top_item_count) return false;
	snprintf(out, out_sz, "%s", ui->top_items[oi]);
	return true;
}

bool ui_console_get_tab_rect(const ui_console_t *ui, ui_module_id_t mod, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
	if (!ui || mod < 0 || mod >= UI_MOD_COUNT) return false;
	for (int s = 0; s < 2; s++) {
		lv_obj_t *bar = (s == 0) ? ui->tabs_left : ui->tabs_right;
		if (!bar) continue;
		uint32_t nc = lv_obj_get_child_count(bar);
		for (uint32_t i = 0; i < nc; i++) {
			lv_obj_t *ch = lv_obj_get_child(bar, i);
			if ((intptr_t)lv_obj_get_user_data(ch) == (intptr_t)mod) {
				return get_obj_rect(ui, ch, x, y, w, h);
			}
		}
	}
	return false;
}

ui_module_id_t ui_console_get_active_tab(const ui_console_t *ui, bool is_left)
{
	if (!ui) return UI_MOD_PAN;
	return is_left ? ui->left_active : ui->right_active;
}

void ui_console_set_osk_enabled(ui_console_t *ui, bool enabled)
{
	if (!ui) return;
	ui->osk_enabled = enabled;
	if (!enabled && ui->osk && ui_osk_is_open(ui->osk)) {
		ui_osk_close(ui->osk);
	}
	ui->dirty_set = true;
}

bool ui_console_get_osk_enabled(const ui_console_t *ui)
{
	return ui ? ui->osk_enabled : false;
}

bool ui_console_is_picker_visible(const ui_console_t *ui)
{
	return ui && ui->picker_overlay && !lv_obj_has_flag(ui->picker_overlay, LV_OBJ_FLAG_HIDDEN);
}

bool ui_console_get_picker_rect(const ui_console_t *ui, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
	if (!ui || !ui_console_is_picker_visible(ui)) return false;
	return get_obj_rect(ui, ui->picker_overlay, x, y, w, h);
}

int32_t ui_console_get_set_scroll_y(const ui_console_t *ui)
{
	if (!ui || !ui->set_wrap || !lv_obj_is_valid(ui->set_wrap)) return 0;
	lv_obj_update_layout(ui->screen);
	return lv_obj_get_scroll_y(ui->set_wrap);
}

int32_t ui_console_get_deck_scroll_y(const ui_console_t *ui, int deck_idx)
{
	if (!ui || deck_idx < 0 || deck_idx >= 2 || !ui->deck_wrap[deck_idx] || !lv_obj_is_valid(ui->deck_wrap[deck_idx])) return 0;
	lv_obj_update_layout(ui->screen);
	return lv_obj_get_scroll_y(ui->deck_wrap[deck_idx]);
}

float ui_console_get_pan_split(const ui_console_t *ui)
{
	return (ui && ui->pan) ? ui_panadapter_split_ratio(ui->pan) : 0.20f;
}

float ui_console_get_dock_split(const ui_console_t *ui)
{
	return ui ? ui->dock_split : 0.56f;
}

bool ui_console_get_dock_splitter_rect(const ui_console_t *ui, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
	if (!ui || !ui->left_open || !ui->right_open || !ui->dock_splitter) return false;
	return get_obj_rect(ui, ui->dock_splitter, x, y, w, h);
}

bool ui_console_get_ta_rect(const ui_console_t *ui, int field_idx, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
	if (!ui) return false;
	lv_obj_t *ta = NULL;
	if (field_idx == 0) ta = ui->cmd_ta;
	else if (field_idx == 1) ta = ui->digi_ta;
	else if (field_idx == 2) ta = ui->st_ta_call;
	else if (field_idx == 3) ta = ui->wifi_ta_pass;
	else return false;
	return get_obj_rect(ui, ta, x, y, w, h);
}

bool ui_console_handle_text(ui_console_t *ui, const char *utf8)
{
	if (!ui || !utf8 || !utf8[0]) return false;

	if (ui->keypad_open) {
		bool handled = false;
		for (const char *p = utf8; *p; p++) {
			char c = *p;
			if ((c >= '0' && c <= '9') || c == '.') {
				size_t n = strlen(ui->keypad_buf);
				if (n + 1 < sizeof(ui->keypad_buf)) {
					ui->keypad_buf[n] = c;
					ui->keypad_buf[n + 1] = '\0';
				}
				handled = true;
			}
		}
		if (handled && ui->keypad_disp) {
			lv_label_set_text(ui->keypad_disp, ui->keypad_buf[0] ? ui->keypad_buf : "Enter kHz / MHz");
		}
		return handled;
	}

	if (ui->focused_ta && lv_obj_is_valid(ui->focused_ta) &&
	    !lv_obj_has_flag(ui->focused_ta, LV_OBJ_FLAG_HIDDEN)) {
		lv_textarea_add_text(ui->focused_ta, utf8);
		return true;
	}
	return false;
}

bool ui_console_handle_key(ui_console_t *ui, ui_special_key_t key)
{
	if (!ui) return false;

	if (ui->keypad_open) {
		if (key == UI_KEY_ENTER) { keypad_commit(ui); return true; }
		if (key == UI_KEY_ESC) { ui_console_show_keypad(ui, false); return true; }
		if (key == UI_KEY_BACKSPACE) {
			size_t n = strlen(ui->keypad_buf);
			if (n > 0) ui->keypad_buf[n - 1] = '\0';
			if (ui->keypad_disp)
				lv_label_set_text(ui->keypad_disp, ui->keypad_buf[0] ? ui->keypad_buf : "Enter kHz / MHz");
			return true;
		}
		return false;
	}

	if (ui->focused_ta && lv_obj_is_valid(ui->focused_ta) &&
	    !lv_obj_has_flag(ui->focused_ta, LV_OBJ_FLAG_HIDDEN)) {
		lv_obj_t *ta = ui->focused_ta;
		switch (key) {
		case UI_KEY_BACKSPACE: lv_textarea_delete_char(ta); return true;
		case UI_KEY_DELETE:    lv_textarea_delete_char_forward(ta); return true;
		case UI_KEY_LEFT:      lv_textarea_cursor_left(ta); return true;
		case UI_KEY_RIGHT:     lv_textarea_cursor_right(ta); return true;
		case UI_KEY_HOME:      lv_textarea_set_cursor_pos(ta, 0); return true;
		case UI_KEY_END:       lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST); return true;
		case UI_KEY_ESC:
			if (ui->osk && ui_osk_is_open(ui->osk)) ui_osk_close(ui->osk);
			unfocus_ta(ui);
			return true;
		case UI_KEY_ENTER: {
			ui_osk_submit_cb_t cb = NULL;
			bool keep = false;
			for (int i = 0; i < ui->osk_bind_count; i++) {
				if (ui->osk_binds[i].ta == ta) {
					cb = ui->osk_binds[i].on_submit;
					keep = ui->osk_binds[i].keep_open;
					break;
				}
			}
			if (cb) cb(ui, ta);
			if (!keep) {
				if (ui->osk && ui_osk_is_open(ui->osk)) ui_osk_close(ui->osk);
				unfocus_ta(ui);
			}
			return true;
		}
		case UI_KEY_TAB:
			return false;
		}
	}

	if (key == UI_KEY_ESC) {
		if (ui->picker_tile) { ui->picker_tile = NULL; refresh_picker_overlay(ui); return true; }
		if (ui->armed_tile) { ui_console_disarm_focus(ui); return true; }
		if (ui->log_modal && !lv_obj_has_flag(ui->log_modal, LV_OBJ_FLAG_HIDDEN)) { close_log_modal(ui); return true; }
	}
	return false;
}
