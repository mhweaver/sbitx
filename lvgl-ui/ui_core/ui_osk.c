#include "ui_osk.h"

#include <stdlib.h>
#include <string.h>

struct ui_osk {
	lv_obj_t *screen;
	lv_obj_t *wrap;
	lv_obj_t *hdr;
	lv_obj_t *title_lbl;
	lv_obj_t *submit_btn;
	lv_obj_t *close_btn;
	lv_obj_t *kb;

	int32_t screen_w;
	int32_t screen_h;
	int32_t top_bar_h;
	int32_t total_h;
	bool open;
	bool keep_open;

	lv_obj_t *active_ta;
	ui_osk_submit_cb_t on_submit;
	void *submit_ud;
};

static void trigger_submit(ui_osk_t *osk)
{
	if (!osk || !osk->open) return;
	lv_obj_t *ta = osk->active_ta;
	bool keep = osk->keep_open;
	ui_osk_submit_cb_t cb = osk->on_submit;
	void *ud = osk->submit_ud;

	if (cb) cb(ud, ta);
	if (!keep) {
		ui_osk_close(osk);
	} else if (ta && lv_obj_is_valid(ta)) {
		lv_obj_add_state(ta, LV_STATE_FOCUSED);
	}
}

static void on_kb_event(lv_event_t *e)
{
	ui_osk_t *osk = (ui_osk_t *)lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_READY) {
		trigger_submit(osk);
	} else if (code == LV_EVENT_CANCEL) {
		ui_osk_close(osk);
	}
}

static void on_submit_btn(lv_event_t *e)
{
	trigger_submit((ui_osk_t *)lv_event_get_user_data(e));
}

static void on_close_btn(lv_event_t *e)
{
	ui_osk_close((ui_osk_t *)lv_event_get_user_data(e));
}

