#include "ui_theme.h"

#include <string.h>

typedef struct {
	float pos;
	uint8_t r, g, b;
} lut_stop_t;

static void build_lut(uint32_t out[256], const lut_stop_t *stops, int n_stops)
{
	for (int i = 0; i < 256; i++) {
		float t = (float)i / 255.0f;
		int k = 0;
		while (k + 1 < n_stops && t > stops[k + 1].pos) k++;
		const lut_stop_t *a = &stops[k];
		const lut_stop_t *b = (k + 1 < n_stops) ? &stops[k + 1] : a;
		float span = b->pos - a->pos;
		float u = (span > 1e-5f) ? (t - a->pos) / span : 0.0f;
		if (u < 0.0f) u = 0.0f;
		if (u > 1.0f) u = 1.0f;
		uint32_t r = (uint32_t)(a->r + (b->r - a->r) * u + 0.5f);
		uint32_t g = (uint32_t)(a->g + (b->g - a->g) * u + 0.5f);
		uint32_t bl = (uint32_t)(a->b + (b->b - a->b) * u + 0.5f);
		out[i] = 0xFF000000u | (r << 16) | (g << 8) | bl;
	}
}

static ui_palette_t g_palettes[3];
static bool g_palettes_inited = false;

static void ensure_palettes(void)
{
	if (g_palettes_inited) return;
	g_palettes_inited = true;

	/* 1. Icom TFT (Black/Blue) — default */
	ui_palette_t *ic = &g_palettes[UI_STYLE_ICOM_TFT];
	ic->id = UI_STYLE_ICOM_TFT;
	ic->name = "Icom TFT";
	ic->bg_panel = 0x050910;
	ic->bg_recessed = 0x020408;
	ic->bg_dock_hdr = 0x0D1A2B;
	ic->bg_softkey = 0x162840;
	ic->bg_softkey_active = 0x1E4672;
	ic->bg_tab = 0x0D1928;
	ic->bg_tab_active = 0x1E4672;
	ic->border_bezel = 0x2F4E73;
	ic->border_softkey = 0x3A6290;
	ic->border_focus = 0x4EC8FF;
	ic->fg_primary = 0xECF4FF;
	ic->fg_legend = 0x8DB8E8;
	ic->fg_vfo = 0xFFFFFF;
	ic->fg_vfo_b = 0x8EC4FF;
	ic->led_active = 0x38D4FF;
	ic->led_off = 0x20324A;
	ic->tx_bg = 0xB81D24;
	ic->tx_fg = 0xFFFFFF;
	ic->tune_bg = 0xA86A08;
	ic->tune_fg = 0xFFFFFF;
	ic->accent = 0x42B6FF;
	ic->meter_face = 0x081322;
	ic->meter_bezel = 0x3C608A;
	ic->meter_tick = 0xD8E8FF;
	ic->meter_over_s9 = 0xE63B3B;
	ic->meter_needle = 0xF8FCFF;
	ic->meter_peak = 0xFFB020;
	ic->meter_text = 0x9CC4EE;
	ic->pan_bg = 0x02060C;
	ic->pan_grid = 0x13273E;
	ic->pan_passband = 0x143D63;
	ic->pan_trace = 0x60DCFF;
	ic->pan_fill = 0x0F3557;
	ic->pan_peak = 0xB8E6FF;
	ic->pan_cursor = 0xFF3E3E;
	ic->pan_hatch = 0x2B3A4D;
	ic->pan_divider = 0x2C5482;
	ic->pan_text = 0xA9CEEE;
	static const lut_stop_t ic_stops[] = {
		{ 0.00f,   2,   6,  20 },
		{ 0.25f,  10,  38, 128 },
		{ 0.50f,  18, 148, 224 },
		{ 0.72f, 232, 212,  48 },
		{ 0.88f, 240,  96,  18 },
		{ 1.00f, 255, 250, 220 },
	};
	build_lut(ic->wf_lut, ic_stops, 6);

	/* 2. Daylight Field (White/Cobalt) — anti-glare outdoor POTA */
	ui_palette_t *dl = &g_palettes[UI_STYLE_DAYLIGHT];
	dl->id = UI_STYLE_DAYLIGHT;
	dl->name = "Daylight Field";
	dl->bg_panel = 0xE7ECF3;
	dl->bg_recessed = 0xFFFFFF;
	dl->bg_dock_hdr = 0xCDD8E6;
	dl->bg_softkey = 0xF7F9FC;
	dl->bg_softkey_active = 0x15488A;
	dl->bg_tab = 0xD7E1EE;
	dl->bg_tab_active = 0x15488A;
	dl->border_bezel = 0x6A82A3;
	dl->border_softkey = 0x4A6A94;
	dl->border_focus = 0x0B3D8C;
	dl->fg_primary = 0x0C1D36;
	dl->fg_legend = 0x2E4B73;
	dl->fg_vfo = 0x061529;
	dl->fg_vfo_b = 0x274B7A;
	dl->led_active = 0x0A6EF0;
	dl->led_off = 0xB8C6D9;
	dl->tx_bg = 0xC41620;
	dl->tx_fg = 0xFFFFFF;
	dl->tune_bg = 0xC26D00;
	dl->tune_fg = 0xFFFFFF;
	dl->accent = 0x15488A;
	dl->meter_face = 0xFFFFFF;
	dl->meter_bezel = 0x3D5678;
	dl->meter_tick = 0x122640;
	dl->meter_over_s9 = 0xC91C1C;
	dl->meter_needle = 0xCC1616;
	dl->meter_peak = 0x0E5EC2;
	dl->meter_text = 0x1B365D;
	dl->pan_bg = 0xF8FAFD;
	dl->pan_grid = 0xCFD8E5;
	dl->pan_passband = 0xCBE0F9;
	dl->pan_trace = 0x0D47A1;
	dl->pan_fill = 0xB5CFF0;
	dl->pan_peak = 0x1E65B8;
	dl->pan_cursor = 0xC91C1C;
	dl->pan_hatch = 0xB8C4D4;
	dl->pan_divider = 0x335B8F;
	dl->pan_text = 0x142A4A;
	static const lut_stop_t dl_stops[] = {
		{ 0.00f, 245, 248, 253 },
		{ 0.30f, 165, 198, 238 },
		{ 0.58f,  34,  92, 184 },
		{ 0.80f, 182,  48,  68 },
		{ 1.00f, 110,   0,  18 },
	};
	build_lut(dl->wf_lut, dl_stops, 5);

	/* 3. Night Ops (Cockpit Red) — zero-blue dark-adapted */
	ui_palette_t *no = &g_palettes[UI_STYLE_NIGHT_OPS];
	no->id = UI_STYLE_NIGHT_OPS;
	no->name = "Night Ops";
	no->bg_panel = 0x090202;
	no->bg_recessed = 0x040000;
	no->bg_dock_hdr = 0x1A0505;
	no->bg_softkey = 0x220707;
	no->bg_softkey_active = 0x52110E;
	no->bg_tab = 0x190505;
	no->bg_tab_active = 0x52110E;
	no->border_bezel = 0x541512;
	no->border_softkey = 0x731C16;
	no->border_focus = 0xFF4F2A;
	no->fg_primary = 0xFF6B52;
	no->fg_legend = 0xBD4230;
	no->fg_vfo = 0xFF5436;
	no->fg_vfo_b = 0xB83D28;
	no->led_active = 0xFF7B24;
	no->led_off = 0x360C08;
	no->tx_bg = 0xB01812;
	no->tx_fg = 0xFFD9B0;
	no->tune_bg = 0x8F4500;
	no->tune_fg = 0xFFD9A0;
	no->accent = 0xFF4F2A;
	no->meter_face = 0x110303;
	no->meter_bezel = 0x6B1914;
	no->meter_tick = 0xD93E28;
	no->meter_over_s9 = 0xFF8C24;
	no->meter_needle = 0xFFA53B;
	no->meter_peak = 0xFF4020;
	no->meter_text = 0xD94530;
	no->pan_bg = 0x050000;
	no->pan_grid = 0x290806;
	no->pan_passband = 0x3D1009;
	no->pan_trace = 0xFF5232;
	no->pan_fill = 0x3B0D08;
	no->pan_peak = 0xFF9C40;
	no->pan_cursor = 0xFFB84D;
	no->pan_hatch = 0x3B110D;
	no->pan_divider = 0x7A2018;
	no->pan_text = 0xD9503A;
	static const lut_stop_t no_stops[] = {
		{ 0.00f,   5,   0,   0 },
		{ 0.30f,  58,   6,   2 },
		{ 0.62f, 168,  26,   8 },
		{ 0.85f, 238, 108,  14 },
		{ 1.00f, 255, 208,  72 },
	};
	build_lut(no->wf_lut, no_stops, 5);
}

