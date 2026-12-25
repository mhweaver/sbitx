# Unified Console Control & Transport Protocol (`v1`)

This specification defines the wire protocol between the headless radio daemon (`daemon/`) and all UI clients (`web-ui/`, `lvgl-ui/`), plus legacy CAT/TCI compatibility bridges.

---

## 1. Endpoints & Transport

| Service | Default Port / Path | Transport | Purpose |
| :--- | :--- | :--- | :--- |
| Static Web UI & REST | `:8080` (`/`, `/api/v1/health`, `/api/v1/adif`) | HTTP (optional HTTPS) | Serves standalone `web-ui/` assets and ADIF downloads |
| Unified Console API | `:8080/ws/v1` | WebSocket (Text JSON + Binary) | Control, state sync, meters, `ftx-queue`, native FFT, RX/TX audio |
| Hamlib CAT | `:4532` | TCP line protocol | `rigctld`-compatible CAT (`f`/`F`, `m`/`M`, `t`/`T`, `v`/`V`, `s`) |
| TCI Bridge *(optional)* | `:50001` | WebSocket text | Optional TCI v1.x bridge for third-party loggers/CW/digi apps |

- **Text WebSocket frames:** UTF-8 JSON objects with a common envelope.
- **Binary WebSocket frames:** Compact little-endian frames prefixed with a 1-byte `frame_type` tag (`0x01`–`0x04`).
- **Backpressure:** Spectrum (`0x01`) and RX audio (`0x02`) frames are real-time; if a client socket's send buffer exceeds its high-water mark, the daemon drops the oldest pending spectrum frame rather than stalling the audio or control path.

---

## 2. JSON Envelope & Session Lifecycle

Every JSON message uses:

```json
{
  "v": 1,
  "type": "<domain.action>",
  "id": "optional-req-id",
  "ts_ms": 1735000000123,
  "payload": {}
}
```

### 2.1 Handshake (`session.hello` → `session.welcome`)

Client sends immediately after WebSocket open:

```json
{
  "v": 1,
  "type": "session.hello",
  "id": "1",
  "payload": {
    "client": "web-ui",
    "client_version": "0.1.0",
    "passkey": "123",
    "subscriptions": ["state", "meter", "console", "digi", "spectrum", "audio_rx"]
  }
}
```

*Note:* Loopback (`127.0.0.1` / `::1`) connections bypass passkey checks when configured; remote LAN clients validate against the configured passkey (`#passkey`).

Daemon replies with `session.welcome`, followed immediately by a full `state.snapshot` and `digi.queue`:

```json
{
  "v": 1,
  "type": "session.welcome",
  "id": "1",
  "payload": {
    "session_id": "s-4a91f0",
    "rig_id": "sbitx",
    "rig_version": "sbitx v5.401",
    "protocol_version": 1,
    "watchdog_default_ms": 5000,
    "watchdog_min_ms": 1000,
    "watchdog_max_ms": 15000,
    "capabilities": {
      "rx_panadapter": true,
      "tx_panadapter": true,
      "panadapter_history": true,
      "audio_rx": true,
      "audio_tx": true,
      "ftx_queue": true,
      "rigctld": true,
      "tci": false,
      "controls": [
        "BAND", "MODE", "STEP", "BW", "AF", "AGC", "RIT", "SPLIT",
        "NR", "NB", "NOTCH", "WPM", "PITCH", "A/B",
        "IF", "DRIVE", "MIC", "COMP", "CESSB", "SQUELCH", "TUNE"
      ]
    }
  }
}
```

*Capability Masking:* When `lvgl-ui` talks to a QMX backend (Phase 3), `capabilities.controls` advertises `ATT`, `QSK`, `PWR` instead of sBitx-specific `IF`, `DRIVE`, `MIC`, `COMP`, and the UI hides unsupported softkeys automatically.

---

## 3. Mandatory PTT Dead-Man Watchdog Protocol

Remote TX is **lease-based** and enforced strictly on the daemon using `CLOCK_MONOTONIC`.

