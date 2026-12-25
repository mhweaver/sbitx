---
description: Strict architecture, branching, RF safety, testing, and UI rules for the Unified sBitx & QMX Console on branch unified-console.
---

# Unified sBitx & QMX Console — Workspace Rules

## 1. Repository & Branching Safety (STRICT)
- Active development happens **exclusively** on branch `unified-console` (branched from `ftx-queue`).
- **NEVER** commit to, force-push, rebase, or modify `ftx-queue`, `dev`, `main`, or `master`.
- Keep all new protocol, daemon, test, and UI code cleanly isolated in top-level directories:
  - `docs/` — Architecture, protocol, and test specifications
  - `daemon/` — Headless sBitx daemon, WebSocket/TCI/`rigctld` server, PTT watchdog, audio service
  - `tests/` — `tests/c/`, `tests/integration/`, `tests/e2e/`
  - `web-ui/` — Standalone HTML5/Canvas client (zero build bloat; speaks only `docs/PROTOCOL.md`)
  - `lvgl-ui/` — *(Phase 2+)* Portable `ui_core/`, `backends/`, and `platforms/`
- **Zero `#include` coupling from UI/protocol layers (`web-ui/`, `lvgl-ui/`) into `src/` internals.** UI directories must remain extractable into a standalone repository via `git subtree split`.

## 2. Proven Radio DSP & Native Panadapter FFT Preservation
- Preserve existing C DSP in `src/sbitx.c`, `sdr_request()`, CW keying, SQLite/ADIF logbook, and the `ftx-queue` FT8/FTX queuing engine (`src/modem_ft8.c`, `src/ftx_rules.c`).
- **CRITICAL — Native Panadapter FFT Behavior:** Do **NOT** precompute, resample, or downsample panadapter FFT bins to a fixed arbitrary size on the daemon. Preserve `src/panadapter_fft.c` behavior and native bin resolution end-to-end; stream native frames (`first_hz`, `bin_step_hz`, `fft_bins`, `decimation`, `count`, native dB bins) and let clients render/zoom/pan from the native spectrum stream.
- **Audio Pipeline Exception:** Unlike FFT bins, remote RX/TX audio **may** be resampled, framed, or encoded (e.g., low-latency PCM16 or Opus over WebSocket/UDP) on the daemon to improve latency, bandwidth, or browser/Tab5 portability.

## 3. RF Safety & PTT Dead-Man Watchdog (MANDATORY)
- Every remote TX session MUST be guarded by a server-side monotonic PTT dead-man watchdog (configurable, default **5000 ms**).
- If client heartbeats stop, the WebSocket closes/errors, or the daemon receives `SIGINT`/`SIGTERM`, the daemon MUST immediately drop TX (`tx_off()` / `sdr_request("tx=off")`) and de-assert `EXT_PTT` / `TX_LINE`.
- Never bypass or weaken T/R relay settling and ADC/speaker muting order in `tr_switch()`.

## 4. Test-First & Regression Safety Mandate
- Build and pass the mocked C characterization & regression suite (`tests/c/`) under **ASan + UBSan** (`-fsanitize=address,undefined`) **BEFORE** refactoring `src/sbitx.c` or decoupling `src/sbitx_gtk.c`.
- Every phase must wire into the single `make test` entry point (`make test-c`, `make test-integration`, `make test-ui`) and GitHub Actions CI (`.github/workflows/ci.yml`).
- Never silently skip failing tests or disable sanitizers to make CI green.

## 5. UI / UX & Target Hardware Guardrails
- **Authentic RF Transceiver Aesthetic:** Must look like a real bench RF transceiver / embedded instrument. **NO** generic AI/SaaS dark-charcoal-and-amber cards, floating translucent pills, glowing neon borders, or rounded KPI widgets. Use system/embedded sans & monospace typography (`Liberation Sans` / `Arial` / `Liberation Mono`) and flush, beveled hardware softkeys with top legend strip and bottom LED indicator bar.
- **Three Faceplate Styles (configured ONLY inside `SET`, never in the top bar):**
  1. **Icom TFT (Black/Blue)** *(default)*
  2. **Daylight Field (White/Cobalt)**
  3. **Night Ops (Cockpit Red)**
- **Layout:** Modular IDE Docks (Left/Right docks with `MOVE>` / `<MOVE` and `X`) + Custom Widget Dashboard when both docks are closed; automatic vertical stacking on portrait phones (`<= 620px`). No permanent bottom VFO bar (contextual FOCUS adjuster appears only when a numeric FOCUS tile is armed).
- **Out of Scope:** Small-screen CYD / ESP32 `320×240` displays are explicitly out of scope.
- **Phase 2 / Tab5 Pinning:** Pin ESP-IDF (`v5.4.4`) and LVGL versions; never modify working MIPI-DSI/GT911/DMA `sdkconfig` timings without explicit user approval. Maintain physical touch targets of ~8–10 mm+ on Tab5 (`1280×720` @ ~294 PPI).

## 6. Communication & Workflow
- The operator frequently drives sessions from a mobile phone: keep updates concise, structured, and easy to skim.
- Present a clear plan and get go-ahead before large refactors.
