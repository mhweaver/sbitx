/* M5Stack Tab5 (ESP32-P4, 1280x720 5" Hi-DPI ~294 PPI, ESP-IDF v5.4.4).
 * Uses shared LVGL v9.2.2 ui_core/ with Tab5 Hi-DPI touch scaling (hidpi = true)
 * for >= 8-10mm physical touch targets, plus USB-A Host QMX CAT+IQ transport
 * and Wi-Fi (ESP32-C6) sBitx WebSocket v1 transport hooks.
 *
 * NOTE: Never alter working MIPI-DSI / touch / DMA sdkconfig timings here.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "sim_backend.h"
#include "qmx_backend.h"
#include "sbitx_ws_backend.h"
#include "ui_console.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "tab5_console";

/* ESP32-C6 Wi-Fi bridge hooks for M5Stack Tab5 (wire to esp_wifi / esp_netif in BSP) */
static ui_wifi_status_t g_tab5_wifi_st = {
	.connected = false,
	.ssid = "",
	.ip = "",
	.rssi_dbm = 0,
	.message = "Ready (ESP32-C6 Wi-Fi)",
};

static int tab5_wifi_scan(void *ctx, ui_wifi_ap_t *out, int max_aps)
{
	(void)ctx;
	(void)out;
	(void)max_aps;
	/* TODO: Invoke esp_wifi_scan_start() / esp_wifi_scan_get_ap_records() over ESP-Hosted C6 link */
	snprintf(g_tab5_wifi_st.message, sizeof(g_tab5_wifi_st.message), "C6 scan hook invoked");
	return 0;
}

static int tab5_wifi_connect(void *ctx, const char *ssid, const char *password)
{
	(void)ctx;
	(void)password;
	if (!ssid || !ssid[0]) return -1;
	/* TODO: Configure wifi_config_t and invoke esp_wifi_connect() over ESP-Hosted C6 link */
	snprintf(g_tab5_wifi_st.ssid, sizeof(g_tab5_wifi_st.ssid), "%s", ssid);
	snprintf(g_tab5_wifi_st.message, sizeof(g_tab5_wifi_st.message), "Connecting to %s...", ssid);
	return 0;
}

static void tab5_wifi_disconnect(void *ctx)
{
	(void)ctx;
	/* TODO: Invoke esp_wifi_disconnect() over ESP-Hosted C6 link */
	g_tab5_wifi_st.connected = false;
	g_tab5_wifi_st.ip[0] = '\0';
	snprintf(g_tab5_wifi_st.message, sizeof(g_tab5_wifi_st.message), "Disconnected");
}

static void tab5_wifi_get_status(void *ctx, ui_wifi_status_t *out)
{
	(void)ctx;
	if (out) *out = g_tab5_wifi_st;
}

static const ui_wifi_ops_t g_tab5_wifi_ops = {
	.scan = tab5_wifi_scan,
	.connect = tab5_wifi_connect,
	.disconnect = tab5_wifi_disconnect,
	.get_status = tab5_wifi_get_status,
};

static uint32_t tab5_tick_ms(void)
{
	return (uint32_t)(esp_timer_get_time() / 1000LL);
}

void app_main(void)
{
	ESP_LOGI(TAG, "Starting Unified sBitx & QMX Console (LVGL v9.2.2, Tab5 Hi-DPI)");
	lv_init();
	lv_tick_set_cb(tab5_tick_ms);

	/* Wire board-specific MIPI-DSI display & GT911/ST7123 touch indev here via Tab5 BSP */
	lv_obj_t *scr = lv_screen_active();
	rig_backend_t *be = sim_backend_create(RIG_PROFILE_QMX);
	ui_console_t *ui = ui_console_create(scr, be, 1280, 720, true, UI_STYLE_ICOM_TFT);
	ui_console_set_wifi_ops(ui, &g_tab5_wifi_ops, NULL);

	for (;;) {
		ui_console_tick(ui, tab5_tick_ms());
		lv_timer_handler();
		vTaskDelay(pdMS_TO_TICKS(16));
	}
}
