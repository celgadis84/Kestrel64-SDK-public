#!/usr/bin/env python3
"""I-cache layout simulator and link-order search for the VR4300's 16 KB direct-mapped I-cache.

Input: a line trace from kestrel64 (KESTREL_ITRACE=<file>: physical line numbers, a new entry
each time instruction fetch moves to another 32-byte line, written at prof.stop; prof_cpu.py
--fields does start/stop) and the link map (.map, lld -Map) of the ELF that produced it.

The unit of placement is the linker's input section (one per function with -ffunction-sections,
or a whole named section such as .text.hot.x). The model lays .text out the way lld does with
--symbol-ordering-file: input-section descriptions of the script in order (boot, .text.hot*,
.text/.text.*, .coldtext, vectors), and inside each one the sections holding a listed symbol
first (by the first listed position among their symbols, locals included), then the others in
input order, each at its own alignment. Trace lines inside a section move with it; the rest
(code generated at run time on the heap, vectors) stay put. A section aligned to less than a
line changes phase when moved; its lines are then mapped through their first byte (approximate:
build with -falign-functions=32 for an exact model).

  icsim.py TRACE MAP                        misses of the traced layout (checks the model)
  icsim.py TRACE MAP --order FILE           misses with this order file
  icsim.py TRACE MAP --search OUT           searches an order (hot units by density, then moves
         [--keep N] [--rounds R]            of single units while the simulated misses drop),
                                            writes it to OUT
  icsim.py TRACE MAP --check NEWMAP --order FILE   compares the model's layout with a real link
"""
import argparse
import re
import sys
import time

import numpy as np

ISD = [('boot', lambda s: s == '.text.boot'),
       ('hot', lambda s: s == '.text.hot' or s.startswith('.text.hot.')),
       ('text', lambda s: s == '.text' or s.startswith('.text.')),
       ('cold', lambda s: s == '.coldtext')]


def isd_of(sec):
    for i, (_, f) in enumerate(ISD):
        if f(sec):
            return i
    return len(ISD)                  # .text.vec / .text.exc: after everything


def parse_map(path):
    """Input sections of the .text output section: list of dicts (addr, size, align, key, isd, syms)."""
    units = []
    text0 = None
    in_text = False
    rx = re.compile(r'^\s*([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+(\d+)(\s+)(.*)$')
    for line in open(path, encoding='latin-1'):
        m = rx.match(line)
        if not m:
            continue
        vma, size, align, ind, rest = int(m.group(1), 16), int(m.group(3), 16), int(m.group(4)), len(m.group(5)), m.group(6).strip()
        if ind == 1:                  # output section
            in_text = rest == '.text'
            if in_text:
                text0 = vma
            continue
        if not in_text:
            continue
        if ind <= 9 and ':(' in rest:  # input section
            sec = rest[rest.rindex(':(') + 2:-1]
            units.append({'addr': vma & 0x1FFFFFFF, 'size': size, 'align': align, 'key': rest,
                          'sec': sec, 'isd': isd_of(sec), 'syms': []})
        elif ind > 9 and units and not rest.startswith(('$', '.L')) and '=' not in rest:
            units[-1]['syms'].append(rest)
    return units, text0 & 0x1FFFFFFF


