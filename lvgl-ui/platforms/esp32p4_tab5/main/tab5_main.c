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

static const char *TAG = "tab5_console";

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

	for (;;) {
		ui_console_tick(ui, tab5_tick_ms());
		lv_timer_handler();
		vTaskDelay(pdMS_TO_TICKS(16));
	}
}
