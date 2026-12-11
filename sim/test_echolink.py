#!/usr/bin/env python3
"""EchoLink-mode test, run against the hardware-free build (sim/build.sh).

    sim/test_echolink.py            # all checks; exit status 0 only if every one passes

What it proves, using the stand-in hardware in sim/:
  1. RF safety. With --echolink, pressing the hand-mic PTT (20 short presses and a long
     one), keying over hamlib and the TUNE button never drive the T/R line or the
     external PTT high, and the codec channel that feeds the
     transmitter stays at digital zero for the whole run.
     The same PTT press WITHOUT --echolink does drive the T/R line high, which shows the
     test would notice.
  2. Receive. A 1 kHz tone played into the "app -> sbitx" loopback comes out of the
     speaker at 1 kHz, and the "sbitx -> app" loopback carries only silence.
  3. Transmit. While the PTT is down a 700 Hz tone on the mic comes out of the
     "sbitx -> app" loopback at 700 Hz, and the speaker is silent.
  4. The synthetic IF is a clean upper-sideband signal: switching the receiver to LSB
     makes the tone drop by more than 50 dB.
  5. The PTT is reported on the SvxLink squelch PTY ($SBITX_EL_SQL_PTY): O while the PTT
     is down, Z while it is up, repeated as a heartbeat, and again after the PTY has gone
     away and come back (SvxLink restarted).
"""
import os
import shutil
import socket
import subprocess
import sys
import threading
import time
import tty

import numpy as np

SIM = os.path.dirname(os.path.abspath(__file__))
RUN = os.environ.get("SBITX_SIM_RUN", "/tmp/sbitx-sim-echolink")
WORK = os.path.join(RUN, "test")
GPIO = os.path.join(WORK, "gpio")
SPEAKER = os.path.join(WORK, "speaker.raw")      # S32 stereo 96 kHz: L speaker, R transmitter feed
LOOP_OUT = os.path.join(WORK, "loop_out.raw")    # S32 stereo 48 kHz: what EchoLink would record
SQL_LINK = os.path.join(WORK, "sql")             # where sbitx is told SvxLink's squelch PTY is
TX_LINE, EXT_PTT = 4, 26
sql = None

results = []


class SquelchPty:
    """Stands in for SvxLink's squelch PTY (SQL_DET=PTY): collects what sbitx writes."""

    def __init__(self, link):
        # the slave end stays open here: with no writer at all, reading the master fails
        self.master, self.slave = os.openpty()
        slave = self.slave
        tty.setraw(slave)
        self.data = bytearray()
        if os.path.lexists(link):
            os.remove(link)
        os.symlink(os.ttyname(slave), link)
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        try:
            while True:
                b = os.read(self.master, 256)
                if not b:
                    return
                self.data += b
        except OSError:
            return

    def close(self):
        os.close(self.master)
        os.close(self.slave)

    def since(self, mark):
        return bytes(self.data[mark:])


def presses(stream):
    """Number of Z->O changes in what sbitx wrote."""
    return sum(1 for a, b in zip(b"Z" + stream, stream) if a == ord("Z") and b == ord("O"))


def check(name, ok, detail=""):
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {name}{('  (' + detail + ')') if detail else ''}", flush=True)


def tone(path, hz, rate, amplitude, seconds=1.0):
    t = np.arange(int(rate * seconds)) / rate
    (np.sin(2 * np.pi * hz * t) * amplitude * 2**31).astype("<i4").tofile(path)


def start(echolink=True):
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(GPIO)
    tone(os.path.join(WORK, "loop_in.raw"), 1000, 48000, 0.25)
    # the hand mic peaks at a few percent of the codec's range
    tone(os.path.join(WORK, "mic.raw"), 700, 96000, 0.06)
    global sql
    sql = SquelchPty(SQL_LINK) if echolink else None
    env = dict(os.environ, SBITX_SIM_RUN=RUN, SBITX_EL_SQL_PTY=SQL_LINK, SBITX_SIM_GPIO=GPIO, SBITX_SIM_SPEAKER=SPEAKER,
               SBITX_SIM_LOOP_OUT=LOOP_OUT, SBITX_SIM_MIC=os.path.join(WORK, "mic.raw"),
               SBITX_SIM_LOOP_IN=os.path.join(WORK, "loop_in.raw"),
               SBITX_SIM_ARGS="--echolink" if echolink else "")
    subprocess.run([os.path.join(SIM, "run.sh"), "start", ""], env=env, check=True)
    time.sleep(6)  # UI up, sound threads running, receive mute over


