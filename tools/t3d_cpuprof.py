#!/usr/bin/env python3
"""Per-function CPU profile of one ROM in kestrel64 (local dev helper).

    t3d_cpuprof.py <rom.z64> <prog.elf> [--warmup 2] [--fields 60] [--port 9147] [--top 15]
                   [--wait name,name...]

Runs the ROM on the CPU interpreter (KESTREL_JIT=0: the PC sampler only sees what the
interpreter executes, and there it counts every retired instruction), advances --warmup
seconds, then profiles --fields VI fields. Buckets (16 B of physical PC) are mapped to
functions with llvm-nm on the ELF. Prints the hottest functions and a one-line summary:
instructions per field, and the share spent in the functions named by --wait (the
vblank / RSP / RDP wait loops), so busy = total - wait.
"""
import argparse, bisect, os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(__file__))
from prof_rsp import Tel, EXE


def symbols(elf):
    out = subprocess.run(['llvm-nm', '-n', '--defined-only', elf], capture_output=True, text=True).stdout
    syms = []
    for ln in out.splitlines():
        p = ln.split()
        if len(p) == 3 and p[1] in 'tTwW' and not p[2].startswith('$'):  # gcc's $L labels
            syms.append((int(p[0], 16) & 0x1FFFFFFF, p[2]))
    syms.sort()
    return [a for a, _ in syms], [n for _, n in syms]


def main():
    p = argparse.ArgumentParser()
    p.add_argument('rom')
    p.add_argument('elf')
    p.add_argument('--warmup', type=float, default=2)
    p.add_argument('--fields', type=int, default=60)
    p.add_argument('--port', type=int, default=9147)
    p.add_argument('--top', type=int, default=15)
    p.add_argument('--wait', default='')
    p.add_argument('--timeout', type=int, default=180)
    p.add_argument('--pad', help='buttons held from boot (e.g. cright), as t3d_ab.py --pad')
    p.add_argument('--func', help='also list the hottest 16-byte buckets inside this function')
    a = p.parse_args()
    addrs, names = symbols(a.elf)
    env = dict(os.environ, KESTREL_AUDIO='0', KESTREL_JIT='0')
    proc = subprocess.Popen([EXE, a.rom, '--port', str(a.port)], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        t = None
        for _ in range(100):
            try:
                t = Tel(a.port)
                t.q('status')
                break
            except OSError:
                time.sleep(0.1)
        if a.pad:
            t.q('pad.set', buttons=a.pad, stick_x=0, stick_y=0, polls=-1)
        t.q('frame.advance', fields=int(a.warmup * 60), timeout_ms=a.timeout * 1000)
        t.q('prof.start')
        t.q('frame.advance', fields=a.fields, timeout_ms=a.timeout * 1000)
        t.q('prof.stop')
        d = t.q('prof.cpu', top=1 << 20)
    finally:
        proc.kill()
        proc.wait()
    per = {}
    inner = []
    total = d.get('execTotal') or 1
    for e in d.get('hot', []):
        i = bisect.bisect_right(addrs, e['phys']) - 1
        n = names[i] if i >= 0 else '?'
        per[n] = per.get(n, 0) + e['count']
        if n == a.func:
            inner.append((e['count'], e['phys'] - addrs[i], e.get('disasm', '')))
    for c, off, dis in sorted(inner, reverse=True)[:20]:
        print('    %6.2f%%  %s+0x%x  %s' % (100.0 * c / total, a.func, off, dis))
    wait = set(w for w in a.wait.split(',') if w)
    waited = sum(v for k, v in per.items() if k in wait)
    for n, v in sorted(per.items(), key=lambda x: -x[1])[:a.top]:
        print('  %6.2f%%  %s%s' % (100.0 * v / total, n, '  [wait]' if n in wait else ''))
    print('ops/field %.0f  wait %.1f%%  busy %.1f%%  busy_ops/field %.0f' % (
        total / a.fields, 100.0 * waited / total, 100.0 * (total - waited) / total, (total - waited) / a.fields))


if __name__ == '__main__':
    main()
