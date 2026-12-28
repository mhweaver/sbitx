# M5Stack Tab5 Build Notes (ESP-IDF v5.4.4 + LVGL v9.2.2)

This directory compiles the exact shared `lvgl-ui/ui_core/` and `lvgl-ui/backends/`
sources for the M5Stack Tab5 (ESP32-P4, 1280×720 5" ~294 PPI IPS touch display,
ESP32-C6 Wi-Fi 6 coprocessor, USB-A Host port).

## Build
```bash
idf.py set-target esp32p4
idf.py build
idf.py flash monitor
```

## Notes
- Pinned versions in `main/idf_component.yml`: `idf == 5.4.4`, `lvgl/lvgl == 9.2.2`.
- Do NOT alter working MIPI-DSI, touch controller, or DMA `sdkconfig` timings without hardware verification.
- `ui_console_create(..., hidpi = true, ...)` enforces ≥ 8–10 mm physical touch targets on Tab5.