const ui_palette_t *ui_theme_get(ui_style_id_t id)
{
	ensure_palettes();
	if ((int)id < 0 || (int)id > 2) id = UI_STYLE_ICOM_TFT;
	return &g_palettes[id];
}

const char *ui_theme_name(ui_style_id_t id)
{
	return ui_theme_get(id)->name;
}

void ui_metrics_compute(ui_metrics_t *m, int32_t w, int32_t h, bool hidpi)
{
	memset(m, 0, sizeof(*m));
	m->screen_w = w;
	m->screen_h = h;
	m->hidpi = hidpi;

	if (hidpi) {
		/* M5Stack Tab5 (5" 1280x720 @ ~294 PPI = 11.56 px/mm): true finger-friendly ~7-9.5mm targets */
		m->top_bar_h = 100;
		m->dock_hdr_h = 70;
		m->tile_w = 148;
		m->tile_min_h = 104;
		m->tab_h = 70;
		m->pad = 5;
		m->gap = 5;
		m->vfo_w = 320;
		m->smeter_w = 224;
		m->smeter_h = 88;
		m->top_btn_w = 88;
		m->top_btn_h = 88;
		m->focus_h = 108;
		m->pan_bar_h = 64;
		m->pan_btn_w = 68;
		m->pan_btn_h = 56;
		m->pan_spots_h = 60;
		m->pan_spot_btn_h = 52;
		m->picker_btn_h = 64;
		m->font_vfo = &lv_font_montserrat_40;
		m->font_vfo_b = &lv_font_montserrat_16;
		m->font_value = &lv_font_montserrat_20;
		m->font_label = &lv_font_montserrat_14;
		m->font_small = &lv_font_montserrat_16;
	} else if (w <= 860 || h <= 520) {
		/* sBitx Pi Gen 1 (800x480) */
		m->top_bar_h = 58;
		m->dock_hdr_h = 30;
		m->tile_w = 84;
		m->tile_min_h = 44;
		m->tab_h = 30;
		m->pad = 3;
		m->gap = 3;
		m->vfo_w = 212;
		m->smeter_w = 172;
		m->smeter_h = 50;
		m->top_btn_w = 46;
		m->top_btn_h = 46;
		m->focus_h = 56;
		m->pan_bar_h = 28;
		m->pan_btn_w = 38;
		m->pan_btn_h = 22;
		m->pan_spots_h = 28;
		m->pan_spot_btn_h = 22;
		m->picker_btn_h = 30;
		m->font_vfo = &lv_font_montserrat_24;
		m->font_vfo_b = &lv_font_montserrat_12;
		m->font_value = &lv_font_montserrat_14;
		m->font_label = &lv_font_montserrat_10;
		m->font_small = &lv_font_montserrat_10;
	} else {
		/* Desktop / sBitx Pi Gen 2 (1280x720 standard) */
		m->top_bar_h = 68;
		m->dock_hdr_h = 34;
		m->tile_w = 102;
		m->tile_min_h = 52;
		m->tab_h = 34;
		m->pad = 5;
		m->gap = 4;
		m->vfo_w = 300;
		m->smeter_w = 248;
		m->smeter_h = 58;
		m->top_btn_w = 60;
		m->top_btn_h = 54;
		m->focus_h = 64;
		m->pan_bar_h = 28;
		m->pan_btn_w = 38;
		m->pan_btn_h = 22;
		m->pan_spots_h = 28;
		m->pan_spot_btn_h = 22;
		m->picker_btn_h = 30;
		m->font_vfo = &lv_font_montserrat_32;
		m->font_vfo_b = &lv_font_montserrat_14;
		m->font_value = &lv_font_montserrat_16;
		m->font_label = &lv_font_montserrat_10;
		m->font_small = &lv_font_montserrat_12;
	}
}
