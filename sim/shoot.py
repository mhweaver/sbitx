#!/usr/bin/env python3
"""Drive the simulated sBitx through a list of views and screenshot each one.

    sim/shoot.py IF_DIR OUT_DIR [--zoom-ui] [view-name ...]

IF_DIR holds the IF files made by sim/gen_if.py (see FILES below for the exact commands).
For every view this starts the app on that file if it is not already running on it, sends
the settings over the app's own remote-control port, waits for the waterfall to fill with
the new view, waits for the right moment in the 15 s FT8 cycle, and writes

    OUT_DIR/<view>_full.png   the whole 1280x720 screen, pixel-doubled to 2560x1440
    OUT_DIR/<view>_pan.png    the panadapter only (scope, frequency scale, waterfall), 2x

Two kinds of build are handled:

  default      the stock panadapter, which has a SPAN setting (25K/10K/8K/6K/2.5K)
  --zoom-ui    builds with the high-definition panadapter, which has no SPAN setting:
               the view is zoomed with the mouse. Each double-click on the waterfall
               doubles the zoom and each wheel step multiplies it by 1.25, so from the
               25 kHz full view two double-clicks give 6.25 kHz (the nearest to the stock
               6K) and three plus one wheel step give exactly 2.5 kHz. Each view is taken
               at the same 15 s slot of the IF file as the stock screenshot in
               screenshots/ (STOCK_SLOT below), so the newest slot on screen holds the
               same stations in both.

Select the build with SBITX_SIM_SRC / SBITX_SIM_OUT / SBITX_SIM_RUN (see build.sh, run.sh).
Everything on screen is drawn by the unmodified application; this script only sends
commands and mouse input a user could, and takes screenshots.
"""
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl  # noqa: E402

SIM = os.path.dirname(os.path.abspath(__file__))
RUN_SH = os.path.join(SIM, "run.sh")

# IF files and the gen_if.py arguments that make them (all add --neighbours)
FILES = {
    "a.raw": "",                                        # dial 14.074.000
    "d.raw": "--dial-offset 1500",                      # dial 14.075.500
    "b.raw": "--dial-offset 2500",                      # dial 14.076.500
    "c.raw": "--dial-offset 2500 --strong 2900 70",     # same + synthetic booming station
}

# In the recordings the strongest real station (near 2047 Hz of audio) transmits in the
# 2nd, 4th, ... file, i.e. odd 0-based slot numbers. The synthetic one uses the others.
REAL_STRONG, OTHER = 1, 0

# name, IF file, commands, span, slot parity to capture in, seconds into that slot
VIEWS = [
    # Busy FT8 band exactly as the radio comes up for FT8 on 20 m: dial on 14.074, FT8 mode.
    ("ft8-busy", "a.raw", ["mode FT8", "freq 14074000"], "25K", REAL_STRONG, 13.3),
    ("ft8-busy", "a.raw", ["mode FT8", "freq 14074000"], "6K", REAL_STRONG, 13.3),
    ("ft8-busy", "a.raw", ["mode FT8", "freq 14074000"], "2.5K", REAL_STRONG, 13.3),
    # Dial moved up 1.5 kHz so the FT8 segment fills the screen (the stock panadapter is
    # always centred on the dial). USB mode, since the dial is no longer on the FT8 frequency.
    ("ft8-busy_centred", "d.raw", ["mode USB", "freq 14075500"], "6K", REAL_STRONG, 13.3),
    ("ft8-busy_centred", "d.raw", ["mode USB", "freq 14075500"], "2.5K", REAL_STRONG, 13.3),
    # Leakage, real: the recording's strongest station, mid-transmission, tall scope.
    ("leakage-real", "b.raw", ["mode USB", "freq 14076500", "scopesize 150"], "6K", REAL_STRONG, 10.0),
    ("leakage-real", "b.raw", ["mode USB", "freq 14076500", "scopesize 150"], "2.5K", REAL_STRONG, 10.0),
    # Leakage, with the synthetic 70 dB-over-floor station at 14.076.900, mid-transmission.
    ("leakage-synth", "c.raw", ["mode USB", "freq 14076500", "scopesize 150"], "6K", OTHER, 10.0),
    ("leakage-synth", "c.raw", ["mode USB", "freq 14076500", "scopesize 150"], "2.5K", OTHER, 10.0),
]

# --zoom-ui: (double-clicks, wheel steps) from the full 25 kHz view, and the span that gives
ZOOM = {"25K": (0, 0, "25k"), "6K": (2, 0, "6.25k"), "2.5K": (3, 1, "2.5k")}
# 0-based slot of the IF file at which each stock screenshot in screenshots/ was taken
STOCK_SLOT = {
    "ft8-busy_span25k": 27, "ft8-busy_span6k": 33, "ft8-busy_span2.5k": 1,
    "ft8-busy_centred_span6k": 7, "ft8-busy_centred_span2.5k": 13,
    "leakage-real_span6k": 19, "leakage-real_span2.5k": 25,
    "leakage-synth_span6k": 0, "leakage-synth_span2.5k": 6,
}