### 3.1 Acquire TX (`ptt.acquire`)
```json
{
  "v": 1,
  "type": "ptt.acquire",
  "id": "tx-1",
  "payload": {
    "mode": "tx",
    "ttl_ms": 5000
  }
}
```
- `mode`: `"tx"` (normal TX) or `"tune"` (carrier tune).
- `ttl_ms`: Optional requested lease timeout, clamped by daemon to `[watchdog_min_ms, watchdog_max_ms]` (default `5000 ms`).
- Daemon replies `ptt.granted` (with `lease_id`, `ttl_ms`, `heartbeat_interval_ms`) or `error` (`code: "PTT_BUSY"` if another session or hardware PTT already owns TX).

### 3.2 Heartbeat (`ptt.heartbeat`)
Client MUST send every `<= ttl_ms / 3` (recommended `1000 ms`) while transmitting:
```json
{
  "v": 1,
  "type": "ptt.heartbeat",
  "payload": {
    "lease_id": "lease-7",
    "seq": 42
  }
}
```
Daemon resets its monotonic expiry deadline only if `session_id` matches the active lease owner and `lease_id` matches.

### 3.3 Release TX (`ptt.release`)
```json
{
  "v": 1,
  "type": "ptt.release",
  "id": "tx-2",
  "payload": { "lease_id": "lease-7" }
}
```

### 3.4 Watchdog Trip Event (`ptt.watchdog_trip` — Server Broadcast)
Emitted immediately whenever TX is forcibly dropped due to timeout, socket drop, or SWR protection:
```json
{
  "v": 1,
  "type": "ptt.watchdog_trip",
  "payload": {
    "reason": "heartbeat_timeout",
    "elapsed_ms": 5012,
    "ttl_ms": 5000,
    "previous_owner": "s-4a91f0"
  }
}
```
`reason` values: `"heartbeat_timeout"`, `"socket_closed"`, `"vswr_trip"`, `"daemon_shutdown"`.

---

## 4. Radio Control, State Sync & Meters

### 4.1 `state.snapshot` & `state.patch` (Server → Client)
`state.snapshot` sends the full state object on login; `state.patch` sends only changed keys:

```json
{
  "v": 1,
  "type": "state.snapshot",
  "payload": {
    "vfo_active": "A",
    "vfo_a_hz": 14074000,
    "vfo_b_hz": 7074000,
    "vfo_a_mode": "FT8",
    "vfo_b_mode": "LSB",
    "freq_hz": 14074000,
    "mode": "FT8",
    "band": "20M",
    "step_hz": 100,
    "bw_low_hz": 200,
    "bw_high_hz": 3000,
    "af_gain": 60,
    "if_gain": 60,
    "agc": "SLOW",
    "drive": 40,
    "mic_gain": 30,
    "comp": 0,
    "cessb": false,
    "rit_on": false,
    "rit_hz": 0,
    "split": false,
    "nr": false,
    "nb": false,
    "notch_on": false,
    "notch_hz": 1000,
    "squelch": 0,
    "wpm": 18,
    "pitch_hz": 700,
    "tx_pitch_hz": 1500,
    "rx_pitch_hz": 1500,
    "tx": false,
    "tx_source": "none",
    "tune": false,
    "vswr_tripped": false,
    "mycall": "N0CALL",
    "mygrid": "DN70",
    "pota_ref": "",
    "watchdog_ms": 5000,
    "utc": "2026-12-25T04:55:00Z"
  }
}
```

### 4.2 `rig.set` (Client → Server)
Updates one or more typed fields. Daemon validates/clamps, forwards to `sdr_request()` / radio state engine, and broadcasts `state.patch`:

```json
{
  "v": 1,
  "type": "rig.set",
  "id": "r-10",
  "payload": {
    "freq_hz": 14200000,
    "mode": "USB",
    "bw_low_hz": 200,
    "bw_high_hz": 2800
  }
}
```
Special atomic actions:
- `{"vfo_swap": true}` — swaps VFO A and VFO B (frequency + mode)
- `{"vfo_copy": "A>B"}` — copies VFO A to VFO B
- `{"band": "40M"}` — switches band stack

