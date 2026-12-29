#include "lvgl.h"
#include "qmx_linux_transport.h"
#include "sim_backend.h"
#include "ui_console.h"

#include <SDL2/SDL.h>
#include <png.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t *g_fb = NULL;
static int32_t g_w = 1280;
static int32_t g_h = 720;
static uint32_t g_tick_ms = 0;

static int32_t g_mouse_x = 0;
static int32_t g_mouse_y = 0;
static bool g_mouse_down = false;
static int32_t g_wheel_dy = 0;

static uint32_t get_tick_cb(void) { return g_tick_ms; }

static void fb_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	const uint32_t *src = (const uint32_t *)px_map;
	int32_t aw = area->x2 - area->x1 + 1;
	for (int32_t y = area->y1; y <= area->y2; y++) {
		if (y >= 0 && y < g_h) {
			for (int32_t x = area->x1; x <= area->x2; x++) {
				if (x >= 0 && x < g_w)
					g_fb[y * g_w + x] = 0xFF000000u | (src[(y - area->y1) * aw + (x - area->x1)] & 0xFFFFFFu);
			}
		}
	}
	lv_display_flush_ready(disp);
}

static void mouse_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	data->point.x = g_mouse_x;
	data->point.y = g_mouse_y;
	data->state = g_mouse_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static bool save_png(const char *path, const uint32_t *xrgb, int w, int h)
{
	FILE *fp = fopen(path, "wb");
	if (!fp) return false;
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png ? png_create_info_struct(png) : NULL;
	if (!png || !info || setjmp(png_jmpbuf(png))) {
		if (png) png_destroy_write_struct(&png, &info);
		fclose(fp);
		return false;
	}
	png_init_io(png, fp);
	png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8,
	             PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
	             PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);

	uint8_t *row = (uint8_t *)malloc((size_t)w * 3);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			uint32_t p = xrgb[y * w + x];
			row[x * 3 + 0] = (uint8_t)((p >> 16) & 0xFF);
			row[x * 3 + 1] = (uint8_t)((p >> 8) & 0xFF);
			row[x * 3 + 2] = (uint8_t)(p & 0xFF);
		}
		png_write_row(png, row);
	}
	free(row);
	png_write_end(png, NULL);
	png_destroy_write_struct(&png, &info);
	fclose(fp);
	return true;
}

static void render_snapshot_case(const char *out_dir, const char *filename,
                                 rig_profile_t profile, int32_t w, int32_t h,
                                 bool hidpi, ui_style_id_t style,
                                 bool arm_focus, bool dashboard)
{
	g_w = w;
	g_h = h;
	g_fb = (uint32_t *)calloc((size_t)(w * h), sizeof(uint32_t));
	uint32_t *draw_buf = (uint32_t *)calloc((size_t)(w * 120), sizeof(uint32_t));

	lv_init();
	lv_tick_set_cb(get_tick_cb);
	lv_display_t *disp = lv_display_create(w, h);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, draw_buf, NULL, (uint32_t)(w * 120 * 4), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, fb_flush_cb);

	rig_backend_t *be = sim_backend_create(profile);
	ui_console_t *ui = ui_console_create(lv_screen_active(), be, w, h, hidpi, style);
	if (dashboard) {
		ui_console_set_dock_open(ui, true, false);
		ui_console_set_dock_open(ui, false, false);
	}
	if (arm_focus) {
		ui_console_arm_tile_by_id(ui, profile == RIG_PROFILE_QMX ? "RF_GAIN" : "IF");
	}

	/* Run 90 simulated frames so damped S-meter settles & waterfall fills richly */
	for (int f = 0; f < 90; f++) {
		g_tick_ms += 60;
		ui_console_tick(ui, g_tick_ms);
		lv_timer_handler();
	}

	char path[512];
	snprintf(path, sizeof(path), "%s/%s", out_dir, filename);
	bool ok = save_png(path, g_fb, w, h);
	printf("  [%s] snapshot %s (%dx%d)\n", ok ? "OK" : "FAIL", path, w, h);

	ui_console_destroy(ui);
	be->ops->destroy(be);
	lv_deinit();
	free(draw_buf);
	free(g_fb);
	g_fb = NULL;
}

