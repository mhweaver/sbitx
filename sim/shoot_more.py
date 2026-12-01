#!/usr/bin/env python3
"""More views of the high-definition panadapter: panned off the dial, zoomed far in, CW.

    sim/shoot_more.py IF_DIR OUT_DIR [view-name ...]

For builds with the high-definition panadapter only (set SBITX_SIM_SRC / SBITX_SIM_OUT /
SBITX_SIM_RUN as for shoot.py --zoom-ui). The app is restarted for every view, so each one
starts from default settings and the default view; anything that differs from the defaults
is in the view's command list and in its name. The view is then panned and zoomed with
simulated mouse input (sim/view.py), the waterfall is left to refill, and the screen is
captured. Output files are as for shoot.py: <view>_full.png and <view>_pan.png, 2x.

IF files needed in IF_DIR:
    a.raw        sim/gen_if.py a.raw --neighbours
    cw.raw       sim/gen_cw_contest.py cw.raw --if-shift 600
    cw_usb.raw   sim/gen_cw_contest.py cw_usb.raw --if-shift 0
"""
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl  # noqa: E402
import shoot  # noqa: E402
import view  # noqa: E402

FT8 = ["mode FT8", "freq 14074000"]
CW = ["mode CW", "freq 14012500", "wpm 28"]      # 28 wpm: a contest operator's keyer speed
USB = ["mode USB", "freq 14012500"]

# name, IF file, commands, (centre Hz from the dial, double-clicks, wheel steps)
VIEWS = [
    # FT8, dial left on 14.074.000 in FT8 mode throughout; only the view moves.
    ("ft8-band_span3.1k", "a.raw", FT8, (1550, 3, 0)),          # the whole FT8 segment
    ("ft8-zoom_span1.6k", "a.raw", FT8, (1000, 4, 0)),
    ("ft8-zoom_span1.25k", "a.raw", FT8, (1150, 4, 1)),
    ("ft8-zoom_span625", "a.raw", FT8, (327, 5, 1)),
    ("ft8-fsk_span313", "a.raw", FT8, (327, 6, 1)),
    ("ft8-fsk_span156", "a.raw", FT8, (291, 7, 1)),
    # the same close-up with settings changed from their defaults (named in the file name)
    ("ft8-fsk_span156_panbins4096", "a.raw", FT8 + ["panbins 4096"], (291, 7, 1)),
    ("ft8-fsk_span156_panbins4096_wfspd120", "a.raw", FT8 + ["panbins 4096", "wfspd 120"], (291, 7, 1)),

    # CW contest, CW mode, dial on 14.012.500 where one strong station sits. In CW mode the
    # station on the dial is drawn at dial + PITCH (600 Hz), where the pitch marker is.
    ("cw-contest_span25k", "cw.raw", CW, (0, 0, 0)),
    ("cw-contest_span6.25k", "cw.raw", CW, (0, 2, 0)),
    ("cw-contest_span3.1k_panned", "cw.raw", CW, (6000, 3, 0)),   # another part of the band
    ("cw-contest_span1.25k", "cw.raw", CW, (600, 4, 1)),
    ("cw-contest_span500", "cw.raw", CW, (600, 5, 2)),
    ("cw-contest_span250", "cw.raw", CW, (600, 6, 2)),
    # what the CW handling does: the same 500 Hz slice with the WPM setting left at its
    # default of 12, with the fastest waterfall, and in USB mode (no CW handling at all).
    ("cw-contest_span500_wpm12", "cw.raw", ["mode CW", "freq 14012500"], (600, 5, 2)),
    ("cw-contest_span500_wfspd150", "cw.raw", CW + ["wfspd 150"], (600, 5, 2)),
    ("cw-contest_span500_usbmode", "cw_usb.raw", USB, (0, 5, 2)),
    ("cw-contest_span500_usbmode_wfspd150", "cw_usb.raw", USB + ["wfspd 150"], (0, 5, 2)),
]

PAN_Y1 = {"FT8": 638, "CW": 634, "USB": 678}     # bottom of the waterfall in each layout


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    if_dir, out_dir, only = sys.argv[1], sys.argv[2], sys.argv[3:]
    os.makedirs(out_dir, exist_ok=True)
    for name, fname, cmds, (centre, clicks, wheel) in VIEWS:
        if only and name not in only:
            continue
        path = os.path.join(if_dir, fname)
        subprocess.run([shoot.RUN_SH, "start", path], check=True)
        time.sleep(2)
        ctl.send(cmds)
        time.sleep(1)
        got_centre, got_span = view.View().go(centre, clicks, wheel)
        time.sleep(22 if "wfspd 150" in cmds else 70)       # one full waterfall of the new view
        mode = cmds[0].split()[1]
        if mode == "FT8":       # late in a slot in which the stations being looked at transmit
            shoot.wait_for_slot(path, shoot.REAL_STRONG, 13.6)
        raw = os.path.join(out_dir, f".{name}.png")
        subprocess.run([shoot.RUN_SH, "shot", raw], check=True)
        up = ["-filter", "point", "-resize", "200%", "-strip"]
        subprocess.run(["convert", raw, *up, os.path.join(out_dir, f"{name}_full.png")], check=True)
        crop = f"{shoot.PAN_X1 - shoot.PAN_X0}x{PAN_Y1[mode] - shoot.PAN_Y0}+{shoot.PAN_X0}+{shoot.PAN_Y0}"
        subprocess.run(["convert", raw, "-crop", crop, "+repage", *up, os.path.join(out_dir, f"{name}_pan.png")],
                       check=True)
        os.remove(raw)
        print(f"{name}: centre {got_centre:+.0f} Hz from the dial, span {got_span:.1f} Hz, "
              f"{time.strftime('%H:%M:%S', time.gmtime())}Z", flush=True)
    subprocess.run([shoot.RUN_SH, "stop"])


if __name__ == "__main__":
    main()
