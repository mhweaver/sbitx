#include "ui_panadapter.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAN_MIN_DB -120.0f
#define PAN_MAX_DB -40.0f
#define PAN_RULER_H 18

struct ui_panadapter {
	lv_obj_t *canvas;
	uint32_t *fb;
	uint8_t *wf_rows;      /* Ring of quantized 0..255 waterfall intensity */
	int32_t w;
	int32_t h;
	int32_t wf_cap_h;
	int32_t wf_head;
	float split_ratio;     /* Fraction of height allocated to spectrum (0.25..0.75) */
	int32_t view_span_hz;
	int32_t view_center_hz;
	bool dragging_divider;
	uint64_t last_freq_hz;
	const ui_palette_t *pal;
	float peak_hold[2048];
	int32_t last_frame_ms;

	ui_pan_tune_cb_t on_tune;
	void *user_data;
};

static inline void px_set(uint32_t *fb, int32_t w, int32_t h, int32_t x, int32_t y, uint32_t rgb)
{
	if (x >= 0 && y >= 0 && x < w && y < h)
		fb[y * w + x] = 0xFF000000u | (rgb & 0xFFFFFFu);
}

static void fill_rect(uint32_t *fb, int32_t w, int32_t h,
                      int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t rgb)
{
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > w) x1 = w;
	if (y1 > h) y1 = h;
	uint32_t c = 0xFF000000u | (rgb & 0xFFFFFFu);
	for (int32_t y = y0; y < y1; y++) {
		uint32_t *row = fb + y * w;
		for (int32_t x = x0; x < x1; x++) row[x] = c;
	}
}

static float sample_frame_db(const rig_spectrum_frame_t *f, double rel_hz, bool *out_valid)
{
	if (!f || f->count <= 0 || fabs(f->bin_step_hz) < 1e-6) {
		if (out_valid) *out_valid = false;
		return PAN_MIN_DB;
	}
	if (rel_hz < (double)f->valid_min_hz || rel_hz > (double)f->valid_max_hz) {
		if (out_valid) *out_valid = false;
		return PAN_MIN_DB;
	}
	double idx_f = (rel_hz - f->first_hz) / f->bin_step_hz;
	if (idx_f < 0.0 || idx_f > (double)(f->count - 1)) {
		if (out_valid) *out_valid = false;
		return PAN_MIN_DB;
	}
	if (out_valid) *out_valid = true;
	int i0 = (int)idx_f;
	int i1 = (i0 + 1 < f->count) ? i0 + 1 : i0;
	float t = (float)(idx_f - (double)i0);
	return f->bins_db[i0] * (1.0f - t) + f->bins_db[i1] * t;
}

static void on_pan_pointer(lv_event_t *ev)
{
	ui_panadapter_t *p = (ui_panadapter_t *)lv_event_get_user_data(ev);
	if (!p || !p->canvas) return;
	lv_event_code_t code = lv_event_get_code(ev);
	lv_indev_t *indev = lv_indev_active();
	if (!indev) return;
	lv_point_t pt;
	lv_indev_get_point(indev, &pt);
	lv_area_t coords;
	lv_obj_get_coords(p->canvas, &coords);
	int32_t lx = pt.x - coords.x1;
	int32_t ly = pt.y - coords.y1;
	int32_t spec_h = (int32_t)((float)p->h * p->split_ratio);

	if (code == LV_EVENT_PRESSED) {
		if (ly >= spec_h - 8 && ly <= spec_h + PAN_RULER_H + 8) {
			p->dragging_divider = true;
		} else if (p->on_tune && p->w > 0 && p->last_freq_hz > 0) {
			double frac = (double)lx / (double)p->w;
			double rel_hz = (double)p->view_center_hz + (frac - 0.5) * (double)p->view_span_hz;
			int64_t next = (int64_t)p->last_freq_hz + (int64_t)llround(rel_hz);
			if (next > 100000) p->on_tune(p->user_data, (uint64_t)next);
		}
	} else if (code == LV_EVENT_PRESSING && p->dragging_divider) {
		float ratio = (float)ly / (float)(p->h > 1 ? p->h : 1);
		if (ratio < 0.25f) ratio = 0.25f;
		if (ratio > 0.75f) ratio = 0.75f;
		p->split_ratio = ratio;
	} else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		p->dragging_divider = false;
	}
}

