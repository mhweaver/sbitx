#include "lvgl.h"
#include "sim_backend.h"
#include "ui_console.h"
#include "ui_panadapter.h"
#include "ui_tiles.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t g_tick = 0;
static uint32_t tick_cb(void) { return g_tick; }
static void null_flush(lv_display_t *d, const lv_area_t *a, uint8_t *p)
{
	(void)a; (void)p;
	lv_display_flush_ready(d);
}

typedef struct {
	lv_display_t *disp;
	bool called;
	bool last_hidpi;
	int32_t last_w;
	int32_t last_h;
} test_hidpi_ctx_t;

static void test_hidpi_cb(void *ud, bool hidpi, int32_t w, int32_t h)
{
	test_hidpi_ctx_t *ctx = (test_hidpi_ctx_t *)ud;
	ctx->called = true;
	ctx->last_hidpi = hidpi;
	ctx->last_w = w;
	ctx->last_h = h;
	lv_display_set_resolution(ctx->disp, w, h);
}

static void check_profile(int32_t w, int32_t h, bool hidpi, const char *label)
{
	int32_t max_w = (w > UI_TAB5_WIDTH) ? w : UI_TAB5_WIDTH;
	uint32_t *draw_buf = (uint32_t *)calloc((size_t)(max_w * 80), sizeof(uint32_t));
	lv_init();
	lv_tick_set_cb(tick_cb);
	lv_display_t *disp = lv_display_create(w, h);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, draw_buf, NULL, (uint32_t)(max_w * 80 * 4), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, null_flush);

	test_hidpi_ctx_t hctx = { .disp = disp, .called = false, .last_hidpi = false, .last_w = 0, .last_h = 0 };

	rig_backend_t *qmx = sim_backend_create(RIG_PROFILE_QMX);
	rig_backend_t *sbx = sim_backend_create(RIG_PROFILE_SBITX);
	ui_console_t *ui = ui_console_create(lv_screen_active(), qmx, w, h, hidpi, UI_STYLE_ICOM_TFT);
	ui_console_set_hidpi_cb(ui, test_hidpi_cb, &hctx);

	for (int f = 0; f < 4; f++) {
		g_tick += 60;
		ui_console_tick(ui, g_tick);
		lv_timer_handler();
	}

	ui_layout_stats_t ls;
	ui_console_get_layout_stats(ui, &ls);
	assert(!ls.top_bar_has_style_btn);
	assert(ls.top_bar_overlaps == 0);
	assert(ls.visible_top_buttons == 8);
	assert(!ls.focus_overlay_visible);
	assert(!ls.dashboard_visible);
	assert(ls.left_dock_open && ls.right_dock_open);
	if (hidpi) {
		assert(ls.min_softkey_h >= 96); /* Tab5 ~8-9mm+ target */
		assert(ls.top_bar_clipped == 0);
		assert(ui_console_get_hidpi(ui) == true);
		assert(ui_console_get_width(ui) == UI_TAB5_WIDTH);
		assert(ui_console_get_height(ui) == UI_TAB5_HEIGHT);
	} else {
		assert(ls.min_softkey_h >= 42);
	}

	/* Capability masking: QMX shows RF_GAIN/ATT/PWR/IQ_MODE and hides IF/DRIVE/MIC */
	rig_caps_t qcaps, scaps;
	qmx->ops->get_caps(qmx, &qcaps);
	sbx->ops->get_caps(sbx, &scaps);
	const ui_tile_def_t *arr[40];
	int qn = ui_tiles_for_deck(UI_DECK_ALL, &qcaps, arr, 40);
	bool q_has_rf = false, q_has_if = false;
	for (int i = 0; i < qn; i++) {
		if (!strcmp(arr[i]->id, "RF_GAIN")) q_has_rf = true;
		if (!strcmp(arr[i]->id, "IF")) q_has_if = true;
	}
	assert(q_has_rf && !q_has_if);

	/* Switch to sBitx -> shows IF/DRIVE/MIC and hides RF_GAIN/QSK/IQ_MODE */
	ui_console_set_backend(ui, sbx);
	ui_console_tick(ui, g_tick + 60);
	int sn = ui_tiles_for_deck(UI_DECK_ALL, &scaps, arr, 40);
	bool s_has_rf = false, s_has_if = false;
	for (int i = 0; i < sn; i++) {
		if (!strcmp(arr[i]->id, "RF_GAIN")) s_has_rf = true;
		if (!strcmp(arr[i]->id, "IF")) s_has_if = true;
	}
	assert(s_has_if && !s_has_rf);

	/* MFK focus overlay routing on sBitx: AF default -> IF -> AF */
	rig_state_t st;
	sbx->ops->get_state(sbx, &st);
	assert(strcmp(st.mfk_target, "AF") == 0);
	ui_console_arm_tile_by_id(ui, "IF");
	ui_console_get_layout_stats(ui, &ls);
	assert(ls.focus_overlay_visible);
	sbx->ops->get_state(sbx, &st);
	assert(strcmp(st.mfk_target, "IF") == 0);
	int32_t if_before = st.if_gain;
	int32_t af_before = st.af_gain;
	sbx->ops->apply_mfk_delta(sbx, 3);
	sbx->ops->get_state(sbx, &st);
	assert(st.if_gain == if_before + 6 && st.af_gain == af_before);
	ui_console_disarm_focus(ui);
	ui_console_get_layout_stats(ui, &ls);
	assert(!ls.focus_overlay_visible);
	sbx->ops->get_state(sbx, &st);
	assert(strcmp(st.mfk_target, "AF") == 0);

	/* Default docks: PAN & LOG on left (0); all other modules on right (1) */
	assert(ui_console_get_module_side(ui, UI_MOD_PAN) == 0);
	assert(ui_console_get_module_side(ui, UI_MOD_LOG) == 0);
	assert(ui_console_get_module_side(ui, UI_MOD_MAIN) == 1);
	assert(ui_console_get_module_side(ui, UI_MOD_DSPCW) == 1);
	assert(ui_console_get_module_side(ui, UI_MOD_ALL) == 1);
	assert(ui_console_get_module_side(ui, UI_MOD_DIGI) == 1);
	assert(ui_console_get_module_side(ui, UI_MOD_CMD) == 1);
	assert(ui_console_get_module_side(ui, UI_MOD_SET) == 1);
	assert(ui_console_get_module_side(ui, UI_MOD_EXT) == 1);

	/* Dock move & close both -> Live Custom Dashboard -> tick panadapter -> restore */
	ui_console_move_active_tab(ui, true);
	ui_console_set_dock_open(ui, true, false);
	ui_console_set_dock_open(ui, false, false);
	ui_console_get_layout_stats(ui, &ls);
	assert(ls.dashboard_visible);
	g_tick += 60;
	ui_console_tick(ui, g_tick);
	lv_timer_handler();
	ui_console_set_dock_open(ui, true, true);
	ui_console_set_dock_open(ui, false, true);
	ui_console_get_layout_stats(ui, &ls);
	assert(!ls.dashboard_visible);

	ui_console_move_active_tab(ui, false);
	ui_console_open_tab(ui, UI_MOD_PAN);
	/* Panadapter smooth zoom (wheel over pan) vs VFO tune (wheel over VFO well) vs dock no-op */
	int32_t span0 = ui_console_get_pan_span(ui);
	uint64_t freq0 = ui_console_get_freq_hz(ui);
	ui_console_handle_wheel(ui, w / 4, h / 2, -120); /* Over PAN -> zoom IN, freq unchanged */
	int32_t span1 = ui_console_get_pan_span(ui);
	assert(span1 < span0);
	assert(ui_console_get_freq_hz(ui) == freq0);
	ui_console_pan_reset(ui);
	assert(ui_console_get_pan_span(ui) == span0);
	ui_console_handle_wheel(ui, w - 60, h / 2, -120); /* Over right dock -> NO VFO change! */
	assert(ui_console_get_freq_hz(ui) == freq0);
	ui_console_handle_wheel(ui, 40, 20, -120); /* Over top-bar VFO -> tune freq UP */
	assert(ui_console_get_freq_hz(ui) > freq0);

	/* Hide/show modules (SET refuses to hide) */
	ui_console_set_module_hidden(ui, UI_MOD_DIGI, true);
	assert(ui_console_is_module_hidden(ui, UI_MOD_DIGI));
	ui_console_set_module_hidden(ui, UI_MOD_LOG, true);
	assert(ui_console_is_module_hidden(ui, UI_MOD_LOG));
	ui_console_set_module_hidden(ui, UI_MOD_SET, true);
	assert(!ui_console_is_module_hidden(ui, UI_MOD_SET));

	/* Top bar add/move/remove + deck reorder + layout reset */
	assert(ui_console_top_bar_count(ui) == 8);
	assert(ui_console_top_bar_add(ui, "AGC", 2));
	assert(ui_console_top_bar_count(ui) == 9);
	assert(ui_console_top_bar_move(ui, 2, 0));
	assert(ui_console_top_bar_remove(ui, "AGC"));
	assert(ui_console_top_bar_count(ui) == 8);
	assert(ui_console_deck_reorder(ui, 0, "MODE", 0));
	ui_console_tick(ui, g_tick + 30);

	ui_console_reset_layout(ui);
	assert(!ui_console_is_module_hidden(ui, UI_MOD_DIGI));
	assert(!ui_console_is_module_hidden(ui, UI_MOD_LOG));
	assert(ui_console_get_module_side(ui, UI_MOD_PAN) == 0);
	assert(ui_console_get_module_side(ui, UI_MOD_LOG) == 0);
	assert(ui_console_top_bar_count(ui) == 8);

	/* All 3 faceplate styles */
	ui_console_set_style(ui, UI_STYLE_DAYLIGHT);
	assert(ui_console_get_style(ui) == UI_STYLE_DAYLIGHT);
	ui_console_set_style(ui, UI_STYLE_NIGHT_OPS);
	assert(ui_console_get_style(ui) == UI_STYLE_NIGHT_OPS);
	ui_console_set_style(ui, UI_STYLE_ICOM_TFT);
	assert(ui_console_get_style(ui) == UI_STYLE_ICOM_TFT);

	/* Tab5 Hi-DPI runtime toggle locks 1280x720 and restores base resolution */
	if (!hidpi) {
		hctx.called = false;
		ui_console_set_hidpi(ui, true);
		g_tick += 60;
		ui_console_tick(ui, g_tick);
		lv_timer_handler();
		assert(hctx.called && hctx.last_hidpi == true);
		assert(hctx.last_w == UI_TAB5_WIDTH && hctx.last_h == UI_TAB5_HEIGHT);
		assert(ui_console_get_width(ui) == UI_TAB5_WIDTH && ui_console_get_height(ui) == UI_TAB5_HEIGHT);
		ui_console_get_layout_stats(ui, &ls);
		assert(ls.top_bar_overlaps == 0 && ls.top_bar_clipped == 0 && ls.min_softkey_h >= 96);

		hctx.called = false;
		ui_console_set_hidpi(ui, false);
		g_tick += 60;
		ui_console_tick(ui, g_tick);
		lv_timer_handler();
		assert(hctx.called && hctx.last_hidpi == false);
		assert(hctx.last_w == w && hctx.last_h == h);
		assert(ui_console_get_width(ui) == w && ui_console_get_height(ui) == h);
	}

	ui_console_destroy(ui);
	qmx->ops->destroy(qmx);
	sbx->ops->destroy(sbx);
	lv_deinit();
	free(draw_buf);
	printf("  [PASS] lvgl_ui_%s (%dx%d hidpi=%d)\n", label, w, h, hidpi ? 1 : 0);
}

