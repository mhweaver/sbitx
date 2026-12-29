#include "lvgl.h"
#include "sim_backend.h"
#include "ui_console.h"
#include "ui_panadapter.h"
#include "ui_tiles.h"

#include <assert.h>
#include <math.h>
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

typedef struct {
	int scan_calls;
	int connect_calls;
	int disconnect_calls;
	bool connected;
	char ssid[36];
	char last_pass[64];
} mock_wifi_ctx_t;

static int mock_wifi_scan(void *ctx, ui_wifi_ap_t *out, int max_aps)
{
	mock_wifi_ctx_t *m = (mock_wifi_ctx_t *)ctx;
	m->scan_calls++;
	if (!out || max_aps <= 0) return 0;
	snprintf(out[0].ssid, sizeof(out[0].ssid), "MockRig-AP");
	out[0].rssi_dbm = -42;
	out[0].secured = true;
	return 1;
}

static int mock_wifi_connect(void *ctx, const char *ssid, const char *password)
{
	mock_wifi_ctx_t *m = (mock_wifi_ctx_t *)ctx;
	m->connect_calls++;
	m->connected = true;
	snprintf(m->ssid, sizeof(m->ssid), "%s", ssid ? ssid : "");
	snprintf(m->last_pass, sizeof(m->last_pass), "%s", password ? password : "");
	return 0;
}

static void mock_wifi_disconnect(void *ctx)
{
	mock_wifi_ctx_t *m = (mock_wifi_ctx_t *)ctx;
	m->disconnect_calls++;
	m->connected = false;
	m->ssid[0] = '\0';
}

static void mock_wifi_get_status(void *ctx, ui_wifi_status_t *out)
{
	mock_wifi_ctx_t *m = (mock_wifi_ctx_t *)ctx;
	memset(out, 0, sizeof(*out));
	out->connected = m->connected;
	snprintf(out->ssid, sizeof(out->ssid), "%s", m->ssid);
	snprintf(out->ip, sizeof(out->ip), "%s", m->connected ? "192.168.50.12" : "");
	out->rssi_dbm = m->connected ? -42 : 0;
	snprintf(out->message, sizeof(out->message), "%s", m->connected ? "Mock Connected" : "Mock Disconnected");
}