ui_panadapter_t *ui_panadapter_create(lv_obj_t *parent, int32_t w, int32_t h,
                                      const ui_palette_t *pal,
                                      ui_pan_tune_cb_t on_tune, void *user_data)
{
	if (w < 64) w = 64;
	if (h < 64) h = 64;
	ui_panadapter_t *p = (ui_panadapter_t *)calloc(1, sizeof(*p));
	if (!p) return NULL;
	p->pal = pal;
	p->on_tune = on_tune;
	p->user_data = user_data;
	p->split_ratio = 0.46f;
	p->view_span_hz = 48000;
	p->view_center_hz = 0;
	p->wf_cap_h = 512;
	for (int i = 0; i < 2048; i++) p->peak_hold[i] = PAN_MIN_DB;

	p->w = w;
	p->h = h;
	p->fb = (uint32_t *)calloc((size_t)(w * h), sizeof(uint32_t));
	p->wf_rows = (uint8_t *)calloc((size_t)(w * p->wf_cap_h), sizeof(uint8_t));
	if (!p->fb || !p->wf_rows) {
		free(p->fb);
		free(p->wf_rows);
		free(p);
		return NULL;
	}

	p->canvas = lv_canvas_create(parent);
	lv_canvas_set_buffer(p->canvas, p->fb, w, h, LV_COLOR_FORMAT_XRGB8888);
	lv_obj_set_size(p->canvas, w, h);
	lv_obj_add_flag(p->canvas, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_clear_flag(p->canvas, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_event_cb(p->canvas, on_pan_pointer, LV_EVENT_PRESSED, p);
	lv_obj_add_event_cb(p->canvas, on_pan_pointer, LV_EVENT_PRESSING, p);
	lv_obj_add_event_cb(p->canvas, on_pan_pointer, LV_EVENT_RELEASED, p);
	lv_obj_add_event_cb(p->canvas, on_pan_pointer, LV_EVENT_PRESS_LOST, p);
	return p;
}

void ui_panadapter_destroy(ui_panadapter_t *p)
{
	if (!p) return;
	free(p->fb);
	free(p->wf_rows);
	free(p);
}

lv_obj_t *ui_panadapter_obj(ui_panadapter_t *p) { return p ? p->canvas : NULL; }
float ui_panadapter_split_ratio(const ui_panadapter_t *p) { return p ? p->split_ratio : 0.46f; }

void ui_panadapter_resize(ui_panadapter_t *p, int32_t w, int32_t h)
{
	if (!p || w < 64 || h < 64) return;
	if (w == p->w && h == p->h) return;
	uint32_t *nfb = (uint32_t *)calloc((size_t)(w * h), sizeof(uint32_t));
	uint8_t *nwf = (uint8_t *)calloc((size_t)(w * p->wf_cap_h), sizeof(uint8_t));
	if (!nfb || !nwf) {
		free(nfb);
		free(nwf);
		return;
	}
	free(p->fb);
	free(p->wf_rows);
	p->fb = nfb;
	p->wf_rows = nwf;
	p->w = w;
	p->h = h;
	p->wf_head = 0;
	lv_canvas_set_buffer(p->canvas, p->fb, w, h, LV_COLOR_FORMAT_XRGB8888);
	lv_obj_set_size(p->canvas, w, h);
}

void ui_panadapter_set_theme(ui_panadapter_t *p, const ui_palette_t *pal)
{
	if (p) p->pal = pal;
}

void ui_panadapter_set_span(ui_panadapter_t *p, int32_t span_hz)
{
	if (!p) return;
	if (span_hz < 6000) span_hz = 6000;
	if (span_hz > 96000) span_hz = 96000;
	p->view_span_hz = span_hz;
}

void ui_panadapter_pan_center(ui_panadapter_t *p, int32_t delta_hz)
{
	if (!p) return;
	p->view_center_hz += delta_hz;
	if (p->view_center_hz < -36000) p->view_center_hz = -36000;
	if (p->view_center_hz > 36000) p->view_center_hz = 36000;
}

void ui_panadapter_render(ui_panadapter_t *p, const rig_caps_t *caps,
                          const rig_state_t *st, const rig_spectrum_frame_t *frame)
{
	if (!p || !caps || !st || !p->pal) return;
	const ui_palette_t *pal = p->pal;
	p->last_freq_hz = st->freq_hz;

	int32_t w = p->w;
	int32_t h = p->h;
	int32_t spec_h = (int32_t)((float)h * p->split_ratio);
	if (spec_h < 40) spec_h = 40;
	if (spec_h > h - PAN_RULER_H - 30) spec_h = h - PAN_RULER_H - 30;
	int32_t wf_y = spec_h + PAN_RULER_H;
	int32_t wf_h = h - wf_y;

	double min_rel = (double)p->view_center_hz - 0.5 * (double)p->view_span_hz;
	double max_rel = min_rel + (double)p->view_span_hz;

	/* 1. Background fill */
	fill_rect(p->fb, w, h, 0, 0, w, spec_h, pal->pan_bg);

	/* 2. RX passband highlight */
	int32_t pb_x0 = (int32_t)(((double)st->bw_low_hz - min_rel) / (double)p->view_span_hz * (double)w);
	int32_t pb_x1 = (int32_t)(((double)st->bw_high_hz - min_rel) / (double)p->view_span_hz * (double)w);
	if (pb_x1 > pb_x0)
		fill_rect(p->fb, w, h, pb_x0, 0, pb_x1, spec_h, pal->pan_passband);

	/* 3. Calibrated dBm horizontal grid (-40..-120 dBm every 20 dB) */
	for (int db = -100; db <= -60; db += 20) {
		float frac = (PAN_MAX_DB - (float)db) / (PAN_MAX_DB - PAN_MIN_DB);
		int32_t gy = (int32_t)(frac * (float)(spec_h - 1));
		fill_rect(p->fb, w, h, 0, gy, w, gy + 1, pal->pan_grid);
	}

	/* Vertical kHz grid */
	int32_t grid_step = p->view_span_hz >= 60000 ? 10000 : (p->view_span_hz >= 24000 ? 5000 : 2000);
	int32_t g0 = ((int32_t)min_rel / grid_step) * grid_step;
	for (int32_t f_hz = g0; f_hz <= (int32_t)max_rel; f_hz += grid_step) {
		int32_t gx = (int32_t)(((double)f_hz - min_rel) / (double)p->view_span_hz * (double)w);
		fill_rect(p->fb, w, h, gx, 0, gx + 1, spec_h, pal->pan_grid);
	}

	/* 4. Push new waterfall row when a new spectrum timestamp arrives */
	bool new_row = frame && frame->count > 0 && ((int32_t)frame->sample_end_ms != p->last_frame_ms);
	if (new_row) {
		p->last_frame_ms = (int32_t)frame->sample_end_ms;
		p->wf_head = (p->wf_head + p->wf_cap_h - 1) % p->wf_cap_h;
	}
	uint8_t *cur_wf = p->wf_rows + p->wf_head * w;

	/* 5. Spectrum trace, under-fill, peak-hold, and QMX invalid-region diagonal hatch */
	int32_t prev_y = -1;
	int32_t cols = w < 2048 ? w : 2048;
	for (int32_t x = 0; x < cols; x++) {
		double rel_hz = min_rel + ((double)x / (double)(w > 1 ? w - 1 : 1)) * (double)p->view_span_hz;
		bool valid = false;
		float db = sample_frame_db(frame, rel_hz, &valid);

		if (!valid) {
			/* Hatch region outside valid IF bandwidth (e.g., QMX > dial + 12 kHz) */
			for (int32_t y = 0; y < spec_h; y++) {
				if (((x + y) & 7) == 0)
					px_set(p->fb, w, h, x, y, pal->pan_hatch);
			}
			if (new_row) cur_wf[x] = 0;
			prev_y = -1;
			continue;
		}

		float norm = (db - PAN_MIN_DB) / (PAN_MAX_DB - PAN_MIN_DB);
		if (norm < 0.0f) norm = 0.0f;
		if (norm > 1.0f) norm = 1.0f;
		int32_t y_val = (int32_t)((1.0f - norm) * (float)(spec_h - 2));

		/* Under-fill */
		fill_rect(p->fb, w, h, x, y_val + 1, x + 1, spec_h, pal->pan_fill);

		/* Trace segment */
		if (prev_y >= 0) {
			int32_t ya = prev_y < y_val ? prev_y : y_val;
			int32_t yb = prev_y < y_val ? y_val : prev_y;
			fill_rect(p->fb, w, h, x, ya, x + 1, yb + 2, pal->pan_trace);
		} else {
			fill_rect(p->fb, w, h, x, y_val, x + 1, y_val + 2, pal->pan_trace);
		}
		prev_y = y_val;

		/* Peak-hold decay */
		if (db > p->peak_hold[x]) p->peak_hold[x] = db;
		else p->peak_hold[x] -= 0.45f;
		if (p->peak_hold[x] < PAN_MIN_DB) p->peak_hold[x] = PAN_MIN_DB;
		float pnorm = (p->peak_hold[x] - PAN_MIN_DB) / (PAN_MAX_DB - PAN_MIN_DB);
		int32_t py = (int32_t)((1.0f - pnorm) * (float)(spec_h - 2));
		px_set(p->fb, w, h, x, py, pal->pan_peak);

		if (new_row) {
			int qi = (int)(norm * 255.0f + 0.5f);
			if (qi < 0) qi = 0;
			if (qi > 255) qi = 255;
			cur_wf[x] = (uint8_t)qi;
		}
	}

	/* 6. Dial center cursor */
	int32_t dial_x = (int32_t)((0.0 - min_rel) / (double)p->view_span_hz * (double)w);
	fill_rect(p->fb, w, h, dial_x, 0, dial_x + 2, spec_h, pal->pan_cursor);

	/* 7. Draggable frequency-ruler divider */
	fill_rect(p->fb, w, h, 0, spec_h, w, wf_y, pal->pan_divider);
	fill_rect(p->fb, w, h, w / 2 - 22, spec_h + 2, w / 2 + 22, spec_h + 4, pal->fg_primary);

	/* 8. Waterfall blit from ring buffer */
	for (int32_t r = 0; r < wf_h && r < p->wf_cap_h; r++) {
		int32_t row_idx = (p->wf_head + r) % p->wf_cap_h;
		const uint8_t *src = p->wf_rows + row_idx * w;
		uint32_t *dst = p->fb + (wf_y + r) * w;
		for (int32_t x = 0; x < w; x++) dst[x] = pal->wf_lut[src[x]];
	}
	fill_rect(p->fb, w, h, dial_x, wf_y, dial_x + 1, h, pal->pan_cursor);

	/* 9. Crisp ruler & dBm labels via LVGL layer (text_local copies stack strings!) */
	lv_layer_t layer;
	lv_canvas_init_layer(p->canvas, &layer);
	lv_draw_label_dsc_t ld;
	lv_draw_label_dsc_init(&ld);
	ld.font = &lv_font_montserrat_10;
	ld.color = ui_col(pal->pan_text);
	ld.text_local = 1;

	for (int db = -100; db <= -60; db += 20) {
		float frac = (PAN_MAX_DB - (float)db) / (PAN_MAX_DB - PAN_MIN_DB);
		int32_t gy = (int32_t)(frac * (float)(spec_h - 1)) - 6;
		char lbl[16];
		snprintf(lbl, sizeof(lbl), "%d", db);
		ld.text = lbl;
		lv_area_t box = { 4, gy, 42, gy + 12 };
		lv_draw_label(&layer, &ld, &box);
	}

	/* Frequency ruler labels */
	ld.color = ui_col(0xFFFFFFu);
	ld.align = LV_TEXT_ALIGN_CENTER;
	if (pal->id == UI_STYLE_NIGHT_OPS) ld.color = ui_col(0xFFD0C0u);
	for (int32_t f_hz = g0; f_hz <= (int32_t)max_rel; f_hz += grid_step) {
		int32_t gx = (int32_t)(((double)f_hz - min_rel) / (double)p->view_span_hz * (double)w);
		if (gx < 26 || gx > w - 26) continue;
		double khz = ((double)st->freq_hz + (double)f_hz) / 1000.0;
		char lbl[24];
		snprintf(lbl, sizeof(lbl), "%.0f", khz);
		ld.text = lbl;
		lv_area_t box = { gx - 28, spec_h + 4, gx + 28, wf_y - 1 };
		lv_draw_label(&layer, &ld, &box);
	}

	if (caps->iq_if_offset_hz != 0) {
		ld.text = "QMX +12k LIMIT";
		ld.align = LV_TEXT_ALIGN_RIGHT;
		ld.color = ui_col(pal->pan_text);
		lv_area_t hbox = { w - 110, 4, w - 6, 18 };
		lv_draw_label(&layer, &ld, &hbox);
	}

	lv_canvas_finish_layer(p->canvas, &layer);
	lv_obj_invalidate(p->canvas);
}
