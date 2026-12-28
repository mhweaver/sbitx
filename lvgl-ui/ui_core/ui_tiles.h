#ifndef UNIFIED_UI_TILES_H
#define UNIFIED_UI_TILES_H

#include "rig_backend.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	UI_TILE_PICKER = 0,
	UI_TILE_CYCLE  = 1,
	UI_TILE_FOCUS  = 2,
	UI_TILE_ACTION = 3,
} ui_tile_kind_t;

typedef enum {
	UI_DECK_MAIN   = (1u << 0),
	UI_DECK_DSPCW  = (1u << 1),
	UI_DECK_ALL    = (1u << 2),
} ui_deck_mask_t;

typedef struct {
	const char *id;
	const char *label;
	ui_tile_kind_t kind;
	uint8_t deck_mask;
	rig_cap_bits_t cap;
	int32_t min_val;
	int32_t max_val;
	int32_t step;
	const char *unit;
	const char *const *options;
	int option_count;
} ui_tile_def_t;

const ui_tile_def_t *ui_tiles_all(int *out_count);
const ui_tile_def_t *ui_tiles_find(const char *id);
int ui_tiles_for_deck(uint8_t deck_bit, const rig_caps_t *caps,
                      const ui_tile_def_t **out_arr, int max_out);

void ui_tile_format_value(const ui_tile_def_t *t, const rig_state_t *st,
                          char *out, size_t out_sz);
bool ui_tile_is_active(const ui_tile_def_t *t, const rig_state_t *st);
int32_t ui_tile_get_scalar(const ui_tile_def_t *t, const rig_state_t *st);
void ui_tile_set_scalar(const ui_tile_def_t *t, rig_backend_t *b, const rig_state_t *st, int32_t val);
void ui_tile_toggle(const ui_tile_def_t *t, rig_backend_t *b, const rig_state_t *st);
void ui_tile_set_option(const ui_tile_def_t *t, rig_backend_t *b, const char *opt);
void ui_tile_cycle(const ui_tile_def_t *t, rig_backend_t *b, const rig_state_t *st);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_UI_TILES_H */