static int run_snapshots(const char *out_dir)
{
	printf("Generating headless LVGL v9 PNG snapshots into %s ...\n", out_dir);
	render_snapshot_case(out_dir, "sbitx_800x480_icom.png",           RIG_PROFILE_SBITX,  800, 480, false, UI_STYLE_ICOM_TFT,  false, false);
	render_snapshot_case(out_dir, "sbitx_1280x720_icom.png",          RIG_PROFILE_SBITX, 1280, 720, false, UI_STYLE_ICOM_TFT,  false, false);
	render_snapshot_case(out_dir, "qmx_1280x720_tab5_hidpi_icom.png", RIG_PROFILE_QMX,   1280, 720, true,  UI_STYLE_ICOM_TFT,  false, false);
	render_snapshot_case(out_dir, "qmx_1280x720_daylight.png",        RIG_PROFILE_QMX,   1280, 720, false, UI_STYLE_DAYLIGHT,  false, false);
	render_snapshot_case(out_dir, "qmx_1280x720_night.png",           RIG_PROFILE_QMX,   1280, 720, false, UI_STYLE_NIGHT_OPS, false, false);
	render_snapshot_case(out_dir, "qmx_1280x720_focus_overlay.png",   RIG_PROFILE_QMX,   1280, 720, true,  UI_STYLE_ICOM_TFT,  true,  false);
	render_snapshot_case(out_dir, "qmx_1280x720_dashboard.png",       RIG_PROFILE_QMX,   1280, 720, false, UI_STYLE_ICOM_TFT,  false, true);
	return 0;
}

static uint64_t now_mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

typedef struct {
	lv_display_t *disp;
	bool resize_needed;
} sdl_hidpi_ctx_t;

static void sdl_hidpi_cb(void *ud, bool on, int32_t nw, int32_t nh)
{
	(void)on;
	sdl_hidpi_ctx_t *ctx = (sdl_hidpi_ctx_t *)ud;
	if (nw <= 0 || nh <= 0) return;
	g_w = nw;
	g_h = nh;
	lv_display_set_resolution(ctx->disp, g_w, g_h);
	ctx->resize_needed = true;
}

