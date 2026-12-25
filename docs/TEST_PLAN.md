# Automated Testing & Regression Verification Plan

> **Rule:** Tier 1 (`tests/c/`) characterization & regression tests **must exist and pass under AddressSanitizer + UndefinedBehaviorSanitizer BEFORE refactoring `src/sbitx.c` or decoupling `src/sbitx_gtk.c`.**

---

## 1. Test Architecture Overview

All test tiers run from a single entry point:

```bash
make test              # Runs test-c + test-integration + test-ui
make test-c            # Hardware-mocked C characterization & unit suite (ASan + UBSan)
make test-integration  # Headless daemon WS protocol, rigctld & PTT watchdog tests
make test-ui           # Web UI E2E browser tests across 1280x720, 800x480, 390x844
```

*(Phase 2 adds `make test-lvgl` for headless SDL2 PNG snapshot layout checks.)*

---

## 2. Hardware & OS Mocking Boundaries (`tests/c/mocks/`)

Based on our audit of `ftx-queue`, compiling and testing core C radio code on x86_64/arm64 Linux hosts (and GitHub Actions runners) without physical RF hardware requires mocking five clean link-time boundaries:

| Boundary | Real Source File(s) | Mock Stub (`tests/c/mocks/`) | What the Mock Records / Simulates |
| :--- | :--- | :--- | :--- |
| **GPIO & Timing (`wiringPi`)** | `wiringPi.h`, `wiringSerial.h` (used in `sbitx.c`, `i2cbb.c`, `si5351v2.c`) | `mock_wiringpi.c` + header shim `mocks/include/wiringPi.h` | Pin direction & HIGH/LOW transitions (`TX_LINE`, `EXT_PTT`, `LPF_A..D`), deterministic mock clock `millis()`/`delay()` (zero real sleep in tests). |
| **Synthesizer & I2C (`si5351`, `i2cbb`)** | `src/si5351v2.c`, `src/i2cbb.c` | `mock_hw_rf.c` | Captures `si5351bx_setfreq(clk, freq)` calls, simulates sBitx V2/DE I2C probe & SWR bridge voltage reads (`0x08`). |
| **Audio Hardware (`ALSA`)** | `src/sbitx_sound.c` | `mock_sound.c` | Records ordered `sound_mixer()` / `sound_usb_*()` calls (enables verifying T/R relay mute sequence!) without opening ALSA devices. |
| **UI State & Console (`sdr_ui.h`)** | `src/sbitx_gtk.c` | `mock_sdr_ui.c` | In-memory key-value field map (`field_str`, `field_set`, `field_int`, `get_field_value`), semantic console ring (`write_console_semantic`, `console_line_by_row`), `tx_on`/`tx_off` counters, `call_wipe`/`enter_qso` hooks. |
| **Logbook / External Broadcasts** | `src/logbook.c`, `src/udp_broadcast.c`, `src/adif_broadcast.c`, `src/hpsdr_p1.c` | `mock_logbook.c` (or temp SQLite DB once GTK UI is split) + `mock_net.c` | Captures `logbook_add()` entries & simulates recent call/grid lookups (`logbook_last_qso`, `logbook_grid_last_qso`) without network/GTK side effects. |

---

## 3. Tier 1 — Hardware-Mocked C Characterization & Regression Suite (`tests/c/`)

**Compiler flags (mandatory):**
`-std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wno-unused-function`

### 3.1 `tests/c/test_sdr_request.c` — Core Radio State & Hardware Sequencing
Links directly against `src/sbitx.c`, `src/fft_filter.c`, `src/vfo.c`, `src/queue.c`, `src/ini.c`, `src/para_eq.c`, `src/cessb.c`, `src/squelch.c`, `src/swr_monitor.c`, `src/panadapter_fft.c` + mocks:
- **Command parsing:** `r1:freq=`, `r1:mode=` (all modes: `USB`, `LSB`, `CW`, `CWR`, `AM`, `FM`, `FT8`, `FT4`, `DIGI`, `2TONE`, `TUNE`), `r1:low=`, `r1:high=`, `r1:gain=`, `r1:volume=`, `r1:agc=` (`OFF`/`SLOW`/`MED`/`FAST`), `tx_power=`, `tx_gain=`, `rx_pitch=`, `sidetone=`, `squelch=`, `ctcss_tx=`, `ctcss_rx=`, `cessb=`, `cessb_clip=`, `cessb_limit=`, `stat:tx=`.
- **Frequency & LPF switching:** Verify `set_lpf_40mhz()` selects the exact relay (`LPF_D`/`C`/`B`/`A`) across 80m–10m boundaries and `radio_tune_to()` applies CW/CWR pitch offsets to Si5351 clk2.
- **Boundary & malformed input safety:** Missing `=`, invalid ranges (`cessb_clip=2.5`), volume=0 vs 100 logarithmic scaling, no buffer overflows under ASan.
- **T/R relay safety ordering (`tx=on` / `tx=off`):** Verify `tr_switch(0)` mutes `Master` & `Capture` *before* lowering `EXT_PTT`/`TX_LINE`, clears `in_tx`, and only restores `Capture` *after* relay drop.