ui_osk_t *ui_osk_create(lv_obj_t *screen, int32_t w, int32_t h,
                        const ui_palette_t *pal, const ui_metrics_t *met)
{
	if (!screen || !pal || !met) return NULL;
	ui_osk_t *osk = (ui_osk_t *)calloc(1, sizeof(*osk));
	if (!osk) return NULL;

	osk->screen = screen;
	osk->screen_w = w;
	osk->screen_h = h;
	osk->top_bar_h = met->top_bar_h;

	int32_t hdr_h = met->hidpi ? 48 : 32;
	int32_t kb_h = met->hidpi ? 290 : (h <= 520 ? 196 : 228);
	osk->total_h = hdr_h + kb_h + 6;

	osk->wrap = lv_obj_create(screen);
	lv_obj_set_pos(osk->wrap, 0, h - osk->total_h);
	lv_obj_set_size(osk->wrap, w, osk->total_h);
	lv_obj_set_style_bg_color(osk->wrap, ui_col(pal->bg_dock_hdr), 0);
	lv_obj_set_style_bg_opa(osk->wrap, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(osk->wrap, ui_col(pal->border_focus), 0);
	lv_obj_set_style_border_width(osk->wrap, 2, 0);
	lv_obj_set_style_radius(osk->wrap, 4, 0);
	lv_obj_set_style_pad_all(osk->wrap, 2, 0);
	lv_obj_set_style_pad_gap(osk->wrap, 2, 0);
	lv_obj_set_style_shadow_width(osk->wrap, 0, 0);
	lv_obj_set_flex_flow(osk->wrap, LV_FLEX_FLOW_COLUMN);
	lv_obj_clear_flag(osk->wrap, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(osk->wrap, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_HIDDEN);

	/* Header bar with field title, check-mark submit button, and close X button */
	osk->hdr = lv_obj_create(osk->wrap);
	lv_obj_set_size(osk->hdr, LV_PCT(100), hdr_h);
	lv_obj_set_style_bg_color(osk->hdr, ui_col(pal->bg_panel), 0);
	lv_obj_set_style_bg_opa(osk->hdr, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(osk->hdr, ui_col(pal->border_bezel), 0);
	lv_obj_set_style_border_width(osk->hdr, 1, 0);
	lv_obj_set_style_radius(osk->hdr, 2, 0);
	lv_obj_set_style_pad_hor(osk->hdr, 8, 0);
	lv_obj_set_style_pad_ver(osk->hdr, 2, 0);
	lv_obj_set_style_pad_gap(osk->hdr, 6, 0);
	lv_obj_set_flex_flow(osk->hdr, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(osk->hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_clear_flag(osk->hdr, LV_OBJ_FLAG_SCROLLABLE);

	osk->title_lbl = lv_label_create(osk->hdr);
	lv_label_set_text(osk->title_lbl, "TEXT INPUT");
	lv_obj_set_style_text_font(osk->title_lbl, met->hidpi ? met->font_small : met->font_label, 0);
	lv_obj_set_style_text_color(osk->title_lbl, ui_col(pal->accent), 0);
	lv_obj_set_flex_grow(osk->title_lbl, 1);

	int32_t bh = hdr_h - 6;
	int32_t bw = met->hidpi ? 68 : 44;

	osk->submit_btn = lv_button_create(osk->hdr);
	lv_obj_set_size(osk->submit_btn, bw, bh);
	lv_obj_set_style_bg_color(osk->submit_btn, ui_col(pal->bg_softkey_active), 0);
	lv_obj_set_style_bg_opa(osk->submit_btn, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(osk->submit_btn, ui_col(pal->border_focus), 0);
	lv_obj_set_style_border_width(osk->submit_btn, 1, 0);
	lv_obj_set_style_radius(osk->submit_btn, 2, 0);
	lv_obj_set_style_shadow_width(osk->submit_btn, 0, 0);
	lv_obj_t *sl = lv_label_create(osk->submit_btn);
	lv_label_set_text(sl, LV_SYMBOL_OK);
	lv_obj_set_style_text_font(sl, met->hidpi ? met->font_value : met->font_small, 0);
	lv_obj_set_style_text_color(sl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(sl);
	lv_obj_add_event_cb(osk->submit_btn, on_submit_btn, LV_EVENT_CLICKED, osk);

	osk->close_btn = lv_button_create(osk->hdr);
	lv_obj_set_size(osk->close_btn, bw, bh);
	lv_obj_set_style_bg_color(osk->close_btn, ui_col(pal->tx_bg), 0);
	lv_obj_set_style_bg_opa(osk->close_btn, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(osk->close_btn, ui_col(pal->border_softkey), 0);
	lv_obj_set_style_border_width(osk->close_btn, 1, 0);
	lv_obj_set_style_radius(osk->close_btn, 2, 0);
	lv_obj_set_style_shadow_width(osk->close_btn, 0, 0);
	lv_obj_t *cl = lv_label_create(osk->close_btn);
	lv_label_set_text(cl, LV_SYMBOL_CLOSE);
	lv_obj_set_style_text_font(cl, met->hidpi ? met->font_value : met->font_small, 0);
	lv_obj_set_style_text_color(cl, ui_col(0xFFFFFFu), 0);
	lv_obj_center(cl);
	lv_obj_add_event_cb(osk->close_btn, on_close_btn, LV_EVENT_CLICKED, osk);

	/* LVGL built-in keyboard widget themed to active faceplate palette */
	osk->kb = lv_keyboard_create(osk->wrap);
	lv_obj_set_size(osk->kb, LV_PCT(100), kb_h);
	lv_obj_set_style_bg_color(osk->kb, ui_col(pal->bg_dock_hdr), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(osk->kb, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_width(osk->kb, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(osk->kb, 2, LV_PART_MAIN);
	lv_obj_set_style_pad_gap(osk->kb, met->hidpi ? 4 : 3, LV_PART_MAIN);

	lv_obj_set_style_bg_color(osk->kb, ui_col(pal->bg_softkey), LV_PART_ITEMS);
	lv_obj_set_style_bg_opa(osk->kb, LV_OPA_COVER, LV_PART_ITEMS);
	lv_obj_set_style_border_color(osk->kb, ui_col(pal->border_softkey), LV_PART_ITEMS);
	lv_obj_set_style_border_width(osk->kb, 1, LV_PART_ITEMS);
	lv_obj_set_style_radius(osk->kb, 2, LV_PART_ITEMS);
	lv_obj_set_style_text_color(osk->kb, ui_col(pal->fg_primary), LV_PART_ITEMS);
	lv_obj_set_style_text_font(osk->kb, met->hidpi ? met->font_value : met->font_small, LV_PART_ITEMS);

	lv_obj_set_style_bg_color(osk->kb, ui_col(pal->bg_softkey_active), LV_PART_ITEMS | LV_STATE_CHECKED);
	lv_obj_set_style_border_color(osk->kb, ui_col(pal->border_focus), LV_PART_ITEMS | LV_STATE_CHECKED);
	lv_obj_set_style_text_color(osk->kb, ui_col(0xFFFFFFu), LV_PART_ITEMS | LV_STATE_CHECKED);

	lv_obj_set_style_bg_color(osk->kb, ui_col(pal->bg_softkey_active), LV_PART_ITEMS | LV_STATE_PRESSED);

	lv_obj_add_event_cb(osk->kb, on_kb_event, LV_EVENT_READY, osk);
	lv_obj_add_event_cb(osk->kb, on_kb_event, LV_EVENT_CANCEL, osk);

	return osk;
}

void ui_osk_destroy(ui_osk_t *osk)
{
	if (!osk) return;
	free(osk);
}

void ui_osk_open(ui_osk_t *osk, lv_obj_t *ta, const char *title,
                 lv_keyboard_mode_t mode, bool keep_open_on_submit,
                 ui_osk_submit_cb_t on_submit, void *user_data)
{
	if (!osk || !ta || !osk->wrap || !osk->kb) return;
	osk->active_ta = ta;
	osk->keep_open = keep_open_on_submit;
	osk->on_submit = on_submit;
	osk->submit_ud = user_data;
	osk->open = true;

	lv_label_set_text(osk->title_lbl, (title && title[0]) ? title : "TEXT INPUT");
	lv_keyboard_set_mode(osk->kb, mode);
	lv_keyboard_set_textarea(osk->kb, ta);

	/* Position at bottom unless focused text field would be obscured */
	lv_obj_update_layout(osk->screen);
	lv_area_t tc;
	lv_obj_get_coords(ta, &tc);
	int32_t bot_y = osk->screen_h - osk->total_h;
	if (tc.y2 > bot_y - 4) {
		lv_obj_set_pos(osk->wrap, 0, osk->top_bar_h + 2);
	} else {
		lv_obj_set_pos(osk->wrap, 0, bot_y);
	}

	lv_obj_clear_flag(osk->wrap, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground(osk->wrap);
}

void ui_osk_close(ui_osk_t *osk)
{
	if (!osk) return;
	osk->open = false;
	osk->active_ta = NULL;
	osk->on_submit = NULL;
	osk->submit_ud = NULL;
	if (osk->kb) lv_keyboard_set_textarea(osk->kb, NULL);
	if (osk->wrap) lv_obj_add_flag(osk->wrap, LV_OBJ_FLAG_HIDDEN);
}

bool ui_osk_is_open(const ui_osk_t *osk)
{
	return osk && osk->open;
}

bool ui_osk_contains_obj(const ui_osk_t *osk, lv_obj_t *obj)
{
	if (!osk || !osk->wrap || !obj) return false;
	lv_obj_t *cur = obj;
	while (cur) {
		if (cur == osk->wrap) return true;
		cur = lv_obj_get_parent(cur);
	}
	return false;
}

lv_obj_t *ui_osk_root(const ui_osk_t *osk)
{
	return osk ? osk->wrap : NULL;
}
