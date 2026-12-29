#ifndef UNIFIED_UI_CONSOLE_H
#define UNIFIED_UI_CONSOLE_H

#include "lvgl.h"
#include "rig_backend.h"
#include "ui_theme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	UI_MOD_PAN = 0,
	UI_MOD_DIGI,
	UI_MOD_MAIN,
	UI_MOD_DSPCW,
	UI_MOD_LOG,
	UI_MOD_CMD,
	UI_MOD_SET,
	UI_MOD_EXT,
	UI_MOD_COUNT
} ui_module_id_t;

typedef struct {
	int visible_top_buttons;
	int top_bar_overlaps;
	int top_bar_clipped;
	int min_softkey_h;
	bool top_bar_has_style_btn;
	bool focus_overlay_visible;
	bool picker_overlay_visible;
	bool dashboard_visible;
	bool left_dock_open;
	bool right_dock_open;
	int active_deck_tile_count;
} ui_layout_stats_t;

typedef enum {
	UI_KEY_ENTER = 1,
	UI_KEY_BACKSPACE,
	UI_KEY_DELETE,
	UI_KEY_ESC,
	UI_KEY_LEFT,
	UI_KEY_RIGHT,
	UI_KEY_HOME,
	UI_KEY_END,
	UI_KEY_TAB
} ui_special_key_t;

/* Pluggable Wi-Fi driver API (wired to ESP32-C6 on Tab5; simulated fallback elsewhere) */
#define UI_WIFI_MAX_APS 16

typedef struct {
	char ssid[36];
	int32_t rssi_dbm;
	bool secured;
} ui_wifi_ap_t;

typedef struct {
	bool connected;
	char ssid[36];
	char ip[24];
	int32_t rssi_dbm;
	char message[64];
} ui_wifi_status_t;

typedef struct {
	int  (*scan)(void *ctx, ui_wifi_ap_t *out, int max_aps);
	int  (*connect)(void *ctx, const char *ssid, const char *password);
	void (*disconnect)(void *ctx);
	void (*get_status)(void *ctx, ui_wifi_status_t *out);
} ui_wifi_ops_t;

#define UI_TAB5_WIDTH  1280
#define UI_TAB5_HEIGHT 720

typedef void (*ui_profile_switch_cb_t)(void *user_data, rig_profile_t profile, bool use_live_ws);
typedef void (*ui_hidpi_cb_t)(void *user_data, bool hidpi, int32_t width, int32_t height);

typedef struct ui_console ui_console_t;

ui_console_t *ui_console_create(lv_obj_t *screen, rig_backend_t *backend,
                                int32_t width, int32_t height, bool hidpi,
                                ui_style_id_t initial_style);
void ui_console_destroy(ui_console_t *ui);
void ui_console_set_profile_cb(ui_console_t *ui, ui_profile_switch_cb_t cb, void *user_data);
void ui_console_set_hidpi_cb(ui_console_t *ui, ui_hidpi_cb_t cb, void *user_data);

void ui_console_set_wifi_ops(ui_console_t *ui, const ui_wifi_ops_t *ops, void *ctx);
void ui_console_get_wifi_status(const ui_console_t *ui, ui_wifi_status_t *out);
int  ui_console_wifi_scan(ui_console_t *ui);
bool ui_console_wifi_connect(ui_console_t *ui, const char *ssid, const char *password);
void ui_console_wifi_disconnect(ui_console_t *ui);

void ui_console_tick(ui_console_t *ui, uint64_t now_ms);
void ui_console_set_backend(ui_console_t *ui, rig_backend_t *backend);
void ui_console_set_style(ui_console_t *ui, ui_style_id_t style);
ui_style_id_t ui_console_get_style(const ui_console_t *ui);
void ui_console_set_hidpi(ui_console_t *ui, bool hidpi);
bool ui_console_get_hidpi(const ui_console_t *ui);
int32_t ui_console_get_width(const ui_console_t *ui);
int32_t ui_console_get_height(const ui_console_t *ui);

