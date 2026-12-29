# Portable LVGL v9.2.2 Console Makefile
# Zero coupling into src/ or daemon/.

LVGL_DIR   := third_party/lvgl
BUILD_DIR  := build
WASM_DIR   := build-wasm
SNAP_DIR   := /tmp/lvgl-snapshots

CC         ?= gcc
EMCC       ?= emcc

UI_SRCS := \
	ui_core/ui_theme.c \
	ui_core/ui_tiles.c \
	ui_core/ui_smeter.c \
	ui_core/ui_panadapter.c \
	ui_core/ui_osk.c \
	ui_core/ui_console.c

BACKEND_COMMON_SRCS := \
	backends/sim_radio/sim_backend.c \
	backends/qmx_usb/qmx_cat.c \
	backends/qmx_usb/qmx_iq_fft.c \
	backends/qmx_usb/qmx_backend.c \
	backends/sbitx_ws/ws_v1_codec.c \
	backends/sbitx_ws/sbitx_ws_backend.c

LINUX_QMX_SRC := backends/qmx_usb/qmx_linux_transport.c

LVGL_SRCS := $(shell find $(LVGL_DIR)/src -name '*.c')

INC := -I. -Iui_core -Ibackends/sim_radio -Ibackends/qmx_usb -Ibackends/sbitx_ws -I$(LVGL_DIR)
DEFS := -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE
CFLAGS := -std=gnu11 -O2 -g -Wall -Wno-unused-function $(INC) $(DEFS)
SAN_FLAGS := -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wno-unused-function $(INC) $(DEFS)

SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null)
DRM_CFLAGS := $(shell pkg-config --cflags libdrm 2>/dev/null)
DRM_LIBS   := $(shell pkg-config --libs libdrm 2>/dev/null)
ALSA_OK    := $(shell pkg-config --exists alsa && echo 1 || echo 0)
ifeq ($(ALSA_OK),1)
ALSA_CFLAGS := -DHAVE_ALSA $(shell pkg-config --cflags alsa)
ALSA_LIBS   := $(shell pkg-config --libs alsa)
endif

LVGL_OBJS := $(patsubst $(LVGL_DIR)/%.c,$(BUILD_DIR)/lvgl_obj/%.o,$(LVGL_SRCS))
LVGL_WASM_OBJS := $(patsubst $(LVGL_DIR)/%.c,$(WASM_DIR)/lvgl_obj/%.o,$(LVGL_SRCS))

.PHONY: all tests sdl2 drm wasm wasm-single snapshots clean

all: tests sdl2 drm wasm

$(BUILD_DIR)/lvgl_obj/%.o: $(LVGL_DIR)/%.c lv_conf.h
	@mkdir -p $(dir $@)
	$(CC) -std=gnu11 -O2 -I. -I$(LVGL_DIR) $(DEFS) -w -c $< -o $@

$(BUILD_DIR)/liblvgl.a: $(LVGL_OBJS)
	ar rcs $@ $^

$(BUILD_DIR)/test_qmx_cat: tests/test_qmx_cat.c backends/qmx_usb/qmx_cat.c backends/qmx_usb/qmx_iq_fft.c backends/qmx_usb/qmx_backend.c $(LINUX_QMX_SRC)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(SAN_FLAGS) -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE $^ -lm -o $@

$(BUILD_DIR)/test_qmx_iq_fft: tests/test_qmx_iq_fft.c backends/qmx_usb/qmx_iq_fft.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(SAN_FLAGS) $^ -lm -o $@

$(BUILD_DIR)/test_sbitx_ws_codec: tests/test_sbitx_ws_codec.c backends/sbitx_ws/ws_v1_codec.c backends/sbitx_ws/sbitx_ws_backend.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(SAN_FLAGS) $^ -lm -o $@

$(BUILD_DIR)/test_lvgl_ui: tests/test_lvgl_ui.c $(UI_SRCS) $(BACKEND_COMMON_SRCS) $(BUILD_DIR)/liblvgl.a
	@mkdir -p $(BUILD_DIR)
	$(CC) $(SAN_FLAGS) $^ -lm -lpthread -o $@

tests: $(BUILD_DIR)/test_qmx_cat $(BUILD_DIR)/test_qmx_iq_fft $(BUILD_DIR)/test_sbitx_ws_codec $(BUILD_DIR)/test_lvgl_ui
	@echo "=== Running test_qmx_cat (ASan+UBSan+PTY) ==="
	ASAN_OPTIONS="detect_leaks=1:halt_on_error=1" UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" $(BUILD_DIR)/test_qmx_cat
	@echo "=== Running test_qmx_iq_fft (ASan+UBSan) ==="
	ASAN_OPTIONS="detect_leaks=1:halt_on_error=1" UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" $(BUILD_DIR)/test_qmx_iq_fft
	@echo "=== Running test_sbitx_ws_codec (ASan+UBSan) ==="
	ASAN_OPTIONS="detect_leaks=1:halt_on_error=1" UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" $(BUILD_DIR)/test_sbitx_ws_codec
	@echo "=== Running test_lvgl_ui (ASan+UBSan+LSan) ==="
	ASAN_OPTIONS="detect_leaks=0:halt_on_error=1" UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" $(BUILD_DIR)/test_lvgl_ui

