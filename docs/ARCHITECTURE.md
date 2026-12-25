# Unified sBitx & QMX Console — Architecture

> **Baseline Audited:** Branch `ftx-queue` at commit `ada8c74` (`mhweaver/sbitx`, `VER_STR "sbitx v5.401"`).  
> **Working Branch:** `unified-console` (branched directly from `ftx-queue`).

---

## 1. Executive Summary

The goal of this architecture is to replace the tightly coupled GTK+3 screen (`src/sbitx_gtk.c`), slow VNC workflow, and fragile legacy Web UI (`src/webserver.c` + `web/`) with:

1. **A Headless sBitx Radio Daemon (`daemon/`):** Preserves the proven C DSP, `sdr_request()`, CW keyer, SQLite/ADIF logbook, native `panadapter_fft` engine, and `ftx-queue` FT8/FTX state machine while exposing a versioned WebSocket (JSON + Binary) API, `rigctld` compatibility, optional TCI bridge, low-latency remote audio, and a mandatory server-side PTT dead-man watchdog.
2. **A Zero-Build HTML5/Canvas Web Remote (`web-ui/`):** Served directly by the daemon for instant LAN/Wi-Fi desktop, tablet, and phone operation.
3. **A Portable LVGL Transceiver Console (`lvgl-ui/`, Phase 2+):** Shared C `ui_core/` targeting:
   - sBitx Raspberry Pi local screen (`800×480` Gen 1 & `1280×720` Gen 2 via Linux DRM/KMS + evdev + hardware rotary encoders)
   - M5Stack Tab5 (`1280×720` 5" Hi-DPI, ESP32-P4 + ESP32-C6, ESP-IDF v5.4.4, MIPI-DSI + GT911)
   - Desktop SDL2 simulator for automated visual regression testing
4. **Pluggable Rig Backends (`lvgl-ui/backends/`, Phase 3):** Clean `rig_backend_t` abstraction supporting sBitx (over WebSocket/LAN) and QRP Labs QMX/QMX+ (over USB-A Host UAC/CDC-ACM + local DSP).

---

## 2. Audit of Current `ftx-queue` Codebase

### 2.1 Core Entry Points & Responsibilities

| File | Size | Current Role & Key Entry Points | Coupling Findings |
| :--- | ---: | :--- | :--- |
| `src/sbitx.c` | 3,124 L | Core SDR DSP (`sound_process`, `rx_linear`, `tx_process`, `set_rx_filter`, `agc2`, `calculate_s_meter`, `calculate_zero_beat`), hardware init (`setup`, `setup_oscillators`, `setup_audio_codec`, `tr_switch`, `set_lpf_40mhz`, `read_power`), command API (`sdr_request`), remote audio queues (`remote_audio_output`, `browser_mic_input`, `upsample_browser_mic`), panadapter init (`panadapter_init`). | **Zero GTK calls.** Hardware coupling is limited to ~17 calls (`wiringPi.h` GPIO/millis/delay, `si5351.h`, `i2cbb.h`, `sound.h` ALSA mixer). Cleanly mockable at the link boundary. |
| `src/sbitx_gtk.c` | 13,135 L | Process `main()`, GTK+3/Cairo UI rendering, rotary encoder/GPIO polling (`ui_tick`), **AND** the radio's central state store (`main_controls[]`, `field_set`, `field_str`, `field_int`, `get_field_value`, `cmd_exec`, `remote_execute`, `tx_on`, `tx_off`, `abort_tx`, `save_user_settings`, `enter_qso`, `call_wipe`, `write_console_semantic`, `web_get_spectrum`, `web_get_console`). | **Primary decoupling target.** Non-GTK modules (`modem_ft8.c`, `hamlib.c`, `webserver.c`, `remote.c`, `logbook.c`) depend on the `sdr_ui.h` API implemented inside `sbitx_gtk.c`. |
| `src/panadapter_fft.c` | 735 L | Independent worker thread & lock-free 96 kHz complex I/Q retention ring (`256K`–`1M` samples). Adaptive decimation, Hamming-windowed sinc anti-alias FIR (127 taps), dynamic FFT size (`1024`–`16384` bins), CW dit-capped observation window, live smoothing, and historical waterfall batch reconstruction. | **Zero GTK/hardware calls.** Only depends on `fftw3f`, `pthread`, `math`, and `SDR_SAMPLE_RATE` from `sdr.h`. Already has two independent contexts: `panadapter_fft_context` and `web_panadapter_fft_context`. |
| `src/modem_ft8.c` + `src/ftx_rules.c` | 2,718 L | FT8/FT4 RX/TX modem + `ftx-queue` caller queue (`FTX_QUEUE_CAP = 16`), CQ/reply state machine, `ftx_cqresp_decide`, `ftx_request_cq`, `ftx_end_qso`, `ftx_slot_has_room`, regex/numeric priority rules (`pcre2-8`, SQLite). | **Zero GTK calls.** Depends strictly on `sdr_ui.h` (`field_str`, `field_set`, `field_int`, `get_field_value`, `write_console_semantic`, `call_wipe`, `enter_qso`, `tx_on`, `tx_off`), `logbook.h`, `ft8_lib`, and `clu` (DXCC/locator). Already exposes clean test hooks in `modem_ft8.h`. |
| `src/sbitx_sound.c` | 1,669 L | ALSA PCM capture/playback threads for WM8731 (`hw:0`), digimode loopback (`plughw:CARD=Loopback`), and optional USB headset (`48 kHz`). Invokes `sound_process()` with `MAX_BINS/2 = 1024` samples @ 96 kHz. | Heavy ALSA (`libasound`) dependency (143 refs). Clean boundary via `sound.h` for mocking. |
| `src/logbook.c` | 1,492 L | SQLite QSO logbook (`logbook_open`, `logbook_add`, `logbook_query`, `logbook_last_qso`, `logbook_grid_last_qso`) and ADIF export (`export_adif`, `write_adif_record`). | **Mixed GTK UI (235 refs):** lines 1–684 are core SQLite/ADIF logic; lines 685–1492 are GTK TreeView/dialog callbacks. Needs clean split (or `#ifndef SBITX_HEADLESS` / separate `logbook_core.c`) so daemon & tests link zero GTK. |
| `src/webserver.c` | 1,419 L | Mongoose HTTP/HTTPS + WebSocket server + VNC proxy + shell script runner. Legacy line-based text protocol (`cookie\nfield=value`), single global `session_cookie`, ASCII-encoded spectrum (`web_get_spectrum`), raw 16-bit PCM binary audio. | No PTT watchdog, no structured JSON, no multi-client isolation, ASCII spectrum quantized to 96 levels. |
| `src/hamlib.c` + `src/remote.c` | 670 L | `rigctld` TCP listener (`:4532`) and legacy telnet command interface (`:8081`). | Both call `cmd_exec`, `field_set`, `get_field_value_by_label`, `hamlib_tx`, `sdr_request`. Easy to retain untouched once `sdr_ui.h` state core is headless. |

### 2.2 Panadapter FFT Data Flow (Current vs. Target)

**Current Flow in `ftx-queue`:**
```
ALSA 96 kHz RX ADC ─► sound_process() ─► IQ mixer + 63-tap FIR LPF (filt_i, filt_q, 1024 samples)
                                              │
          ┌───────────────────────────────────┼──────────────────────────────────┐
          ▼                                   ▼                                  ▼
   rx_linear() (demod)             panadapter_fft_push()              hpsdr_send_iq()
                                   (local + web contexts)
                                              │
                                   panadapter_fft_worker()
                                   - Adaptive decimation + 127-tap FIR
                                   - Dynamic FFT: 1024..16384 bins
                                   - Output: struct panadapter_fft_frame
                                     { bins[<=2048], count, first_hz, bin_step_hz,
                                       fft_bins, decimation, sample_end, sample_end_ms }
```
*(In TX mode, `tx_process()` similarly pushes `visual_i, visual_q` into both `panadapter_fft` contexts.)*

**Problem with Stock Web UI:** `web_get_spectrum()` in `src/sbitx_gtk.c` forces a fixed `PANADAPTER_FULL_SPAN_HZ`, quantizes `frame.bins[i]` into printable ASCII characters (`32..127`), discards `first_hz` / `bin_step_hz` / `fft_bins` / `sample_end`, and ignores client zoom/pan.

**Target Daemon Flow (Native Preservation):**
- The daemon **never** resamples, downsamples, or re-bins `panadapter_fft_frame` output to an arbitrary fixed width.
- Each connected client specifies its active viewport (`display_span_hz`, `center_hz`, `display_width_px`, `max_bins`, `refresh_ms`) via `pan.configure` (or uses the full native span by default).
- The daemon passes the config directly to `panadapter_fft` and transmits the **exact native `struct panadapter_fft_frame`** over binary WebSocket frame `0x01` (`first_hz`, `bin_step_hz`, `fft_bins`, `decimation`, `count`, `sample_end`, `sample_end_ms`, and lossless `int16_t` dB bins).
- Clients render, zoom, and pan directly from the native frequency-calibrated bin stream, and can optionally request historical waterfall reconstruction via `panadapter_fft_request_history_batch()`.

### 2.3 RX/TX Audio Data Flow (Current vs. Target)

**Current Flow in `ftx-queue`:**
- **RX Remote:** `rx_linear()` decimates 96 kHz `output_speaker` by 6 (`16 kHz` effective rate, `MAX_BINS/2 / 6 ≈ 170` samples per 10.67 ms block) into `qremote`; `remote_audio_output()` divides by `32786` to `int16_t` and `webserver.c` sends raw binary PCM only when the client polls `"audio"`.
- **TX Remote:** Browser sends 8 kHz `int16_t` PCM over WebSocket binary frames → `browser_mic_input()` → 200 ms ring jitter buffer → `upsample_browser_mic()` repeats each sample 12× (`8 kHz → 96 kHz`) with zero-order hold + high-pass boost.

**Target Daemon Audio Service (Allowed to Resample/Encode):**
- Push-driven (non-polled) low-latency binary audio frames (`0x02` RX, `0x03` TX) on WebSocket (with optional UDP/Opus extension).
- Proper anti-alias decimation/interpolation between internal 96 kHz DSP and remote 16 kHz (or 48 kHz Opus) frames, eliminating zero-order-hold aliasing artifacts on remote TX voice and polling jitter on RX audio.
- Clean 20 ms frame cadence (e.g., 320 samples @ 16 kHz PCM16 = 640 bytes/frame, or Opus ~24–32 kbps).

### 2.4 Build & Dependency Audit

- **Compiler:** GCC 13.3 (`C11`), Makefile-driven (`Makefile` + `build` shell script).
- **Submodules:** `ft8_lib` (`ec1oud/ft8_lib`) and `clu` (`ec1oud/clu`, DXCC/locator).
- **Libraries linked by stock `sbitx`:** `wiringPi`, `asound`, `fftw3`, `fftw3f`, `pthread`, `sqlite3`, `nsl`, `rt`, `ssl`, `crypto`, `pcre2-8`, `gtk+-3.0`, `glib-2.0`.
- **Headless Daemon & Host-Test Libraries:** Drops `wiringPi` (mocked on x86_64/CI), `gtk+-3.0`, and `asound` (mocked in tests); requires only `fftw3`, `fftw3f`, `pthread`, `sqlite3`, `ssl`, `crypto`, `pcre2-8`, `glib-2.0` (only if `clu` requires it; check if `clu` can compile with minimal glib headers).

---

## 3. Target System Architecture

```mermaid
flowchart LR
    subgraph RadioCore["src/ (Proven sBitx DSP + Headless State Core)"]
        DSP["sbitx.c DSP & sdr_request()"]
        FFT["panadapter_fft.c (Native FFT Ring)"]
        FTX["modem_ft8.c + ftx_rules.c (ftx-queue)"]
        LOG["logbook_core (SQLite + ADIF)"]
        STATE["radio_state (Headless sdr_ui.h impl)"]
        HW["HAL: ALSA / Si5351 / GPIO / I2C (or Mocks)"]
        DSP --- HW
        DSP --- FFT
        STATE --- DSP
        STATE --- FTX
        STATE --- LOG
    end

    subgraph Daemon["daemon/ (Headless Service)"]
        WS["WS/HTTP Server (Mongoose)\nJSON v1 + Binary 0x01..0x04"]
        WD["PTT Dead-Man Watchdog\n(Default 5s Hard Timeout)"]
        AUD["Remote Audio Pipeline\n(Resampler / PCM16 / Opus)"]
        RIG["rigctld (:4532) + Optional TCI"]
        WS --- WD
        WS --- STATE
        WS --- FFT
        AUD --- DSP
        RIG --- STATE
    end

    subgraph Clients["Decoupled UIs (Zero #include into src/)"]
        WEB["web-ui/\nHTML5/Canvas Remote\n(Desktop / Phone / Tablet)"]
        LVGL["lvgl-ui/ (Phase 2+)\nui_core/ + rig_backend_t\nPi DRM | Tab5 ESP32-P4 | SDL2"]
    end

    WS <-->|"WS JSON + Bin FFT/Audio"| WEB
    WS <-->|"WS JSON + Bin FFT/Audio"| LVGL
    AUD <-->|"Bin Audio Frames"| WEB
    AUD <-->|"Bin Audio Frames"| LVGL
```

### 3.1 Clean Directory & Extraction Boundary

To guarantee future `git subtree split` extraction with **zero coupling**:

| Directory | May Include | Must NEVER Include |
| :--- | :--- | :--- |
| `src/` | Standard C, DSP/HW libs, `src/*.h` | `daemon/`, `web-ui/`, `lvgl-ui/` |
| `daemon/` | `src/sdr.h`, `src/sdr_ui.h`, `src/panadapter_fft.h`, `src/modem_ft8.h`, `src/logbook.h`, `daemon/*.h` | GTK/GDK/Cairo headers, `lvgl-ui/` |
| `web-ui/` | Pure HTML/CSS/ES6 JS (zero external runtime deps, zero npm build step required) | Any C headers or server internals |
| `lvgl-ui/` | LVGL, `lvgl-ui/ui_core/`, `lvgl-ui/backends/` (`rig_backend_t`) | Anything in `src/` or `daemon/` |
| `tests/` | Public headers + mock stubs under `tests/c/mocks/` | Production GTK widgets |

### 3.2 Decoupling Strategy for `src/sbitx_gtk.c` (Without Breaking Stock Binary)

Rather than a risky big-bang rewrite of 13,135 lines:
1. **Phase 1A (Safety Net First):** Build host-runnable mocked C characterization tests against current `src/sbitx.c`, `src/panadapter_fft.c`, `src/modem_ft8.c`, and `src/logbook.c` (under ASan + UBSan) **before** touching radio C code.
2. **Phase 1B (Extract Headless Radio Controller):**
   - Extract the non-GTK state & control engine out of `src/sbitx_gtk.c` (field table values, `field_set`/`field_str`/`get_field_value`, `cmd_exec`, `tx_on`/`tx_off`, `enter_qso`, `call_wipe`, `write_console_semantic` ring buffer, `save_user_settings`, 1 ms/20 ms tick loop driving `modem_poll`, SWR protection, and encoders) into a clean headless state core (`daemon/radio_core.c` or `src/radio_state.c`), keeping `sbitx` GTK binary buildable as a fallback if desired while introducing the new `sbitxd` headless binary.
   - Separate GTK dialog code in `src/logbook.c` so `sbitxd` and `tests/c/` link `logbook` without GTK.
   - Add `daemon/` WebSocket v1 server, PTT dead-man watchdog, binary native-FFT streamer, audio pipeline, and static serving of `web-ui/`.

### 3.3 Server-Side PTT Dead-Man Watchdog Design

RF safety is non-negotiable when operating remotely over Wi-Fi/LAN:
- **Ownership:** Only one client session may hold the active remote PTT lease at a time (`ptt_owner_id`). Local hardware PTT (`GPIO PTT`) and autonomous modems (`FT8`/`FT4` managed by `modem_ft8.c` slot timers) remain distinct TX sources (`TX_SOURCE_HW_PTT`, `TX_SOURCE_MODEM`, `TX_SOURCE_REMOTE_WS`, `TX_SOURCE_RIGCTLD`).
- **Lease TTL:** Default `5000 ms`, configurable via settings/CLI (`1000`–`15000 ms`).
- **Heartbeat:** While `TX_SOURCE_REMOTE_WS` holds TX, the client must send `ptt.heartbeat` every `<= ttl_ms / 3` (e.g., every `1000 ms`).
- **Hard Unkey Triggers (checked on a 50 ms monotonic server tick AND immediately on socket events):**
  1. `now_monotonic_ms() - last_heartbeat_ms > ttl_ms`
  2. Owner WebSocket emits `MG_EV_CLOSE` or `MG_EV_ERROR`
  3. Daemon receives `SIGINT` / `SIGTERM`
- **Action on Trip:** Immediately invokes `tx_off()` + `sdr_request("tx=off")`, clears `ptt_owner_id`, logs a `ptt.watchdog_trip` event to all clients and `CMD` console, and blocks re-keying until a fresh `ptt.acquire` is received.

### 3.4 Modular UI Architecture (`web-ui/` in Phase 1B, `lvgl-ui/` in Phase 2)

Both `web-ui/` and `lvgl-ui/` share identical information architecture, visual language, and control schemas:
- **Top Transceiver Cluster:** Recessed VFO well (VFO A scroll/drag, VFO B click-to-swap, `RIT`/`SPLIT` flags, station/rig ID), real damped sweeping-needle analog S-Meter (odd labelled ticks `1 3 5 7 9 +20 +40` + unlabelled even ticks + decaying peak-hold; auto-switches to TX Power/SWR and VoIP dBFS), compact dock strip (`L | DASH | R`), and prominent `TUNE` + `TX` controls. No `STYLE` button in top bar.
- **Modular IDE Docks + Custom Widget Dashboard:** Resizable Left & Right docks with movable module tabs (`MOVE>` / `<MOVE`) and close (`X`). Closing both docks reveals the Custom Widget Dashboard with per-card toggles. Automatic vertical stack at viewport width `<= 620 px`.
- **Contextual FOCUS Bar:** Appears *only* when a numeric `FOCUS` softkey tile is armed (`<<`, `-`, drag scrub bar, `+`, `>>`, `X`). No permanent bottom VFO bar.
- **Declarative Softkey Decks (`MAIN`, `DSP/CW`, `ALL`):** Driven by capability-masked `ui_tile_t` metadata (`PICKER`, `CYCLE`, `FOCUS`) with flat pickers (no nested drawers).
- **Modules:** `PAN`, `DIGI` (matching `ftx-queue` + SSTV/VoIP adaptation), `MAIN`, `DSP/CW`, `ALL`, `LOG`, `CMD`, `SET` (including the 3 faceplate styles: **Icom TFT**, **Daylight Field**, **Night Ops**), `EXT`.

---

## 4. Phased Delivery Plan

| Phase | Scope | Exit Gate |
| :--- | :--- | :--- |
| **Phase 0** *(Current)* | Repo branch setup (`unified-console` from `ftx-queue`), codebase audit, `AGENTS.md`, `ARCHITECTURE.md`, `PROTOCOL.md`, `TEST_PLAN.md`. | User review & approval. |
| **Phase 1A** | Mock HAL (`wiringPi`, `i2cbb`, `si5351`, `ALSA`, headless `sdr_ui.h` stub), C characterization tests under ASan/UBSan (`sdr_request`, `ftx-queue`, `panadapter_fft`, audio framing), `make test` runner, `.github/workflows/ci.yml`. | All C tests green under ASan/UBSan on CI before any radio refactor. |
| **Phase 1B** | Headless `sbitxd` daemon (`daemon/`), WebSocket v1 JSON + native binary FFT + audio service, mandatory PTT dead-man watchdog, `rigctld` parity, integration tests, standalone `web-ui/` (all 3 styles, IDE docks + Dashboard, S-meter, `PAN`, `DIGI`, `MAIN`/`DSP/CW`/`ALL`, `LOG`, `CMD`, `SET`), Playwright E2E tests across `1280×720`, `800×480`, `390×844`. | Full `make test` (`test-c`, `test-integration`, `test-ui`) green; usable live LAN remote replacing VNC & stock web UI. |
| **Phase 2** | `lvgl-ui/` portable C `ui_core/` + `rig_backend_t` (sBitx WS backend), Desktop SDL2 simulator + PNG visual regression, Pi Linux DRM/KMS + evdev + rotary encoders (`800×480` & `1280×720`), M5Stack Tab5 target (ESP-IDF v5.4.4, pinned LVGL, Hi-DPI touch scaling). | Verified on SDL2 snapshots, sBitx Pi local screen, and Tab5 Wi-Fi remote. |
| **Phase 3** | `lvgl-ui/backends/qmx_usb`: QRP Labs QMX/QMX+ USB-A Host (UAC + CDC-ACM + local FFT/DSP) behind `rig_backend_t`, capability-masked controls (`ATT`, `QSK`, `PWR`). | Standalone Tab5 + QMX portable operation. |