static void test_panadapter_profile_bounds(rig_profile_t profile, double exp_min_hz, double exp_max_hz, const char *label)
{
	uint32_t *draw_buf = (uint32_t *)calloc((size_t)(800 * 80), sizeof(uint32_t));
	lv_init();
	lv_tick_set_cb(tick_cb);
	lv_display_t *disp = lv_display_create(800, 480);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, draw_buf, NULL, (uint32_t)(800 * 80 * 4), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, null_flush);

	rig_backend_t *be = sim_backend_create(profile);
	rig_caps_t caps;
	rig_state_t st;
	rig_spectrum_frame_t spec;
	be->ops->poll(be, g_tick);
	be->ops->get_caps(be, &caps);
	be->ops->get_state(be, &st);
	be->ops->get_spectrum(be, &spec);

	ui_panadapter_t *pan = ui_panadapter_create(lv_screen_active(), 600, 260,
	                                            ui_theme_get(UI_STYLE_ICOM_TFT), NULL, NULL);
	ui_panadapter_reset_view(pan, &caps);
	ui_panadapter_render(pan, &caps, &st, &spec);

	/* Full span: panning far left or right must never move past valid signal edges */
	ui_panadapter_pan_center(pan, -50000);
	double c = ui_panadapter_get_center(pan);
	double half = (double)ui_panadapter_get_span(pan) * 0.5;
	assert(c - half >= exp_min_hz - 1.0 && c + half <= exp_max_hz + 1.0);

	ui_panadapter_pan_center(pan, 50000);
	c = ui_panadapter_get_center(pan);
	half = (double)ui_panadapter_get_span(pan) * 0.5;
	assert(c - half >= exp_min_hz - 1.0 && c + half <= exp_max_hz + 1.0);

	/* Zoomed in to 12 kHz: verify exact left edge, right edge, and CTR dial centering */
	ui_panadapter_set_span(pan, 12000);
	assert(ui_panadapter_get_span(pan) == 12000);

	ui_panadapter_pan_center(pan, -100000);
	c = ui_panadapter_get_center(pan);
	assert(c >= exp_min_hz + 6000.0 - 1.0 && c <= exp_min_hz + 6000.0 + 1.0);

	ui_panadapter_pan_center(pan, 100000);
	c = ui_panadapter_get_center(pan);
	assert(c >= exp_max_hz - 6000.0 - 1.0 && c <= exp_max_hz - 6000.0 + 1.0);

	ui_panadapter_center_dial(pan);
	c = ui_panadapter_get_center(pan);
	assert(c >= -1.0 && c <= 1.0);
	assert(ui_panadapter_get_span(pan) == 12000);

	/* Zoom out strongly from the right edge and step animation frames */
	ui_panadapter_pan_center(pan, 100000);
	ui_panadapter_zoom_factor(pan, 4.0f, 0);
	for (int i = 0; i < 15; i++) {
		g_tick += 33;
		be->ops->poll(be, g_tick);
		be->ops->get_spectrum(be, &spec);
		ui_panadapter_render(pan, &caps, &st, &spec);
	}
	c = ui_panadapter_get_center(pan);
	half = (double)ui_panadapter_get_span(pan) * 0.5;
	assert(c - half >= exp_min_hz - 1.0 && c + half <= exp_max_hz + 1.0);

	ui_panadapter_destroy(pan);
	be->ops->destroy(be);
	lv_deinit();
	free(draw_buf);
	printf("  [PASS] panadapter_bounds_%s ([%.0f..%.0f])\n", label, exp_min_hz, exp_max_hz);
}

