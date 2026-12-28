#include "ui_panadapter.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAN_MIN_DB    -120.0f
#define PAN_MAX_DB    -40.0f
#define PAN_RULER_H   18
#define PAN_MIN_SPAN  4000.0
#define PAN_WF_BINS   512
#define PAN_WF_CAP_H  360

typedef struct {
	double first_rf_hz;
	double step_hz;
	uint8_t bins[PAN_WF_BINS];
	bool valid;
} wf_row_t;

struct ui_panadapter {
	lv_obj_t *canvas;
	uint32_t *fb;
	wf_row_t *wf_rows;     /* Frequency-locked waterfall ring (absolute RF coordinates) */
	int32_t w;
	int32_t h;
	int32_t wf_cap_h;
	int32_t wf_head;
	float split_ratio;     /* Fraction of height allocated to spectrum (0.25..0.75) */

	/* Smooth animated view window (relative to dial frequency) */
	double view_span_hz;
	double target_span_hz;
	double view_center_hz;
	double target_center_hz;
	double native_span_hz;
	double valid_min_hz;
	double valid_max_hz;
	double iq_if_offset_hz;

	/* Pointer gesture state: 1:1 drag-pan vs tap-to-tune vs divider drag */
	bool dragging_divider;
	bool dragging_pan;
	int32_t press_x;
	int32_t press_y;
	double drag_start_center_hz;

	uint64_t last_freq_hz;
	const ui_palette_t *pal;
	float peak_hold[2048];
	int32_t last_frame_ms;

	ui_pan_tune_cb_t on_tune;
	void *user_data;
};

