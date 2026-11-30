#!/usr/bin/env python3
"""Build a receiver-IF file of a CW contest for sim/alsa_stub.c. Entirely synthetic.

    sim/gen_cw_contest.py OUT.raw [--dial HZ] [--if-shift HZ] [--seconds N] [--seed N]

Output format is the same as gen_if.py's: raw mono S32_LE at 96 kHz, the receiver IF.

What is simulated: the bottom of 20 m during a contest, from the band edge at 14.000 MHz
upwards. About 2.4 "run" stations per kHz each hold a frequency and work a stream of
callers:

    runner   TEST 0K4RTT 0K4RTT           (CQ; often goes unanswered, then repeats)
    caller   0A7ZX                         (a different station, a little off frequency)
    runner   0A7ZX 5NN 123
    caller   TU 5NN 045
    runner   TU 0K4RTT

Every station has its own speed (about 22-40 wpm), strength (a few dB to 60+ dB over the
noise floor), slow fading, and keying edge (most 4-6 ms; about one in eight is hard-keyed
at 1-1.5 ms and clicks). Callers land within some tens of Hz of the runner. Callsigns
start with the digit 0, a prefix no country has, so none of them is anybody's.

--dial      the sBitx dial frequency this file is for (default 14 012 500 Hz). One strong,
            clean runner sits exactly on it, so the app's CW decoder has something to copy.
--if-shift  where the dial frequency sits relative to 24 kHz in the IF. In CW mode the
            sBitx lowers its first oscillator by the CW pitch (radio_tune_to() in
            src/sbitx.c), which puts a station on the dial frequency at 24 kHz + pitch;
            the simulator has no oscillator, so the file carries that shift: use the PITCH
            setting (600 by default) for CW-mode screenshots and 0 for USB-mode ones.
"""
import argparse

import numpy as np
from scipy import signal

from gen_if import FS, IF_CENTRE, INT_PER_UNIT, NOISE_SIGMA

MORSE = {
    "A": ".-", "B": "-...", "C": "-.-.", "D": "-..", "E": ".", "F": "..-.", "G": "--.",
    "H": "....", "I": "..", "J": ".---", "K": "-.-", "L": ".-..", "M": "--", "N": "-.",
    "O": "---", "P": ".--.", "Q": "--.-", "R": ".-.", "S": "...", "T": "-", "U": "..-",
    "V": "...-", "W": ".--", "X": "-..-", "Y": "-.--", "Z": "--..", "0": "-----",
    "1": ".----", "2": "..---", "3": "...--", "4": "....-", "5": ".....", "6": "-....",
    "7": "--...", "8": "---..", "9": "----.",
}
LETTERS = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
BAND_EDGE_HZ = 14_000_000


def keying(text, wpm):
    """On/off pattern for text as a 0/1 array at FS, standard 1:3:1:3:7 timing."""
    dit = max(1, int(round(1.2 / wpm * FS)))
    units = []
    for word in text.split():
        for ch in word:
            for sym in MORSE[ch]:
                units += [1] * (1 if sym == "." else 3) + [0]
            units += [0, 0]              # letter gap: 3 units in all
        units += [0, 0, 0, 0]            # word gap: 7 units in all
    return np.repeat(np.array(units, dtype=np.float32), dit)


def callsign(rng):
    n = rng.integers(1, 4)
    return "0" + LETTERS[rng.integers(26)] + str(rng.integers(10)) + "".join(LETTERS[i] for i in rng.integers(0, 26, n))


class Station:
    def __init__(self, rng, freq_hz, level_db, wpm):
        self.call = callsign(rng)
        self.freq, self.level_db, self.wpm = freq_hz, level_db, wpm
        self.edge_s = rng.uniform(0.001, 0.0015) if rng.random() < 0.12 else rng.uniform(0.004, 0.006)
        self.phase = rng.uniform(0, 2 * np.pi)
        self.serial = int(rng.integers(1, 900))


def fade_track(rng, seconds, depth_db):
    """Slow fading in dB, one value per 0.1 s."""
    n = int(seconds * 10) + 20
    w = signal.sosfilt(signal.butter(2, 0.08, fs=10, output="sos"), rng.standard_normal(n + 300))[300:]
    return depth_db * w / (w.std() + 1e-9)


