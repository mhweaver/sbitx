#!/usr/bin/env python3
"""Build the receiver-IF file that sim/alsa_stub.c feeds to sBitx.

Output: raw mono S32_LE at 96 kHz. This is what the sBitx codec's LEFT channel carries:
a real signal in which the tuned (dial) frequency sits at 24 kHz and a station
d Hz above the dial sits at 24000 + d Hz.

Signal sources
--------------
REAL    ft8_lib/test/wav/20m_busy/test_01..38.wav: 38 consecutive 15 s slots (9.5 min) of
        off-air 20 m FT8 received in USB at a 14.074 MHz dial, 12 kHz mono. These are the
        stations in the FT8 segment (dial + 0.3 ... 2.7 kHz). They are receiver audio, so
        the receiver's own fingerprints are removed first (hum, AGC gain pumping, AGC
        clicks, the click at each file join: see clean_recording). No station is added,
        removed or reshaped.
SYNTH   band noise wherever the recording has none. The recording only holds band noise
        inside its 2.4 kHz SSB passband; the sBitx digitises 48 kHz. Gaussian noise is
        added everywhere else at the recording's own noise-floor density, so there is no
        seam.
SYNTH   optional "neighbours" (--neighbours): a few CW stations below the FT8 segment and
        JS8/FT4-like bursts above it, so wide spans do not look deserted. Random symbols,
        no real traffic.
SYNTH   optional single very strong FT8-shaped station (--strong), for the leakage scene.

Usage:
    sim/gen_if.py OUT.raw [--dial-offset HZ] [--slots N] [--neighbours] [--strong ...]

--dial-offset shifts everything as if the sBitx dial were HZ above 14.074.000 MHz
(e.g. 1500 puts 14.0755 at the centre of the panadapter).
"""
import argparse
import glob
import os
import wave

import numpy as np
from scipy import ndimage, signal

FS_REC = 12000
FS = 96000
UP = FS // FS_REC
IF_CENTRE = 24000.0
SLOT = 15.0
REC_DIAL_HZ = 14_074_000

# sBitx scaling: int32 sample -> /2 (sound loop) -> /2e8 (ADC_SCALE) = "normalised" units.
INT_PER_UNIT = 4e8
# Wideband noise sigma in normalised units. The stock display plots 20*log10|bin| + 30 and
# the default waterfall goes black -> blue -> green -> red over 0 -> 11 -> 22 -> 33 on that
# scale. Noise of this sigma averages sqrt(768)*sigma per bin, i.e. about 3 on that scale:
# a mostly black floor with blue speckle, as on the radio with an antenna on a quiet band.
NOISE_SIGMA = 0.0016


def load_recording(wav_dir, slots):
    files = sorted(glob.glob(os.path.join(wav_dir, "test_*.wav")))[:slots]
    if not files:
        raise SystemExit(f"no recordings in {wav_dir} (run: git submodule update --init)")
    out = []
    for f in files:
        with wave.open(f) as w:
            assert w.getframerate() == FS_REC and w.getnchannels() == 1 and w.getsampwidth() == 2
            x = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float64) / 32768
        n = int(SLOT * FS_REC)
        out.append(np.pad(x, (0, max(0, n - len(x))))[:n])
    return np.concatenate(out), len(files)


# Audio-frequency landmarks of the recordings (Hz)
REC_HPF = 190.0             # we cut hum below this
SSB_LO = (230.0, 330.0)     # source receiver's SSB filter: lower edge rises across this range
SSB_HI = (2600.0, 2800.0)   # ... and falls across this one
REC_TOP = 3700.0            # the recordings are empty above this
PROBE = (3000.0, 3450.0)    # inside the audio band, outside the SSB filter: no stations here


def smooth(v, seconds, fs=FS_REC):
    k = signal.windows.hann(max(3, int(seconds * fs)))
    return signal.fftconvolve(v, k / k.sum(), mode="same")