static void test_backend_digi_log_swr(void)
{
	rig_backend_t *be = sim_backend_create(RIG_PROFILE_SBITX);
	be->ops->poll(be, g_tick);

	/* DIGI freeform TX inserts TX row at top */
	assert(be->ops->digi_send(be, "CQ POTA K7TEST") == 0);
	rig_decode_row_t dec[8];
	int nd = be->ops->get_decodes(be, dec, 8);
	assert(nd >= 1 && dec[0].is_tx && strstr(dec[0].text, "CQ POTA K7TEST") != NULL);

	/* LOG add / update / delete */
	rig_qso_row_t logs[16];
	int n0 = be->ops->get_logs(be, logs, 16);
	assert(be->ops->log_add(be, "W7TEST", "579", "589", "CN87", "first note") == 0);
	int n1 = be->ops->get_logs(be, logs, 16);
	assert(n1 == n0 + 1);
	int32_t new_id = logs[0].id;
	assert(strcmp(logs[0].call, "W7TEST") == 0);
	assert(be->ops->log_update(be, new_id, "W7EDIT", "599", "599", "DN70", "edited") == 0);
	be->ops->get_logs(be, logs, 16);
	assert(strcmp(logs[0].call, "W7EDIT") == 0 && strcmp(logs[0].comments, "edited") == 0);
	assert(be->ops->log_delete(be, new_id) == 0);
	int n2 = be->ops->get_logs(be, logs, 16);
	assert(n2 == n0);

	/* SWR sweep produces valid curve across 40m */
	rig_swr_point_t pts[41];
	int np = be->ops->swr_sweep(be, 7000000ULL, 7300000ULL, 25, pts, 41);
	assert(np == 25 && pts[0].vswr >= 1.0f && pts[0].vswr <= 6.0f);

	be->ops->destroy(be);
	printf("  [PASS] sim_backend digi_send / log CRUD / swr_sweep\n");
}

int main(void)
{
	check_profile(800, 480, false, "pi_gen1");
	check_profile(1280, 720, false, "desktop_pi_gen2");
	check_profile(1280, 720, true, "tab5_hidpi");
	test_panadapter_profile_bounds(RIG_PROFILE_QMX, -36000.0, 12000.0, "qmx");
	test_panadapter_profile_bounds(RIG_PROFILE_SBITX, -48000.0, 48000.0, "sbitx");
	test_backend_digi_log_swr();
	printf("LVGL UI suite: 3/3 display profiles + 2/2 panadapter bounds + DIGI/LOG/SWR passed\n");
	return 0;
}
