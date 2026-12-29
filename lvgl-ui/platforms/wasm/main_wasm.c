#include "lvgl.h"
#include "sbitx_ws_backend.h"
#include "sim_backend.h"
#include "ui_console.h"

#include <emscripten.h>
#include <emscripten/html5.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WASM_W 1280
#define WASM_H 720

static uint32_t g_fb_xrgb[WASM_W * WASM_H];
static uint32_t g_fb_rgba[WASM_W * WASM_H];
static uint32_t g_draw_buf[WASM_W * 120];
static rig_backend_t *g_backend = NULL;
static ui_console_t *g_ui = NULL;
static uint32_t g_frame_count = 0;

static int32_t g_ptr_x = 0;
static int32_t g_ptr_y = 0;
static bool g_ptr_down = false;

static uint32_t wasm_tick_cb(void)
{
	return (uint32_t)emscripten_get_now();
}

static void wasm_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	const uint32_t *src = (const uint32_t *)px_map;
	int32_t aw = area->x2 - area->x1 + 1;
	for (int32_t y = area->y1; y <= area->y2; y++) {
		if (y < 0 || y >= WASM_H) continue;
		for (int32_t x = area->x1; x <= area->x2; x++) {
			if (x < 0 || x >= WASM_W) continue;
			uint32_t p = src[(y - area->y1) * aw + (x - area->x1)];
			g_fb_xrgb[y * WASM_W + x] = p;
			/* Convert XRGB8888 (0x00RRGGBB) -> Canvas ImageData RGBA byte order (ABGR u32 LE) */
			uint32_t r = (p >> 16) & 0xFFu;
			uint32_t g = (p >> 8) & 0xFFu;
			uint32_t b = p & 0xFFu;
			g_fb_rgba[y * WASM_W + x] = 0xFF000000u | (b << 16) | (g << 8) | r;
		}
	}
	lv_display_flush_ready(disp);
}