int main(int argc, char **argv)
{
	const char *snap_dir = NULL;
	const char *rig_arg = "qmx";
	const char *qmx_tty = NULL;
	const char *qmx_alsa = NULL;
	ui_style_id_t style = UI_STYLE_ICOM_TFT;
	bool hidpi = false;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--snapshot") && i + 1 < argc) snap_dir = argv[++i];
		else if (!strcmp(argv[i], "--rig") && i + 1 < argc) rig_arg = argv[++i];
		else if (!strcmp(argv[i], "--qmx-tty") && i + 1 < argc) qmx_tty = argv[++i];
		else if (!strcmp(argv[i], "--qmx-audio") && i + 1 < argc) qmx_alsa = argv[++i];
		else if (!strcmp(argv[i], "--width") && i + 1 < argc) g_w = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--height") && i + 1 < argc) g_h = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--hidpi")) hidpi = true;
		else if (!strcmp(argv[i], "--style") && i + 1 < argc) {
			const char *s = argv[++i];
			if (!strcmp(s, "daylight")) style = UI_STYLE_DAYLIGHT;
			else if (!strcmp(s, "night")) style = UI_STYLE_NIGHT_OPS;
			else style = UI_STYLE_ICOM_TFT;
		}
	}

	if (snap_dir) return run_snapshots(snap_dir);

	if (hidpi) {
		g_w = UI_TAB5_WIDTH;
		g_h = UI_TAB5_HEIGHT;
	}

	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return 1;
	}
	SDL_Window *win = SDL_CreateWindow("Unified sBitx & QMX Console (LVGL v9)",
	                                   SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
	                                   g_w, g_h, SDL_WINDOW_SHOWN);
	SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
	SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, g_w, g_h);

	int32_t max_w = (g_w > UI_TAB5_WIDTH) ? g_w : UI_TAB5_WIDTH;
	int32_t max_h = (g_h > UI_TAB5_HEIGHT) ? g_h : UI_TAB5_HEIGHT;
	g_fb = (uint32_t *)calloc((size_t)(max_w * max_h), sizeof(uint32_t));
	uint32_t *draw_buf = (uint32_t *)calloc((size_t)(max_w * 120), sizeof(uint32_t));

	lv_init();
	lv_tick_set_cb(get_tick_cb);
	lv_display_t *disp = lv_display_create(g_w, g_h);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, draw_buf, NULL, (uint32_t)(max_w * 120 * 4), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, fb_flush_cb);

	lv_indev_t *indev = lv_indev_create();
	lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(indev, mouse_read_cb);

	rig_backend_t *be = NULL;
	if (qmx_tty) {
		be = qmx_linux_backend_open(qmx_tty, 9600, qmx_alsa);
		if (!be) fprintf(stderr, "Failed to open QMX TTY %s; falling back to Sim QMX+\n", qmx_tty);
	}
	if (!be) {
		be = sim_backend_create(!strcmp(rig_arg, "sbitx") ? RIG_PROFILE_SBITX : RIG_PROFILE_QMX);
	}

	sdl_hidpi_ctx_t hidpi_ctx = { .disp = disp, .resize_needed = false };

	ui_console_t *ui = ui_console_create(lv_screen_active(), be, g_w, g_h, hidpi, style);
	ui_console_set_hidpi_cb(ui, sdl_hidpi_cb, &hidpi_ctx);

	SDL_StartTextInput();
	bool running = true;
	uint64_t t0 = now_mono_ms();
	while (running) {
		SDL_Event ev;
		while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) running = false;
			else if (ev.type == SDL_MOUSEMOTION) { g_mouse_x = ev.motion.x; g_mouse_y = ev.motion.y; }
			else if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) { g_mouse_down = true; g_mouse_x = ev.button.x; g_mouse_y = ev.button.y; }
			else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) { g_mouse_down = false; }
			else if (ev.type == SDL_MOUSEWHEEL) { g_wheel_dy += ev.wheel.y; }
			else if (ev.type == SDL_TEXTINPUT) { ui_console_handle_text(ui, ev.text.text); }
			else if (ev.type == SDL_KEYDOWN) {
				switch (ev.key.keysym.sym) {
				case SDLK_RETURN:
				case SDLK_KP_ENTER: ui_console_handle_key(ui, UI_KEY_ENTER); break;
				case SDLK_BACKSPACE: ui_console_handle_key(ui, UI_KEY_BACKSPACE); break;
				case SDLK_DELETE:    ui_console_handle_key(ui, UI_KEY_DELETE); break;
				case SDLK_ESCAPE:    ui_console_handle_key(ui, UI_KEY_ESC); break;
				case SDLK_LEFT:      ui_console_handle_key(ui, UI_KEY_LEFT); break;
				case SDLK_RIGHT:     ui_console_handle_key(ui, UI_KEY_RIGHT); break;
				case SDLK_HOME:      ui_console_handle_key(ui, UI_KEY_HOME); break;
				case SDLK_END:       ui_console_handle_key(ui, UI_KEY_END); break;
				case SDLK_TAB:       ui_console_handle_key(ui, UI_KEY_TAB); break;
				default: break;
				}
			}
		}
		if (g_wheel_dy != 0) {
			ui_console_handle_wheel(ui, g_mouse_x, g_mouse_y, -g_wheel_dy * 120);
			g_wheel_dy = 0;
		}
		g_tick_ms = (uint32_t)(now_mono_ms() - t0);
		ui_console_tick(ui, g_tick_ms);
		lv_timer_handler();
		if (hidpi_ctx.resize_needed) {
			hidpi_ctx.resize_needed = false;
			SDL_SetWindowSize(win, g_w, g_h);
			if (tex) SDL_DestroyTexture(tex);
			tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, g_w, g_h);
			memset(g_fb, 0, (size_t)(g_w * g_h) * sizeof(uint32_t));
			lv_obj_invalidate(lv_screen_active());
			lv_timer_handler();
		}
		SDL_UpdateTexture(tex, NULL, g_fb, g_w * 4);
		SDL_RenderClear(ren);
		SDL_RenderCopy(ren, tex, NULL, NULL);
		SDL_RenderPresent(ren);
		SDL_Delay(16);
	}

	ui_console_destroy(ui);
	be->ops->destroy(be);
	lv_deinit();
	free(draw_buf);
	free(g_fb);
	SDL_DestroyTexture(tex);
	SDL_DestroyRenderer(ren);
	SDL_DestroyWindow(win);
	SDL_Quit();
	return 0;
}
