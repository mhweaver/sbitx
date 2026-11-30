# sBitx without the radio

Runs the sBitx application on an ordinary x86-64 Linux machine with no Raspberry Pi, no
radio board and no sound card, under a headless X server, with recorded off-air signals
fed in where the receiver's IF would arrive. It exists to take screenshots of the
panadapter when the hardware is not to hand.

Nothing under `src/` is changed. The application is compiled as it stands and only the
libraries that talk to hardware are replaced at build time.

## What is mocked

| Hardware | Real interface | Stand-in | What the app sees |
|---|---|---|---|
| GPIO: PTT, key, encoders, T/R and filter relays | wiringPi | `include/wiringPi.h`, `wiringpi_stub.c` | every input reads HIGH (nothing pressed, not transmitting); outputs are accepted; no interrupts fire |
| Si5351 oscillator, RTC, INA260, power/SWR bridge | bit-banged I2C over GPIO (`src/i2cbb.c`) | `i2c_wrap.c` (`-Wl,--wrap`) | the Si5351 acknowledges every write (its driver retries forever otherwise); nothing else is on the bus |
| WM8731 codec, loopback cards, USB headset | ALSA | `alsa_stub.c`, linked instead of `-lasound` | the codec's capture side delivers the IF file at real-time pace (left = receiver IF, right = silent mic); playback is discarded; no mixer controls; no USB audio |

The oscillator is not simulated: tuning the dial does not move the signals. Each IF file is
built for one dial frequency, and the dial has to be set to it.

## Build and run

```bash
sim/build.sh --deps        # --deps apt-installs the build dependencies (Ubuntu 24.04)
```

```bash
sim/gen_if.py /tmp/a.raw --neighbours
```

```bash
sim/run.sh start /tmp/a.raw
```

```bash
sim/ctl.py "mode FT8" "freq 14074000" "span 6K"
```

```bash
sim/run.sh shot /tmp/shot.png
```

```bash
sim/run.sh stop
```

`sim/shoot.py IF_DIR OUT_DIR` does all of the views in `screenshots/` in one go; the
`gen_if.py` arguments for the four IF files it needs are listed at the top of that script.

To run a different branch with the same stand-ins, check it out somewhere else and point
the scripts at it (the `sim/` directory itself stays on this branch):

```bash
git worktree add --detach /tmp/sbitx-after origin/ftx-queue
```

```bash
export SBITX_SIM_SRC=/tmp/sbitx-after SBITX_SIM_OUT=/tmp/sbitx-after-build SBITX_SIM_RUN=/tmp/sbitx-sim-after
```

```bash
sim/build.sh && sim/shoot.py IF_DIR OUT_DIR --zoom-ui
```

The worktree needs `ft8_lib` and `clu` too (`git submodule update --init` in it, or
symlink this checkout's). `--zoom-ui` is for builds with the high-definition panadapter,
which has no SPAN setting: the script zooms with simulated mouse input instead.

The app runs from a private copy of `data/` and `web/` (in `$SBITX_SIM_RUN`, default
`/tmp/sbitx-sim`), so the checkout's `data/` is never written to. It listens on its usual
ports (8080 web, 8081 remote control, 4532 hamlib).

## Where the signals come from

The IF file is raw mono S32_LE at 96 kHz with the dial frequency at 24 kHz, which is what
the codec's left channel carries on the radio (`src/sbitx_sound.c`, `sound_process()` in
`src/sbitx.c`).

**Real.** The stations in the FT8 segment are off-air: `ft8_lib/test/wav/20m_busy/` holds
38 consecutive 15-second recordings (9.5 minutes) of a busy 20 m FT8 band, received in USB
on a 14.074 MHz dial. The app's own FT8 decoder decodes 20 to 30 of them per slot. The file
is played in step with the UTC clock so the 15-second slots line up with the decoder's.

Because these are a receiver's audio, not an antenna feed, `gen_if.py` first removes that
receiver's fingerprints (`clean_recording`): mains hum below 200 Hz, the roughly 10 dB of
AGC gain pumping from slot to slot, the overload burst as the strong station keys up, and
the click at each file join. No station is added, removed or reshaped. Undoing the AGC puts the
strongest station back at its true height above the noise, which the recording had
flattened.

**Synthetic.**

- Band noise outside the recording's 2.4 kHz passband, at the recording's own noise-floor
  density. The sBitx digitises 48 kHz; the recording covers 3.7 kHz of it.
- With `--neighbours`: seven CW stations below the FT8 segment and JS8-like and FT4-like
  bursts above it, so that a 25 kHz span does not look deserted. Random characters and
  symbols; they are not anyone's traffic.
- With `--strong AUDIO_HZ DB`: one FT8-shaped station (random symbols, steady level) that
  many dB above the per-bin noise floor. Used only for the `leakage-synth` screenshots.
- `gen_cw_contest.py`: a whole CW contest, nothing real in it. Callsigns start with the
  digit 0, a prefix no country has. Used only for the `cw-contest` screenshots.

