#!/usr/bin/env python3
"""Pass the sBitx PTT on to EchoLink Web running in Chromium.

sbitx (started with --echolink) sends "PTT 1" / "PTT 0" as UDP datagrams to
127.0.0.1:47800, on every change and again every 250 ms. This program turns that into
calls of the EchoLink Web page's own startMicrophone() / stopMicrophone() functions,
through Chromium's remote-debugging port. No window focus, key press or browser
extension is involved, so the sBitx screen can stay on top.

    echolink/ptt_bridge.py                 # defaults: udp 47800, Chromium on port 9222
    echolink/ptt_bridge.py -v              # also print every state the page reports

Chromium has to be started with --remote-debugging-port=9222 and its own
--user-data-dir (echolink/start.sh does that).

Rules:
  - PTT down: start transmitting if EchoLink is connected and not receiving. While it is
    receiving ("busy") keep trying, so talking starts as soon as the other side stops.
  - PTT up, or no word from sbitx for one second: stop transmitting.
  - EchoLink Web ends a transmission itself after two minutes. It is not restarted
    until the PTT has been released and pressed again.
  - For a few seconds after each release the page is checked again, in case its
    microphone was still starting when the PTT came up.

Other clients (qtel, ...): --exec-down / --exec-up run a shell command on each change
instead of talking to Chromium, e.g.
    echolink/ptt_bridge.py --exec-down 'xdotool keydown ctrl' --exec-up 'xdotool keyup ctrl'

Python 3 standard library only.
"""
import argparse
import base64
import json
import os
import socket
import struct
import subprocess
import sys
import time
import urllib.request

JS_DOWN = """(function () {
  if (typeof cstate === 'undefined' || typeof startMicrophone !== 'function') return 'nopage';
  if (!cstate.fLoggedIn) return 'loggedout';
  if (!cstate.fConnected) return 'notconnected';
  var now = Date.now();
  if (cstate.fTransmitting) { window.__sbitxPttPending = 0; return 'tx'; }
  if (window.__sbitxPttPending && now - window.__sbitxPttPending < 3000) return 'starting';
  if (cstate.fReceiving) return 'busy';
  if (%(started)s) return 'timedout';
  window.__sbitxPttPending = now;
  startMicrophone();
  return 'starting';
})()"""

JS_UP = """(function () {
  if (typeof cstate === 'undefined' || typeof stopMicrophone !== 'function') return 'nopage';
  window.__sbitxPttPending = 0;
  if (cstate.fTransmitting) { stopMicrophone(); return 'stopped'; }
  return cstate.fReceiving ? 'rx-audio' : 'rx';
})()"""


