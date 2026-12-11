#!/usr/bin/env python3
"""Test ptt_bridge.py against a real Chromium, with a stand-in for the EchoLink Web page.

    echolink/test_ptt_bridge.py                 # mock page only
    echolink/test_ptt_bridge.py --live          # also load https://webapp.echolink.org/
                                                # and check the functions the bridge calls
                                                # are really there (no login needed)

The mock page has the same globals the real one has (cstate, startMicrophone,
stopMicrophone) and, like the real one, only starts "transmitting" a moment after
startMicrophone() is called. Chromium is found in $CHROMIUM, or as chromium /
chromium-browser on the PATH.
"""
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ptt_bridge  # noqa: E402

CDP_PORT, UDP_PORT = 9333, 47833

MOCK = """<!doctype html><title>mock</title><script>
var cstate = {fTransmitting: false, fReceiving: false, fConnected: true, fLoggedIn: true};
var calls = [];
function startMicrophone() { calls.push('start'); setTimeout(function () { cstate.fTransmitting = true; }, 200); }
function stopMicrophone() { calls.push('stop'); cstate.fTransmitting = false; }
</script>"""

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {name}{('  (' + str(detail) + ')') if detail else ''}", flush=True)


def find_chromium():
    for c in (os.environ.get("CHROMIUM"), "chromium", "chromium-browser", "/opt/pw-browsers/chromium"):
        if not c:
            continue
        path = c if os.path.isabs(c) else shutil.which(c)
        if path and os.path.isdir(path):  # a Playwright browser directory
            for root, _, files in os.walk(path):
                if "chrome" in files:
                    return os.path.join(root, "chrome")
        elif path and os.path.exists(path):
            return path
    sys.exit("no Chromium found: set $CHROMIUM")


def main():
    live = "--live" in sys.argv
    tmp = tempfile.mkdtemp(prefix="pttbridge-")
    mock = os.path.join(tmp, "webapp.echolink.org.mock.html")
    with open(mock, "w") as f:
        f.write(MOCK)
    chrome = subprocess.Popen(
        [find_chromium(), "--headless=new", "--no-sandbox", "--disable-gpu",
         f"--remote-debugging-port={CDP_PORT}", f"--user-data-dir={tmp}/profile", "file://" + mock],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    bridge = subprocess.Popen(
        [sys.executable, os.path.join(HERE, "ptt_bridge.py"), "--udp-port", str(UDP_PORT),
         "--cdp", f"http://127.0.0.1:{CDP_PORT}", "--match", "webapp.echolink.org"],
        stdout=open(os.path.join(tmp, "bridge.log"), "w"), stderr=subprocess.STDOUT)
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    page = ptt_bridge.Page(f"http://127.0.0.1:{CDP_PORT}", "webapp.echolink.org")

    def ptt(down, seconds):
        """Say the same thing every 250 ms, as sbitx does."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            udp.sendto(b"PTT 1\n" if down else b"PTT 0\n", ("127.0.0.1", UDP_PORT))
            time.sleep(0.25)

    def js(expr):
        return page.evaluate(expr)

    try:
        for _ in range(50):
            if js("typeof cstate") == "object":
                break
            time.sleep(0.2)
        check("mock page reachable over the debugging port", js("typeof cstate") == "object", page.last_error)

        ptt(True, 1.5)
        check("PTT down starts one transmission", js("calls.join()") == "start" and js("cstate.fTransmitting") is True,
              js("calls.join()"))
        ptt(False, 1.0)
        check("PTT up stops it", js("calls.join()") == "start,stop" and js("cstate.fTransmitting") is False,
              js("calls.join()"))

        # released while the microphone was still starting: must not be left transmitting
        js("calls = []")
        ptt(True, 0.1)
        ptt(False, 1.5)
        check("a short press does not leave EchoLink transmitting",
              js("cstate.fTransmitting") is False and js("calls.join()") == "start,stop", js("calls.join()"))

        # the other station is talking: wait, then start as soon as it stops
        js("calls = []; cstate.fReceiving = true")
        ptt(True, 1.0)
        check("no transmission while EchoLink is receiving", js("calls.join()") == "", js("calls.join()"))
        js("cstate.fReceiving = false")
        ptt(True, 1.0)
        check("transmission starts once receiving ends", js("cstate.fTransmitting") is True, js("calls.join()"))

        # EchoLink's own two-minute limit: not restarted while the PTT is still down
        js("calls = []; stopMicrophone()")
        ptt(True, 1.5)
        check("after EchoLink times the transmission out it is not restarted",
              js("calls.join()") == "stop" and js("cstate.fTransmitting") is False, js("calls.join()"))
        ptt(False, 0.6)

        # sbitx dies with the PTT down
        js("calls = []")
        ptt(True, 1.0)
        on = js("cstate.fTransmitting")
        time.sleep(2.0)  # silence
        check("transmission stops when sbitx goes quiet", on is True and js("cstate.fTransmitting") is False,
              js("calls.join()"))

        # not connected to a station: nothing is called
        js("calls = []; cstate.fConnected = false")
        ptt(True, 0.8)
        ptt(False, 0.5)
        check("nothing happens when EchoLink is not connected", js("calls.join()") == "", js("calls.join()"))

        if live:
            js("location.href = 'https://webapp.echolink.org/'")
            state = None
            for _ in range(40):
                time.sleep(0.5)
                state = js("typeof cstate + ',' + typeof startMicrophone + ',' + typeof stopMicrophone")
                if state == "object,function,function":
                    break
            check("live EchoLink Web page has cstate, startMicrophone(), stopMicrophone()",
                  state == "object,function,function", state)
            flags = js("['fTransmitting','fReceiving','fConnected','fLoggedIn']"
                       ".map(function (k) { return typeof cstate[k]; }).join()")
            check("live page has the four state flags the bridge reads", flags == "boolean,boolean,boolean,boolean", flags)
            down = js(ptt_bridge.JS_DOWN % {"started": "false"})
            check("bridge's PTT-down script runs on the live page (logged out, so no transmission)",
                  down == "loggedout", down)
    finally:
        bridge.terminate()
        chrome.terminate()
        chrome.wait(timeout=10)
        print("---- bridge log")
        print(open(os.path.join(tmp, "bridge.log")).read().rstrip())
        shutil.rmtree(tmp, ignore_errors=True)

    print(f"\n{sum(results)}/{len(results)} checks passed")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
