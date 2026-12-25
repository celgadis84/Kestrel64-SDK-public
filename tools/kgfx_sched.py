#!/usr/bin/env python3
"""kgfx_sched: one game's kgfx top file -> a flat source scheduled for its own piece set.

    kgfx_sched.py TOP.S -o OUT.S [--regions vtx,light] [--iters N] [--seeds a,b,..] [--no-sched]
                  [--manifest PIECES]

The top file (tools/kgfx_pieces.py --top) includes the sections, whose hot loops carry small
.ifdef PIECE hooks. tools/rsp_sched.mjs cannot schedule across a directive, so a loop with a
hook keeps std's order in every variant. Here the top file is flattened (every .include
inlined), the conditionals on piece names are resolved for this selection (other conditionals
stay), and each region is then rescheduled with RSPL (rsp_sched.mjs --iters N --keep-equal:
deterministic: one run per seed, the cheapest kept; original order unless strictly cheaper in the model). The result assembles
exactly like the top file when nothing is rescheduled (--no-sched).

Results are cached in OUT's directory by a hash of the flat text, the regions, the iteration
count and the scheduler's source; OUT is only rewritten when its text changes. If node or
the RSPL checkout is missing, the flat file is written unscheduled with a warning.
"""
import argparse, hashlib, os, re, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
SDK = os.path.dirname(HERE)
RSP = os.path.join(SDK, 'src', 'rsp')
SCHED = os.path.join(HERE, 'rsp_sched.mjs')


def piece_names(manifest):
    names = set()
    with open(manifest, encoding='utf-8') as f:
        for line in f:
            p = [x.strip() for x in line.split('|')]
            if len(p) > 1 and p[0] == 'piece':
                names.add(p[1])
    return names


def read(path):
    with open(path, encoding='utf-8') as f:
        return f.read().splitlines()


def flatten(path, dirs, depth=0):
    if depth > 32:
        sys.exit('kgfx_sched: include nesting too deep')
    out = []
    for raw in read(path):
        m = re.match(r'^\s*\.include\s+"([^"]+)"', raw)
        if m:
            for d in dirs:
                p = os.path.join(d, m.group(1))
                if os.path.exists(p):
                    out.append('// ---- %s' % m.group(1))
                    out.extend(flatten(p, dirs, depth + 1))
                    break
            else:
                sys.exit('kgfx_sched: cannot find include "%s"' % m.group(1))
            continue
        out.append(raw)
    return out


def resolve(lines, pieces, taken):
    """Resolve .ifdef / .ifndef on piece names; keep every other conditional as it is."""
    out, stack = [], []          # entries: ['r', value] resolved, ['k', emitted] kept
    def on():
        return all(e[1] for e in stack if e[0] == 'r')
    for raw in lines:
        t = re.sub(r'//.*$', '', raw).strip()
        m = re.match(r'^\.(if|ifdef|ifndef|else|endif)\b\s*(\S*)', t)
        if m:
            d, arg = m.group(1), m.group(2)
            if d in ('ifdef', 'ifndef') and arg in pieces:
                v = arg in taken
                stack.append(['r', v if d == 'ifdef' else not v])
                continue
            if d in ('if', 'ifdef', 'ifndef'):
                stack.append(['k', on()])
                if on():
                    out.append(raw)
                continue
            if not stack:
                sys.exit('kgfx_sched: .%s without .if' % d)
            e = stack[-1]
            if e[0] == 'r':
                if d == 'else':
                    e[1] = not e[1]
                else:
                    stack.pop()
                continue
            if e[1]:
                out.append(raw)
            if d == 'endif':
                stack.pop()
            continue
        if on():
            out.append(raw)
    if stack:
        sys.exit('kgfx_sched: unterminated .if')
    return out


def schedule(flat_path, regions, iters, seeds):
    """Each region: one annealing run per seed (fixed steps), the cheapest result kept. Returns the log lines and False when
    something was missing (node, RSPL), so that the unscheduled text is not cached."""
    if not shutil.which('node'):
        print('kgfx_sched: warning: node not found, %s left unscheduled' % flat_path, file=sys.stderr)
        return [], False
    log, done = [], True
    for r in regions:
        best = None
        for s in seeds:
            cand = '%s.%s.%d' % (flat_path, r, s)
            p = subprocess.run(['node', SCHED, flat_path, r, '0', '--iters', str(iters), '--seed', str(s),
                                '--keep-equal', '--write', cand], capture_output=True, text=True)
            if p.returncode:
                if 'region not found' not in p.stderr:
                    done = False
                    err = p.stderr.strip().splitlines() or ['?']
                    msg = next((l.strip() for l in err if re.match(r'\w*Error\b', l)), err[-1])     # node ends a trace with its version
                    print('kgfx_sched: warning: region %s not scheduled: %s' % (r, msg), file=sys.stderr)
                break
            first = p.stdout.splitlines()[0] if p.stdout else ''
            m = re.search(r'cycles (\d+) -> (\d+), exit-weighted ([\d.]+) -> ([\d.]+)', first)
            c = (int(m.group(2)), float(m.group(4))) if m else (1 << 30, 0.0)
            if best is None or c < best[0]:
                if best:
                    os.remove(best[1])
                best = (c, cand, first)
            else:
                os.remove(cand)
        if best:
            os.replace(best[1], flat_path)
            log.append(best[2])
    return log, done


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('top')
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('--regions', default='vtx,light')
    ap.add_argument('--iters', type=int, default=60000)
    ap.add_argument('--seeds', default='12345,1,2,3', help='one annealing run per seed, cheapest kept')
    ap.add_argument('--no-sched', action='store_true')
    ap.add_argument('--manifest', default=os.path.join(RSP, 'kgfx', 'PIECES'))
    a = ap.parse_args()

    pieces = piece_names(a.manifest)
    top = read(a.top)
    taken = {m.group(1) for m in (re.match(r'^\s*\.equ\s+(\w+)\s*,\s*1\b', l) for l in top) if m
             and m.group(1) in pieces}
    dirs = [os.path.dirname(os.path.abspath(a.top)), RSP]
    flat = resolve(flatten(a.top, dirs), pieces, taken)
    text = '\n'.join(flat) + '\n'

    regions = [] if a.no_sched else [r for r in a.regions.split(',') if r]
    seeds = [int(s) for s in a.seeds.split(',') if s]
    with open(SCHED, 'rb') as f:
        key = hashlib.sha1(text.encode() + repr((regions, a.iters, seeds)).encode() + f.read()).hexdigest()[:16]
    outdir = os.path.dirname(os.path.abspath(a.out))
    cache = os.path.join(outdir, '.kgfx_sched', key + '.S')
    if os.path.exists(cache):
        with open(cache, encoding='utf-8') as f:
            res = f.read()
    else:
        os.makedirs(os.path.dirname(cache), exist_ok=True)
        tmp = cache + '.tmp'
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        log, done = schedule(tmp, regions, a.iters, seeds) if regions else ([], True)
        for line in log:
            print('kgfx_sched: ' + line)
        with open(tmp, encoding='utf-8') as f:
            res = f.read()
        if done:
            os.replace(tmp, cache)
        else:
            os.remove(tmp)          # tried again at the next build, when node / RSPL may be there
    old = None
    if os.path.exists(a.out):
        with open(a.out, encoding='utf-8') as f:
            old = f.read()
    if old != res:
        with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
            f.write(res)


if __name__ == '__main__':
    main()