class WebSocket:
    """Just enough of RFC 6455 for the DevTools protocol: text frames, client side."""

    def __init__(self, url, timeout=2.0):
        assert url.startswith("ws://"), url
        hostport, _, path = url[5:].partition("/")
        host, _, port = hostport.partition(":")
        self.sock = socket.create_connection((host, int(port or 80)), timeout=timeout)
        key = base64.b64encode(os.urandom(16)).decode()
        # no Origin header: Chromium accepts that without --remote-allow-origins
        self.sock.sendall((f"GET /{path} HTTP/1.1\r\nHost: {hostport}\r\nUpgrade: websocket\r\n"
                           f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                           "Sec-WebSocket-Version: 13\r\n\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("closed during handshake")
            head += chunk
        if b" 101 " not in head.split(b"\r\n", 1)[0]:
            raise ConnectionError(head.split(b"\r\n", 1)[0].decode(errors="replace"))
        self.buf = head.split(b"\r\n\r\n", 1)[1]

    def _read(self, n):
        while len(self.buf) < n:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise ConnectionError("closed")
            self.buf += chunk
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def _frame(self, opcode, payload):
        mask = os.urandom(4)
        n = len(payload)
        if n < 126:
            head = struct.pack("!BB", 0x80 | opcode, 0x80 | n)
        elif n < 65536:
            head = struct.pack("!BBH", 0x80 | opcode, 0x80 | 126, n)
        else:
            head = struct.pack("!BBQ", 0x80 | opcode, 0x80 | 127, n)
        self.sock.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

    def send(self, text):
        self._frame(0x1, text.encode())

    def recv(self):
        """Next complete text message."""
        message = b""
        while True:
            b0, b1 = self._read(2)
            opcode, fin, n = b0 & 0x0F, b0 & 0x80, b1 & 0x7F
            if n == 126:
                n = struct.unpack("!H", self._read(2))[0]
            elif n == 127:
                n = struct.unpack("!Q", self._read(8))[0]
            mask = self._read(4) if b1 & 0x80 else None
            data = self._read(n)
            if mask:
                data = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
            if opcode == 0x8:
                raise ConnectionError("closed by peer")
            if opcode == 0x9:
                self._frame(0xA, data)
                continue
            if opcode == 0xA:
                continue
            message += data
            if fin:
                return message.decode(errors="replace")

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


class Page:
    """The EchoLink Web tab, reached over the DevTools protocol. Reconnects by itself."""

    def __init__(self, cdp, match):
        self.cdp, self.match = cdp.rstrip("/"), match
        self.ws = None
        self.next_id = 0
        self.last_error = None

    def _connect(self):
        with urllib.request.urlopen(self.cdp + "/json/list", timeout=2) as r:
            targets = json.load(r)
        for t in targets:
            if t.get("type") == "page" and self.match in t.get("url", "") and t.get("webSocketDebuggerUrl"):
                self.ws = WebSocket(t["webSocketDebuggerUrl"])
                return
        raise ConnectionError(f"no tab with '{self.match}' in its address")

    def evaluate(self, expression):
        """Run JavaScript in the page; returns its (string) result, or None on failure."""
        try:
            if self.ws is None:
                self._connect()
            self.next_id += 1
            self.ws.send(json.dumps({"id": self.next_id, "method": "Runtime.evaluate",
                                     "params": {"expression": expression, "returnByValue": True,
                                                "userGesture": True}}))
            while True:
                reply = json.loads(self.ws.recv())
                if reply.get("id") == self.next_id:
                    break
            self.last_error = None
            result = reply.get("result", {})
            if "exceptionDetails" in result:
                return "error: " + str(result["exceptionDetails"].get("text"))
            return result.get("result", {}).get("value")
        except (OSError, ValueError, ConnectionError) as e:
            if self.ws:
                self.ws.close()
            self.ws = None
            self.last_error = str(e)
            return None


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--udp-port", type=int, default=47800, help="where sbitx sends the PTT state (default 47800)")
    ap.add_argument("--cdp", default="http://127.0.0.1:9222", help="Chromium remote-debugging address")
    ap.add_argument("--match", default="webapp.echolink.org", help="text that identifies the EchoLink tab's address")
    ap.add_argument("--exec-down", help="shell command to run on PTT down, instead of using Chromium")
    ap.add_argument("--exec-up", help="shell command to run on PTT up")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    udp.bind(("127.0.0.1", args.udp_port))
    udp.settimeout(0.1)
    use_exec = bool(args.exec_down or args.exec_up)
    page = None if use_exec else Page(args.cdp, args.match)
    log(f"listening for sbitx on udp 127.0.0.1:{args.udp_port};",
        "running commands" if use_exec else f"EchoLink tab via {args.cdp}")

    want = False            # what sbitx asks for
    heard_at = 0.0          # when sbitx last said anything
    started = False         # this press has already transmitted once
    check_until = 0.0       # keep enforcing "not transmitting" until then
    next_poll = 0.0
    last_state = None
    exec_state = False

    while True:
        try:
            data, _ = udp.recvfrom(64)
            word = data.split()
            if len(word) == 2 and word[0] == b"PTT" and word[1] in (b"0", b"1"):
                heard_at = time.monotonic()
                new = word[1] == b"1"
                if new != want:
                    want = new
                    started = False
                    next_poll = 0.0
                    if not want:
                        check_until = time.monotonic() + 5.0
                    log("PTT down" if want else "PTT up")
        except socket.timeout:
            pass
        except OSError:
            # e.g. an ICMP error surfacing on the socket: ignore and carry on
            pass

        now = time.monotonic()
        if want and now - heard_at > 1.0:
            want = False
            started = False
            check_until = now + 5.0
            next_poll = 0.0
            log("sbitx went quiet: PTT released")

        if use_exec:
            if want != exec_state:
                exec_state = want
                cmd = args.exec_down if want else args.exec_up
                if cmd:
                    subprocess.call(cmd, shell=True)
            continue

        if now < next_poll or not (want or now < check_until):
            continue
        if want:
            state = page.evaluate(JS_DOWN % {"started": "true" if started else "false"})
            if state == "tx":
                started = True
        else:
            state = page.evaluate(JS_UP)
        if state is None:
            state = "no Chromium tab: " + str(page.last_error)
            next_poll = now + 1.0
        else:
            # quick while something is still changing, relaxed once it has settled
            next_poll = now + (0.1 if state in ("starting", "busy", "stopped") else 0.25)
        if state != last_state or args.verbose:
            log("EchoLink:", state)
            last_state = state


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(0)