def inband_floor(x):
    """Band-noise density inside the SSB passband over time (one-sided, per Hz, one value
    per 12 kHz sample).

    While stations are on the air: the 20th percentile across frequency of a 6.25 Hz-bin
    spectrogram, which on a busy band still lands between stations, corrected for the bias
    of taking a low percentile and median-filtered over a third of a second.

    In the gaps between slots nobody transmits, the source receiver's AGC lets go within a
    fraction of a second and the slow estimate above cannot follow. But then the band holds
    nothing except noise, so its total power is the noise: that direct, 30 ms measurement
    is used whenever the total is within 6 dB of the highest noise level the slow estimate
    ever reports (signals lift the total 20 to 30 dB above that).
    """
    def pct(sig):
        f, t, sp = signal.spectrogram(sig, FS_REC, window="hann", nperseg=1920, noverlap=1440,
                                      scaling="density")
        band = (f > SSB_LO[1]) & (f < SSB_HI[0])
        return t, np.percentile(sp[band], 20, axis=0)

    white = np.random.default_rng(0).standard_normal(FS_REC * 60)
    bias = np.median(pct(white)[1]) / (1.0 / (FS_REC / 2))
    t, q = pct(x)
    q = signal.medfilt(q / bias, 9)
    slow = np.interp(np.arange(len(x)) / FS_REC, t, q)

    sos = signal.butter(8, (SSB_LO[1], SSB_HI[0]), btype="band", fs=FS_REC, output="sos")
    total = np.maximum(smooth(signal.sosfiltfilt(sos, x) ** 2, 0.03), 1e-30) / (SSB_HI[0] - SSB_LO[1])
    quiet = total < 4 * np.percentile(slow, 95)
    return smooth(np.where(quiet, total, slow), 0.02)


def probe_floor(x, seconds):
    """Noise density in the PROBE strip over time."""
    sos = signal.butter(6, PROBE, btype="band", fs=FS_REC, output="sos")
    return np.maximum(smooth(signal.sosfiltfilt(sos, x) ** 2, seconds), 1e-30) / (PROBE[1] - PROBE[0])


def clean_recording(x):
    """Turn receiver audio back into something like what the antenna delivered.

    The recordings were made through a receiver with AGC. Three things in them are the
    receiver's doing, not the band's, and a panadapter fed from the antenna (as the
    sBitx's is, ahead of its AGC) would show none of them:

    1. Hum below 200 Hz of audio. High-passed away (no FT8 station sits that low here).
    2. AGC gain pumping. Every other slot holds one very strong station, and the receiver
       turned itself down about 10 dB for it, taking the band noise and every other
       station down too. Band noise is the one thing that was really constant, so the
       recording is rescaled moment by moment to hold its in-band noise floor level.
       This restores the strong station to its true height above the noise.
    3. Overload as the strong station keys up, before the AGC has caught it: a broadband
       click 5-80 ms long about 1.3 s into most slots, and in some slots up to 0.4 s of
       raised noise before it. The recording is ducked for those moments, to the noise
       floor.

    Returns the cleaned audio and the noise density (per Hz) its floor now sits at.
    """
    sos = signal.butter(8, REC_HPF, btype="high", fs=FS_REC, output="sos")
    x = signal.sosfiltfilt(sos, x)

    floor = inband_floor(x)
    n_ref = np.median(floor)
    agc_db = np.clip(10 * np.log10(floor / n_ref), -15, 15)
    x = x * 10 ** (-agc_db / 20)

    fast = probe_floor(x, 0.010)
    duck = np.where(fast > 2 * n_ref, np.sqrt(n_ref / fast), 1.0)
    duck = ndimage.minimum_filter1d(duck, int(0.012 * FS_REC))     # widen each dip a little
    duck = smooth(duck, 0.004)
    n_clicks = int(np.sum(np.diff((duck < 0.7).astype(int)) == 1))
    x = x * duck

    # Overload bursts: finer look (80 ms) at the in-band floor; where it still stands more
    # than 5 dB proud, bring the recording down by the excess.
    def fine(sig):
        f, t, sp = signal.spectrogram(sig, FS_REC, window="hann", nperseg=960, noverlap=720,
                                      scaling="density")
        band = (f > SSB_LO[1]) & (f < SSB_HI[0])
        return t, np.percentile(sp[band], 20, axis=0)
    white = np.random.default_rng(0).standard_normal(FS_REC * 60)
    bias = np.median(fine(white)[1]) / (1.0 / (FS_REC / 2))
    t, q = fine(x)
    excess = q / bias / n_ref
    excess = np.where(excess > 10 ** 0.5, excess, 1.0)
    n_bursts = int(np.sum(np.diff((excess > 1).astype(int)) == 1))
    x = x / np.sqrt(np.interp(np.arange(len(x)) / FS_REC, t, excess))

    print(f"cleaned: AGC swing of {agc_db.min():+.1f} .. {agc_db.max():+.1f} dB undone, "
          f"{n_clicks} AGC clicks and {n_bursts} overload bursts ducked")
    return x, n_ref