def run_frequency(rng, runner, seconds, t0):
    """One run frequency's traffic as a list of (start time, station, text, extra dB)."""
    out, t = [], t0
    while t < seconds:
        cq = [f"TEST {runner.call} {runner.call}", f"CQ TEST {runner.call} {runner.call} TEST",
              f"TEST {runner.call}"][rng.integers(3)]

        def say(station, text, gap):
            nonlocal t
            out.append((t, station, text))
            t += len(keying(text, station.wpm)) / FS + gap

        say(runner, cq, rng.uniform(0.25, 0.6))
        while rng.random() < 0.62 and t < seconds:           # somebody answers
            caller = Station(rng, runner.freq + float(np.clip(rng.normal(0, 35), -90, 90)),
                             float(np.clip(rng.normal(24, 11), 4, 58)),
                             float(np.clip(rng.normal(runner.wpm, 3), 18, 40)))
            say(caller, caller.call, rng.uniform(0.15, 0.4))
            runner.serial += 1
            say(runner, f"{caller.call} 5NN {runner.serial:03d}", rng.uniform(0.15, 0.35))
            say(caller, f"TU 5NN {caller.serial:03d}" if rng.random() < 0.6 else f"5NN {caller.serial:03d}",
                rng.uniform(0.15, 0.35))
            say(runner, f"TU {runner.call}" if rng.random() < 0.7 else "TU", rng.uniform(0.3, 0.8))
            if rng.random() > 0.35:                           # nobody tail-ends: back to CQ
                break
        t += rng.uniform(0.8, 2.5)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out")
    ap.add_argument("--dial", type=int, default=14_012_500)
    ap.add_argument("--if-shift", type=float, default=600.0)
    ap.add_argument("--seconds", type=int, default=300)
    ap.add_argument("--seed", type=int, default=20261130)
    a = ap.parse_args()
    rng = np.random.default_rng(a.seed)
    n = a.seconds * FS

    # run frequencies from just above the band edge to past the top of the widest view
    freqs, f = [], BAND_EDGE_HZ + 350.0
    while f < a.dial + 15000:
        freqs.append(f)
        f += 200 + rng.exponential(220)
    freqs = [f for f in freqs if abs(f - a.dial) > 280 and f > a.dial - 15000]
    runners = [Station(rng, f, float(np.clip(rng.normal(30, 11), 8, 62)), float(np.clip(rng.normal(30, 3.5), 22, 40)))
               for f in freqs]
    for big in rng.choice(len(runners), 3, replace=False):   # a few very loud ones
        runners[big].level_db = rng.uniform(60, 68)
    me = Station(rng, float(a.dial), 46.0, 28.0)             # the one on the dial: strong, clean
    me.edge_s = 0.005
    runners.append(me)

    # amplitude of a tone that equals the mean noise magnitude in one 46.875 Hz stock bin
    floor_bin_amp = np.sqrt(768.0) * NOISE_SIGMA / 512.0
    out = (rng.standard_normal(n) * NOISE_SIGMA).astype(np.float32)
    n_tx = 0
    for runner in runners:
        fades = {}
        for t, st, text in run_frequency(rng, runner, a.seconds, rng.uniform(0, 4)):
            start = int(t * FS)
            env = keying(text, st.wpm)
            if start + len(env) + FS // 50 >= n:
                continue                                      # nothing straddles the loop point
            edge = signal.windows.hann(max(3, int(st.edge_s * FS)))
            env = np.convolve(env, edge / edge.sum(), mode="full")
            if st not in fades:
                fades[st] = fade_track(rng, a.seconds, 4.0 if st is runner else 2.0)
            idx = np.arange(start, start + len(env))
            level_db = st.level_db + np.interp(idx / FS, np.arange(len(fades[st])) / 10.0, fades[st])
            if_hz = IF_CENTRE + a.if_shift + (st.freq - a.dial)
            carrier = np.cos(2 * np.pi * ((if_hz / FS * idx) % 1.0) + st.phase)
            out[idx] += (env * floor_bin_amp * 10 ** (level_db / 20) * carrier).astype(np.float32)
            n_tx += 1

    peak = np.abs(out).max() * INT_PER_UNIT
    print(f"{len(runners)} run frequencies from {min(freqs)/1e6:.4f} to {max(freqs)/1e6:.4f} MHz, "
          f"{n_tx} transmissions, {a.seconds} s, peak {20*np.log10(peak/2**31):.1f} dBFS")
    if peak >= 2 ** 31:
        raise SystemExit("would clip")
    np.round(out * INT_PER_UNIT).astype("<i4").tofile(a.out)
    print("wrote", a.out)


if __name__ == "__main__":
    main()