A live web-SDR capture was the first choice of source and was not used: the session this
was built in could not make the recording.

## Screenshots

Three sets, all from the same four IF files:

- `screenshots/*.png`: **before**, the stock panadapter (`main`, `adabdd7`).
- `screenshots/after/*.png`: **after**, the `ftx-queue` branch (`ada8c74`), which carries
  the high-definition panadapter. Same dial, mode and settings, view centred on the dial,
  and each one taken at the same 15-second slot of the recording as its "before", so the
  newest slot on screen holds the same stations in both. That build zooms in steps of 2x
  and 1.25x from 25 kHz, so 6.25 kHz stands in for the stock 6K; 25 kHz and 2.5 kHz match
  exactly. All its panadapter settings are at their defaults (PANPERF HIGH, 16384 bins).
- `screenshots/compare/*.png`: the two panadapter crops side by side, labelled.

- `screenshots/after/extra/*.png`: more from `ftx-queue` only (`shoot_more.py`), showing
  what the stock panadapter cannot do at all. The view is moved with simulated mouse input
  (`view.py`: double-click, wheel, drag), the dial is not touched.
  - `ft8-band`, `ft8-zoom`, `ft8-fsk`: the dial stays on 14.074.000 in FT8 mode while the
    view is panned over the FT8 segment and zoomed from 3.1 kHz down to 156 Hz.
  - `cw-contest`: a synthetic CW contest (`gen_cw_contest.py`, about 60 run stations in
    25 kHz) in CW mode at 28 WPM, from the full 25 kHz down to 250 Hz.
  - Names ending in a setting (`_panbins4096`, `_wfspd120`, `_wfspd150`, `_wpm12`,
    `_usbmode`) have that one setting changed from its default; everything else is at
    defaults. The `_usbmode` pair shows the same CW stations without the CW handling.

Each view comes twice: `_full` is the whole 1280x720 screen and `_pan` is the panadapter
alone. Both are pixel-doubled (nearest neighbour), so `_full` is 2560x1440. The
application drew everything in them; the stand-ins only supplied input.

| View | Dial, mode | Settings changed from default | Signals |
|---|---|---|---|
| `ft8-busy_span25k` | 14.074.000, FT8 | none (25K is the default span) | real FT8 in 14.0743-14.0767; everything else on screen is a synthetic neighbour |
| `ft8-busy_span6k`, `_span2.5k` | 14.074.000, FT8 | span | real FT8 only |
| `ft8-busy_centred_span6k`, `_span2.5k` | 14.075.500, USB | span | real FT8 only |
| `leakage-real_span6k`, `_span2.5k` | 14.076.500, USB | span, SCOPESIZE 150 | real FT8; at 6K the two stations near 14.079 are synthetic neighbours |
| `leakage-synth_span6k`, `_span2.5k` | 14.076.500, USB | span, SCOPESIZE 150 | real FT8 plus the synthetic station at 14.076.90, 70 dB over the floor; at 6K also the neighbours near 14.079 |

The left-hand list in the FT8-mode views is the app's own decoder working on the fed
signal, so the callsigns are those of the stations in the recording. `contact-sheet.jpg`
shows all nine views at a glance.

Level calibration: the stock display plots `20*log10|bin| + 30` and the default waterfall
runs black, blue, green, red over 0, 11, 22, 33 on that scale. The noise floor is set to
average about 3, so it is mostly black with blue speckle. A station then turns red at
about 30 dB over the floor in one 46.875 Hz bin.

## Things to know

- CW mode. The sBitx lowers its first oscillator by the CW pitch in CW mode
  (`radio_tune_to()`), so a station exactly on the dial frequency arrives 600 Hz above the
  IF centre, is heard at 600 Hz (measured from the simulated speaker output, see
  `SBITX_SIM_SPEAKER` in `alsa_stub.c`) and is drawn at dial + 600 Hz, under the pitch
  marker. The simulator has no oscillator, so a CW-mode IF file has to carry that shift
  (`gen_cw_contest.py --if-shift`).

- The display FFT in this code is already Hann-windowed (`rx_linear()` in `src/sbitx.c`
  multiplies by `spectrum_window` before `plan_spectrum`). The skirts in the leakage
  screenshots are therefore what a Hann window and 46.875 Hz bins leave, not the result of
  a missing window.
- `run.sh` deletes `user_settings.ini` before every start. Loading it overruns a
  100-byte buffer in `set_field()` (`src/sbitx_gtk.c`: `char b[100]` receives the ~290
  character CTCSS tone list). The Pi build survives this; a build with Ubuntu's default
  hardening aborts.
- There is no window manager under Xvfb, so `run.sh` stretches the main window over the
  screen itself. `display_settings.ini` is left at `ui_scale` 1.0.
- Changing the span does not clear the stock waterfall: rows drawn at the old span stay
  until they scroll off, about a minute. `shoot.py` waits for that.