def band_shapes(f):
    """(ssb, audio): 0..1 power shapes versus audio frequency of the source receiver's SSB
    passband (where the recording holds band noise) and of the whole recorded audio band
    (where, outside the SSB filter, it holds only the receiver's much lower audio noise)."""
    def ramp(lo, hi):
        return np.clip((f - lo) / (hi - lo), 0, 1)
    raised = lambda r: 0.5 - 0.5 * np.cos(np.pi * r)
    ssb = raised(ramp(*SSB_LO)) * raised(1 - ramp(*SSB_HI))
    audio = raised(ramp(REC_HPF - 40, REC_HPF + 40)) * raised(1 - ramp(REC_TOP, REC_TOP + 100))
    return ssb, np.maximum(audio, ssb)


def shaped_noise(n, rng, f_prof, amp_prof, shift_hz, outside):
    """Real 96 kHz Gaussian noise (unit variance where the response is 1) with amplitude
    response amp_prof(f_prof) around IF centre + shift_hz and `outside` everywhere else."""
    white = rng.standard_normal(n).astype(np.float32)
    freqs = np.linspace(0, FS / 2, 4097)
    rel = freqs - (IF_CENTRE + shift_hz)          # Hz above the recording's dial
    amp = np.interp(rel, f_prof, amp_prof, left=outside, right=outside)
    taps = signal.firwin2(4097, freqs, amp, fs=FS).astype(np.float32)
    return signal.oaconvolve(white, taps, mode="same").astype(np.float32)


def upconvert(z, shift_hz):
    """Complex 12 kHz baseband (0 Hz = recording dial) -> real 96 kHz IF."""
    h = signal.firwin(UP * 96 + 1, 4500, window=("kaiser", 12.0), fs=FS)   # resample_poly applies the gain of UP
    zu = signal.resample_poly(z, UP, 1, window=h)
    t = np.arange(len(zu)) / FS
    lo = np.exp(2j * np.pi * ((IF_CENTRE + shift_hz) * t % 1.0))
    return (zu * lo).real.astype(np.float32)


# ---- synthetic neighbours -------------------------------------------------------------

MORSE = {
    "A": ".-", "B": "-...", "C": "-.-.", "D": "-..", "E": ".", "F": "..-.", "G": "--.",
    "H": "....", "I": "..", "J": ".---", "K": "-.-", "L": ".-..", "M": "--", "N": "-.",
    "O": "---", "P": ".--.", "Q": "--.-", "R": ".-.", "S": "...", "T": "-", "U": "..-",
    "V": "...-", "W": ".--", "X": "-..-", "Y": "-.--", "Z": "--..", "0": "-----",
    "1": ".----", "2": "..---", "3": "...--", "4": "....-", "5": ".....", "6": "-....",
    "7": "--...", "8": "---..", "9": "----.",
}


def fading(n_ctl, rng, depth_db):
    """Slow log-normal-ish fading track sampled at 10 Hz."""
    w = rng.standard_normal(n_ctl)
    sos = signal.butter(2, 0.15, fs=10, output="sos")
    w = signal.sosfilt(sos, w)
    w = w / (w.std() + 1e-9)
    return 10 ** (depth_db * w / 20)


