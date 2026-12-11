# sBitx without the radio

Builds and runs the sBitx application on an ordinary x86-64 Linux machine with no
Raspberry Pi, no radio board and no sound card, under a headless X server. It is used here
to test EchoLink mode (`echolink/README.md`).

The application sources are compiled as they stand. Only the libraries that talk to
hardware are replaced at build time.

## What is mocked

| Hardware | Real interface | Stand-in | What the app sees |
|---|---|---|---|
| GPIO: PTT, key, encoders, T/R and filter relays | wiringPi | `include/wiringPi.h`, `wiringpi_stub.c` | inputs read HIGH (nothing pressed), except the PTT when a test presses it; outputs are accepted; no interrupts fire |
| Si5351 oscillator, RTC, INA260, power/SWR bridge | bit-banged I2C over GPIO (`src/i2cbb.c`) | `i2c_wrap.c` (`-Wl,--wrap`) | the Si5351 acknowledges every write; nothing else is on the bus |
| WM8731 codec, loopback cards, USB headset | ALSA | `alsa_stub.c`, linked instead of `-lasound` | capture at real-time pace from files or silence; playback discarded or written to files; no mixer controls; no USB audio |

The oscillator is not simulated: tuning the dial does not move anything.

## EchoLink-mode test

```bash
sim/build.sh --deps        # --deps apt-installs the build dependencies (Ubuntu 24.04)
```

```bash
sim/test_echolink.py
```

The test needs `numpy`. It starts the app three times (a few minutes in all) and
exits 0 only if every check passes:

1. **RF safety.** With `--echolink`: 20 short PTT presses, one long one, hamlib PTT and
   the TUNE button. The T/R line and the external PTT must never be written HIGH, and the
   codec channel that feeds the transmitter must stay at zero for the whole run. A control
   run without `--echolink` must write the T/R line HIGH, which shows the test would
   notice.
2. **Receive.** A 1 kHz tone on the "app to sbitx" loopback comes out of the speaker at
   1 kHz, and the "sbitx to app" loopback carries only zeros.
3. **Transmit.** With the PTT down, a 700 Hz tone on the mic comes out of the "sbitx to
   app" loopback, and the speaker is silent. A 10 ms PTT glitch is ignored.
4. **Sideband.** Switching the receiver to LSB drops the tone by more than 50 dB.
5. **SvxLink squelch PTY.** With `SBITX_EL_SQL_PTY` set, sbitx writes `O` for each press
   and `Z` for each release, repeats the state as a heartbeat, and carries on after the
   PTY has been replaced (SvxLink restarted).

## Test hooks

Environment variables read by the stand-ins:

| Variable | Read by | Meaning |
|---|---|---|
| `SBITX_SIM_GPIO` | `wiringpi_stub.c` | a directory. The PTT reads pressed while the file `ptt` exists in it. Every write to the T/R line (pin 4) and external PTT (pin 26) is appended to `tx_line.log` as `<ms> <pin> <value>`. |
| `SBITX_SIM_IF` | `alsa_stub.c` | receiver IF: raw mono S32_LE, 96 kHz, dial frequency at 24 kHz, looped (codec capture, left) |
| `SBITX_SIM_MIC` | `alsa_stub.c` | microphone: raw mono S32_LE, 96 kHz, looped (codec capture, right) |
| `SBITX_SIM_LOOP_IN` | `alsa_stub.c` | what another program plays to sbitx: raw mono S32_LE, 48 kHz, looped |
| `SBITX_SIM_LOOP_OUT` | `alsa_stub.c` | file that receives what sbitx plays to other programs (S32_LE stereo, 48 kHz) |
| `SBITX_SIM_SPEAKER` | `alsa_stub.c` | file that receives the codec playback (S32_LE stereo, 96 kHz): left is the speaker, right is the transmitter feed |
| `SBITX_SIM_ARGS` | `run.sh` | command-line options for sbitx, for example `--echolink` |

## Running by hand

```bash
SBITX_SIM_ARGS=--echolink sim/run.sh start ""
```

```bash
sim/ctl.py "freq 12250000"
```

```bash
sim/run.sh shot /tmp/shot.png
```

```bash
sim/run.sh stop
```

The argument after `start` is the IF file (empty for none). The app runs from a private
copy of `data/` and `web/` in `$SBITX_SIM_RUN` (default `/tmp/sbitx-sim`), so the
checkout's `data/` is never written to. It listens on its usual ports (8080 web, 8081
remote control, 4532 hamlib).

## Things to know

- `run.sh` deletes `user_settings.ini` before every start. Loading it overruns a
  100-byte buffer in `set_field()` (`src/sbitx_gtk.c`: `char b[100]` receives the ~290
  character CTCSS tone list). The Pi build survives this; a build with Ubuntu's default
  hardening aborts.
- There is no window manager under Xvfb, so `run.sh` stretches the main window over the
  screen itself.
- The stand-ins and the scripts that generate off-air IF files and panadapter screenshots
  come from the branch `claude/wonderful-heisenberg-yjihaa`; only the parts needed for
  this test are here.