static const ui_wifi_ops_t g_mock_wifi_ops = {
	.scan = mock_wifi_scan,
	.connect = mock_wifi_connect,
	.disconnect = mock_wifi_disconnect,
	.get_status = mock_wifi_get_status,
};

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
	assert(fabsf(ui_console_get_pan_split(ui) - 0.20f) < 0.01f);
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
	int qn = ui_tiles_for_deck(UI_DECK_MAIN | UI_DECK_DSPCW, &qcaps, arr, 40);
	bool q_has_rf = false, q_has_if = false, q_has_tx = false, q_has_tune = false, q_has_dash = false;
	for (int i = 0; i < qn; i++) {
		if (!strcmp(arr[i]->id, "RF_GAIN")) q_has_rf = true;
		if (!strcmp(arr[i]->id, "IF")) q_has_if = true;
		if (!strcmp(arr[i]->id, "TX")) q_has_tx = true;
		if (!strcmp(arr[i]->id, "TUNE")) q_has_tune = true;
		if (!strcmp(arr[i]->id, "DASH")) q_has_dash = true;
	}
	assert(q_has_rf && !q_has_if && q_has_tx && q_has_tune && q_has_dash);

	/* Switch to sBitx -> shows IF/DRIVE/MIC and hides RF_GAIN/QSK/IQ_MODE */
	ui_console_set_backend(ui, sbx);
	ui_console_tick(ui, g_tick + 60);
	int sn = ui_tiles_for_deck(UI_DECK_MAIN | UI_DECK_DSPCW, &scaps, arr, 40);
	bool s_has_rf = false, s_has_if = false, s_has_tx = false, s_has_tune = false, s_has_dash = false;
	for (int i = 0; i < sn; i++) {
		if (!strcmp(arr[i]->id, "RF_GAIN")) s_has_rf = true;
		if (!strcmp(arr[i]->id, "IF")) s_has_if = true;
		if (!strcmp(arr[i]->id, "TX")) s_has_tx = true;
		if (!strcmp(arr[i]->id, "TUNE")) s_has_tune = true;
		if (!strcmp(arr[i]->id, "DASH")) s_has_dash = true;
	}
	assert(s_has_if && !s_has_rf && s_has_tx && s_has_tune && s_has_dash);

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

	/* Wi-Fi built-in simulated fallback */
	ui_wifi_status_t wst;
	assert(ui_console_wifi_scan(ui) >= 3);
	assert(ui_console_wifi_connect(ui, "POTA-Hotspot", "secret"));
	ui_console_get_wifi_status(ui, &wst);
	assert(wst.connected && strcmp(wst.ssid, "POTA-Hotspot") == 0);
	ui_console_wifi_disconnect(ui);
	ui_console_get_wifi_status(ui, &wst);
	assert(!wst.connected);

	/* Pluggable Wi-Fi ops delegation (Tab5 ESP32-C6 hook contract) */
	mock_wifi_ctx_t mw = {0};
	ui_console_set_wifi_ops(ui, &g_mock_wifi_ops, &mw);
	assert(ui_console_wifi_scan(ui) == 1 && mw.scan_calls == 1);
	assert(ui_console_wifi_connect(ui, "MockRig-AP", "pw123") && mw.connect_calls == 1);
	assert(strcmp(mw.last_pass, "pw123") == 0);
	ui_console_get_wifi_status(ui, &wst);
	assert(wst.connected && strcmp(wst.ssid, "MockRig-AP") == 0);
	ui_console_wifi_disconnect(ui);
	assert(mw.disconnect_calls == 1);
	ui_console_get_wifi_status(ui, &wst);
	assert(!wst.connected);
	ui_console_set_wifi_ops(ui, NULL, NULL);

	/* OSK must never overlap active text field (0=CMD, 1=DIGI, 2=LOG NOTES, 3=SET WIFI PASS) */
	for (int f = 0; f < 4; f++) {
		assert(ui_console_verify_osk_no_overlap(ui, f));
	}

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

	/* Station & awards (Call/Grid/POTA/SOTA/IOTA) persistence */
	assert(be->ops->set_station(be, "K7XYZ", "CN87", "US-1234", "W7W/KG-001", "NA-065") == 0);
	rig_state_t st;
	be->ops->get_state(be, &st);
	assert(strcmp(st.mycall, "K7XYZ") == 0);
	assert(strcmp(st.mygrid, "CN87") == 0);
	assert(strcmp(st.pota_ref, "US-1234") == 0);
	assert(strcmp(st.sota_ref, "W7W/KG-001") == 0);
	assert(strcmp(st.iota_ref, "NA-065") == 0);

	/* SWR sweep produces valid curve across 40m */
	rig_swr_point_t pts[41];
	int np = be->ops->swr_sweep(be, 7000000ULL, 7300000ULL, 25, pts, 41);
	assert(np == 25 && pts[0].vswr >= 1.0f && pts[0].vswr <= 6.0f);

	be->ops->destroy(be);

	/* Also verify set_station on QMX profile and zero dial-locked beacon carrier */
	rig_backend_t *qmx = sim_backend_create(RIG_PROFILE_QMX);
	assert(qmx->ops->set_station(qmx, "W7QMX", "DN06", "US-9876", "W7O/WV-002", "NA-066") == 0);
	qmx->ops->get_state(qmx, &st);
	assert(strcmp(st.mycall, "W7QMX") == 0 && strcmp(st.pota_ref, "US-9876") == 0 &&
	       strcmp(st.sota_ref, "W7O/WV-002") == 0 && strcmp(st.iota_ref, "NA-066") == 0);

	rig_spectrum_frame_t spec;
	qmx->ops->set_freq(qmx, 7050000ULL);
	for (int k = 0; k < 5; k++) { g_tick += 60; qmx->ops->poll(qmx, g_tick); }
	qmx->ops->get_spectrum(qmx, &spec);
	int idx0 = (int)llround((0.0 - spec.first_hz) / spec.bin_step_hz);
	assert(idx0 >= 0 && idx0 < spec.count);
	assert(spec.bins_db[idx0] < -95.0f);
	qmx->ops->destroy(qmx);
	printf("  [PASS] sim_backend digi_send / log CRUD / swr_sweep / set_station / no_dial_beacon\n");
}

static int32_t g_test_ptr_x = 0;
static int32_t g_test_ptr_y = 0;
static bool g_test_ptr_down = false;

