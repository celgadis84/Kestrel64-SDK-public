#!/usr/bin/env python3
"""I-cache aliasing from an imiss profile (prof_cpu.py --metric imiss --raw FILE).

The VR4300 I-cache is 16 KB direct-mapped with 32-byte lines: code whose physical addresses
agree in bits 5-13 shares a line. This groups the misses by line index and names the owners
fighting over each one ('?' owners are split by 1 KB of physical address, so native code in a
code buffer shows where it lies). Prints the hottest indexes and the owner pairs that collide
most (misses at indexes where both own at least a fifth of them).

usage: tools/icalias.py RAW [--top N]
"""
import argparse
import collections


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('raw')
    ap.add_argument('--top', type=int, default=25)
    a = ap.parse_args()
    idx = collections.defaultdict(collections.Counter)
    total = 0
    for line in open(a.raw):
        addr, cnt, fn = line.split(None, 2)
        addr, cnt, fn = int(addr, 16), int(cnt), fn.strip()
        if fn == '?':
            fn = '?%x' % (addr & ~0x3FF)
        idx[(addr >> 5) & 0x1FF][fn] += cnt
        total += cnt
    print('imiss total %d' % total)
    rows = sorted(idx.items(), key=lambda kv: -sum(kv[1].values()))
    print('hottest line indexes (index*32, misses, owners):')
    for i, c in rows[:a.top]:
        s = sum(c.values())
        own = ', '.join('%s %d%%' % (f, 100 * n // s) for f, n in c.most_common(4))
        print('  %04x %7d  %s' % (i * 32, s, own))
    pairs = collections.Counter()
    for i, c in idx.items():
        s = sum(c.values())
        big = [f for f, n in c.items() if n * 5 >= s]
        for x in range(len(big)):
            for y in range(x + 1, len(big)):
                pairs[tuple(sorted((big[x], big[y])))] += s
    print('colliding pairs (misses at the indexes both share):')
    for (x, y), n in pairs.most_common(a.top):
        print('  %7d %5.2f%%  %s / %s' % (n, 100.0 * n / total, x, y))


if __name__ == '__main__':
    main()
