/* Linux DRM/KMS + evdev platform driver for sBitx Raspberry Pi local screen
 * (Gen 1 800x480 & Gen 2 1280x720) with optional direct QMX USB CAT+IQ support.
 */
#include "lvgl.h"
#include "qmx_linux_transport.h"
#include "sim_backend.h"
#include "ui_console.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static volatile sig_atomic_t g_quit = 0;
static int g_drm_fd = -1;
static uint32_t *g_drm_map = NULL;
static size_t g_drm_size = 0;
static uint32_t g_drm_pitch_px = 0;
static int32_t g_w = 800, g_h = 480;
static int g_ev_fd = -1;
static int32_t g_tx = 0, g_ty = 0;
static bool g_tdown = false;

static void on_sig(int sig) { (void)sig; g_quit = 1; }

static uint32_t tick_ms_cb(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL);
}

static void drm_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	if (g_drm_map) {
		const uint32_t *src = (const uint32_t *)px_map;
		int32_t aw = area->x2 - area->x1 + 1;
		for (int32_t y = area->y1; y <= area->y2; y++) {
			if (y < 0 || y >= g_h) continue;
			uint32_t *dst = g_drm_map + (uint32_t)y * g_drm_pitch_px + area->x1;
			memcpy(dst, src + (y - area->y1) * aw, (size_t)aw * 4u);
		}
	}
	lv_display_flush_ready(disp);
}

static void evdev_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	if (g_ev_fd >= 0) {
		struct input_event ev;
		while (read(g_ev_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
			if (ev.type == EV_ABS && (ev.code == ABS_X || ev.code == ABS_MT_POSITION_X)) g_tx = ev.value;
			else if (ev.type == EV_ABS && (ev.code == ABS_Y || ev.code == ABS_MT_POSITION_Y)) g_ty = ev.value;
			else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) g_tdown = (ev.value != 0);
		}
	}
	data->point.x = g_tx;
	data->point.y = g_ty;
	data->state = g_tdown ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

int main(int argc, char **argv)
{
	const char *drm_dev = "/dev/dri/card0";
	const char *ev_dev = "/dev/input/event0";
	const char *qmx_tty = NULL;
	const char *qmx_alsa = NULL;
	const char *rig_arg = "sbitx";

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--drm") && i + 1 < argc) drm_dev = argv[++i];
		else if (!strcmp(argv[i], "--evdev") && i + 1 < argc) ev_dev = argv[++i];
		else if (!strcmp(argv[i], "--qmx-tty") && i + 1 < argc) qmx_tty = argv[++i];
		else if (!strcmp(argv[i], "--qmx-audio") && i + 1 < argc) qmx_alsa = argv[++i];
		else if (!strcmp(argv[i], "--rig") && i + 1 < argc) rig_arg = argv[++i];
	}

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	g_drm_fd = open(drm_dev, O_RDWR | O_CLOEXEC);
	if (g_drm_fd < 0) {
		fprintf(stderr, "DRM open %s failed: %s\n", drm_dev, strerror(errno));
		return 1;
	}
	drmModeRes *res = drmModeGetResources(g_drm_fd);
	if (!res) { close(g_drm_fd); return 1; }
	drmModeConnector *conn = NULL;
	for (int i = 0; i < res->count_connectors; i++) {
		conn = drmModeGetConnector(g_drm_fd, res->connectors[i]);
		if (conn && conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) break;
		if (conn) { drmModeFreeConnector(conn); conn = NULL; }
	}
	if (!conn) { drmModeFreeResources(res); close(g_drm_fd); return 1; }

	drmModeModeInfo mode = conn->modes[0];
	g_w = (int32_t)mode.hdisplay;
	g_h = (int32_t)mode.vdisplay;

	struct drm_mode_create_dumb creq = { 0 };
	creq.width = mode.hdisplay;
	creq.height = mode.vdisplay;
	creq.bpp = 32;
	if (drmIoctl(g_drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) return 1;
	uint32_t fb_id = 0;
	drmModeAddFB(g_drm_fd, creq.width, creq.height, 24, 32, creq.pitch, creq.handle, &fb_id);
	struct drm_mode_map_dumb mreq = { .handle = creq.handle };
	drmIoctl(g_drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq);
	g_drm_size = creq.size;
	g_drm_pitch_px = creq.pitch / 4u;
	g_drm_map = (uint32_t *)mmap(0, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, g_drm_fd, mreq.offset);

	drmModeEncoder *enc = conn->encoder_id ? drmModeGetEncoder(g_drm_fd, conn->encoder_id) : NULL;
	uint32_t crtc_id = enc ? enc->crtc_id : res->crtcs[0];
	drmModeSetCrtc(g_drm_fd, crtc_id, fb_id, 0, 0, &conn->connector_id, 1, &mode);

	g_ev_fd = open(ev_dev, O_RDONLY | O_NONBLOCK);

	lv_init();
	lv_tick_set_cb(tick_ms_cb);
	uint32_t *draw_buf = (uint32_t *)calloc((size_t)(g_w * 100), sizeof(uint32_t));
	lv_display_t *disp = lv_display_create(g_w, g_h);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, draw_buf, NULL, (uint32_t)(g_w * 100 * 4), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, drm_flush_cb);
	lv_indev_t *indev = lv_indev_create();
	lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(indev, evdev_read_cb);

	rig_backend_t *be = qmx_tty ? qmx_linux_backend_open(qmx_tty, 9600, qmx_alsa)
	                            : sim_backend_create(!strcmp(rig_arg, "qmx") ? RIG_PROFILE_QMX : RIG_PROFILE_SBITX);
	ui_console_t *ui = ui_console_create(lv_screen_active(), be, g_w, g_h, false, UI_STYLE_ICOM_TFT);

	while (!g_quit) {
		ui_console_tick(ui, tick_ms_cb());
		lv_timer_handler();
		struct timespec nap = { 0, 16000000L };
		nanosleep(&nap, NULL);
	}

	ui_console_destroy(ui);
	be->ops->destroy(be);
	lv_deinit();
	free(draw_buf);
	if (g_ev_fd >= 0) close(g_ev_fd);
	if (g_drm_map && g_drm_map != MAP_FAILED) munmap(g_drm_map, g_drm_size);
	if (enc) drmModeFreeEncoder(enc);
	drmModeFreeConnector(conn);
	drmModeFreeResources(res);
	close(g_drm_fd);
	return 0;
}
