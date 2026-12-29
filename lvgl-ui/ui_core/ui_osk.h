#ifndef UNIFIED_UI_OSK_H
#define UNIFIED_UI_OSK_H

#include "lvgl.h"
#include "ui_theme.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ui_osk_submit_cb_t)(void *user_data, lv_obj_t *ta);

typedef struct ui_osk ui_osk_t;

ui_osk_t *ui_osk_create(lv_obj_t *screen, int32_t w, int32_t h,
                        const ui_palette_t *pal, const ui_metrics_t *met);
void ui_osk_destroy(ui_osk_t *osk);

void ui_osk_open(ui_osk_t *osk, lv_obj_t *ta, const char *title,
                 lv_keyboard_mode_t mode, bool keep_open_on_submit,
                 ui_osk_submit_cb_t on_submit, void *user_data);
void ui_osk_close(ui_osk_t *osk);

bool ui_osk_is_open(const ui_osk_t *osk);
bool ui_osk_contains_obj(const ui_osk_t *osk, lv_obj_t *obj);
lv_obj_t *ui_osk_root(const ui_osk_t *osk);
lv_obj_t *ui_osk_active_ta(const ui_osk_t *osk);
int32_t ui_osk_height(const ui_osk_t *osk);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_UI_OSK_H */
