#!/usr/bin/env python3
"""tiny3d A/B over all examples in kestrel64 (local dev helper).

    t3d_ab.py [names...] [--warmup 3] [--fields 120] [--port 9146] [--pad cright]

A = build/aside/a_<name>.z64 (tiny3d on libdragon), B = build/compat/t3d_<name>.z64. Per
ROM: start kestrel64 on a private port, advance --warmup s, reset rdp.stats, advance
--fields fields, read rdp.stats and grab the VI image (build/ab/<side>_<name>.png). Prints
one line per example: ms/flip, RSP and RDP busy, CPU idle and triangles per flip for both
sides, plus the share of pixels that differ by more than 24 levels in some channel.
Optional --csv appends the rows to a file.
"""
import argparse, json, os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(__file__))
from prof_rsp import Tel, EXE

ROOT = os.path.join(os.path.dirname(__file__), '..', 'build')


def q_blob(t, cmd, **args):
    """Tel.q that also returns the binary blob after the JSON."""
    t.id += 1
    req = {'id': t.id, 'cmd': cmd}
    if args:
        req['args'] = args
    j = json.dumps(req).encode()
    payload = struct.pack('<I', len(j)) + j
    t.s.sendall(struct.pack('<I', len(payload)) + payload)
    (total,) = struct.unpack('<I', t.recv(4))
    p = t.recv(total)
    (jl,) = struct.unpack('<I', p[:4])
    r = json.loads(p[4:4 + jl].decode())
    if not r.get('ok'):
        raise RuntimeError(r.get('error'))
    return r.get('data', {}), p[4 + jl:]


def run(a, rom, png):
    env = dict(os.environ, KESTREL_AUDIO='0')
    if a.timing:
        env['KESTREL_RSP_TIMING'] = '1'
    proc = subprocess.Popen([EXE, rom, '--port', str(a.port)], env=env,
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
        if t is None:
            raise ConnectionError('telemetry did not come up')
        if a.pad:
            t.q('pad.set', buttons=a.pad, stick_x=0, stick_y=0, polls=-1)
        t.q('frame.advance', fields=int(a.warmup * 60), timeout_ms=a.timeout * 1000)
        t.q('rdp.stats.reset')
        if a.timing:
            t.q('prof.reset')
        t.q('frame.advance', fields=a.fields, timeout_ms=a.timeout * 1000)
        d = t.q('rdp.stats')
        tm = t.q('rsp.regs').get('timing', {}) if a.timing else {}
        img = None
        try:
            meta, blob = q_blob(t, 'vi.capture')
            from PIL import Image
            img = Image.frombytes('RGBA', (meta['width'], meta['height']), blob).convert('RGB')
            img.save(png)
        except Exception as e:
            print(f'  capture failed: {e}', file=sys.stderr)
        g = dict(d.get('guest', {}))
        flips = max(d.get('flips', 0), 1)
        g['flips'] = d.get('flips', 0)
        if tm.get('cycles'):    # modelled RSP time (stalls, dual issue, DMA waits) per guest second
            win = a.fields / 59.94 * 62.5e6
            g['rspRunPct'] = 100.0 * tm['cycles'] / win
            g['rspDmaPct'] = 100.0 * tm.get('dmaStall', 0) / win
        g['tris'] = sum(v for k, v in d.get('ops', {}).items() if k.startswith('TRI')) / flips
        return g, img
    finally:
        proc.kill()
        proc.wait()


def measure(a, rom, png):
    if not os.path.exists(rom):
        return None, None
    for _ in range(3):        # kestrel64 sometimes dies mid-run over telemetry: retry
        try:
            return run(a, rom, png)
        except (ConnectionError, OSError, RuntimeError) as e:
            err = e
    print(f'  {os.path.basename(rom)}: {err}', file=sys.stderr)
    return None, None


def diff(ia, ib):
    if ia is None or ib is None:
        return '-'
    if ia.size != ib.size:
        return 'size'
    import numpy as np
    x = np.asarray(ia, dtype=np.int16)
    y = np.asarray(ib, dtype=np.int16)
    return '%.1f%%' % (100.0 * (np.abs(x - y).max(axis=2) > 24).mean())


def main():
    p = argparse.ArgumentParser()
    p.add_argument('names', nargs='*')
    p.add_argument('--warmup', type=float, default=3)
    p.add_argument('--fields', type=int, default=120)
    p.add_argument('--port', type=int, default=9146)
    p.add_argument('--pad')
    p.add_argument('--timeout', type=int, default=120, help='seconds per frame.advance')
    p.add_argument('--csv')
    p.add_argument('--timing', action='store_true', help='RSP %% from the KESTREL_RSP_TIMING pipeline model (DMA waits included)')
    p.add_argument('--bdir', help='build dir of the B ROMs (default: build)')
    a = p.parse_args()
    names = a.names or sorted(f[2:-4] for f in os.listdir(os.path.join(ROOT, 'aside')) if f.endswith('.z64'))
    os.makedirs(os.path.join(ROOT, 'ab'), exist_ok=True)
    tag = ('_' + a.pad) if a.pad else ''
    hdr = '%-16s | %7s %7s | %5s %5s | %5s %5s | %5s %5s | %6s %6s | %s' % (
        'example', 'A ms', 'B ms', 'A rsp', 'B rsp', 'A rdp', 'B rdp', 'A idl', 'B idl', 'A tri', 'B tri', 'diff')
    print(hdr)
    for n in names:
        ga, ia = measure(a, os.path.join(ROOT, 'aside', f'a_{n}.z64'), os.path.join(ROOT, 'ab', f'a_{n}{tag}.png'))
        gb, ib = measure(a, os.path.join(a.bdir or ROOT, 'compat', f't3d_{n}.z64'), os.path.join(ROOT, 'ab', f'b_{n}{tag}.png'))

        def f(g, k, fmt):
            return fmt % g[k] if g and isinstance(g.get(k), (int, float)) else '-'
        row = (n, f(ga, 'msPerFlip', '%.2f'), f(gb, 'msPerFlip', '%.2f'), f(ga, 'rspRunPct', '%.1f'), f(gb, 'rspRunPct', '%.1f'),
               f(ga, 'rdpBusyPct', '%.1f'), f(gb, 'rdpBusyPct', '%.1f'), f(ga, 'cpuIdlePct', '%.1f'), f(gb, 'cpuIdlePct', '%.1f'),
               f(ga, 'tris', '%.0f'), f(gb, 'tris', '%.0f'), diff(ia, ib))
        print('%-16s | %7s %7s | %5s %5s | %5s %5s | %5s %5s | %6s %6s | %s' % row, flush=True)
        if a.csv:
            with open(a.csv, 'a') as fh:
                fh.write(','.join(str(x) for x in row + (a.pad or '',)) + '\n')


if __name__ == '__main__':
    main()
