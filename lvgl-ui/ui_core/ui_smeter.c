#include "ui_smeter.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

struct ui_smeter {
	lv_obj_t *canvas;
	uint32_t *buf;
	int32_t w;
	int32_t h;
	const ui_palette_t *pal;
	float needle;       /* Normalized 0..1 */
	float vel;          /* Needle angular velocity */
	float peak;         /* Peak-hold marker 0..1 */
	uint64_t peak_ms;
	uint64_t last_ms;
	bool last_tx;
};

static inline void blend_px(uint32_t *buf, int32_t w, int32_t h, int32_t x, int32_t y, uint32_t rgb, float cov)
{
	if (x < 0 || y < 0 || x >= w || y >= h || cov <= 0.0f) return;
	if (cov >= 1.0f) {
		buf[y * w + x] = 0xFF000000u | (rgb & 0xFFFFFFu);
		return;
	}
	uint32_t dst = buf[y * w + x];
	uint32_t sr = (rgb >> 16) & 0xFFu, sg = (rgb >> 8) & 0xFFu, sb = rgb & 0xFFu;
	uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
	float inv = 1.0f - cov;
	uint32_t r = (uint32_t)(sr * cov + dr * inv + 0.5f);
	uint32_t g = (uint32_t)(sg * cov + dg * inv + 0.5f);
	uint32_t b = (uint32_t)(sb * cov + db * inv + 0.5f);
	buf[y * w + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void draw_aa_line(uint32_t *buf, int32_t w, int32_t h,
                         float x0, float y0, float x1, float y1, uint32_t col, float half_w)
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
			float cov = (half_w + 0.6f) - dist;
			if (cov > 0.0f) blend_px(buf, w, h, x, y, col, cov > 1.0f ? 1.0f : cov);
		}
	}
}

static void draw_aa_arc(uint32_t *buf, int32_t w, int32_t h,
                        float cx, float cy, float r, float a0, float a1, uint32_t col, float half_w)
{
	float r_out = r + half_w + 1.5f;
	int32_t min_x = (int32_t)floorf(cx - r_out);
	int32_t max_x = (int32_t)ceilf(cx + r_out);
	int32_t min_y = (int32_t)floorf(cy - r_out);
	int32_t max_y = (int32_t)ceilf(cy + r_out);
	if (min_x < 0) min_x = 0; if (max_x >= w) max_x = w - 1;
	if (min_y < 0) min_y = 0; if (max_y >= h) max_y = h - 1;

	for (int32_t y = min_y; y <= max_y; y++) {
		float dy = ((float)y + 0.5f) - cy;
		for (int32_t x = min_x; x <= max_x; x++) {
			float dx = ((float)x + 0.5f) - cx;
			float dist = sqrtf(dx * dx + dy * dy);
			float rad_err = fabsf(dist - r);
			if (rad_err > half_w + 1.0f) continue;
			float ang = atan2f(dy, dx);
			if (ang < a0 - 0.02f || ang > a1 + 0.02f) continue;
			float cov = (half_w + 0.6f) - rad_err;
			/* Soft end-cap fade over ~0.015 rad */
			if (ang < a0) cov *= 1.0f - (a0 - ang) / 0.02f;
			else if (ang > a1) cov *= 1.0f - (ang - a1) / 0.02f;
			if (cov > 0.0f) blend_px(buf, w, h, x, y, col, cov > 1.0f ? 1.0f : cov);
		}
	}
}

ui_smeter_t *ui_smeter_create(lv_obj_t *parent, int32_t w, int32_t h, const ui_palette_t *pal)
{
	ui_smeter_t *m = (ui_smeter_t *)calloc(1, sizeof(*m));
	if (!m) return NULL;
	m->w = w;
	m->h = h;
	m->pal = pal;
	m->buf = (uint32_t *)calloc((size_t)(w * h), sizeof(uint32_t));
	if (!m->buf) { free(m); return NULL; }

	m->canvas = lv_canvas_create(parent);
	lv_canvas_set_buffer(m->canvas, m->buf, w, h, LV_COLOR_FORMAT_XRGB8888);
	lv_obj_set_size(m->canvas, w, h);
	lv_obj_clear_flag(m->canvas, LV_OBJ_FLAG_SCROLLABLE);

	rig_meter_t z;
	memset(&z, 0, sizeof(z));
	z.s_units = 3.0f;
	ui_smeter_update(m, &z, true, 16);
	return m;
}