### 3.2 `tests/c/test_ftx_queue.c` — `ftx-queue` Engine & ADIF/Logbook Invariants
Links directly against `src/modem_ft8.c` + real `ft8_lib/libft8.a` + `clu` + mocks:
- **Queue capacity & ordering:** Enqueue multiple callers up to `FTX_QUEUE_CAP` (16), verify priority ordering, `ftx_queue_count()`, `ftx_queue_callsign_at(rank)`, duplicate call merging, and `ftx_queue_remove_at(rank)`.
- **Auto-sequencing & `ftx_cqresp_decide()`:** Verify `FTX_CQRESP_IDLE`, `FTX_CQRESP_BUSY`, `FTX_CQRESP_RESUME_QUEUE` (queue drains before answering new CQs), and `FTX_CQRESP_ANSWER_CANDIDATE`.
- **Queueable CQ (`ftx_request_cq()`):** Immediate TX when idle; enqueues without hijacking when QSO is active; clears cleanly on band/mode switch (`ftx_queue_clear()`).
- **Terminal transitions (`ftx_end_qso()`):** Verify `call_wipe()` + automatic dequeue of next waiting caller on 73 completion or abort.
- **EVEN/ODD slot handling:** Verify `ftx_slot_has_room(slot_relative_ms, is_ft4)` guard margins for both FT8 (15 s) and FT4 (7.5 s), and verify `ftx_tx1st_for_test()` only updates when actually transmitting (not when queuing a waiting caller).
- **ADIF/Logbook writes:** Verify QSO logging triggers `enter_qso()` / `logbook_add()` and produces valid ADIF records (`<CALL:...><GRIDSQUARE:...><MODE:...><RST_SENT:...><RST_RCVD:...><EOR>`).

### 3.3 `tests/c/test_panadapter_fft.c` — Native Panadapter FFT Invariants
Links directly against `src/panadapter_fft.c` + `src/panadapter_view.c` + `src/panadapter_presets.c`:
- **Ring sizing:** `panadapter_fft_ring_size()` clamps to power-of-two `[256K, 1M]`.
- **Tone-injection frequency accuracy:** Push synthetic 96 kHz complex sinusoid at known baseband offset (e.g., `+3500 Hz`, `-7200 Hz`), request frames at full span (`48000 Hz`) and zoomed spans (`10000 Hz`, `5000 Hz`), assert peak bin index maps via `first_hz + i * bin_step_hz` within `<= 1 bin` of injected frequency.
- **Native bin count & passband alignment:** Assert `frame.count`, `frame.fft_bins` (1024..16384), `frame.decimation`, and level invariance across zoom levels (`FFT_LEVEL_REFERENCE_BINS = 2048` scaling).
- **CW dit-capped observation:** Verify `is_cw = 1` caps observation window to one dit duration at given WPM and disables smoothing (`new_frame_weight = 1.0`).
- **History reconstruction:** Push >300K samples, request `panadapter_fft_request_history_batch()`, verify `panadapter_fft_take_history_batch()` returns non-smoothed historical frames matching past injected tones.

### 3.4 `tests/c/test_audio_pipeline.c` — Audio Queue & Loopback Framing
- **`qremote` RX decimation & `remote_audio_output()`:** Verify 1024-sample 96 kHz blocks produce expected decimated sample counts and lossless scaling without queue overflow/underflow.
- **`browser_mic_input()` & `upsample_browser_mic()`:** Verify 8 kHz jitter buffer wrap-around, overflow drop-oldest behavior, silence fill on underrun, timeout expiry (`BROWSER_MIC_TIMEOUT`), and clean resampler output (Phase 1B).

---

## 4. Tier 2 — Daemon Protocol & RF Safety Integration Suite (`tests/integration/`)

Runs against the real compiled `sbitxd --mock-hw --port <ephemeral> --rigctld-port <ephemeral>` binary:

1. **WebSocket JSON Contract Tests:**
   - Auth passkey acceptance/rejection, `session.hello` → `session.welcome` capabilities, full `state.snapshot`.
   - `rig.set` round-trips (`freq_hz`, `mode`, `bw_*`, `vfo_swap`, `split`, `rit`) broadcast `state.patch` to multiple connected clients.
   - `digi.*` round-trips (mock decode injection → `digi.decode` with semantic spans → `digi.click_row` → `digi.queue` updates).
   - `cmd.exec` passthrough and `log.query` / `/api/v1/adif` export.
