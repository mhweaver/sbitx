#!/usr/bin/env python3
"""Pick a free public EchoLink proxy.

An EchoLink proxy carries the whole EchoLink conversation over one ordinary outgoing TCP
connection, for networks that cannot pass UDP ports 5198/5199 inwards. EchoLink publishes
the public ones, with "Ready" or "Busy" against each. This reads that list, opens a TCP
connection to a few of the Ready ones to see which answer and how fast, and prints the
quickest as "HOST PORT". Nothing about this station is sent anywhere.

  proxypick.py                 print "HOST PORT" of a proxy that answers
  proxypick.py --list          print every Ready proxy on the list instead
  proxypick.py --file F        read the list from a saved copy of the page
"""
import html
import os
import random
import re
import socket
import sys
import time
import urllib.request

LIST_URL = "https://www.echolink.org/proxylist.jsp"
PROBES = 8          # how many Ready proxies to try
PROBE_TIMEOUT = 3.0  # seconds for each to accept a connection

HOST_RE = re.compile(r"^(?=.{1,253}$)[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?(\.[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?)+$")


def cell_text(cell):
    return html.unescape(re.sub(r"<[^>]*>", "", cell)).replace("\xa0", " ").strip()


def parse(page):
    """The Ready proxies on the page, as (host, port, name)."""
    ready = []
    for row in re.findall(r"<tr[^>]*>(.*?)</tr>", page, re.S | re.I):
        cells = [cell_text(c) for c in re.findall(r"<td[^>]*>(.*?)</td>", row, re.S | re.I)]
        if len(cells) < 5 or cells[4] != "Ready":
            continue
        name, host, port = cells[0], cells[1], cells[2]
        # the list is somebody else's text that ends up in a configuration file
        if not HOST_RE.match(host) or not port.isdigit() or not 0 < int(port) < 65536:
            continue
        ready.append((host, int(port), name))
    return ready


def fetch():
    req = urllib.request.Request(LIST_URL, headers={"User-Agent": "proxypick"})
    with urllib.request.urlopen(req, timeout=20) as r:
        return r.read(4_000_000).decode("latin-1")


def answer_time(host, port):
    """Seconds the proxy takes to accept a connection, or None."""
    t = time.time()
    try:
        with socket.create_connection((host, port), timeout=PROBE_TIMEOUT):
            return time.time() - t
    except OSError:
        return None


def main():
    args = sys.argv[1:]
    try:
        saved = os.environ.get("ECHOLINK_PROXY_LIST")  # a saved copy, for testing
        if "--file" in args:
            saved = args[args.index("--file") + 1]
        if saved:
            with open(saved, encoding="latin-1") as f:
                page = f.read()
        else:
            page = fetch()
    except (OSError, IndexError) as e:
        sys.exit("proxypick: cannot read the proxy list (%s): %s" % (LIST_URL, e))
    ready = parse(page)
    if not ready:
        sys.exit("proxypick: no proxy on the list is marked Ready (or the page has changed)")
    if "--list" in args:
        for host, port, name in ready:
            print(host, port, name)
        return
    best = None
    for host, port, name in random.sample(ready, min(PROBES, len(ready))):
        t = answer_time(host, port)
        print("proxypick: %-40s %s" % ("%s:%d" % (host, port),
                                      "no answer" if t is None else "%3.0f ms" % (t * 1000)),
              file=sys.stderr)
        if t is not None and (best is None or t < best[0]):
            best = (t, host, port)
    if best is None:
        sys.exit("proxypick: none of the Ready proxies tried accepted a connection")
    print(best[1], best[2])


if __name__ == "__main__":
    main()
