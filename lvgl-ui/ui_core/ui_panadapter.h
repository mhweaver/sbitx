#ifndef UNIFIED_UI_PANADAPTER_H
#define UNIFIED_UI_PANADAPTER_H

#include "lvgl.h"
#include "rig_backend.h"
#include "ui_theme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ui_pan_tune_cb_t)(void *user_data, uint64_t new_freq_hz);

typedef struct ui_panadapter ui_panadapter_t;

ui_panadapter_t *ui_panadapter_create(lv_obj_t *parent, int32_t w, int32_t h,
                                      const ui_palette_t *pal,
                                      ui_pan_tune_cb_t on_tune, void *user_data);
void ui_panadapter_destroy(ui_panadapter_t *p);
lv_obj_t *ui_panadapter_obj(ui_panadapter_t *p);
void ui_panadapter_resize(ui_panadapter_t *p, int32_t w, int32_t h);
void ui_panadapter_set_theme(ui_panadapter_t *p, const ui_palette_t *pal);
void ui_panadapter_set_span(ui_panadapter_t *p, int32_t span_hz);
void ui_panadapter_pan_center(ui_panadapter_t *p, int32_t delta_hz);
void ui_panadapter_zoom_factor(ui_panadapter_t *p, float factor, int32_t anchor_px);
void ui_panadapter_reset_view(ui_panadapter_t *p, const rig_caps_t *caps);
void ui_panadapter_center_dial(ui_panadapter_t *p);
int32_t ui_panadapter_get_span(const ui_panadapter_t *p);
double ui_panadapter_get_center(const ui_panadapter_t *p);
void ui_panadapter_render(ui_panadapter_t *p, const rig_caps_t *caps,
                          const rig_state_t *st, const rig_spectrum_frame_t *frame);
float ui_panadapter_split_ratio(const ui_panadapter_t *p);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_UI_PANADAPTER_H */
