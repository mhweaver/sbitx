#!/usr/bin/env python3
"""Watch EchoLink's own network traffic for a while and say which way it flows.

    sudo echolink/netcheck.py [SECONDS]       (default 45; run by echolink/svx.sh net)
    echolink/netcheck.py --classify ADDRESS   (is this a public address?)

SvxLink talks to an EchoLink station over UDP ports 5198 (audio) and 5199 (control).
A connection that stays at CONNECTING means SvxLink's request went out and no answer
came back. This counts the packets in each direction, so the two cases can be told
apart: nothing coming back (router, provider, or the far station not answering), or
answers arriving that SvxLink then ignores.

Standard library only. Needs root, because it reads packets off the network interface.
"""
import collections
import ipaddress
import re
import socket
import struct
import subprocess
import sys
import time

PORTS = {5198: "audio", 5199: "control"}
PACKET_OUTGOING = 4


def local_addresses():
    """This machine's own IPv4 addresses: a packet from one of them is one we sent."""
    found = {"127.0.0.1"}
    try:
        out = subprocess.run(["ip", "-4", "-o", "addr", "show"], capture_output=True, text=True).stdout
        found |= set(re.findall(r"inet (\d+\.\d+\.\d+\.\d+)", out))
    except OSError:
        pass
    try:
        # the address used for the default route (connecting a UDP socket sends nothing)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect(("192.0.2.1", 9))
            found.add(probe.getsockname()[0])
    except OSError:
        pass
    return found


def classify(address):
    try:
        ip = ipaddress.ip_address(address)
    except ValueError:
        return "not an address"
    if ip in ipaddress.ip_network("100.64.0.0/10"):
        return "PROVIDER NAT (100.64.x.x): the provider shares one public address between customers"
    if ip.is_private:
        return "PRIVATE: there is a second router between this one and the internet"
    return "public"


def watch(seconds, include_lo=False):
    try:
        # ETH_P_ALL: a socket asking for IPv4 only is not shown the packets we send
        s = socket.socket(socket.AF_PACKET, socket.SOCK_DGRAM, socket.ntohs(0x0003))
    except PermissionError:
        sys.exit("netcheck: needs root (run it with sudo)")
    s.settimeout(1.0)
    flows = collections.Counter()
    mine = local_addresses()
    end = time.time() + seconds
    while time.time() < end:
        try:
            data, addr = s.recvfrom(65535)
        except socket.timeout:
            continue
        if addr[1] != 0x0800 or (addr[0] == "lo" and not include_lo):
            continue
        if addr[0] == "lo" and addr[2] == PACKET_OUTGOING:
            continue  # loopback shows every packet twice
        if len(data) < 28 or data[0] >> 4 != 4 or data[9] != 17:
            continue  # not IPv4 UDP
        if struct.unpack("!H", data[6:8])[0] & 0x1FFF:
            continue  # not the first fragment: no UDP header in it
        ihl = (data[0] & 15) * 4
        sport, dport = struct.unpack("!HH", data[ihl:ihl + 4])
        src, dst = socket.inet_ntoa(data[12:16]), socket.inet_ntoa(data[16:20])
        if src in mine or addr[2] == PACKET_OUTGOING:
            if dport in PORTS:
                flows[("sent", dst, dport, sport)] += 1
        elif sport in PORTS or dport in PORTS:
            flows[("received", src, sport, dport)] += 1
    return flows


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "--classify":
        print(classify(sys.argv[2]))
        return
    args = [a for a in sys.argv[1:] if a != "--lo"]
    seconds = int(args[0]) if args else 45
    print(f"   watching UDP ports 5198 and 5199 for {seconds} s ...", flush=True)
    flows = watch(seconds, include_lo="--lo" in sys.argv)
    sent = sum(n for k, n in flows.items() if k[0] == "sent")
    received = sum(n for k, n in flows.items() if k[0] == "received")
    for (way, peer, peer_port, local_port), n in sorted(flows.items()):
        if way == "sent":
            print(f"   sent     {n:4d} to   {peer} port {peer_port} ({PORTS.get(peer_port, '?')}), from local port {local_port}")
        else:
            print(f"   received {n:4d} from {peer} port {peer_port}, to local port {local_port} ({PORTS.get(local_port, '?')})")
    print(f"   total: {sent} sent, {received} received")
    if sent == 0 and received == 0:
        print("   RESULT: no EchoLink traffic at all. SvxLink did not try to connect in this time\n"
              "           (not logged in, no station to dial, or it is using a proxy).")
    elif received == 0:
        print("   RESULT: requests go out and NOTHING comes back. SvxLink is not at fault. Either the\n"
              "           answers are stopped on the way in (router or provider), or the far station\n"
              "           does not answer this callsign.")
    else:
        peers_out = {k[1] for k in flows if k[0] == "sent"}
        peers_in = {k[1] for k in flows if k[0] == "received"}
        if peers_in - peers_out:
            print("   RESULT: packets arrive from an address SvxLink did not dial:", ", ".join(sorted(peers_in - peers_out)))
        else:
            print("   RESULT: answers DO arrive. If SvxLink still shows CONNECTING, the fault is on this Pi.")


if __name__ == "__main__":
    main()
