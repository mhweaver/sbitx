#!/usr/bin/env python3
"""Send commands to a running sBitx over its own remote-control port (telnet, 8081).

    sim/ctl.py "freq 14074000" "mode FT8" "span 6K"     # commands, as typed in the app's text box
    sim/ctl.py "?SPAN"                                    # query a field by label

Each command goes in its own packet with a pause after it, because the app reads one
command per recv() and executes them from its UI tick.
"""
import socket
import sys
import time


def send(commands, host="127.0.0.1", port=8081, pause=0.4):
    out = []
    with socket.create_connection((host, port), timeout=5) as s:
        s.settimeout(0.5)
        time.sleep(0.5)
        for c in commands:
            s.sendall(c.encode() + b"\n")
            time.sleep(pause)
            try:
                out.append(s.recv(65536).decode(errors="replace"))
            except socket.timeout:
                out.append("")
    return out


if __name__ == "__main__":
    for cmd, reply in zip(sys.argv[1:], send(sys.argv[1:])):
        if cmd.startswith("?"):
            print(cmd, "->", reply.strip().splitlines()[-1] if reply.strip() else "")
