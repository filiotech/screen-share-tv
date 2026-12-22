#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Checks whether a receiver is visible on the local network, the way an iPhone
looks for it: by sending mDNS (Bonjour) queries for _airplay._tcp and
_raop._tcp and printing what answers.

Standard library only. Run it on a computer on the same Wi-Fi as the Fire TV:

    python3 scripts/check-discovery.py                  # ask the whole network
    python3 scripts/check-discovery.py --to 192.168.1.50   # also ask one device directly
    python3 scripts/check-discovery.py --interface 192.168.1.20  # pick the network card

It only sends standard discovery questions and prints the answers.
"""

import argparse
import socket
import struct
import time

MDNS_GROUP = ("224.0.0.251", 5353)
SERVICES = ["_airplay._tcp.local", "_raop._tcp.local"]
TYPE_A, TYPE_PTR, TYPE_TXT, TYPE_AAAA, TYPE_SRV = 1, 12, 16, 28, 33


def encode_name(name):
    out = b""
    for label in name.rstrip(".").split("."):
        raw = label.encode("utf-8")
        out += bytes([len(raw)]) + raw
    return out + b"\x00"


def build_query(names, qtype):
    # Sent from an ephemeral port, so responders answer by unicast (RFC 6762 6.7).
    header = struct.pack("!HHHHHH", 0, 0, len(names), 0, 0, 0)
    questions = b"".join(encode_name(n) + struct.pack("!HH", qtype, 0x8001) for n in names)
    return header + questions


def read_name(data, offset):
    labels, jumped, end = [], False, offset
    for _ in range(128):
        length = data[offset]
        if length == 0:
            offset += 1
            break
        if length & 0xC0 == 0xC0:
            pointer = ((length & 0x3F) << 8) | data[offset + 1]
            if not jumped:
                end = offset + 2
            jumped = True
            offset = pointer
            continue
        labels.append(data[offset + 1:offset + 1 + length].decode("utf-8", "replace"))
        offset += 1 + length
    return ".".join(labels), (end if jumped else offset)


def parse(data):
    _id, _flags, qd, an, ns, ar = struct.unpack("!HHHHHH", data[:12])
    offset = 12
    for _ in range(qd):
        _, offset = read_name(data, offset)
        offset += 4
    records = []
    for _ in range(an + ns + ar):
        name, offset = read_name(data, offset)
        rtype, _rclass, _ttl, length = struct.unpack("!HHIH", data[offset:offset + 10])
        offset += 10
        rdata = data[offset:offset + length]
        if rtype == TYPE_PTR:
            value = read_name(data, offset)[0]
        elif rtype == TYPE_SRV:
            port = struct.unpack("!H", rdata[4:6])[0]
            value = (port, read_name(data, offset + 6)[0])
        elif rtype == TYPE_TXT:
            value, i = [], 0
            while i < len(rdata):
                n = rdata[i]
                value.append(rdata[i + 1:i + 1 + n].decode("utf-8", "replace"))
                i += 1 + n
        elif rtype == TYPE_A:
            value = socket.inet_ntoa(rdata)
        elif rtype == TYPE_AAAA:
            value = socket.inet_ntop(socket.AF_INET6, rdata)
        else:
            value = None
        records.append((name, rtype, value))
        offset += length
    return records


def ask(sock, packet, targets, seconds):
    for target in targets:
        sock.sendto(packet, target)
    records, deadline = [], time.time() + seconds
    while time.time() < deadline:
        sock.settimeout(max(0.05, deadline - time.time()))
        try:
            data, sender = sock.recvfrom(9000)
        except socket.timeout:
            break
        try:
            records += [(sender[0],) + r for r in parse(data)]
        except (IndexError, struct.error, UnicodeError):
            pass
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--to", help="also ask this device directly (its IPv4 address)")
    parser.add_argument("--interface", help="local IPv4 address of the network card to use")
    parser.add_argument("--seconds", type=float, default=3.0)
    args = parser.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 255)
    if args.interface:
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(args.interface))
        sock.bind((args.interface, 0))
    else:
        sock.bind(("", 0))
    targets = [MDNS_GROUP] + ([(args.to, 5353)] if args.to else [])

    records = ask(sock, build_query(SERVICES, TYPE_PTR), targets, args.seconds)
    instances = sorted({(r[3], r[0]) for r in records if r[2] == TYPE_PTR and r[1] in SERVICES})
    if not instances:
        print("No receiver answered. Check that the app is open on the TV, that both devices are")
        print("on the same network, and that the router does not block multicast (client isolation).")
        return 1

    # Ask for the details of each instance, in case they were not in the first answer.
    names = [name for name, _ in instances]
    records += ask(sock, build_query(names, 255), targets, args.seconds)

    # The same record often arrives several times (multicast and direct answers).
    unique = []
    for _, rname, rtype, value in records:
        item = (rname, rtype, tuple(value) if isinstance(value, list) else value)
        if item not in unique:
            unique.append(item)

    for name, sender in instances:
        print(f"{name}  (answered by {sender})")
        for rname, rtype, value in unique:
            if rname != name:
                continue
            if rtype == TYPE_SRV:
                print(f"  port {value[0]} on host {value[1]}")
                for host, htype, addr in unique:
                    if host == value[1] and htype in (TYPE_A, TYPE_AAAA):
                        print(f"  address {addr}")
            elif rtype == TYPE_TXT:
                for entry in value:
                    key, _, val = entry.partition("=")
                    shown = val if len(val) <= 24 else val[:20] + "..."
                    print(f"  {key} = {shown}")
        print()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