2. **Binary Spectrum (`0x01`) & Audio (`0x02`/`0x03`) Contract Tests:**
   - Verify binary spectrum header parses cleanly, `count` matches `payload_bytes / 2`, `first_hz` and `bin_step_hz` accurately reflect `pan.configure` changes (proving **no arbitrary fixed-size resampling** on daemon).
   - Verify RX audio frames arrive at expected cadence/codec and TX audio frames are rejected when client does not hold PTT lease.
3. **`rigctld` Parity Tests:**
   - Connect via TCP to `rigctld`, run `f`, `F 14074000`, `m`, `M USB 2700`, `t`, `T 1`, `T 0`, verify state stays synchronized with WebSocket clients.
4. **PTT Dead-Man Watchdog Safety Tests (MANDATORY):**
   - **Heartbeat Timeout:** Acquire PTT with `ttl_ms: 1000`, stop sending heartbeats, assert daemon drops TX and broadcasts `ptt.watchdog_trip` (`reason: "heartbeat_timeout"`) within `1000–1300 ms`.
   - **Active Heartbeat Hold:** Send `ptt.heartbeat` every `300 ms` for `2000 ms`, assert TX stays active throughout, then `ptt.release` cleanly drops TX.
   - **Abrupt Socket Drop / Client Crash:** Acquire PTT, forcibly close/RST the TCP socket without `ptt.release`, assert TX drops immediately (`< 150 ms`) with `reason: "socket_closed"`.
   - **Non-Owner Isolation:** Client B cannot send `ptt.heartbeat` or `BIN_AUDIO_TX` for Client A's lease, and cannot steal TX while Client A holds it.

---

## 5. Tier 3 — Web UI End-to-End Verification (`tests/e2e/`)

Automated Playwright (headless Chromium) suite running `web-ui/` against `sbitxd --mock-hw` across three mandatory viewports:
- **Desktop / Gen 2 / Tab5:** `1280×720`
- **Gen 1 Pi Touchscreen:** `800×480`
- **Mobile Portrait Phone:** `390×844`

Assertions per viewport:
1. **Zero errors:** Zero `console.error`, zero uncaught `pageerror`, zero failed asset requests.
2. **Aesthetic & Top-Bar Compliance:** Verify no `STYLE` button exists in the top bar; verify `L | DASH | R` dock strip, VFO A/B, analog S-meter canvas, `TUNE`, and `TX` controls are visible and non-overlapping.
3. **IDE Docks & Dashboard:** Toggle `L` and `R` docks; move a tab (`MOVE>` / `<MOVE`); close tabs (`X`); close both docks to verify Custom Widget Dashboard appears and card toggles persist; verify vertical stacking at `390×844`.
4. **Tuning & Contextual FOCUS Strip:** Verify FOCUS strip is hidden initially; arm a numeric tile (e.g., `IF` or `DRIVE`), verify FOCUS strip appears (`<<`, `-`, scrub bar, `+`, `>>`, `X`), adjust value, verify daemon state updates, dismiss with `X`. Scroll/drag VFO A and click VFO B to swap.
5. **Panadapter & Waterfall (`PAN`):** Verify live binary spectrum frames render onto canvas, click-to-tune updates frequency, span zoom (`-`/`+`) sends `pan.configure`.
6. **Digital Workflow (`DIGI`):** Edit `CALL`, `GRID`, `SENT`, `RCVD`, `TONE`; click a decoded line; verify `EVEN/ODD`, `AUTO`, queue list, and `LOG` button interactions.
7. **Faceplate Styles (`SET`):** Open `SET`, switch across **Icom TFT**, **Daylight Field**, and **Night Ops**, verify theme attribute/palette updates cleanly without layout regressions.

---

## 6. Tier 4 — LVGL SDL2 Visual Regression (`tests/lvgl/`, Phase 2)

- Compiles `lvgl-ui/` against the headless `desktop_sdl2` backend.
- Renders key screens (`MAIN+PAN`, `DIGI`, `SET` in all 3 faceplate styles, Custom Dashboard) at `800×480`, `1280×720` standard, and `1280×720` Tab5 Hi-DPI to PNG snapshots.
- Verifies zero widget overlaps/clipping and compares against approved golden baselines.

---

## 7. CI Workflow (`.github/workflows/ci.yml`)

Triggered on pushes and pull requests targeting `unified-console`:
1. Checkout with `submodules: recursive` (`ft8_lib`, `clu`).
2. Install build & test dependencies (`libfftw3-dev`, `libsqlite3-dev`, `libpcre2-dev`, `libssl-dev`, `libglib2.0-dev`, Python 3, Node.js + Playwright Chromium).
3. Run `make test-c` (with ASan + UBSan).
4. Build `sbitxd --mock-hw` and run `make test-integration`.
5. Run `make test-ui` and upload Playwright screenshots/traces as artifacts on failure.