SLOT = 15.0
FILL_SECONDS = 75          # the waterfall keeps about a minute; old rows are not cleared
ZOOM_FILL_SECONDS = {50: 66, 150: 60}   # --zoom-ui, by scope size: just enough to refill
WATERFALL_XY = (818, 420)  # middle of the waterfall = the dial frequency, clear of its buttons
PAN_X0, PAN_X1, PAN_Y0 = 360, 1278, 98
PAN_Y1 = {"FT8": 638, "USB": 678}      # the waterfall is taller when the FT8 buttons are absent


def file_seconds(path):
    return os.path.getsize(path) / 4 / 96000


def wait_for_slot(path, parity, at, slot_wanted=None):
    """Sleep until the wall clock is `at` seconds into a slot of the wanted parity (or into
    one particular slot). sim/alsa_stub.c plays the file at (UTC time modulo file length),
    so the slot the app is hearing can be worked out from the clock."""
    length = file_seconds(path)
    while True:
        pos = time.time() % length
        slot, into = int(pos // SLOT), pos % SLOT
        ok = slot == slot_wanted if slot_wanted is not None else (parity is None or slot % 2 == parity)
        if ok and at <= into < at + 0.3:
            return slot
        time.sleep(0.05)


def mouse(*args):
    subprocess.run(["xdotool", *[str(a) for a in args]], check=True)


def zoom_with_mouse(double_clicks, wheel_steps):
    x, y = WATERFALL_XY
    for _ in range(double_clicks):
        mouse("mousemove", x, y, "click", "--repeat", 2, "--delay", 80, 1)
        time.sleep(1.2)
    for _ in range(wheel_steps):
        mouse("mousemove", x, y, "click", 4)
        time.sleep(0.5)
    mouse("mousemove", 660, 60)       # park the pointer on empty screen


def main():
    args = sys.argv[1:]
    zoom_ui = "--zoom-ui" in args
    args = [a for a in args if a != "--zoom-ui"]
    if len(args) < 2:
        sys.exit(__doc__)
    if_dir, out_dir, only = args[0], args[1], args[2:]
    os.makedirs(out_dir, exist_ok=True)
    running = zoomed = None
    for base, fname, cmds, span, parity, at in VIEWS:
        stock_name = f"{base}_span{span.lower()}"
        name = f"{base}_span{ZOOM[span][2]}" if zoom_ui else stock_name
        if only and name not in only and stock_name not in only:
            continue
        path = os.path.join(if_dir, fname)
        clicks, wheel, _ = ZOOM[span]
        # the zoom UI only zooms in from here, so start afresh if this view is wider
        if running != fname or (zoom_ui and zoomed is not None and (clicks, wheel) < zoomed):
            subprocess.run([RUN_SH, "start", path], check=True)
            running, zoomed = fname, (0, 0)
            time.sleep(2)
        mode = cmds[0].split()[1]
        scope = 150 if "scopesize 150" in cmds else 50
        if zoom_ui:
            ctl.send(cmds)
            zoom_with_mouse(clicks - zoomed[0], wheel - zoomed[1])
            zoomed = (clicks, wheel)
            time.sleep(ZOOM_FILL_SECONDS[scope])
            slot = wait_for_slot(path, None, at, STOCK_SLOT[stock_name])
        else:
            ctl.send(cmds + [f"span {span}"])
            time.sleep(FILL_SECONDS)
            slot = wait_for_slot(path, parity, at)
        raw = os.path.join(out_dir, f".{name}.png")
        subprocess.run([RUN_SH, "shot", raw], check=True)
        full = os.path.join(out_dir, f"{name}_full.png")
        pan = os.path.join(out_dir, f"{name}_pan.png")
        up = ["-filter", "point", "-resize", "200%", "-strip"]
        subprocess.run(["convert", raw, *up, full], check=True)
        crop = f"{PAN_X1 - PAN_X0}x{PAN_Y1[mode] - PAN_Y0}+{PAN_X0}+{PAN_Y0}"
        subprocess.run(["convert", raw, "-crop", crop, "+repage", *up, pan], check=True)
        os.remove(raw)
        print(f"{name}: slot {slot} (0-based) of the file, {time.strftime('%H:%M:%S', time.gmtime())}Z", flush=True)
    subprocess.run([RUN_SH, "stop"])


if __name__ == "__main__":
    main()
