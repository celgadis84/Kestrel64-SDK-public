#!/usr/bin/env python3
"""heapmap.py ELF [--port P] [--png OUT.png] [--every S --n N] [--heap SYM ...] : memory map of a running SDK ROM, from outside.

Reads the RDRAM of a running kestrel64 (telemetry `mem.read`, coherent with the D$) and walks the headers of the default heap
(src/rt/heap.c: g_heap + g_extra) and of any other k64_heap_t named with --heap (a pool's own heap). The ROM needs no debug build,
only its ELF. Prints one line per snapshot (used, free, largest free block, holes) and, with --png:
  - one snapshot: the whole RDRAM, 512 pixels per row, 64..256 bytes per pixel, address growing left to right, top to bottom;
  - --n > 1: one row band per snapshot (time goes down), to see the holes grow.
Colours: grey = outside the heaps (code, data, framebuffers, zones), blue = used (darker = bigger block), green = free,
bright green = the largest free block."""
import argparse
import json
import os
import re
import struct
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from prof_rsp import Tel  # noqa: E402

NM = os.environ.get('NM', r'C:\msys64\clang64\bin\llvm-nm.exe')


def read(t, addr, n):
    """RDRAM bytes [addr, addr + n) as the CPU sees them"""
    out = b''
    while n:
        k = min(n, 0x40000)
        t.id += 1
        j = json.dumps({'id': t.id, 'cmd': 'mem.read', 'args': {'region': 'RDRAM', 'addr': addr, 'len': k, 'coherent': 1}}).encode()
        pl = struct.pack('<I', len(j)) + j
        t.s.sendall(struct.pack('<I', len(pl)) + pl)
        r = t.recv(struct.unpack('<I', t.recv(4))[0])
        b = r[4 + struct.unpack('<I', r[:4])[0]:]      # binary blob after the JSON
        if len(b) < k:
            sys.exit('mem.read: %s' % r[4:204])
        out += b[:k]
        addr += k
        n -= k
    return out


def walk(m, base, end):
    """[(address, bytes, used)] of one heap region; stops at the sentinel"""
    res, p = [], base
    while p < end - 16:
        sz = struct.unpack_from('>I', m, (p & 0x1FFFFFFF) + 4)[0]
        s = sz & ~1
        if s < 32 or s & 15 or p + s > end:
            return res, False
        res.append((p & 0x1FFFFFFF, s, sz & 1))
        p += s
    return res, True


def snapshot(t, size, syms, names):
    m = read(t, 0, size)
    regs = []
    for n in names:
        a = syms.get(n)
        if a is None:
            continue
        a &= 0x1FFFFFFF
        cnt = struct.unpack_from('>I', m, syms['g_nextra'] & 0x1FFFFFFF)[0] if n == 'g_extra' and 'g_nextra' in syms else 1
        for i in range(min(cnt, 8)):
            b, e = struct.unpack_from('>II', m, a + i * (12 + 32 * 4))
            if 0x80000000 <= b < e <= 0x80000000 + size:
                blk, ok = walk(m, b, e)
                regs.append((n if cnt == 1 and n != 'g_extra' else '%s[%d]' % (n, i), b & 0x1FFFFFFF, e & 0x1FFFFFFF, blk, ok))
    return m, regs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('elf')
    ap.add_argument('--port', type=int, default=9128)
    ap.add_argument('--png')
    ap.add_argument('--every', type=float, default=2.0, help='seconds between snapshots')
    ap.add_argument('--n', type=int, default=1)
    ap.add_argument('--heap', action='append', default=[], help='another k64_heap_t symbol (a pool)')
    ap.add_argument('--size', type=lambda x: int(x, 0), default=0x800000)
    ap.add_argument('--holes', type=int, default=0, help='list the N blocks in use that sit between the biggest holes')
    a = ap.parse_args()
    syms = {}
    for l in subprocess.run([NM, a.elf], capture_output=True, text=True).stdout.split('\n'):
        m = re.match(r'^([0-9a-f]+) \w (\S+)$', l)
        if m:
            syms.setdefault(m.group(2), int(m.group(1), 16))
    t = Tel(a.port)
    rows = []
    for k in range(a.n):
        if k:
            time.sleep(a.every)
        _, regs = snapshot(t, a.size, syms, ['g_heap', 'g_extra'] + a.heap)
        main_ = [r for r in regs if r[0].startswith('g_')]
        if not main_:
            sys.exit('heapmap: no default heap yet (or no g_heap in the ELF)')
        free = [b for r in main_ for b in r[3] if not b[2]]
        used = [b for r in main_ for b in r[3] if b[2]]
        big = max((b[1] for b in free), default=0)
        print('%3d used %5d KB in %5d blocks | free %4d KB in %4d holes, largest %4d KB, under 4 KB: %3d KB%s' % (
            k, sum(b[1] for b in used) >> 10, len(used), sum(b[1] for b in free) >> 10, len(free), big >> 10,
            sum(b[1] for b in free if b[1] < 4096) >> 10, '' if all(r[4] for r in regs) else '  (chain cut: changed while reading)'), flush=True)
        for r in regs:
            if not r[0].startswith('g_'):
                f = [b[1] for b in r[3] if not b[2]]
                print('      %-10s %4d KB: free %4d KB, largest %4d KB' % (r[0], (r[2] - r[1]) >> 10, sum(f) >> 10, max(f, default=0) >> 10))
        rows.append(regs)
    if a.holes:
        cand = []
        for r in rows[-1]:
            b = r[3]
            for i in range(1, len(b) - 1):
                if b[i][2] and not b[i - 1][2] and not b[i + 1][2]:
                    cand.append((min(b[i - 1][1], b[i + 1][1]), b[i]))
        for g, b in sorted(cand, reverse=True)[:a.holes]:
            print('pin %08x %6d B keeps holes of >= %d B apart' % (0x80000000 | b[0] + 16, b[1], g))
    if a.png:
        from PIL import Image, ImageDraw
        W = 512 if a.n == 1 else 1024
        bpp = 64 if a.n == 1 else a.size // W
        H = a.size // (W * bpp) if a.n == 1 else 8
        im = Image.new('RGB', (W, H * len(rows)), (70, 70, 70))
        px = im.load()
        for k, regs in enumerate(rows):
            frees = [b for r in regs for b in r[3] if not b[2]]
            top = max(frees, key=lambda b: b[1])[0] if frees else -1
            fr, us = bytearray(a.size // bpp), [None] * (a.size // bpp)
            acc = {}
            for r in regs:
                for ad, s, u in r[3]:
                    for q in range(ad // bpp, (ad + s - 1) // bpp + 1):
                        n = min(ad + s, (q + 1) * bpp) - max(ad, q * bpp)
                        c = (40, 80, 255 if s < 1024 else 200 if s < 16384 else 130) if u else ((90, 255, 90) if ad == top else (0, 160, 60))
                        e = acc.setdefault(q, [0, 0, 0, 0])
                        for j in range(3):
                            e[j] += c[j] * n
                        e[3] += n
            for q, e in acc.items():
                c = tuple(int(e[j] / e[3]) for j in range(3))
                if a.n == 1:
                    px[q % W, q // W] = c
                else:
                    for y in range(H):
                        px[q, k * H + y] = c
        if a.n == 1:
            im = im.resize((W * 2, H * 2), Image.NEAREST)
        im.save(a.png)
        print('map -> %s' % a.png)


if __name__ == '__main__':
    main()