static void wasm_ptr_read(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	data->point.x = g_ptr_x;
	data->point.y = g_ptr_y;
	data->state = g_ptr_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* Browser WebSocket bridge for live sBitx daemon connection */
EM_JS(void, js_ws_connect, (const char *url), {
	const u = UTF8ToString(url);
	if (window._sbitxLvglWs) { try { window._sbitxLvglWs.close(); } catch(e) {} }
	try {
		const ws = new WebSocket(u);
		ws.binaryType = 'arraybuffer';
		ws.onopen = () => Module.ccall('wasm_ws_on_open', null, [], []);
		ws.onclose = () => Module.ccall('wasm_ws_on_close', null, [], []);
		ws.onmessage = (ev) => {
			if (typeof ev.data === 'string') {
				Module.ccall('wasm_ws_on_text', null, ['string'], [ev.data]);
			} else {
				const bytes = new Uint8Array(ev.data);
				const ptr = Module._malloc(bytes.length);
				Module.HEAPU8.set(bytes, ptr);
				Module.ccall('wasm_ws_on_bin', null, ['number','number'], [ptr, bytes.length]);
				Module._free(ptr);
			}
		};
		window._sbitxLvglWs = ws;
	} catch (e) { console.warn('WS connect failed:', e); }
});

EM_JS(void, js_ws_send, (const char *msg), {
	if (window._sbitxLvglWs && window._sbitxLvglWs.readyState === 1) {
		window._sbitxLvglWs.send(UTF8ToString(msg));
	}
});

EM_JS(void, js_ws_close, (), {
	if (window._sbitxLvglWs) { try { window._sbitxLvglWs.close(); } catch(e) {} window._sbitxLvglWs = null; }
});

static int wasm_ws_tx(void *ctx, const char *json, size_t len)
{
	(void)ctx;
	char *tmp = (char *)malloc(len + 1);
	if (!tmp) return -1;
	memcpy(tmp, json, len);
	tmp[len] = '\0';
	js_ws_send(tmp);
	free(tmp);
	return (int)len;
}

static void wasm_ws_close_io(void *ctx)
{
	(void)ctx;
	js_ws_close();
}

static void switch_profile_cb(void *ud, rig_profile_t profile, bool use_live_ws)
{
	(void)ud;
	rig_backend_t *old = g_backend;
	if (use_live_ws) {
		ws_transport_t tr = {
			.send_text = wasm_ws_tx,
			.close_io = wasm_ws_close_io,
			.passkey = "123",
			.rig_label = "sBitx Live WS",
		};
		g_backend = sbitx_ws_backend_create(&tr);
		js_ws_connect("ws://127.0.0.1:8080/ws/v1");
	} else {
		g_backend = sim_backend_create(profile);
	}
	ui_console_set_backend(g_ui, g_backend);
	if (old) old->ops->destroy(old);
}

/* Exported JS / Playwright hooks */
EMSCRIPTEN_KEEPALIVE void wasm_ws_on_open(void) { sbitx_ws_backend_on_open(g_backend); }
EMSCRIPTEN_KEEPALIVE void wasm_ws_on_close(void) { sbitx_ws_backend_on_close(g_backend); }
EMSCRIPTEN_KEEPALIVE void wasm_ws_on_text(const char *s) { sbitx_ws_backend_on_text(g_backend, s, strlen(s), (uint64_t)emscripten_get_now()); }
EMSCRIPTEN_KEEPALIVE void wasm_ws_on_bin(const uint8_t *p, int n) { if (n > 0) sbitx_ws_backend_on_binary(g_backend, p, (size_t)n); }

EMSCRIPTEN_KEEPALIVE void wasm_pointer_event(int x, int y, int down)
{
	if (x < 0) x = 0; if (x >= WASM_W) x = WASM_W - 1;
	if (y < 0) y = 0; if (y >= WASM_H) y = WASM_H - 1;
	g_ptr_x = x;
	g_ptr_y = y;
	g_ptr_down = (down != 0);
}

EMSCRIPTEN_KEEPALIVE void wasm_wheel_event(int x, int y, int delta_y)
{
	ui_console_handle_wheel(g_ui, x, y, delta_y);
}

EM_JS(void, js_set_tab5_lock, (int locked, int w, int h), {
	if (window._setTab5Lock) window._setTab5Lock(!!locked, w, h);
});

static void hidpi_change_cb(void *ud, bool hidpi, int32_t w, int32_t h)
{
	(void)ud;
	js_set_tab5_lock(hidpi ? 1 : 0, w, h);
}

EMSCRIPTEN_KEEPALIVE void wasm_set_hidpi(int on) { ui_console_set_hidpi(g_ui, on != 0); }
EMSCRIPTEN_KEEPALIVE int wasm_get_hidpi(void) { return ui_console_get_hidpi(g_ui) ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int wasm_get_width(void) { return ui_console_get_width(g_ui); }
EMSCRIPTEN_KEEPALIVE int wasm_get_height(void) { return ui_console_get_height(g_ui); }

EMSCRIPTEN_KEEPALIVE int wasm_is_dragging(void) { return ui_console_is_dragging(g_ui) ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int wasm_get_drag_ghost_x(void) { int32_t x = -1; return ui_console_get_drag_ghost_rect(g_ui, &x, NULL, NULL, NULL) ? x : -1; }
EMSCRIPTEN_KEEPALIVE int wasm_get_drag_ghost_y(void) { int32_t y = -1; return ui_console_get_drag_ghost_rect(g_ui, NULL, &y, NULL, NULL) ? y : -1; }
EMSCRIPTEN_KEEPALIVE const char *wasm_get_deck_tile_id(int deck_idx, int slot_idx)
{
	static char buf[32];
	buf[0] = '\0';
	ui_console_get_deck_tile_id(g_ui, deck_idx, slot_idx, buf, sizeof(buf));
	return buf;
}

EMSCRIPTEN_KEEPALIVE int wasm_key_event(int special_key) { return ui_console_handle_key(g_ui, (ui_special_key_t)special_key) ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int wasm_text_input(const char *utf8) { return ui_console_handle_text(g_ui, utf8) ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE void wasm_set_osk_enabled(int on) { ui_console_set_osk_enabled(g_ui, on != 0); }
EMSCRIPTEN_KEEPALIVE int wasm_get_osk_enabled(void) { return ui_console_get_osk_enabled(g_ui) ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int wasm_is_picker_visible(void) { return ui_console_is_picker_visible(g_ui) ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int wasm_get_set_scroll_y(void) { return (int)ui_console_get_set_scroll_y(g_ui); }

EMSCRIPTEN_KEEPALIVE const char *wasm_get_rig_id(void) { return ui_console_get_rig_id(g_ui); }
EMSCRIPTEN_KEEPALIVE int wasm_get_style(void) { return (int)ui_console_get_style(g_ui); }
EMSCRIPTEN_KEEPALIVE uint32_t wasm_get_freq_hz(void) { return (uint32_t)ui_console_get_freq_hz(g_ui); }
EMSCRIPTEN_KEEPALIVE uint32_t wasm_get_frame_count(void) { return g_frame_count; }
EMSCRIPTEN_KEEPALIVE void wasm_switch_rig(int is_sbitx) { switch_profile_cb(NULL, is_sbitx ? RIG_PROFILE_SBITX : RIG_PROFILE_QMX, false); }
EMSCRIPTEN_KEEPALIVE void wasm_set_style(int st) { ui_console_set_style(g_ui, (ui_style_id_t)st); }
EMSCRIPTEN_KEEPALIVE void wasm_connect_ws(const char *url) {
	rig_backend_t *old = g_backend;
	ws_transport_t tr = { .send_text = wasm_ws_tx, .close_io = wasm_ws_close_io, .passkey = "123", .rig_label = "sBitx Live WS" };
	g_backend = sbitx_ws_backend_create(&tr);
	ui_console_set_backend(g_ui, g_backend);
	if (old) old->ops->destroy(old);
	js_ws_connect(url);
}

EM_JS(void, js_blit_canvas, (uint32_t ptr, int w, int h), {
	const canvas = document.getElementById('lvgl-canvas');
	if (!canvas) return;
	if (!window._lvglCtx) {
		window._lvglCtx = canvas.getContext('2d');
	}
	const view = new Uint8ClampedArray(Module.HEAPU8.buffer, ptr, w * h * 4);
	const img = new ImageData(view, w, h);
	window._lvglCtx.putImageData(img, 0, 0);
});

static void main_loop_cb(void)
{
	uint64_t now_ms = (uint64_t)emscripten_get_now();
	ui_console_tick(g_ui, now_ms);
	lv_timer_handler();
	js_blit_canvas((uint32_t)(uintptr_t)g_fb_rgba, WASM_W, WASM_H);
	g_frame_count++;
}

int main(void)
{
	lv_init();
	lv_tick_set_cb(wasm_tick_cb);

	lv_display_t *disp = lv_display_create(WASM_W, WASM_H);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, g_draw_buf, NULL, sizeof(g_draw_buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, wasm_flush_cb);

	lv_indev_t *indev = lv_indev_create();
	lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(indev, wasm_ptr_read);

	/* Default to Sim QMX+ so user can immediately test QMX+ before repairing sBitx */
	g_backend = sim_backend_create(RIG_PROFILE_QMX);
	g_ui = ui_console_create(lv_screen_active(), g_backend, WASM_W, WASM_H, false, UI_STYLE_ICOM_TFT);
	ui_console_set_profile_cb(g_ui, switch_profile_cb, NULL);
	ui_console_set_hidpi_cb(g_ui, hidpi_change_cb, NULL);

	emscripten_set_main_loop(main_loop_cb, 30, 1);
	return 0;
}