class Model:
    def __init__(self, trace, mapfile, inmap=None):
        self.u, self.text0 = parse_map(mapfile)
        self.n = len(self.u)
        # input order (the place of a section no order lists): the traced map's own order is that
        # only if it was linked without an order file; else a map linked with an empty one gives it
        if inmap:
            rk = {u['key']: k for k, u in enumerate(parse_map(inmap)[0])}
            self.irank = [rk.get(u['key'], 1 << 30) for u in self.u]
        else:
            self.irank = list(range(self.n))
        self.addr = np.array([u['addr'] for u in self.u], dtype=np.int64)
        self.size = np.array([u['size'] for u in self.u], dtype=np.int64)
        tr = np.fromfile(trace, dtype='<u4').astype(np.int64)
        byte = tr * 32
        ends = self.addr + self.size
        # owner: the last unit starting at or before the line's last byte that the line reaches
        fi = np.searchsorted(self.addr, byte + 31, side='right') - 1
        ok = (fi >= 0)
        fi0 = np.maximum(fi, 0)
        ok &= (byte < ends[fi0]) & (self.size[fi0] > 0)
        # a line whose last unit is empty or ends before it: try the unit holding its first byte
        fj = np.searchsorted(self.addr, byte, side='right') - 1
        fj0 = np.maximum(fj, 0)
        okj = ~ok & (fj >= 0) & (byte < ends[fj0]) & (self.size[fj0] > 0)
        fi = np.where(ok, fi, np.where(okj, fj, -1))
        self.tr = tr
        self.fn = fi
        self.fixed = fi < 0
        f0 = np.maximum(fi, 0)
        # byte offset of the line's first byte inside its unit (clamped at the unit start)
        self.boff = np.where(self.fixed, 0, np.maximum(byte, self.addr[f0]) - self.addr[f0])
        self.heat = np.bincount(fi[fi >= 0], minlength=self.n)
        # symbol -> units holding it (static functions of the same name in several files)
        self.sym2u = {}
        for i, u in enumerate(self.u):
            for s in u['syms']:
                self.sym2u.setdefault(s, []).append(i)

    def name(self, i):
        u = self.u[i]
        return u['syms'][0] if u['syms'] else u['key']

    def layout(self, order):
        """Start address per unit for an order file (list of symbol names), lld's rules."""
        prio = {}
        for p, s in enumerate(order):
            for i in self.sym2u.get(s, ()):
                prio.setdefault(i, p)
        groups = [[] for _ in range(len(ISD) + 1)]
        for i, u in enumerate(self.u):
            groups[u['isd']].append(i)
        new = self.addr.copy()
        a = self.text0
        for g in groups:
            listed = sorted((i for i in g if i in prio), key=lambda i: (prio[i], self.irank[i]))
            rest = sorted((i for i in g if i not in prio), key=lambda i: self.irank[i])
            for i in listed + rest:
                al = max(self.u[i]['align'], 1)
                a = (a + al - 1) // al * al
                new[i] = a
                a += self.size[i]
        return new

    def lines(self, new):
        if new is None:
            return self.tr
        f0 = np.maximum(self.fn, 0)
        return np.where(self.fixed, self.tr, (new[f0] + self.boff) // 32)

    def misses(self, new=None):
        lines = self.lines(new)
        idx = (lines & 511).astype(np.int16)
        o = np.argsort(idx, kind='stable')      # radix sort on 16-bit keys
        si, sl = idx[o], lines[o]
        same = si[1:] == si[:-1]
        return int(np.count_nonzero(sl[1:][same] != sl[:-1][same]) + np.unique(si).size)

    def per_owner(self, new=None):
        lines = self.lines(new)
        idx = (lines & 511).astype(np.int16)
        o = np.argsort(idx, kind='stable')
        si, sl, sf = idx[o], lines[o], self.fn[o]
        m = np.ones(len(o), dtype=bool)
        m[1:] = (si[1:] != si[:-1]) | (sl[1:] != sl[:-1])
        return np.bincount(np.where(sf[m] >= 0, sf[m], self.n), minlength=self.n + 1)


_wmd = None


def _winit(trace, mapfile, inmap):
    global _wmd
    _wmd = Model(trace, mapfile, inmap)


def _weval(order):
    return _wmd.misses(_wmd.layout(order))


def search(md, keep, rounds, seed_order, pool):
    hot = [int(i) for i in np.argsort(-md.heat) if md.heat[i] > 0 and md.u[i]['syms']][:keep]
    nm = lambda o: [md.name(i) for i in o]
    # start: by density (fetched lines per byte), the I-cache classic; or the given order's ranks
    order = sorted(hot, key=lambda i: -md.heat[i] / max(md.size[i], 1))
    best = md.misses(md.layout(nm(order)))
    sys.stderr.write('density order: %d misses\n' % best)
    if seed_order:
        rank = {s: k for k, s in enumerate(seed_order)}
        o2 = sorted(hot, key=lambda i: min((rank.get(s, 1 << 30) for s in md.u[i]['syms']), default=1 << 30))
        m2 = md.misses(md.layout(nm(o2)))
        sys.stderr.write('seed order: %d misses\n' % m2)
        if m2 < best:
            order, best = o2, m2
    t0 = time.time()
    for r in range(rounds):
        improved = False
        for f in sorted(order, key=lambda i: -md.heat[i]):
            k = order.index(f)
            base = order[:k] + order[k + 1:]
            cands = [base[:p] + [f] + base[p:] for p in range(len(base) + 1) if p != k]
            ms = pool.map(_weval, [nm(o) for o in cands]) if pool else [md.misses(md.layout(nm(o))) for o in cands]
            cand = None
            for o, m in zip(cands, ms):
                if m < best:
                    best, cand = m, o
            if cand:
                order = cand
                improved = True
                sys.stderr.write('  round %d: %s -> pos %d, %d misses (%.0fs)\n'
                                 % (r, md.name(f), order.index(f), best, time.time() - t0))
        if not improved:
            break
    return nm(order), best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('trace')
    ap.add_argument('map')
    ap.add_argument('--order')
    ap.add_argument('--inmap', help='map of the same objects linked with an empty order file (input order)')
    ap.add_argument('--search')
    ap.add_argument('--check', help='real link map built with --order: compare its layout with the model')
    ap.add_argument('--keep', type=int, default=48)
    ap.add_argument('--rounds', type=int, default=3)
    ap.add_argument('--top', type=int, default=20)
    ap.add_argument('--jobs', type=int, default=6, help='worker processes evaluating candidate orders')
    a = ap.parse_args()
    md = Model(a.trace, a.map, a.inmap)
    t = time.time()
    print('trace %d lines, %d in .text units; traced layout: %d misses (%.2fs/eval)'
          % (md.tr.size, int(np.count_nonzero(~md.fixed)), md.misses(), time.time() - t))
    order = [l.strip() for l in open(a.order) if l.strip()] if a.order else None
    new = None
    if order is not None:
        new = md.layout(order)
        print('order %s: %d misses' % (a.order, md.misses(new)))
    if a.check:
        real, _ = parse_map(a.check)
        rk = {u['key']: u['addr'] for u in real}
        bad = [(md.u[i]['key'], new[i], rk[md.u[i]['key']]) for i in range(md.n)
               if md.u[i]['key'] in rk and md.heat[i] and rk[md.u[i]['key']] != new[i]]
        print('check: %d hot units placed elsewhere than modelled' % len(bad))
        for k, m, r in bad[:10]:
            print('  %s model %x real %x' % (k, m, r))
    if a.search:
        pool = None
        if a.jobs > 1:
            import multiprocessing
            pool = multiprocessing.Pool(a.jobs, _winit, (a.trace, a.map, a.inmap))
        order, m = search(md, a.keep, a.rounds, order, pool)
        with open(a.search, 'w') as f:
            f.write('\n'.join(order) + '\n')
        new = md.layout(order)
        print('search: %d misses -> %s' % (m, a.search))
    po = md.per_owner(new)
    for i in np.argsort(-po)[:a.top]:
        print('  %8d  %s' % (po[i], md.name(i) if i < md.n else '(fixed: generated code, vectors)'))


if __name__ == '__main__':
    main()