void ui_smeter_destroy(ui_smeter_t *m)
{
	if (!m) return;
	free(m->buf);
	free(m);
}

lv_obj_t *ui_smeter_obj(ui_smeter_t *m) { return m ? m->canvas : NULL; }

void ui_smeter_set_theme(ui_smeter_t *m, const ui_palette_t *pal)
{
	if (m) m->pal = pal;
}

void ui_smeter_update(ui_smeter_t *m, const rig_meter_t *meter, bool is_qmx, uint64_t now_ms)
{
	if (!m || !meter || !m->pal) return;
	const ui_palette_t *p = m->pal;

	/* Compute target deflection 0..1 */
	float target = 0.0f;
	if (meter->tx) {
		float max_w = is_qmx ? 6.0f : 40.0f;
		target = meter->fwd_w / max_w;
	} else {
		float total = meter->s_units + (meter->s_over_db / 20.0f) * 2.0f;
		target = total / 13.0f; /* 0..9 = 9 units, +20/+40 = +4 units */
	}
	if (target < 0.0f) target = 0.0f;
	if (target > 1.0f) target = 1.0f;

	/* 2nd-order critically damped ballistic needle */
	float dt = (m->last_ms > 0 && now_ms > m->last_ms) ? (float)(now_ms - m->last_ms) * 0.001f : 0.03f;
	if (dt > 0.08f) dt = 0.08f;
	float k = 65.0f, d = 14.0f;
	float acc = k * (target - m->needle) - d * m->vel;
	m->vel += acc * dt;
	m->needle += m->vel * dt;
	if (m->needle < 0.0f) { m->needle = 0.0f; m->vel = 0.0f; }
	if (m->needle > 1.0f) { m->needle = 1.0f; m->vel = 0.0f; }

	if (m->needle >= m->peak || now_ms - m->peak_ms > 900ULL) {
		if (m->needle >= m->peak) {
			m->peak = m->needle;
			m->peak_ms = now_ms;
		} else {
			m->peak -= dt * 0.42f;
			if (m->peak < m->needle) m->peak = m->needle;
		}
	}
	m->last_ms = now_ms;
	m->last_tx = meter->tx;

	/* Fill meter face + crisp bezel border */
	uint32_t face = 0xFF000000u | (p->meter_face & 0xFFFFFFu);
	uint32_t bezel = 0xFF000000u | (p->meter_bezel & 0xFFFFFFu);
	for (int32_t y = 0; y < m->h; y++) {
		for (int32_t x = 0; x < m->w; x++) {
			bool edge = (x == 0 || y == 0 || x == m->w - 1 || y == m->h - 1);
			m->buf[y * m->w + x] = edge ? bezel : face;
		}
	}

	/* Wide classic bench-rig sweep geometry spanning ~80% of meter face */
	float cx = (float)m->w * 0.5f;
	float cy = (float)m->h * 2.15f;
	float r  = (float)m->h * 1.88f;
	float a_min = (float)(-M_PI * 0.5 - 0.50);
	float a_max = (float)(-M_PI * 0.5 + 0.50);
	float a_s9  = a_min + (a_max - a_min) * (9.0f / 13.0f);

	draw_aa_arc(m->buf, m->w, m->h, cx, cy, r, a_min, a_s9, p->meter_tick, 0.9f);
	draw_aa_arc(m->buf, m->w, m->h, cx, cy, r, a_s9, a_max, p->meter_over_s9, 1.4f);

	/* Odd major ticks (1,3,5,7,9,+20,+40) & unlabelled even minor ticks */
	for (int step = 0; step <= 13; step++) {
		float frac = (float)step / 13.0f;
		float a = a_min + (a_max - a_min) * frac;
		bool major = (step % 2 == 1) || (step == 13);
		float r0 = r - (major ? 7.5f : 4.2f);
		float r1 = r + 1.5f;
		uint32_t col = (step > 9) ? p->meter_over_s9 : p->meter_tick;
		draw_aa_line(m->buf, m->w, m->h,
		             cx + cosf(a) * r0, cy + sinf(a) * r0,
		             cx + cosf(a) * r1, cy + sinf(a) * r1,
		             col, major ? 0.9f : 0.55f);
	}

	/* Peak-hold marker tick */
	float ap = a_min + (a_max - a_min) * m->peak;
	draw_aa_line(m->buf, m->w, m->h,
	             cx + cosf(ap) * (r - 9.5f), cy + sinf(ap) * (r - 9.5f),
	             cx + cosf(ap) * (r + 3.0f), cy + sinf(ap) * (r + 3.0f),
	             p->meter_peak, 1.0f);

	/* Sweeping damped needle (sub-pixel AA) */
	float an = a_min + (a_max - a_min) * m->needle;
	draw_aa_line(m->buf, m->w, m->h,
	             cx, cy,
	             cx + cosf(an) * (r + 2.5f),
	             cy + sinf(an) * (r + 2.5f),
	             p->meter_needle, 1.05f);

	/* Subtle bottom pivot arc cap */
	draw_aa_arc(m->buf, m->w, m->h, cx, (float)m->h - 1.0f, 5.0f, (float)(-M_PI), 0.0f, p->meter_bezel, 1.5f);

	/* Use LVGL canvas layer for razor-sharp numeric scale legend & readout */
	lv_layer_t layer;
	lv_canvas_init_layer(m->canvas, &layer);
	lv_draw_label_dsc_t ld;
	lv_draw_label_dsc_init(&ld);
	ld.font = &lv_font_montserrat_10;
	ld.color = ui_col(p->meter_text);
	ld.align = LV_TEXT_ALIGN_CENTER;
	ld.text_local = 1;

	static const struct { int step; const char *lbl; } labels[] = {
		{ 1, "1" }, { 3, "3" }, { 5, "5" }, { 7, "7" }, { 9, "9" }, { 11, "+20" }, { 13, "+40" }
	};
	for (int i = 0; i < 7; i++) {
		float frac = (float)labels[i].step / 13.0f;
		float a = a_min + (a_max - a_min) * frac;
		int32_t lx = (int32_t)(cx + cosf(a) * (r - 17.0f));
		int32_t ly = (int32_t)(cy + sinf(a) * (r - 17.0f)) - 4;
		ld.text = labels[i].lbl;
		ld.color = ui_col(labels[i].step > 9 ? p->meter_over_s9 : p->meter_text);
		lv_area_t box = { lx - 14, ly, lx + 14, ly + 12 };
		lv_draw_label(&layer, &ld, &box);
	}

	char readout[32];
	if (meter->tx) {
		snprintf(readout, sizeof(readout), "TX %.1fW  SWR %.1f", meter->fwd_w, meter->vswr);
		ld.color = ui_col(p->meter_over_s9);
	} else {
		int s_int = (int)(meter->s_units + 0.5f);
		if (s_int > 9) s_int = 9;
		if (meter->s_over_db >= 1.0f)
			snprintf(readout, sizeof(readout), "S9+%d  %.0fdBm", (int)meter->s_over_db, meter->s_dbm);
		else
			snprintf(readout, sizeof(readout), "S%d  %.0fdBm", s_int, meter->s_dbm);
		ld.color = ui_col(p->meter_text);
	}
	ld.text = readout;
	ld.align = LV_TEXT_ALIGN_LEFT;
	lv_area_t rbox = { 6, m->h - 13, m->w - 6, m->h - 1 };
	lv_draw_label(&layer, &ld, &rbox);

	lv_canvas_finish_layer(m->canvas, &layer);
	lv_obj_invalidate(m->canvas);
}
