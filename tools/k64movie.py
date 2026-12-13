#!/usr/bin/env python3
"""Writes a kestrel64 input movie (.k64m) for a ROM: scripted pad presses, for headless tests.

  k64movie.py rom.z64 out.k64m [--polls N] [--ch 0] EVENT...

EVENT = BUTTONS@START+COUNT   BUTTONS: names joined with '|' (A B Z START UP DOWN LEFT RIGHT L R
                              CUP CDOWN CLEFT CRIGHT); START and COUNT in joybus polls.
        e.g.  R@10+1  A|R@40+30  (R pressed for one poll at poll 10; A and R held 30 polls from 40)

One poll = one pad read of the game (the SDK reads once per k64_pad_poll). The file holds one
sample per poll for the connector --ch (default 0); polls not covered by an event are idle.
Format (kestrel64 src/core/movie.hpp): 64-byte header "K64MOVIE", version 1, cold start flag,
ROM CRC1/CRC2 (header 0x10/0x14), tv, RDRAM MB, port mask, sample count, name; then 5-byte
samples (connector, buttons hi, buttons lo, stick X, stick Y). After the tape the host pad
returns. Playback needs the same ROM (CRCs): rebuild the movie after every ROM rebuild.
"""
import argparse, struct, sys

BTN = dict(A=0x8000, B=0x4000, Z=0x2000, START=0x1000, UP=0x0800, DOWN=0x0400, LEFT=0x0200, RIGHT=0x0100,
           L=0x0020, R=0x0010, CUP=0x0008, CDOWN=0x0004, CLEFT=0x0002, CRIGHT=0x0001)


def parse_event(s):
    b, rest = s.split("@")
    start, _, count = rest.partition("+")
    mask = 0
    for n in b.split("|"):
        mask |= BTN[n.strip().upper()]
    return mask, int(start), int(count or 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom")
    ap.add_argument("out")
    ap.add_argument("--polls", type=int, default=0, help="total polls (default: end of the last event + 1)")
    ap.add_argument("--ch", type=int, default=0)
    ap.add_argument("--ports", type=int, default=1, help="connector mask stored in the header")
    ap.add_argument("--tv", type=int, default=1)
    ap.add_argument("--rdram", type=int, default=8)
    ap.add_argument("events", nargs="*")
    a = ap.parse_args()
    rom = open(a.rom, "rb").read(0x40)
    if rom[:4] == bytes([0x80, 0x37, 0x12, 0x40]):       # z64 (big endian)
        h = rom
    elif rom[:4] == bytes([0x37, 0x80, 0x40, 0x12]):     # v64 (byte swapped)
        h = bytes(rom[i ^ 1] for i in range(len(rom)))
    else:
        sys.exit("unsupported ROM byte order")
    crc1, crc2 = struct.unpack(">II", h[0x10:0x18])
    name = h[0x20:0x34].rstrip(b"\0 ")
    ev = [parse_event(e) for e in a.events]
    total = a.polls or (max((s + c for _, s, c in ev), default=0) + 1)
    hdr = bytearray(64)
    hdr[0:8] = b"K64MOVIE"
    struct.pack_into("<I", hdr, 8, 1)
    struct.pack_into("<I", hdr, 0x0C, 1)
    struct.pack_into("<II", hdr, 0x10, crc1, crc2)
    hdr[0x18] = a.tv; hdr[0x19] = a.rdram; hdr[0x1A] = a.ports
    struct.pack_into("<Q", hdr, 0x1C, total)
    hdr[0x24:0x24 + len(name[:20])] = name[:20]
    body = bytearray()
    for p in range(total):
        m = 0
        for mask, s, c in ev:
            if s <= p < s + c:
                m |= mask
        body += bytes([a.ch, m >> 8, m & 255, 0, 0])
    open(a.out, "wb").write(bytes(hdr) + bytes(body))
    print("wrote %s: %d polls, crc %08x/%08x" % (a.out, total, crc1, crc2))


main()