def stop():
    subprocess.run([os.path.join(SIM, "run.sh"), "stop"], env=dict(os.environ, SBITX_SIM_RUN=RUN))


def ptt(down):
    path = os.path.join(GPIO, "ptt")
    if down:
        open(path, "w").close()
    elif os.path.exists(path):
        os.remove(path)


def size(path):
    return os.path.getsize(path) if os.path.exists(path) else 0


def window(path, start_bytes, end_bytes, channels):
    with open(path, "rb") as f:
        f.seek(start_bytes - start_bytes % (4 * channels))
        raw = f.read(end_bytes - start_bytes)
    a = np.frombuffer(raw[: len(raw) - len(raw) % (4 * channels)], dtype="<i4")
    return a.reshape(-1, channels).astype(np.float64)


def peak_hz(x, rate):
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x))))
    return np.argmax(spec) * rate / len(x)


def tx_line_highs():
    path = os.path.join(GPIO, "tx_line.log")
    if not os.path.exists(path):
        return []
    return [line.split() for line in open(path) if line.split()[2] != "0"]


def send(port, lines, pause=0.5):
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=5) as s:
            s.settimeout(0.5)
            time.sleep(0.3)
            for line in lines:
                s.sendall(line.encode() + b"\n")
                time.sleep(pause)
                try:
                    s.recv(65536)
                except socket.timeout:
                    pass
        return True
    except OSError as e:
        print(f"      (port {port}: {e})")
        return False


def log_count(text):
    with open(os.path.join(RUN, "sbitx.log"), errors="replace") as f:
        return f.read().count(text)


def run_echolink():
    global sql
    start(echolink=True)
    try:
        check("app started in EchoLink mode", log_count("EchoLink mode: RF transmit is disabled") == 1)

        # ---- receive
        s0, l0 = size(SPEAKER), size(LOOP_OUT)
        mark = len(sql.data)
        time.sleep(3)
        s1, l1 = size(SPEAKER), size(LOOP_OUT)
        idle = sql.since(mark)
        check("squelch PTY: Z is repeated while listening", len(idle) >= 8 and set(idle) == {ord("Z")},
              f"{len(idle)} bytes in 3 s: {idle[:12].decode(errors='replace')}")
        spk = window(SPEAKER, s0, s1, 2)
        out = window(LOOP_OUT, l0, l1, 2)
        f = peak_hz(spk[:, 0], 96000)
        check("RX: loopback tone is heard in the speaker at 1 kHz", abs(f - 1000) < 5 and np.abs(spk[:, 0]).max() > 1e6,
              f"peak at {f:.0f} Hz, level {np.abs(spk[:, 0]).max():.3g}")
        check("RX: nothing is sent back to EchoLink", len(out) > 48000 and not out.any(),
              f"{len(out)} frames, max {np.abs(out).max():.0f}")

        # ---- transmit: one long press
        ptt(True)
        time.sleep(1.0)  # debounce, and the speaker/loopback pipelines settle
        s0, l0 = size(SPEAKER), size(LOOP_OUT)
        time.sleep(3)
        s1, l1 = size(SPEAKER), size(LOOP_OUT)
        ptt(False)
        spk = window(SPEAKER, s0, s1, 2)
        out = window(LOOP_OUT, l0, l1, 2)
        f = peak_hz(out[:, 0], 48000)
        level = np.abs(out[:, 0]).max() / 2**31
        check("TX: mic tone reaches EchoLink at 700 Hz", abs(f - 700) < 5 and level > 0.2,
              f"peak at {f:.0f} Hz, {20 * np.log10(level + 1e-12):.1f} dBFS")
        check("TX: speaker is muted", not spk[:, 0].any(), f"max {np.abs(spk[:, 0]).max():.0f}")
        check("TX: app shows transmit", log_count("EchoLink TX") == 1, f"{log_count('EchoLink TX')} TX starts logged")
        time.sleep(1.0)

        # ---- back to receive
        s0, l0 = size(SPEAKER), size(LOOP_OUT)
        time.sleep(2)
        s1, l1 = size(SPEAKER), size(LOOP_OUT)
        spk = window(SPEAKER, s0, s1, 2)
        out = window(LOOP_OUT, l0, l1, 2)
        f = peak_hz(spk[:, 0], 96000)
        check("RX after TX: speaker audio is back, loopback out is silent again",
              abs(f - 1000) < 5 and np.abs(spk[:, 0]).max() > 1e6 and not out.any(),
              f"peak at {f:.0f} Hz")

        # ---- every other way of keying the radio
        before = log_count("EchoLink TX")
        mark = len(sql.data)
        for _ in range(20):
            ptt(True)
            time.sleep(0.2)
            ptt(False)
            time.sleep(0.2)
        check("20 short PTT presses each start one EchoLink transmission",
              log_count("EchoLink TX") - before == 20, f"{log_count('EchoLink TX') - before} starts")
        stream = sql.since(mark)
        check("squelch PTY: 20 presses give 20 O/Z pairs, ending closed",
              presses(stream) == 20 and stream.endswith(b"Z") and set(stream) <= set(b"OZ"),
              f"{presses(stream)} openings in {len(stream)} bytes")

        # a 10 ms glitch on the PTT line must not key anything
        before = log_count("EchoLink TX")
        ptt(True)
        time.sleep(0.01)
        ptt(False)
        time.sleep(0.5)
        check("a 10 ms PTT glitch is ignored (debounce)", log_count("EchoLink TX") == before)

        # SvxLink restarted: its PTY disappears and a new one appears under the same name
        sql.close()
        time.sleep(0.6)
        sql = SquelchPty(SQL_LINK)
        time.sleep(1.0)
        again = sql.since(0)
        ptt(True)
        time.sleep(0.5)
        held = sql.since(len(again))
        ptt(False)
        time.sleep(0.5)
        check("squelch PTY: state is sent again after the PTY was replaced",
              len(again) >= 1 and set(again) == {ord("Z")} and held.lstrip(b"Z").startswith(b"O") and sql.since(0).endswith(b"Z"),
              f"after reopen: {again[:6].decode(errors='replace')}, PTT down: {held[:4].decode(errors='replace')}")

        before = log_count("EchoLink TX")
        send(4532, ["T 1"], pause=1.0)
        send(4532, ["T 0"], pause=1.0)
        hamlib = log_count("EchoLink TX") - before
        before = log_count("EchoLink TX")
        send(8081, ["tune on"], pause=1.5)
        send(8081, ["tune off"], pause=1.0)
        tune = log_count("EchoLink TX") - before
        check("hamlib PTT and the TUNE button both reach the T/R switch", hamlib >= 1 and tune >= 1,
              f"hamlib {hamlib}, TUNE {tune}")

        time.sleep(1)
        highs = tx_line_highs()
        check("T/R line and external PTT were never driven high", not highs,
              f"{len(highs)} high writes" if highs else "only LOW writes in the GPIO log")
        whole = window(SPEAKER, 0, size(SPEAKER), 2)
        check("transmitter feed (codec right channel) stayed at zero for the whole run",
              len(whole) > 96000 * 20 and not whole[:, 1].any(), f"{len(whole) / 96000:.0f} s checked")
    finally:
        ptt(False)
        stop()


