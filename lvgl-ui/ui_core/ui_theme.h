#ifndef UNIFIED_UI_THEME_H
#define UNIFIED_UI_THEME_H

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	UI_STYLE_ICOM_TFT = 0,   /* Black/Blue bench TFT (default) */
	UI_STYLE_DAYLIGHT = 1,   /* White/Cobalt anti-glare outdoor POTA */
	UI_STYLE_NIGHT_OPS = 2,  /* Zero-blue cockpit red dark-adapted */
} ui_style_id_t;

typedef struct {
	ui_style_id_t id;
	const char *name;
	/* RGB888 colors (0x00RRGGBB) */
	uint32_t bg_panel;
	uint32_t bg_recessed;
	uint32_t bg_dock_hdr;
	uint32_t bg_softkey;
	uint32_t bg_softkey_active;
	uint32_t bg_tab;
	uint32_t bg_tab_active;
	uint32_t border_bezel;
	uint32_t border_softkey;
	uint32_t border_focus;

	uint32_t fg_primary;
	uint32_t fg_legend;
	uint32_t fg_vfo;
	uint32_t fg_vfo_b;
	uint32_t led_active;
	uint32_t led_off;
	uint32_t tx_bg;
	uint32_t tx_fg;
	uint32_t tune_bg;
	uint32_t tune_fg;
	uint32_t accent;

	/* Analog S-Meter */
	uint32_t meter_face;
	uint32_t meter_bezel;
	uint32_t meter_tick;
	uint32_t meter_over_s9;
	uint32_t meter_needle;
	uint32_t meter_peak;
	uint32_t meter_text;

	/* Panadapter & Waterfall */
	uint32_t pan_bg;
	uint32_t pan_grid;
	uint32_t pan_passband;
	uint32_t pan_trace;
	uint32_t pan_fill;
	uint32_t pan_peak;
	uint32_t pan_cursor;
	uint32_t pan_hatch;
	uint32_t pan_divider;
	uint32_t pan_text;

	/* Precomputed 256-entry RGB888 waterfall LUT (0xFFRRGGBB for XRGB8888 blit) */
	uint32_t wf_lut[256];
} ui_palette_t;

typedef struct {
	int32_t screen_w;
	int32_t screen_h;
	bool hidpi;
	int32_t top_bar_h;
	int32_t dock_hdr_h;
	int32_t tile_w;
	int32_t tile_min_h;
	int32_t tab_h;
	int32_t pad;
	int32_t gap;
	int32_t vfo_w;
	int32_t smeter_w;
	int32_t smeter_h;
	int32_t top_btn_w;
	int32_t top_btn_h;
	int32_t focus_h;
	int32_t pan_bar_h;
	int32_t pan_btn_w;
	int32_t pan_btn_h;
	int32_t pan_spots_h;
	int32_t pan_spot_btn_h;
	int32_t picker_btn_h;
	const lv_font_t *font_vfo;
	const lv_font_t *font_vfo_b;
	const lv_font_t *font_value;
	const lv_font_t *font_label;
	const lv_font_t *font_small;
} ui_metrics_t;

const ui_palette_t *ui_theme_get(ui_style_id_t id);
const char *ui_theme_name(ui_style_id_t id);
void ui_metrics_compute(ui_metrics_t *m, int32_t w, int32_t h, bool hidpi);

static inline lv_color_t ui_col(uint32_t rgb)
{
	return lv_color_hex(rgb & 0xFFFFFFu);
}

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_UI_THEME_H */