### 4.3 `meter.update` (Server → Client, ~10–20 Hz)
```json
{
  "v": 1,
  "type": "meter.update",
  "payload": {
    "s_units": 7,
    "s_over_db": 0,
    "s_dbm": -85.0,
    "fwd_watts": 0.0,
    "vswr": 1.0,
    "alc": 1.0,
    "volts": 13.4,
    "amps": 0.82,
    "zerobeat_hz": 0,
    "voip_dbfs": -60.0
  }
}
```

### 4.4 `cmd.exec` & `cmd.output` (Legacy `\command` Console)
Client sends raw sBitx command string (`\freq 7074`, `\call ...`, `\status`, etc.); daemon runs `cmd_exec()` and streams console lines back.

---

## 5. Panadapter Configuration & Native Binary Spectrum (`0x01`)

### 5.1 `pan.configure` (Client → Server)
Configures this client's view against `panadapter_fft` **without** daemon-side arbitrary resampling:

```json
{
  "v": 1,
  "type": "pan.configure",
  "id": "p-1",
  "payload": {
    "enabled": true,
    "display_span_hz": 25000,
    "center_hz": 0,
    "display_width_px": 1024,
    "max_bins": 0,
    "refresh_ms": 50
  }
}
```
- `max_bins: 0` uses native `PANADAPTER_FFT_MAX_BINS` (16384).
- `display_span_hz`: Full span (`48000` Hz) down to zoomed span (e.g. `5000` Hz).

### 5.2 Binary Spectrum Frame (`0x01`, Server → Client)
Exact lossless representation of `struct panadapter_fft_frame` (all multi-byte fields **little-endian**):

| Offset | Size | Type | Field | Description |
| ---: | ---: | :--- | :--- | :--- |
| 0 | 1 | `uint8` | `frame_type` | `0x01` (`BIN_SPECTRUM_FRAME`) |
| 1 | 1 | `uint8` | `flags` | Bit 0: `is_tx`, Bit 1: `is_cw`, Bit 2: `is_history_row` |
| 2 | 2 | `uint16` | `count` | Number of native bins (`1..2048`) |
| 4 | 2 | `uint16` | `fft_bins` | Underlying FFT size (`1024..16384`) |
| 6 | 2 | `uint16` | `decimation` | Decimation factor used by `panadapter_fft` |
| 8 | 8 | `float64` | `first_hz` | Baseband offset (Hz) of `bins[0]` (`frame.first_hz`) |
| 16 | 8 | `float64` | `bin_step_hz` | Signed Hz step between consecutive bins (`frame.bin_step_hz`) |
| 24 | 8 | `uint64` | `vfo_hz` | Active tuned RF frequency (Hz) when frame was captured |
| 32 | 8 | `uint64` | `sample_end` | Monotonic I/Q sample counter (`frame.sample_end`) |
| 40 | 8 | `uint64` | `sample_end_ms` | Monotonic capture timestamp ms (`frame.sample_end_ms`) |
| 48 | `2 * count` | `int16[]` | `bins` | Native bin power in **tenths of dB** (`frame.bins[i] * 10`, e.g. `-1100` = `-110.0 dB`) |

- **Invariant:** `bins[i]` corresponds to RF frequency `vfo_hz + first_hz + i * bin_step_hz` (accounting for sideband polarity), preserving exact `panadapter_fft` output end-to-end.

---

## 6. Binary RX/TX Audio Frames (`0x02`, `0x03`)

Unlike panadapter FFT bins, remote audio frames are intentionally resampled/framed on the daemon for low latency and portability.

| Offset | Size | Type | Field | Description |
| ---: | ---: | :--- | :--- | :--- |
| 0 | 1 | `uint8` | `frame_type` | `0x02` (`BIN_AUDIO_RX` daemon→client) or `0x03` (`BIN_AUDIO_TX` client→daemon) |
| 1 | 1 | `uint8` | `codec` | `0x01` = PCM16 LE mono, `0x02` = Opus mono |
| 2 | 2 | `uint16` | `sample_rate_hz` | `16000` (default PCM16) or `48000` (Opus) |
| 4 | 4 | `uint32` | `seq` | Monotonic sequence number for jitter/loss tracking |
| 8 | 4 | `uint32` | `timestamp_ms` | Sender monotonic ms |
| 12 | 2 | `uint16` | `frame_samples` | Samples per channel in this frame (e.g., `320` = 20 ms @ 16 kHz) |
| 14 | 2 | `uint16` | `payload_bytes` | Byte length of audio payload following header |
| 16 | `payload_bytes` | `uint8[]` | `payload` | PCM16 LE samples or single Opus packet |

