#ifndef UNIFIED_UI_SMETER_H
#define UNIFIED_UI_SMETER_H

#include "lvgl.h"
#include "rig_backend.h"
#include "ui_theme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ui_smeter ui_smeter_t;

ui_smeter_t *ui_smeter_create(lv_obj_t *parent, int32_t w, int32_t h, const ui_palette_t *pal);
void ui_smeter_destroy(ui_smeter_t *m);
lv_obj_t *ui_smeter_obj(ui_smeter_t *m);
void ui_smeter_set_theme(ui_smeter_t *m, const ui_palette_t *pal);
void ui_smeter_update(ui_smeter_t *m, const rig_meter_t *meter, bool is_qmx, uint64_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_UI_SMETER_H */