void ui_console_set_dock_open(ui_console_t *ui, bool is_left, bool open);
void ui_console_move_active_tab(ui_console_t *ui, bool from_left);
void ui_console_open_tab(ui_console_t *ui, ui_module_id_t mod);
ui_module_id_t ui_console_get_active_tab(const ui_console_t *ui, bool is_left);
void ui_console_set_module_hidden(ui_console_t *ui, ui_module_id_t mod, bool hidden);
bool ui_console_is_module_hidden(const ui_console_t *ui, ui_module_id_t mod);
int  ui_console_get_module_side(const ui_console_t *ui, ui_module_id_t mod);
void ui_console_set_show_move_btns(ui_console_t *ui, bool show);
bool ui_console_top_bar_add(ui_console_t *ui, const char *item_id, int insert_idx);
bool ui_console_top_bar_remove(ui_console_t *ui, const char *item_id);
bool ui_console_top_bar_move(ui_console_t *ui, int from_idx, int to_idx);
int  ui_console_top_bar_count(const ui_console_t *ui);
bool ui_console_deck_reorder(ui_console_t *ui, int deck_idx, const char *tile_id, int to_idx);
void ui_console_reset_layout(ui_console_t *ui);

void ui_console_set_osk_enabled(ui_console_t *ui, bool enabled);
bool ui_console_get_osk_enabled(const ui_console_t *ui);
bool ui_console_is_osk_visible(const ui_console_t *ui);
bool ui_console_verify_osk_no_overlap(ui_console_t *ui, int field_idx);
bool ui_console_get_ta_rect(const ui_console_t *ui, int field_idx, int32_t *x, int32_t *y, int32_t *w, int32_t *h);
bool ui_console_handle_text(ui_console_t *ui, const char *utf8);
bool ui_console_handle_key(ui_console_t *ui, ui_special_key_t key);

bool ui_console_is_picker_visible(const ui_console_t *ui);
bool ui_console_get_picker_rect(const ui_console_t *ui, int32_t *x, int32_t *y, int32_t *w, int32_t *h);
int32_t ui_console_get_set_scroll_y(const ui_console_t *ui);
int32_t ui_console_get_deck_scroll_y(const ui_console_t *ui, int deck_idx);
float ui_console_get_pan_split(const ui_console_t *ui);
float ui_console_get_dock_split(const ui_console_t *ui);
bool ui_console_get_dock_splitter_rect(const ui_console_t *ui, int32_t *x, int32_t *y, int32_t *w, int32_t *h);

bool ui_console_is_dragging(const ui_console_t *ui);
bool ui_console_get_drag_ghost_rect(const ui_console_t *ui, int32_t *x, int32_t *y, int32_t *w, int32_t *h);
bool ui_console_get_deck_tile_rect(const ui_console_t *ui, int deck_idx, int slot_idx, int32_t *x, int32_t *y, int32_t *w, int32_t *h);
bool ui_console_get_deck_tile_id(const ui_console_t *ui, int deck_idx, int slot_idx, char *out, size_t out_sz);
bool ui_console_get_top_bar_item_rect(const ui_console_t *ui, int slot_idx, int32_t *x, int32_t *y, int32_t *w, int32_t *h);
bool ui_console_get_top_bar_id(const ui_console_t *ui, int slot_idx, char *out, size_t out_sz);
bool ui_console_get_tab_rect(const ui_console_t *ui, ui_module_id_t mod, int32_t *x, int32_t *y, int32_t *w, int32_t *h);

void ui_console_arm_tile_by_id(ui_console_t *ui, const char *tile_id);
void ui_console_disarm_focus(ui_console_t *ui);
void ui_console_show_keypad(ui_console_t *ui, bool show);

const char *ui_console_get_rig_id(const ui_console_t *ui);
uint64_t ui_console_get_freq_hz(const ui_console_t *ui);
void ui_console_handle_wheel(ui_console_t *ui, int32_t x, int32_t y, int32_t delta_y);
int32_t ui_console_get_pan_span(const ui_console_t *ui);
void ui_console_pan_reset(ui_console_t *ui);
void ui_console_get_layout_stats(const ui_console_t *ui, ui_layout_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_UI_CONSOLE_H */
