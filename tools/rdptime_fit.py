#!/usr/bin/env python3
"""Fit demo 54 (RDPTIME.CSV) per config: clk/prim = a + b*lines + c*pixels (least squares over
the per-cell slopes, slope = median over reps of (clk(3n) - clk(n)) / 2n).
   python tools/rdptime_fit.py <RDPTIME.CSV> [other.csv]   (second file: same table, side by side)"""
import csv, statistics, sys


def cells(path):
    rows = {}
    for r in csv.DictReader(open(path)):
        if r['build'] == 'END' or not r.get('W'): continue
        k = (r['config'], int(r['W']), int(r['H']), r['prim'])
        rows.setdefault(k, {}).setdefault(int(r['N']), []).append(int(r['clk_delta']))
    out = {}
    for k, byn in rows.items():
        ns = sorted(n for n in byn if n)
        if len(ns) < 2: continue
        lo, hi = ns[0], ns[-1]
        out[k] = (statistics.median(byn[hi]) - statistics.median(byn[lo])) / (hi - lo)
    return out


def area(prim, w, h):
    # demo 54 triangles: right triangle, first line w wide shrinking to 0 -> ~w*h/2; rects w*h
    return w * h / 2 if prim == 'tri' else w * h


def fit(c):
    by = {}
    for (cfg, w, h, prim), s in c.items(): by.setdefault(cfg, []).append((1.0, h, area(prim, w, h), s))
    res = {}
    for cfg, pts in by.items():
        # normal equations 3x3
        A = [[sum(p[i] * p[j] for p in pts) for j in range(3)] for i in range(3)]
        y = [sum(p[i] * p[3] for p in pts) for i in range(3)]
        for i in range(3):
            piv = A[i][i]
            for j in range(i + 1, 3):
                f = A[j][i] / piv
                for kk in range(3): A[j][kk] -= f * A[i][kk]
                y[j] -= f * y[i]
        x = [0.0] * 3
        for i in (2, 1, 0): x[i] = (y[i] - sum(A[i][j] * x[j] for j in range(i + 1, 3))) / A[i][i]
        err = max(abs(x[0] + x[1] * p[1] + x[2] * p[2] - p[3]) / max(p[3], 1) for p in pts)
        res[cfg] = (x, err, len(pts))
    return res


files = sys.argv[1:]
fits = [fit(cells(f)) for f in files]
print('config          ' + ''.join(f'| base  /line  /px   maxerr ' for _ in files))
for cfg in fits[0]:
    line = f'{cfg:15s} '
    for fr in fits:
        if cfg in fr:
            (a, b, c), e, n = fr[cfg]
            line += f'| {a:5.1f} {b:5.2f} {c:5.2f} {100 * e:4.0f}% '
    print(line)