sdl2: $(BUILD_DIR)/sbitx-lvgl-sdl2

$(BUILD_DIR)/sbitx-lvgl-sdl2: platforms/desktop_sdl2/main_sdl2.c $(UI_SRCS) $(BACKEND_COMMON_SRCS) $(LINUX_QMX_SRC) $(BUILD_DIR)/liblvgl.a
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SDL_CFLAGS) $(ALSA_CFLAGS) $^ $(SDL_LIBS) $(ALSA_LIBS) -lpng -lm -lpthread -o $@

snapshots: sdl2
	@rm -rf $(SNAP_DIR) && mkdir -p $(SNAP_DIR)
	$(BUILD_DIR)/sbitx-lvgl-sdl2 --snapshot $(SNAP_DIR)
	python3 tests/verify_snapshots.py $(SNAP_DIR)

drm: $(BUILD_DIR)/sbitx-lvgl-drm

$(BUILD_DIR)/sbitx-lvgl-drm: platforms/linux_drm/main_drm.c $(UI_SRCS) $(BACKEND_COMMON_SRCS) $(LINUX_QMX_SRC) $(BUILD_DIR)/liblvgl.a
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DRM_CFLAGS) $(ALSA_CFLAGS) $^ $(DRM_LIBS) $(ALSA_LIBS) -lm -lpthread -o $@

# Emscripten WebAssembly (uses default system FROZEN_CACHE; zero SDL port download!)
$(WASM_DIR)/lvgl_obj/%.o: $(LVGL_DIR)/%.c lv_conf.h
	@mkdir -p $(dir $@)
	$(EMCC) -O2 -I. -I$(LVGL_DIR) $(DEFS) -w -c $< -o $@

$(WASM_DIR)/liblvgl_wasm.a: $(LVGL_WASM_OBJS)
	emar rcs $@ $^

WASM_EXPORTS := '["_main","_malloc","_free","_wasm_ws_on_open","_wasm_ws_on_close","_wasm_ws_on_text","_wasm_ws_on_bin","_wasm_pointer_event","_wasm_wheel_event","_wasm_get_rig_id","_wasm_get_style","_wasm_get_freq_hz","_wasm_get_frame_count","_wasm_switch_rig","_wasm_set_style","_wasm_set_hidpi","_wasm_get_hidpi","_wasm_get_width","_wasm_get_height","_wasm_is_dragging","_wasm_get_drag_ghost_x","_wasm_get_drag_ghost_y","_wasm_get_deck_tile_id","_wasm_key_event","_wasm_text_input","_wasm_set_osk_enabled","_wasm_get_osk_enabled","_wasm_is_picker_visible","_wasm_get_set_scroll_y","_wasm_connect_ws"]'

wasm: $(WASM_DIR)/index.html

$(WASM_DIR)/index.html: platforms/wasm/main_wasm.c platforms/wasm/shell.html $(UI_SRCS) $(BACKEND_COMMON_SRCS) $(WASM_DIR)/liblvgl_wasm.a
	@mkdir -p $(WASM_DIR)
	$(EMCC) -O2 $(INC) $(DEFS) \
		platforms/wasm/main_wasm.c $(UI_SRCS) $(BACKEND_COMMON_SRCS) $(WASM_DIR)/liblvgl_wasm.a \
		-sEXPORTED_FUNCTIONS=$(WASM_EXPORTS) \
		-sEXPORTED_RUNTIME_METHODS='["ccall","UTF8ToString","HEAPU8"]' \
		-sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=33554432 \
		-o $(WASM_DIR)/lvgl_app.js
	python3 -c "from pathlib import Path; s=Path('platforms/wasm/shell.html').read_text(); Path('$(WASM_DIR)/index.html').write_text(s.replace('{{{ SCRIPT }}}', '<script src=\"lvgl_app.js\"></script>'))"

wasm-single: $(WASM_DIR)/sbitx_lvgl_wasm_demo.html

$(WASM_DIR)/sbitx_lvgl_wasm_demo.html: platforms/wasm/main_wasm.c platforms/wasm/shell.html $(UI_SRCS) $(BACKEND_COMMON_SRCS) $(WASM_DIR)/liblvgl_wasm.a
	@mkdir -p $(WASM_DIR)
	$(EMCC) -O2 $(INC) $(DEFS) \
		platforms/wasm/main_wasm.c $(UI_SRCS) $(BACKEND_COMMON_SRCS) $(WASM_DIR)/liblvgl_wasm.a \
		-sWASM=0 -sSINGLE_FILE=1 -sDYNAMIC_EXECUTION=0 \
		-sEXPORTED_FUNCTIONS=$(WASM_EXPORTS) \
		-sEXPORTED_RUNTIME_METHODS='["ccall","UTF8ToString","HEAPU8"]' \
		-sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=33554432 \
		-o $(WASM_DIR)/lvgl_app_single.js
	python3 -c "from pathlib import Path; s=Path('platforms/wasm/shell.html').read_text(); js=Path('$(WASM_DIR)/lvgl_app_single.js').read_text(); Path('$(WASM_DIR)/sbitx_lvgl_wasm_demo.html').write_text(s.replace('{{{ SCRIPT }}}', '<script>' + js + '</script>'))"

clean:
	rm -rf $(BUILD_DIR) $(WASM_DIR) $(SNAP_DIR)