static inline void blend_px(uint32_t *fb, int32_t w, int32_t h, int32_t x, int32_t y, uint32_t rgb, float cov)
{
	if (x < 0 || y < 0 || x >= w || y >= h || cov <= 0.0f) return;
	if (cov >= 1.0f) {
		fb[y * w + x] = 0xFF000000u | (rgb & 0xFFFFFFu);
		return;
	}
	uint32_t dst = fb[y * w + x];
	uint32_t sr = (rgb >> 16) & 0xFFu, sg = (rgb >> 8) & 0xFFu, sb = rgb & 0xFFu;
	uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
	float inv = 1.0f - cov;
	uint32_t r = (uint32_t)(sr * cov + dr * inv + 0.5f);
	uint32_t g = (uint32_t)(sg * cov + dg * inv + 0.5f);
	uint32_t b = (uint32_t)(sb * cov + db * inv + 0.5f);
	fb[y * w + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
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

static void draw_aa_line(uint32_t *fb, int32_t w, int32_t h,
                         float x0, float y0, float x1, float y1,
                         uint32_t rgb, float half_w, float max_alpha)
{
	float pad = half_w + 1.5f;
	int32_t min_x = (int32_t)floorf(fminf(x0, x1) - pad);
	int32_t max_x = (int32_t)ceilf(fmaxf(x0, x1) + pad);
	int32_t min_y = (int32_t)floorf(fminf(y0, y1) - pad);
	int32_t max_y = (int32_t)ceilf(fmaxf(y0, y1) + pad);
	if (min_x < 0) min_x = 0; if (max_x >= w) max_x = w - 1;
	if (min_y < 0) min_y = 0; if (max_y >= h) max_y = h - 1;

	float vx = x1 - x0, vy = y1 - y0;
	float len2 = vx * vx + vy * vy;
	float inv_len2 = (len2 > 1e-6f) ? (1.0f / len2) : 0.0f;

	for (int32_t y = min_y; y <= max_y; y++) {
		float py = (float)y + 0.5f;
		for (int32_t x = min_x; x <= max_x; x++) {
			float px = (float)x + 0.5f;
			float t = (len2 > 1e-6f) ? ((px - x0) * vx + (py - y0) * vy) * inv_len2 : 0.0f;
			if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
			float dx = px - (x0 + t * vx);
			float dy = py - (y0 + t * vy);
			float dist = sqrtf(dx * dx + dy * dy);
			float cov = (half_w + 0.55f) - dist;
			if (cov > 0.0f) {
				if (cov > 1.0f) cov = 1.0f;
				blend_px(fb, w, h, x, y, rgb, cov * max_alpha);
			}
		}
	}
}

static void clamp_window(const ui_panadapter_t *p, double *span_hz, double *center_hz)
{
	double avail_span = p->valid_max_hz - p->valid_min_hz;
	double max_span = (avail_span >= PAN_MIN_SPAN) ? avail_span
	                : (p->native_span_hz >= PAN_MIN_SPAN ? p->native_span_hz : 48000.0);
	if (*span_hz < PAN_MIN_SPAN) *span_hz = PAN_MIN_SPAN;
	if (*span_hz > max_span) *span_hz = max_span;

	double lo_ctr = p->valid_min_hz + (*span_hz) * 0.5;
	double hi_ctr = p->valid_max_hz - (*span_hz) * 0.5;
	if (lo_ctr >= hi_ctr) {
		*center_hz = 0.5 * (p->valid_min_hz + p->valid_max_hz);
	} else {
		if (*center_hz < lo_ctr) *center_hz = lo_ctr;
		if (*center_hz > hi_ctr) *center_hz = hi_ctr;
	}
}

static void clamp_view_targets(ui_panadapter_t *p)
{
	clamp_window(p, &p->target_span_hz, &p->target_center_hz);
}

static float sample_frame_db(const rig_spectrum_frame_t *f, double rel_hz, bool *out_valid)
{
	if (!f || f->count <= 0 || fabs(f->bin_step_hz) < 1e-6) {
		if (out_valid) *out_valid = false;
		return PAN_MIN_DB;
	}
	if (rel_hz < (double)f->valid_min_hz - 1e-4 || rel_hz > (double)f->valid_max_hz + 1e-4) {
		if (out_valid) *out_valid = false;
		return PAN_MIN_DB;
	}
	double idx_f = (rel_hz - f->first_hz) / f->bin_step_hz;
	double max_idx = (double)(f->count - 1);
	if (idx_f < -1e-4 || idx_f > max_idx + 1e-4) {
		if (out_valid) *out_valid = false;
		return PAN_MIN_DB;
	}
	if (idx_f < 0.0) idx_f = 0.0;
	else if (idx_f > max_idx) idx_f = max_idx;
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
		p->press_x = lx;
		p->press_y = ly;
		p->drag_start_center_hz = p->view_center_hz;
		p->dragging_pan = false;
		p->dragging_divider = (ly >= spec_h - 10 && ly <= spec_h + PAN_RULER_H + 10);
	} else if (code == LV_EVENT_PRESSING) {
		if (p->dragging_divider) {
			float ratio = (float)ly / (float)(p->h > 1 ? p->h : 1);
			if (ratio < 0.25f) ratio = 0.25f;
			if (ratio > 0.75f) ratio = 0.75f;
			p->split_ratio = ratio;
		} else {
			int32_t dx = lx - p->press_x;
			if (p->dragging_pan || abs(dx) >= 6) {
				p->dragging_pan = true;
				double delta_hz = -(double)dx * p->view_span_hz / (double)(p->w > 1 ? p->w : 1);
				double raw_center = p->drag_start_center_hz + delta_hz;
				p->target_center_hz = raw_center;
				clamp_view_targets(p);
				if (fabs(p->target_center_hz - raw_center) > 1e-3) {
					/* Re-anchor at the edge so reversing drag responds immediately with zero slack */
					p->press_x = lx;
					p->drag_start_center_hz = p->target_center_hz;
				}
				/* 1:1 immediate tracking while dragging for crisp touch feel */
				p->view_center_hz = p->target_center_hz;
			}
		}
	} else if (code == LV_EVENT_RELEASED) {
		if (!p->dragging_divider && !p->dragging_pan && p->on_tune && p->w > 0 && p->last_freq_hz > 0) {
			double frac = (double)lx / (double)p->w;
			double rel_hz = p->view_center_hz + (frac - 0.5) * p->view_span_hz;
			int64_t next = (int64_t)p->last_freq_hz + (int64_t)llround(rel_hz);
			if (next > 100000) p->on_tune(p->user_data, (uint64_t)next);
		}
		p->dragging_divider = false;
		p->dragging_pan = false;
	} else if (code == LV_EVENT_PRESS_LOST) {
		p->dragging_divider = false;
		p->dragging_pan = false;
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
	p->native_span_hz = 48000.0;
	p->valid_min_hz = -24000.0;
	p->valid_max_hz = 24000.0;
	p->view_span_hz = 48000.0;
	p->target_span_hz = 48000.0;
	p->view_center_hz = 0.0;
	p->target_center_hz = 0.0;
	p->wf_cap_h = PAN_WF_CAP_H;
	for (int i = 0; i < 2048; i++) p->peak_hold[i] = PAN_MIN_DB;

	p->w = w;
	p->h = h;
	p->fb = (uint32_t *)calloc((size_t)(w * h), sizeof(uint32_t));
	p->wf_rows = (wf_row_t *)calloc((size_t)p->wf_cap_h, sizeof(wf_row_t));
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
int32_t ui_panadapter_get_span(const ui_panadapter_t *p) { return p ? (int32_t)llround(p->target_span_hz) : 0; }
double ui_panadapter_get_center(const ui_panadapter_t *p) { return p ? p->target_center_hz : 0.0; }

void ui_panadapter_resize(ui_panadapter_t *p, int32_t w, int32_t h)
{
	if (!p || w < 64 || h < 64) return;
	if (w == p->w && h == p->h) return;
	uint32_t *nfb = (uint32_t *)calloc((size_t)(w * h), sizeof(uint32_t));
	if (!nfb) return;
	free(p->fb);
	p->fb = nfb;
	p->w = w;
	p->h = h;
	/* wf_rows are frequency-locked, so they survive resize cleanly! */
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
	p->target_span_hz = (double)span_hz;
	clamp_view_targets(p);
}

void ui_panadapter_pan_center(ui_panadapter_t *p, int32_t delta_hz)
{
	if (!p) return;
	p->target_center_hz += (double)delta_hz;
	clamp_view_targets(p);
}

void ui_panadapter_zoom_factor(ui_panadapter_t *p, float factor, int32_t anchor_px)
{
	if (!p || factor <= 0.0f) return;
	double old_span = p->target_span_hz;
	double anchor_frac = 0.5;
	if (anchor_px >= 0 && p->w > 1) {
		anchor_frac = (double)anchor_px / (double)(p->w - 1);
		if (anchor_frac < 0.0) anchor_frac = 0.0;
		if (anchor_frac > 1.0) anchor_frac = 1.0;
	}
	double anchor_rel_hz = p->target_center_hz + (anchor_frac - 0.5) * old_span;
	p->target_span_hz = old_span * (double)factor;
	double max_span = p->native_span_hz >= PAN_MIN_SPAN ? p->native_span_hz : 48000.0;
	if (p->target_span_hz < PAN_MIN_SPAN) p->target_span_hz = PAN_MIN_SPAN;
	if (p->target_span_hz > max_span) p->target_span_hz = max_span;
	/* Preserve the frequency directly under the cursor/finger while zooming! */
	p->target_center_hz = anchor_rel_hz - (anchor_frac - 0.5) * p->target_span_hz;
	clamp_view_targets(p);
}

void ui_panadapter_reset_view(ui_panadapter_t *p, const rig_caps_t *caps)
{
	if (!p) return;
	if (caps && caps->native_span_hz >= (int32_t)PAN_MIN_SPAN) {
		p->native_span_hz = (double)caps->native_span_hz;
		p->iq_if_offset_hz = (double)caps->iq_if_offset_hz;
		p->valid_min_hz = -0.5 * p->native_span_hz - p->iq_if_offset_hz;
		p->valid_max_hz =  0.5 * p->native_span_hz - p->iq_if_offset_hz;
	}
	p->target_span_hz = p->native_span_hz;
	/* At full QMX span (-36k..+12k), center at -12k so valid band fills 100% of width */
	p->target_center_hz = -p->iq_if_offset_hz;
	clamp_view_targets(p);
}

void ui_panadapter_center_dial(ui_panadapter_t *p)
{
	if (!p) return;
	p->target_center_hz = 0.0;
	clamp_view_targets(p);
}

void ui_panadapter_render(ui_panadapter_t *p, const rig_caps_t *caps,
                          const rig_state_t *st, const rig_spectrum_frame_t *frame)
{
	if (!p || !caps || !st || !p->pal) return;
	const ui_palette_t *pal = p->pal;
	p->last_freq_hz = st->freq_hz;

	/* Sync rig geometry limits, then tighten to the actual frame's valid bin extent */
	if (caps->native_span_hz >= (int32_t)PAN_MIN_SPAN) {
		p->native_span_hz = (double)caps->native_span_hz;
		p->iq_if_offset_hz = (double)caps->iq_if_offset_hz;
		p->valid_min_hz = -0.5 * p->native_span_hz - p->iq_if_offset_hz;
		p->valid_max_hz =  0.5 * p->native_span_hz - p->iq_if_offset_hz;
	}
	if (frame && frame->count > 1 && fabs(frame->bin_step_hz) > 1e-6) {
		double f0 = frame->first_hz;
		double f1 = frame->first_hz + frame->bin_step_hz * (double)(frame->count - 1);
		double f_lo = f0 < f1 ? f0 : f1;
		double f_hi = f0 > f1 ? f0 : f1;
		if (frame->valid_max_hz > frame->valid_min_hz) {
			if ((double)frame->valid_min_hz > f_lo) f_lo = (double)frame->valid_min_hz;
			if ((double)frame->valid_max_hz < f_hi) f_hi = (double)frame->valid_max_hz;
		}
		if (f_hi - f_lo >= PAN_MIN_SPAN) {
			p->valid_min_hz = f_lo;
			p->valid_max_hz = f_hi;
		}
	}
	clamp_view_targets(p);

	/* Smooth exponential easing toward target pan/zoom */
	double ds = p->target_span_hz - p->view_span_hz;
	if (fabs(ds) < 2.0) p->view_span_hz = p->target_span_hz;
	else p->view_span_hz += ds * 0.32;

	double dc = p->target_center_hz - p->view_center_hz;
	if (fabs(dc) < 2.0) p->view_center_hz = p->target_center_hz;
	else p->view_center_hz += dc * 0.32;

	clamp_window(p, &p->view_span_hz, &p->view_center_hz);

	int32_t w = p->w;
	int32_t h = p->h;
	int32_t spec_h = (int32_t)((float)h * p->split_ratio);
	if (spec_h < 40) spec_h = 40;
	if (spec_h > h - PAN_RULER_H - 30) spec_h = h - PAN_RULER_H - 30;
	int32_t wf_y = spec_h + PAN_RULER_H;
	int32_t wf_h = h - wf_y;

	double min_rel = p->view_center_hz - 0.5 * p->view_span_hz;
	double max_rel = min_rel + p->view_span_hz;

	/* 1. Background fill */
	fill_rect(p->fb, w, h, 0, 0, w, spec_h, pal->pan_bg);

	/* 2. RX passband highlight */
	int32_t pb_x0 = (int32_t)(((double)st->bw_low_hz - min_rel) / p->view_span_hz * (double)w);
	int32_t pb_x1 = (int32_t)(((double)st->bw_high_hz - min_rel) / p->view_span_hz * (double)w);
	if (pb_x1 > pb_x0)
		fill_rect(p->fb, w, h, pb_x0, 0, pb_x1, spec_h, pal->pan_passband);

	/* 3. Calibrated dBm horizontal grid (-40..-120 dBm every 20 dB) */
	for (int db = -100; db <= -60; db += 20) {
		float frac = (PAN_MAX_DB - (float)db) / (PAN_MAX_DB - PAN_MIN_DB);
		int32_t gy = (int32_t)(frac * (float)(spec_h - 1));
		fill_rect(p->fb, w, h, 0, gy, w, gy + 1, pal->pan_grid);
	}

	/* Adaptive vertical kHz grid */
	int32_t grid_step = p->view_span_hz >= 60000.0 ? 10000 :
	                    (p->view_span_hz >= 22000.0 ? 5000 :
	                    (p->view_span_hz >= 10000.0 ? 2000 : 1000));
	int32_t g0 = ((int32_t)floor(min_rel / grid_step)) * grid_step;
	for (int32_t f_hz = g0; f_hz <= (int32_t)max_rel + grid_step; f_hz += grid_step) {
		int32_t gx = (int32_t)(((double)f_hz - min_rel) / p->view_span_hz * (double)w);
		fill_rect(p->fb, w, h, gx, 0, gx + 1, spec_h, pal->pan_grid);
	}

	/* 4. Push new frequency-locked waterfall row when a new spectrum frame arrives */
	bool new_row = frame && frame->count > 0 && ((int32_t)frame->sample_end_ms != p->last_frame_ms);
	if (new_row) {
		p->last_frame_ms = (int32_t)frame->sample_end_ms;
		p->wf_head = (p->wf_head + p->wf_cap_h - 1) % p->wf_cap_h;
		wf_row_t *wr = &p->wf_rows[p->wf_head];
		double vmin = p->valid_min_hz;
		double vmax = p->valid_max_hz;
		wr->first_rf_hz = (double)st->freq_hz + vmin;
		wr->step_hz = (vmax - vmin) / (double)(PAN_WF_BINS - 1);
		wr->valid = (wr->step_hz > 1.0);
		if (wr->valid) {
			for (int k = 0; k < PAN_WF_BINS; k++) {
				double rel = vmin + wr->step_hz * (double)k;
				bool v = false;
				float db = sample_frame_db(frame, rel, &v);
				float norm = v ? (db - PAN_MIN_DB) / (PAN_MAX_DB - PAN_MIN_DB) : 0.0f;
				if (norm < 0.0f) norm = 0.0f;
				if (norm > 1.0f) norm = 1.0f;
				wr->bins[k] = (uint8_t)(norm * 255.0f + 0.5f);
			}
		}
	}

	/* 5. Gradient under-fill, anti-aliased spectrum trace, peak-hold, and soft hatch */
	int32_t cols = w < 2048 ? w : 2048;
	float prev_x = 0.0f, prev_y = 0.0f, prev_py = 0.0f;
	bool have_prev = false;

	for (int32_t x = 0; x < cols; x++) {
		double rel_hz = min_rel + ((double)x / (double)(w > 1 ? w - 1 : 1)) * p->view_span_hz;
		bool valid = false;
		float db = sample_frame_db(frame, rel_hz, &valid);

		if (!valid) {
			/* Soft alpha-blended diagonal hatch outside valid IF band */
			for (int32_t y = 0; y < spec_h; y++) {
				int m = (x + y) & 7;
				if (m == 0) blend_px(p->fb, w, h, x, y, pal->pan_hatch, 0.45f);
				else if (m == 1) blend_px(p->fb, w, h, x, y, pal->pan_hatch, 0.16f);
			}
			have_prev = false;
			continue;
		}

		float norm = (db - PAN_MIN_DB) / (PAN_MAX_DB - PAN_MIN_DB);
		if (norm < 0.0f) norm = 0.0f;
		if (norm > 1.0f) norm = 1.0f;
		float fy = (1.0f - norm) * (float)(spec_h - 3) + 1.0f;
		int32_t iy = (int32_t)fy;

		/* Tapered vertical under-fill */
		float fill_h = (float)(spec_h - iy);
		if (fill_h < 1.0f) fill_h = 1.0f;
		for (int32_t y = iy; y < spec_h; y++) {
			float frac_down = (float)(y - iy) / fill_h;
			float a = 0.44f - 0.34f * frac_down;
			blend_px(p->fb, w, h, x, y, pal->pan_fill, a);
		}

		/* Peak-hold decay */
		if (db > p->peak_hold[x]) p->peak_hold[x] = db;
		else p->peak_hold[x] -= 0.40f;
		if (p->peak_hold[x] < PAN_MIN_DB) p->peak_hold[x] = PAN_MIN_DB;
		float pnorm = (p->peak_hold[x] - PAN_MIN_DB) / (PAN_MAX_DB - PAN_MIN_DB);
		float fpy = (1.0f - pnorm) * (float)(spec_h - 3) + 1.0f;

		if (have_prev) {
			draw_aa_line(p->fb, w, h, prev_x, prev_py, (float)x, fpy, pal->pan_peak, 0.45f, 0.55f);
			draw_aa_line(p->fb, w, h, prev_x, prev_y,  (float)x, fy,  pal->pan_trace, 0.85f, 1.0f);
		}
		prev_x = (float)x;
		prev_y = fy;
		prev_py = fpy;
		have_prev = true;
	}

	/* 6. Dial center cursor */
	int32_t dial_x = (int32_t)((0.0 - min_rel) / p->view_span_hz * (double)w);
	fill_rect(p->fb, w, h, dial_x, 0, dial_x + 2, spec_h, pal->pan_cursor);

	/* 7. Draggable frequency-ruler divider */
	fill_rect(p->fb, w, h, 0, spec_h, w, wf_y, pal->pan_divider);
	fill_rect(p->fb, w, h, w / 2 - 24, spec_h + 2, w / 2 + 24, spec_h + 4, pal->fg_primary);

	/* 8. Frequency-locked waterfall blit with linear horizontal interpolation */
	uint32_t wf_bg = pal->wf_lut[0];
	for (int32_t r = 0; r < wf_h && r < p->wf_cap_h; r++) {
		const wf_row_t *wr = &p->wf_rows[(p->wf_head + r) % p->wf_cap_h];
		uint32_t *dst = p->fb + (wf_y + r) * w;
		if (!wr->valid || wr->step_hz <= 0.0) {
			for (int32_t x = 0; x < w; x++) dst[x] = wf_bg;
			continue;
		}
		double inv_step = 1.0 / wr->step_hz;
		double rf_start = (double)st->freq_hz + min_rel;
		double rf_step = p->view_span_hz / (double)(w > 1 ? w - 1 : 1);
		for (int32_t x = 0; x < w; x++) {
			double rf_hz = rf_start + rf_step * (double)x;
			double idx_f = (rf_hz - wr->first_rf_hz) * inv_step;
			double max_idx = (double)(PAN_WF_BINS - 1);
			if (idx_f < -1e-4 || idx_f > max_idx + 1e-4) {
				dst[x] = wf_bg;
				continue;
			}
			if (idx_f < 0.0) idx_f = 0.0;
			else if (idx_f > max_idx) idx_f = max_idx;
			int i0 = (int)idx_f;
			int i1 = (i0 + 1 < PAN_WF_BINS) ? i0 + 1 : i0;
			float t = (float)(idx_f - (double)i0);
			int qi = (int)((float)wr->bins[i0] * (1.0f - t) + (float)wr->bins[i1] * t + 0.5f);
			if (qi < 0) qi = 0; else if (qi > 255) qi = 255;
			dst[x] = pal->wf_lut[qi];
		}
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
	for (int32_t f_hz = g0; f_hz <= (int32_t)max_rel + grid_step; f_hz += grid_step) {
		int32_t gx = (int32_t)(((double)f_hz - min_rel) / p->view_span_hz * (double)w);
		if (gx < 26 || gx > w - 26) continue;
		double khz = ((double)st->freq_hz + (double)f_hz) / 1000.0;
		char lbl[24];
		snprintf(lbl, sizeof(lbl), "%.0f", khz);
		ld.text = lbl;
		lv_area_t box = { gx - 28, spec_h + 4, gx + 28, wf_y - 1 };
		lv_draw_label(&layer, &ld, &box);
	}

	/* Show QMX limit label only when zoomed out past +12 kHz */
	if (caps->iq_if_offset_hz != 0 && max_rel > p->valid_max_hz + 500.0) {
		ld.text = "QMX +12k LIMIT";
		ld.align = LV_TEXT_ALIGN_RIGHT;
		ld.color = ui_col(pal->pan_text);
		lv_area_t hbox = { w - 110, 4, w - 6, 18 };
		lv_draw_label(&layer, &ld, &hbox);
	}

	lv_canvas_finish_layer(p->canvas, &layer);
	lv_obj_invalidate(p->canvas);
}