static void test_ptr_read(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	data->point.x = g_test_ptr_x;
	data->point.y = g_test_ptr_y;
	data->state = g_test_ptr_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void pump_ui(ui_console_t *ui, int steps, uint32_t dt_ms)
{
	for (int i = 0; i < steps; i++) {
		g_tick += dt_ms;
		lv_timer_handler();
		ui_console_tick(ui, g_tick);
	}
}

static void ptr_move_smooth(ui_console_t *ui, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int steps)
{
	for (int i = 1; i <= steps; i++) {
		g_test_ptr_x = x0 + (x1 - x0) * i / steps;
		g_test_ptr_y = y0 + (y1 - y0) * i / steps;
		pump_ui(ui, 1, 35);
	}
}

static void test_pointer_drag_and_drop(bool hidpi, const char *label)
{
	int32_t w = UI_TAB5_WIDTH;
	int32_t h = UI_TAB5_HEIGHT;
	uint32_t *draw_buf = (uint32_t *)calloc((size_t)(w * 80), sizeof(uint32_t));
	lv_init();
	lv_tick_set_cb(tick_cb);
	lv_display_t *disp = lv_display_create(w, h);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, draw_buf, NULL, (uint32_t)(w * 80 * 4), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, null_flush);

	g_test_ptr_x = 0; g_test_ptr_y = 0; g_test_ptr_down = false;
	lv_indev_t *indev = lv_indev_create();
	lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(indev, test_ptr_read);

	rig_backend_t *sbx = sim_backend_create(RIG_PROFILE_SBITX);
	ui_console_t *ui = ui_console_create(lv_screen_active(), sbx, w, h, hidpi, UI_STYLE_ICOM_TFT);
	pump_ui(ui, 4, 35);

	/* 1. Deck tile reorder (BAND slot 0 -> slot 2) with live reflow */
	int32_t x0, y0, w0, h0, x2, y2, w2, h2, gx0, gy0, gx1, gy1;
	char id0[32] = {0}, id_mid[32] = {0}, id_after[32] = {0};
	assert(ui_console_get_deck_tile_id(ui, 0, 0, id0, sizeof(id0)));
	assert(strcmp(id0, "BAND") == 0);
	assert(ui_console_get_deck_tile_rect(ui, 0, 0, &x0, &y0, &w0, &h0));
	assert(ui_console_get_deck_tile_rect(ui, 0, 2, &x2, &y2, &w2, &h2));

	int32_t sx = x0 + w0 / 2, sy = y0 + h0 / 2;
	int32_t tx = x2 + w2 / 2, ty = y2 + h2 / 2;
	g_test_ptr_x = sx; g_test_ptr_y = sy; g_test_ptr_down = true;
	pump_ui(ui, 26, 35); /* ~910 ms > 700 ms long press */
	assert(ui_console_is_dragging(ui));
	assert(ui_console_get_drag_ghost_rect(ui, &gx0, &gy0, NULL, NULL));

	ptr_move_smooth(ui, sx, sy, tx, ty, 8);
	assert(ui_console_get_drag_ghost_rect(ui, &gx1, &gy1, NULL, NULL));
	assert(gx1 > gx0 + 80); /* Ghost tracked pointer rightward */
	assert(ui_console_get_deck_tile_id(ui, 0, 2, id_mid, sizeof(id_mid)));
	assert(strcmp(id_mid, "BAND") == 0); /* Live sibling reflow before release! */

	g_test_ptr_down = false;
	pump_ui(ui, 3, 35);
	assert(!ui_console_is_dragging(ui));
	assert(ui_console_get_deck_tile_id(ui, 0, 2, id_after, sizeof(id_after)));
	assert(strcmp(id_after, "BAND") == 0);

	/* 2. Deck tile dragged to top bar (AGC -> top bar) */
	int agc_slot = -1;
	for (int s = 0; s < 16; s++) {
		char tid[32] = {0};
		if (!ui_console_get_deck_tile_id(ui, 0, s, tid, sizeof(tid))) break;
		if (strcmp(tid, "AGC") == 0) { agc_slot = s; break; }
	}
	assert(agc_slot >= 0);
	int top_before = ui_console_top_bar_count(ui);
	assert(ui_console_get_deck_tile_rect(ui, 0, agc_slot, &x0, &y0, &w0, &h0));
	int32_t top_x, top_y, top_w, top_h;
	assert(ui_console_get_top_bar_item_rect(ui, 2, &top_x, &top_y, &top_w, &top_h));

	sx = x0 + w0 / 2; sy = y0 + h0 / 2;
	tx = top_x + top_w / 2; ty = 24;
	g_test_ptr_x = sx; g_test_ptr_y = sy; g_test_ptr_down = true;
	pump_ui(ui, 26, 35);
	assert(ui_console_is_dragging(ui));
	ptr_move_smooth(ui, sx, sy, tx, ty, 10);
	assert(ui_console_get_drag_ghost_rect(ui, &gx1, &gy1, NULL, NULL));
	assert(gy1 < 80);
	g_test_ptr_down = false;
	pump_ui(ui, 3, 35);
	assert(!ui_console_is_dragging(ui));
	assert(ui_console_top_bar_count(ui) == top_before + 1);

	/* 3. Top bar reorder (find AGC, drag left 2 slots) and then drag down to trash */
	int agc_top_slot = -1;
	int top_items_n = ui_console_top_bar_count(ui) - 2;
	for (int s = 0; s < top_items_n; s++) {
		char tid[32] = {0};
		if (ui_console_get_top_bar_id(ui, s, tid, sizeof(tid)) && strcmp(tid, "AGC") == 0) {
			agc_top_slot = s; break;
		}
	}
	assert(agc_top_slot >= 2);
	int dst_slot = agc_top_slot - 2;
	assert(ui_console_get_top_bar_item_rect(ui, agc_top_slot, &x0, &y0, &w0, &h0));
	assert(ui_console_get_top_bar_item_rect(ui, dst_slot, &x2, &y2, &w2, &h2));

	sx = x0 + w0 / 2; sy = y0 + h0 / 2;
	tx = x2 + 8; ty = y2 + h2 / 2;
	g_test_ptr_x = sx; g_test_ptr_y = sy; g_test_ptr_down = true;
	pump_ui(ui, 26, 35);
	assert(ui_console_is_dragging(ui));
	assert(ui_console_get_drag_ghost_rect(ui, &gx0, &gy0, NULL, NULL));
	ptr_move_smooth(ui, sx, sy, tx, ty, 8);
	assert(ui_console_get_drag_ghost_rect(ui, &gx1, &gy1, NULL, NULL));
	assert(gx1 < gx0 - 40);
	g_test_ptr_down = false;
	pump_ui(ui, 3, 35);
	assert(!ui_console_is_dragging(ui));

	int agc_new_slot = -1;
	for (int s = 0; s < top_items_n; s++) {
		char tid[32] = {0};
		if (ui_console_get_top_bar_id(ui, s, tid, sizeof(tid)) && strcmp(tid, "AGC") == 0) {
			agc_new_slot = s; break;
		}
	}
	assert(agc_new_slot >= 0 && agc_new_slot < agc_top_slot);

	/* Now drag AGC down into trash area (y = 140) */
	assert(ui_console_get_top_bar_item_rect(ui, agc_new_slot, &x0, &y0, &w0, &h0));
	sx = x0 + w0 / 2; sy = y0 + h0 / 2;
	g_test_ptr_x = sx; g_test_ptr_y = sy; g_test_ptr_down = true;
	pump_ui(ui, 26, 35);
	assert(ui_console_is_dragging(ui));
	ptr_move_smooth(ui, sx, sy, w / 2, 140, 8);
	g_test_ptr_down = false;
	pump_ui(ui, 3, 35);
	assert(!ui_console_is_dragging(ui));
	assert(ui_console_top_bar_count(ui) == top_before);

	/* 4. Cross-dock tab drag: LOG (left dock) -> right dock tab bar */
	assert(ui_console_get_module_side(ui, UI_MOD_LOG) == 0);
	assert(ui_console_get_tab_rect(ui, UI_MOD_LOG, &x0, &y0, &w0, &h0));
	assert(ui_console_get_tab_rect(ui, UI_MOD_MAIN, &x2, &y2, &w2, &h2));

	sx = x0 + w0 / 2; sy = y0 + h0 / 2;
	tx = x2 + w2 / 2; ty = y2 + h2 / 2;
	g_test_ptr_x = sx; g_test_ptr_y = sy; g_test_ptr_down = true;
	pump_ui(ui, 26, 35);
	assert(ui_console_is_dragging(ui));
	assert(ui_console_get_drag_ghost_rect(ui, &gx0, &gy0, NULL, NULL));
	ptr_move_smooth(ui, sx, sy, tx, ty, 10);
	assert(ui_console_get_drag_ghost_rect(ui, &gx1, &gy1, NULL, NULL));
	assert(gx1 > gx0 + 200);
	g_test_ptr_down = false;
	pump_ui(ui, 3, 35);
	assert(!ui_console_is_dragging(ui));
	assert(ui_console_get_module_side(ui, UI_MOD_LOG) == 1);

	/* 5. Mouse wheel vertical scrolling on SET (without changing VFO freq) */
	ui_console_open_tab(ui, UI_MOD_SET);
	pump_ui(ui, 2, 35);
	uint64_t fq_before_wheel = ui_console_get_freq_hz(ui);
	assert(ui_console_get_set_scroll_y(ui) == 0);
	ui_console_handle_wheel(ui, w - 120, h / 2, 240);
	int32_t sy1 = ui_console_get_set_scroll_y(ui);
	assert(sy1 > 0);
	assert(ui_console_get_freq_hz(ui) == fq_before_wheel);
	ui_console_handle_wheel(ui, w - 120, h / 2, -240);
	int32_t sy2 = ui_console_get_set_scroll_y(ui);
	assert(sy2 < sy1);
	ui_console_handle_wheel(ui, w - 120, h / 2, -600);
	pump_ui(ui, 2, 35);

	/* 6. Bottom overlay picker bar from top-bar BAND without jumping out of SET */
	assert(ui_console_top_bar_add(ui, "BAND", 0));
	pump_ui(ui, 2, 35);
	assert(ui_console_get_active_tab(ui, false) == UI_MOD_SET);
	int32_t bx, by, bw, bh;
	assert(ui_console_get_top_bar_item_rect(ui, 0, &bx, &by, &bw, &bh));
	g_test_ptr_x = bx + bw / 2; g_test_ptr_y = by + bh / 2;
	g_test_ptr_down = true; pump_ui(ui, 1, 35);
	g_test_ptr_down = false; pump_ui(ui, 2, 35);
	assert(ui_console_is_picker_visible(ui));
	assert(ui_console_get_active_tab(ui, false) == UI_MOD_SET);
	int32_t px, py, pw, ph;
	assert(ui_console_get_picker_rect(ui, &px, &py, &pw, &ph));
	assert(py >= h - 130);
	assert(ui_console_handle_key(ui, UI_KEY_ESC));
	assert(!ui_console_is_picker_visible(ui));
	assert(ui_console_top_bar_remove(ui, "BAND"));
	pump_ui(ui, 2, 35);

	/* 7. Scroll-drag starting on a text field suppresses OSK; clean tap opens OSK */
	int32_t tx_r, ty_r, tw_r, th_r;
	assert(ui_console_get_ta_rect(ui, 2, &tx_r, &ty_r, &tw_r, &th_r)); /* SET CALLSIGN */
	int32_t cx = tx_r + tw_r / 2, cy = ty_r + th_r / 2;
	g_test_ptr_x = cx; g_test_ptr_y = cy; g_test_ptr_down = true;
	pump_ui(ui, 1, 35);
	ptr_move_smooth(ui, cx, cy, cx, cy - 65, 6);
	g_test_ptr_down = false;
	pump_ui(ui, 3, 35);
	assert(!ui_console_is_osk_visible(ui));
	assert(ui_console_get_set_scroll_y(ui) > 0);

	/* Scroll back to top and perform a clean short tap -> OSK opens */
	ui_console_handle_wheel(ui, w - 120, h / 2, -600);
	pump_ui(ui, 2, 35);
	assert(ui_console_get_ta_rect(ui, 2, &tx_r, &ty_r, &tw_r, &th_r));
	g_test_ptr_x = tx_r + tw_r / 2; g_test_ptr_y = ty_r + th_r / 2;
	g_test_ptr_down = true; pump_ui(ui, 1, 35);
	g_test_ptr_down = false; pump_ui(ui, 2, 35);
	assert(ui_console_is_osk_visible(ui));
	assert(ui_console_handle_key(ui, UI_KEY_ESC));
	assert(!ui_console_is_osk_visible(ui));

	/* 8. OSK disable setting + physical keyboard typing in CMD and VFO keypad */
	ui_console_set_osk_enabled(ui, false);
	assert(!ui_console_get_osk_enabled(ui));
	ui_console_open_tab(ui, UI_MOD_CMD);
	pump_ui(ui, 2, 35);
	assert(ui_console_get_ta_rect(ui, 0, &tx_r, &ty_r, &tw_r, &th_r));
	g_test_ptr_x = tx_r + tw_r / 2; g_test_ptr_y = ty_r + th_r / 2;
	g_test_ptr_down = true; pump_ui(ui, 1, 35);
	g_test_ptr_down = false; pump_ui(ui, 2, 35);
	assert(!ui_console_is_osk_visible(ui));
	assert(ui_console_handle_text(ui, "freq 14090009"));
	assert(ui_console_handle_key(ui, UI_KEY_BACKSPACE));
	assert(ui_console_handle_text(ui, "0"));
	assert(ui_console_handle_key(ui, UI_KEY_ENTER));
	pump_ui(ui, 2, 35);
	assert(ui_console_get_freq_hz(ui) == 14090000ULL);

	ui_console_show_keypad(ui, true);
	assert(ui_console_handle_text(ui, "7.050"));
	assert(ui_console_handle_key(ui, UI_KEY_ENTER));
	pump_ui(ui, 2, 35);
	assert(ui_console_get_freq_hz(ui) == 7050000ULL);
	ui_console_set_osk_enabled(ui, true);
	assert(ui_console_get_osk_enabled(ui));

	/* 9. Scroll position preservation across module hide/show & OSK toggle */
	ui_console_open_tab(ui, UI_MOD_SET);
	pump_ui(ui, 2, 35);
	ui_console_handle_wheel(ui, w - 120, h / 2, 480);
	pump_ui(ui, 2, 35);
	int32_t sy_keep = ui_console_get_set_scroll_y(ui);
	assert(sy_keep > 100);
	ui_console_set_module_hidden(ui, UI_MOD_DIGI, true);
	pump_ui(ui, 2, 35);
	assert(abs(ui_console_get_set_scroll_y(ui) - sy_keep) <= 20);
	ui_console_set_module_hidden(ui, UI_MOD_DIGI, false);
	pump_ui(ui, 2, 35);
	assert(abs(ui_console_get_set_scroll_y(ui) - sy_keep) <= 20);
	ui_console_set_osk_enabled(ui, false);
	pump_ui(ui, 2, 35);
	assert(abs(ui_console_get_set_scroll_y(ui) - sy_keep) <= 20);
	ui_console_set_osk_enabled(ui, true);
	pump_ui(ui, 2, 35);

	/* 10. Draggable dock splitter bar resizes left/right docks & resets cleanly */
	int32_t spx, spy, spw, sph;
	assert(ui_console_get_dock_splitter_rect(ui, &spx, &spy, &spw, &sph));
	float split0 = ui_console_get_dock_split(ui);
	int32_t scx = spx + spw / 2, scy = spy + sph / 2;
	g_test_ptr_x = scx; g_test_ptr_y = scy; g_test_ptr_down = true;
	pump_ui(ui, 2, 35);
	ptr_move_smooth(ui, scx, scy, scx - 140, scy, 6);
	float split_l = ui_console_get_dock_split(ui);
	assert(split_l < split0 - 0.08f);
	ptr_move_smooth(ui, scx - 140, scy, scx + 120, scy, 8);
	float split_r = ui_console_get_dock_split(ui);
	assert(split_r > split0 + 0.06f);
	g_test_ptr_down = false;
	pump_ui(ui, 2, 35);
	assert(fabsf(ui_console_get_dock_split(ui) - split_r) < 0.01f);
	ui_console_reset_layout(ui);
	pump_ui(ui, 2, 35);
	assert(fabsf(ui_console_get_dock_split(ui) - (hidpi ? 0.50f : 0.56f)) < 0.01f);

	ui_console_destroy(ui);
	sbx->ops->destroy(sbx);
	lv_deinit();
	free(draw_buf);
	printf("  [PASS] pointer_drag_and_drop_%s (deck/top/trash/tab/wheel/picker/osk/kbd/scroll/splitter)\n", label);
}

int main(void)
{
	check_profile(800, 480, false, "pi_gen1");
	check_profile(1280, 720, false, "desktop_pi_gen2");
	check_profile(1280, 720, true, "tab5_hidpi");
	test_panadapter_profile_bounds(RIG_PROFILE_QMX, -36000.0, 12000.0, "qmx");
	test_panadapter_profile_bounds(RIG_PROFILE_SBITX, -48000.0, 48000.0, "sbitx");
	test_backend_digi_log_swr();
	test_pointer_drag_and_drop(false, "desktop");
	test_pointer_drag_and_drop(true, "tab5_hidpi");
	printf("LVGL UI suite: 3/3 display profiles + 2/2 panadapter bounds + DIGI/LOG/SWR/STATION/WIFI/OSK + 2/2 DnD passed\n");
	return 0;
}