- Daemon rejects `0x03` (`BIN_AUDIO_TX`) frames unless the sending session holds the active `ptt` lease.

---

## 7. Digital Modes & `ftx-queue` Messages (`digi.*`)

Directly maps to `src/modem_ft8.h`, `src/sdr_ui.h` (`text_span_semantic`), and `src/ftx_rules.h`.

### 7.1 Semantic Decode Line (`digi.decode`, Server → Client)
```json
{
  "v": 1,
  "type": "digi.decode",
  "payload": {
    "row": 1482,
    "mode": "FT8",
    "slot": "EVEN",
    "text": "045500  -08  0.2 1420 ~  CQ K7IHZ DN06",
    "spans": [
      {"col": 0, "len": 6, "sem": "TIME"},
      {"col": 8, "len": 3, "sem": "SNR"},
      {"col": 17, "len": 4, "sem": "FREQ"},
      {"col": 28, "len": 5, "sem": "CALLER"},
      {"col": 34, "len": 4, "sem": "GRID"}
    ]
  }
}
```

### 7.2 Queue & Active QSO State (`digi.queue`, Server → Client)
```json
{
  "v": 1,
  "type": "digi.queue",
  "payload": {
    "auto_mode": "CQRESP",
    "even_odd": "EVEN",
    "tx_active": false,
    "tx_text": "W1AW N0CALL DN70",
    "selected": {
      "call": "W1AW",
      "grid": "FN31",
      "sent": "-07",
      "rcvd": "-11",
      "tone_hz": 1420
    },
    "queue": [
      {"rank": 0, "call": "K7IHZ", "grid": "DN06"},
      {"rank": 1, "call": "CQ"}
    ]
  }
}
```

### 7.3 Digital Actions (Client → Server)
- `digi.click_row`: `{"row": 1482}` → calls `ftx_call_or_continue()` on that exact semantic row.
- `digi.select_update`: updates editable fields `{"call", "grid", "sent", "rcvd", "tone_hz"}`.
- `digi.request_cq`: `{"text": "CQ POTA N0CALL DN70"}` → calls `ftx_request_cq()`.
- `digi.send_free_text`: `{"text": "TNX 73", "tone_hz": 1420}` → queues/transmits free text.
- `digi.queue_remove`: `{"rank": 0}` → calls `ftx_queue_remove_at(rank)`.
- `digi.queue_clear`: `{}` → calls `ftx_queue_clear()`.
- `digi.end_qso`: `{}` → calls `ftx_end_qso()`.
- `digi.log_qso`: `{}` → calls `enter_qso()`.

---

## 8. Logbook Messages (`log.*`)

- `log.query`: `{"search": "", "from_id": 0, "limit": 50}` → `log.results` with QSO rows (`id`, `date`, `time`, `freq_khz`, `mode`, `call`, `rst_sent`, `exch_sent`, `rst_rcvd`, `exch_rcvd`, `tx_power`, `vswr`, `comments`).
- `log.add`: saves current or explicit QSO fields to SQLite (`logbook_add`).
- `GET /api/v1/adif?start=YYYY-MM-DD&end=YYYY-MM-DD`: exports ADIF using `export_adif()`.

---

## 9. Error Format

```json
{
  "v": 1,
  "type": "error",
  "id": "tx-1",
  "payload": {
    "code": "PTT_BUSY",
    "message": "TX is currently owned by hardware PTT"
  }
}
```
Standard error codes: `AUTH_FAILED`, `INVALID_JSON`, `INVALID_PARAM`, `PTT_BUSY`, `PTT_NOT_OWNER`, `UNSUPPORTED_CAPABILITY`, `INTERNAL_ERROR`.