def cw_station(n, rng, wpm, level):
    """Keying envelope at 96 kHz for random 5-character groups, with listening pauses."""
    dit = int(1.2 / wpm * FS)
    env = np.zeros(n, dtype=np.float32)
    pos = int(rng.uniform(0, 20) * FS)
    letters = list(MORSE)
    while pos < n:
        over_end = pos + int(rng.uniform(8, 25) * FS)       # one transmission
        while pos < min(over_end, n):
            for sym in MORSE[letters[rng.integers(len(letters))]]:
                ln = dit if sym == "." else 3 * dit
                env[pos:pos + ln] = 1.0
                pos += ln + dit
            pos += 2 * dit
            if rng.random() < 0.2:
                pos += 4 * dit
        pos += int(rng.uniform(6, 30) * FS)                 # receive period
    edge = signal.windows.hann(int(0.010 * FS))
    env = signal.fftconvolve(env, edge / edge.sum(), mode="same").astype(np.float32)
    fade = np.interp(np.arange(n) / FS, np.arange(n // (FS // 10) + 2) / 10,
                     fading(n // (FS // 10) + 2, rng, 5.0))
    return env * fade.astype(np.float32) * level


def mfsk_bursts(n, rng, baud, n_tones, n_sym, slot_s, level, parity, fade_db=4.0, skip=0.25):
    """Constant-envelope M-FSK bursts (FT8 / FT4 / JS8-like) with random symbols.
    Returns (envelope, frequency offset track in Hz) at 96 kHz."""
    env = np.zeros(n, dtype=np.float32)
    foff = np.zeros(n, dtype=np.float32)
    sps = int(round(FS / baud))
    n_slot = int(slot_s * FS)
    for s in range(n // n_slot + 1):
        if s % 2 != parity or rng.random() < skip:
            continue
        start = s * n_slot + int((0.5 + rng.uniform(-0.2, 0.4)) * FS)
        syms = rng.integers(0, n_tones, n_sym)
        tr = np.repeat(syms * baud, sps).astype(np.float32)
        end = min(n, start + len(tr))
        if end <= start:
            continue
        foff[start:end] = tr[:end - start]
        env[start:end] = 1.0
    g = signal.windows.gaussian(sps * 2, sps / 2.5)
    foff = signal.fftconvolve(foff, g / g.sum(), mode="same").astype(np.float32)
    edge = signal.windows.hann(int(0.02 * FS))
    env = signal.fftconvolve(env, edge / edge.sum(), mode="same").astype(np.float32)
    if fade_db:
        fade = np.interp(np.arange(n) / FS, np.arange(n // (FS // 10) + 2) / 10,
                         fading(n // (FS // 10) + 2, rng, fade_db))
        env *= fade.astype(np.float32)
    return env * level, foff


def tone_from(env, f_hz, foff=None):
    n = len(env)
    if foff is None:
        phase = 2 * np.pi * ((f_hz / FS * np.arange(n)) % 1.0)
    else:
        phase = 2 * np.pi * np.cumsum((f_hz + foff.astype(np.float64)) / FS)
    return (env * np.cos(phase)).astype(np.float32)


def neighbours(n, rng, shift_hz, floor_bin_amp):
    """A handful of synthetic stations outside the FT8 segment. Levels are relative to the
    amplitude of a tone that equals the noise floor in one 46.875 Hz sBitx bin."""
    out = np.zeros(n, dtype=np.float32)

    def db(x):
        return floor_bin_amp * 10 ** (x / 20)

    # CW, dial -13 kHz ... -4.5 kHz (14.061 - 14.0695)
    for _ in range(7):
        d = rng.uniform(-13000, -4500)
        out += tone_from(cw_station(n, rng, rng.uniform(17, 28), db(rng.uniform(8, 30))),
                         IF_CENTRE + shift_hz + d)
    # JS8-like, dial + 4.3 ... 5.6 kHz (14.078 dial + audio)
    for _ in range(4):
        d = 4000 + rng.uniform(400, 1700)
        env, fo = mfsk_bursts(n, rng, 6.25, 8, 79, 15.0, db(rng.uniform(8, 24)), rng.integers(2))
        out += tone_from(env, IF_CENTRE + shift_hz + d, fo)
    # FT4-like, dial + 6.4 ... 8.6 kHz (14.080 dial + audio)
    for _ in range(9):
        d = 6000 + rng.uniform(400, 2600)
        env, fo = mfsk_bursts(n, rng, 20.8333, 4, 105, 7.5, db(rng.uniform(8, 27)), rng.integers(2))
        out += tone_from(env, IF_CENTRE + shift_hz + d, fo)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out")
    ap.add_argument("--wav-dir", default=os.path.join(os.path.dirname(__file__), "..", "ft8_lib", "test", "wav", "20m_busy"))
    ap.add_argument("--slots", type=int, default=38, help="number of 15 s recordings to use (even)")
    ap.add_argument("--dial-offset", type=float, default=0.0,
                    help="Hz the sBitx dial sits above 14.074.000")
    ap.add_argument("--neighbours", action="store_true", help="add synthetic CW/JS8/FT4-like stations outside the FT8 segment")
    ap.add_argument("--strong", type=float, nargs=2, metavar=("AUDIO_HZ", "DB_OVER_FLOOR"),
                    help="add a synthetic FT8-shaped station AUDIO_HZ above 14.074.000, DB above the per-bin noise floor")
    ap.add_argument("--seed", type=int, default=20261130)
    a = ap.parse_args()
    rng = np.random.default_rng(a.seed)
    shift = -a.dial_offset          # where the recording's dial lands relative to IF centre

    x, n_slots = load_recording(a.wav_dir, a.slots)
    if n_slots % 2:
        raise SystemExit("--slots must be even so even/odd FT8 periods stay in step when the file loops")

    x, n_ref = clean_recording(x)

    # cross-fade the recording out for 30 ms either side of every file join (clicks)
    n_slot = int(SLOT * FS_REC)
    w = np.ones(len(x))
    ramp = int(0.03 * FS_REC)
    r = 0.5 - 0.5 * np.cos(np.pi * np.arange(ramp) / ramp)
    for s in range(n_slots):
        w[s * n_slot: s * n_slot + ramp] = r
        w[(s + 1) * n_slot - ramp: (s + 1) * n_slot] = r[::-1]
    x *= w

    # What noise the cleaned recording still lacks, relative to a flat floor at n_ref:
    #   inside the SSB passband   almost nothing (only at the joins and the ducked clicks)
    #   rest of its audio band    most of it (only receiver audio noise there)
    #   everywhere else           all of it
    lack_ssb = np.sqrt(np.clip(1 - inband_floor(x) / n_ref, 0, 1))
    lack_audio = np.sqrt(np.clip(1 - probe_floor(x, 0.3) / n_ref, 0, 1))
    f_prof = np.linspace(0, FS_REC / 2, 1201)
    ssb, audio = band_shapes(f_prof)

    # Synthetic real noise of variance NOISE_SIGMA^2 over FS/2 Hz has one-sided density
    # NOISE_SIGMA^2/(FS/2). The single-sideband IF built from the recording keeps the
    # recording's one-sided density, so one scale factor lines the two up.
    k = np.sqrt((NOISE_SIGMA ** 2 / (FS / 2)) / n_ref)
    z = signal.hilbert(x) * k                      # analytic: only +f, i.e. USB above the dial
    del x
    out = upconvert(z, shift)
    del z
    n = len(out)

    def at_96k(v):
        return np.interp(np.arange(n) / UP, np.arange(len(v)), v).astype(np.float32)

    out += shaped_noise(n, rng, f_prof, np.sqrt(1 - audio), shift, outside=1.0) * NOISE_SIGMA
    out += shaped_noise(n, rng, f_prof, np.sqrt(audio - ssb), shift, outside=0.0) * NOISE_SIGMA * at_96k(lack_audio)
    out += shaped_noise(n, rng, f_prof, np.sqrt(ssb), shift, outside=0.0) * NOISE_SIGMA * at_96k(lack_ssb)
    del lack_ssb, lack_audio

    # amplitude of a tone that equals the mean noise magnitude in one sBitx display bin:
    # tone -> |X| = 512*A ; noise -> |X|rms = sqrt(768)*sigma
    floor_bin_amp = np.sqrt(768.0) * NOISE_SIGMA / 512.0
    if a.neighbours:
        out += neighbours(n, rng, shift, floor_bin_amp)
    if a.strong:
        # One synthetic "booming local": FT8-shaped (8 tones, 6.25 baud, 12.6 s) with random
        # symbols, steady level, transmitting in the slots where the recording's own
        # strongest station is silent.
        audio_hz, db_over = a.strong
        env, fo = mfsk_bursts(n, np.random.default_rng(a.seed + 7), 6.25, 8, 79, SLOT,
                              floor_bin_amp * 10 ** (db_over / 20), parity=0, fade_db=0, skip=0)
        out += tone_from(env, IF_CENTRE + shift + audio_hz, fo)

    peak = np.abs(out).max() * INT_PER_UNIT
    print(f"{n/FS:.0f} s, peak {20*np.log10(peak/2**31):.1f} dBFS of the int32 range")
    if peak >= 2 ** 31:
        raise SystemExit("would clip: lower NOISE_SIGMA")
    np.round(out * INT_PER_UNIT).astype("<i4").tofile(a.out)
    print("wrote", a.out)


if __name__ == "__main__":
    main()
