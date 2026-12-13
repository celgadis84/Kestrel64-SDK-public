#!/usr/bin/env python3
"""Hot code set from an imiss profile: functions by misses with their size and the running
total of both, to see how much code a cache layout has to keep apart.

usage: tools/icset.py RAW ELF [--top N]   (RAW from prof_cpu.py --raw, misses or exec)
"""
import argparse
import collections
import subprocess


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('raw')
    ap.add_argument('elf')
    ap.add_argument('--top', type=int, default=60)
    ap.add_argument('--nm', default='llvm-nm')
    a = ap.parse_args()
    size, addr = {}, {}
    for line in subprocess.run([a.nm, '-S', a.elf], capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) == 4 and p[2] in 'tT':
            size[p[3]] = int(p[1], 16)
            addr[p[3]] = int(p[0], 16)
    per = collections.Counter()
    total = 0
    for line in open(a.raw):
        ad, cnt, fn = line.split(None, 2)
        per[fn.strip()] += int(cnt)
        total += int(cnt)
    cm = cs = 0
    print('%-28s %8s %6s %6s %7s %8s' % ('function', 'misses', 'size', 'index', 'cum%', 'cumsize'))
    for fn, n in per.most_common(a.top):
        s = size.get(fn, 0)
        cm += n
        cs += s
        print('%-28s %8d %6x %6x %6.1f%% %8x' % (fn[:28], n, s, addr.get(fn, 0) & 0x3FFF, 100.0 * cm / total, cs))


if __name__ == '__main__':
    main()
