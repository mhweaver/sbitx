#!/usr/bin/env python3
"""Drive the simulated sBitx through a list of views and screenshot each one.

    sim/shoot.py IF_DIR OUT_DIR [view-name ...]

IF_DIR holds the IF files made by sim/gen_if.py (see FILES below for the exact commands).
For every view this starts the app on that file if it is not already running on it, sends
the settings over the app's own remote-control port, waits for the waterfall to fill with
the new view, waits for the right moment in the 15 s FT8 cycle, and writes

    OUT_DIR/<view>_full.png   the whole 1280x720 screen, pixel-doubled to 2560x1440
    OUT_DIR/<view>_pan.png    the panadapter only (scope, frequency scale, waterfall), 2x

Everything on screen is drawn by the unmodified application; this script only types
commands a user could type and takes screenshots.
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

# name, IF file, commands, slot parity to capture in (None = any), seconds into that slot
VIEWS = [
    # Busy FT8 band exactly as the radio comes up for FT8 on 20 m: dial on 14.074, FT8 mode.
    ("ft8-busy_span25k", "a.raw", ["mode FT8", "freq 14074000", "span 25K"], REAL_STRONG, 13.3),
    ("ft8-busy_span6k", "a.raw", ["mode FT8", "freq 14074000", "span 6K"], REAL_STRONG, 13.3),
    ("ft8-busy_span2.5k", "a.raw", ["mode FT8", "freq 14074000", "span 2.5K"], REAL_STRONG, 13.3),
    # Dial moved up 1.5 kHz so the FT8 segment fills the screen (the stock panadapter is
    # always centred on the dial). USB mode, since the dial is no longer on the FT8 frequency.
    ("ft8-busy_centred_span6k", "d.raw", ["mode USB", "freq 14075500", "span 6K"], REAL_STRONG, 13.3),
    ("ft8-busy_centred_span2.5k", "d.raw", ["mode USB", "freq 14075500", "span 2.5K"], REAL_STRONG, 13.3),
    # Leakage, real: the recording's strongest station, mid-transmission, tall scope.
    ("leakage-real_span6k", "b.raw", ["mode USB", "freq 14076500", "scopesize 150", "span 6K"], REAL_STRONG, 10.0),
    ("leakage-real_span2.5k", "b.raw", ["mode USB", "freq 14076500", "scopesize 150", "span 2.5K"], REAL_STRONG, 10.0),
    # Leakage, with the synthetic 70 dB-over-floor station at 14.076.900, mid-transmission.
    ("leakage-synth_span6k", "c.raw", ["mode USB", "freq 14076500", "scopesize 150", "span 6K"], OTHER, 10.0),
    ("leakage-synth_span2.5k", "c.raw", ["mode USB", "freq 14076500", "scopesize 150", "span 2.5K"], OTHER, 10.0),
]

SLOT = 15.0
FILL_SECONDS = 75          # the stock waterfall keeps about a minute; old rows are not cleared
PAN_X0, PAN_X1, PAN_Y0 = 360, 1278, 98
PAN_Y1 = {"FT8": 638, "USB": 678}      # the waterfall is taller when the FT8 buttons are absent


def file_seconds(path):
    return os.path.getsize(path) / 4 / 96000


def wait_for_slot(path, parity, at):
    """Sleep until the wall clock is `at` seconds into a slot of the wanted parity.
    sim/alsa_stub.c plays the file at (UTC time modulo file length), so the slot the app
    is hearing can be worked out from the clock."""
    length = file_seconds(path)
    while True:
        pos = time.time() % length
        slot, into = int(pos // SLOT), pos % SLOT
        if (parity is None or slot % 2 == parity) and at <= into < at + 0.3:
            return slot
        time.sleep(0.05)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    if_dir, out_dir, only = sys.argv[1], sys.argv[2], sys.argv[3:]
    os.makedirs(out_dir, exist_ok=True)
    running = None
    for name, fname, cmds, parity, at in VIEWS:
        if only and name not in only:
            continue
        path = os.path.join(if_dir, fname)
        if running != fname:
            subprocess.run([RUN_SH, "start", path], check=True)
            running = fname
            time.sleep(2)
        ctl.send(cmds)
        mode = cmds[0].split()[1]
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
        print(f"{name}: slot {slot + 1} of the file, {time.strftime('%H:%M:%S', time.gmtime())}Z", flush=True)
    subprocess.run([RUN_SH, "stop"])


if __name__ == "__main__":
    main()