def run_sideband():
    """Listen on LSB: an upper-sideband-only signal must vanish."""
    start(echolink=True)
    try:
        s0 = size(SPEAKER)
        time.sleep(2)
        usb = window(SPEAKER, s0, size(SPEAKER), 2)[:, 0]
        send(8081, ["mode LSB"], pause=1.0)
        s0 = size(SPEAKER)
        time.sleep(2)
        lsb = window(SPEAKER, s0, size(SPEAKER), 2)[:, 0]

        def tone_over_floor(x):
            spec = np.abs(np.fft.rfft(x * np.hanning(len(x))))
            hz = np.arange(len(spec)) * 96000 / len(x)
            tone_bin = spec[(hz > 990) & (hz < 1010)].max()
            floor = np.median(spec[(hz > 300) & (hz < 3000)])
            return 20 * np.log10(tone_bin / floor)

        u, l = tone_over_floor(usb), tone_over_floor(lsb)
        check("synthetic IF is upper sideband only", u > 40 and u - l > 50,
              f"1 kHz tone over the noise: USB {u:.0f} dB, LSB {l:.0f} dB")
    finally:
        stop()


def run_control():
    """Normal mode: the same PTT press must key the radio, or the test proves nothing."""
    start(echolink=False)
    try:
        send(8081, ["mode USB"], pause=1.0)
        ptt(True)
        time.sleep(1.5)
        ptt(False)
        time.sleep(1.0)
        highs = [h for h in tx_line_highs() if int(h[1]) == TX_LINE]
        check("control: without --echolink the PTT does drive the T/R line high", len(highs) >= 1,
              f"{len(highs)} high writes")
    finally:
        ptt(False)
        stop()


if __name__ == "__main__":
    run_echolink()
    run_sideband()
    run_control()
    print(f"\n{sum(results)}/{len(results)} checks passed")
    sys.exit(0 if all(results) else 1)
