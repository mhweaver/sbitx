/**
 * @file lv_conf.h
 * Pinned LVGL v9.2.2 configuration for Unified sBitx & QMX Console.
 * Shared across Desktop SDL2, WebAssembly (Emscripten), Linux DRM/KMS (Pi),
 * and M5Stack Tab5 (ESP32-P4, ESP-IDF v5.4.4).
 */
#if 1 /* Enable content */

#ifndef LV_CONF_H
#define LV_CONF_H

/* Color depth: 32-bit XRGB8888 (zero byte-swap for SDL2/DRM, simple R<->B swap for WASM/PNG) */
#define LV_COLOR_DEPTH 32

/* Standard C stdlib for portability across Linux, WASM, ESP-IDF, and ASan/UBSan */
#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

#define LV_DEF_REFR_PERIOD      16      /* ~60 FPS UI / smooth analog S-meter */
#define LV_DPI_DEF              130

/* Software renderer (portable everywhere including headless CI & WASM) */
#define LV_USE_DRAW_SW 1
#define LV_DRAW_SW_DRAW_UNIT_CNT 1
#define LV_DRAW_SW_COMPLEX 1
#define LV_DRAW_SW_SHADOW_CACHE_SIZE 0
#define LV_DRAW_SW_CIRCLE_CACHE_SIZE 4

/* OS / Logging */
#define LV_USE_OS LV_OS_NONE
#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 1

/* Built-in Montserrat fonts covering 800x480 compact -> 1280x720 Tab5 Hi-DPI */
#define LV_FONT_MONTSERRAT_10 1
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_18 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_22 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_FONT_MONTSERRAT_36 1
#define LV_FONT_MONTSERRAT_40 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14

/* Core widgets used by Unified RF Console */
#define LV_USE_ANIMIMG    0
#define LV_USE_ARC        1
#define LV_USE_BAR        1
#define LV_USE_BUTTON     1
#define LV_USE_BUTTONMATRIX 1
#define LV_USE_CALENDAR   0
#define LV_USE_CANVAS     1
#define LV_USE_CHART      0
#define LV_USE_CHECKBOX   1
#define LV_USE_DROPDOWN   1
#define LV_USE_IMAGE      1
#define LV_USE_IMAGEBUTTON 0
#define LV_USE_KEYBOARD   1
#define LV_USE_LABEL      1
#define LV_USE_LED        1
#define LV_USE_LINE       1
#define LV_USE_LIST       1
#define LV_USE_MENU       0
#define LV_USE_MSGBOX     0
#define LV_USE_ROLLER     0
#define LV_USE_SCALE      0
#define LV_USE_SLIDER     1
#define LV_USE_SPAN       0
#define LV_USE_SPINBOX    0
#define LV_USE_SPINNER    0
#define LV_USE_SWITCH     1
#define LV_USE_TABLE      1
#define LV_USE_TABVIEW    0
#define LV_USE_TEXTAREA   1
#define LV_USE_TILEVIEW   0
#define LV_USE_WIN        0

/* Layouts */
#define LV_USE_FLEX 1
#define LV_USE_GRID 1

/* Themes: disable default bloat so our 3 authentic RF faceplates own all styling */
#define LV_USE_THEME_DEFAULT 0
#define LV_USE_THEME_SIMPLE  1
#define LV_USE_THEME_MONO    0

/* Disable unused heavy extras */
#define LV_USE_SYSMON     0
#define LV_USE_PROFILER   0
#define LV_USE_MONKEY     0
#define LV_USE_SNAPSHOT   0
#define LV_USE_LODEPNG    0
#define LV_USE_LIBPNG     0
#define LV_USE_BMP        0
#define LV_USE_TJPGD      0
#define LV_USE_GIF        0
#define LV_USE_QRCODE     0
#define LV_USE_FREETYPE   0
#define LV_USE_TINY_TTF   0
#define LV_USE_RLOTTIE    0
#define LV_USE_FFMPEG     0

/* Drivers: we wire SDL2 / WASM / DRM / Tab5 explicitly in platforms/ */
#define LV_USE_SDL        0
#define LV_USE_LINUX_FBDEV 0
#define LV_USE_LINUX_DRM  0
#define LV_USE_EVDEV      0

#define LV_BUILD_EXAMPLES 0

#endif /* LV_CONF_H */
#endif /* End of "Content enable" */
