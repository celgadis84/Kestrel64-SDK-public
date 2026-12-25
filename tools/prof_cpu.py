#!/usr/bin/env python3
"""CPU profile of a ROM running in kestrel64, per function (local dev helper).

    prof_cpu.py rom.z64 rom.elf [--warmup 3] [--secs 5 | --fields N] [--top 30] [--pad cright] [--func name]

Samples the CPU PC with kestrel64's profiler (`prof.cpu`, physical PC in 16-byte buckets)
and attributes each bucket to the ELF function containing it (llvm-nm, with sizes). A PC
outside every function (code generated at run time on the heap, e.g. a translator's buffer)
counts as '?', and --unknown lists those buckets. The emulator is stopped by PID.
Code paged by k64/vm.h is resolved through the pager table read at the end of the run.
"""
import argparse, bisect, json, os, re, struct, subprocess, sys, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from prof_rsp import Tel, EXE


def symbols(elf):
    out = subprocess.run(['llvm-nm', '-n', '-S', '--defined-only', elf], capture_output=True, text=True).stdout
    syms = []
    for l in out.splitlines():
        p = l.split()
        if p and (p[-1].startswith('$L') or p[-1].startswith('.L')):
            continue                                     # GCC local labels, not functions
        if len(p) == 4 and p[2] in 'tTwW':
            syms.append((int(p[0], 16), int(p[1], 16), p[3]))
        elif len(p) == 3 and p[1] in 'tTwW':          # no size (assembly labels)
            syms.append((int(p[0], 16), 0, p[2]))
    syms.sort()
    return syms


def owner(syms, starts, pc):
    """The function holding pc; an unsized symbol reaches up to the next one."""
    i = bisect.bisect_right(starts, pc) - 1
    if i < 0:
        return '?'
    a, size, name = syms[i]
    if size:
        return name if pc < a + size else '?'
    end = syms[i + 1][0] if i + 1 < len(syms) else a + 0x1000
    return name if pc < min(end, a + 0x1000) else '?'


def read_mem(t, addr, n):
    """mem.read of physical RDRAM (through the D-cache): the reply's raw blob."""
    t.id += 1
    j = json.dumps({'id': t.id, 'cmd': 'mem.read', 'args': {'region': 'RDRAM', 'addr': addr, 'len': n,
                                                            'coherent': 1}}).encode()
    payload = struct.pack('<I', len(j)) + j
    t.s.sendall(struct.pack('<I', len(payload)) + payload)
    (total,) = struct.unpack('<I', t.recv(4))
    p = t.recv(total)
    (jl,) = struct.unpack('<I', p[:4])
    return p[4 + jl:]


def vm_map(t, elf):
    """Code paged by k64/vm.h runs from pool frames: physical 8 KiB frame -> virtual unit base,
    read from the pager's table (k64_vm_table[unit] = EntryLo) at the end of the run. {} if the
    ROM does not page code."""
    out = subprocess.run(['llvm-nm', '--defined-only', elf], capture_output=True, text=True).stdout
    sym = {p[2]: int(p[0], 16) for p in (l.split() for l in out.splitlines()) if len(p) == 3}
    if 'k64_vm_table' not in sym:
        return {}
    rd32 = lambda a: struct.unpack('>I', read_mem(t, a & 0x1FFFFFFF, 4))[0]
    base, units, tab = rd32(sym['k64_vm_base']), rd32(sym['k64_vm_units']), rd32(sym['k64_vm_table'])
    if not tab or not units:
        return {}
    raw = b''
    for off in range(0, units * 4, 4096):    # mem.read replies are size-capped: read in chunks
        raw += read_mem(t, (tab & 0x1FFFFFFF) + off, min(4096, units * 4 - off))
    # k64_vm_code_4k: the table is per 4 KiB page (units counted in pages), else per 8 KiB unit
    shift = 12 if 'k64_vm_code4k' in sym and rd32(sym['k64_vm_code4k']) else 13
    m = {'shift': shift}
    for u in range(min(units, len(raw) // 4)):
        lo = struct.unpack('>I', raw[u * 4:u * 4 + 4])[0] & 0x00FFFFFF   # top byte: CLOCK flag
        if lo:
            m[((lo >> 6) << 12) >> shift] = base + (u << shift)
    return m


def virt(vm, phys):
    """The address the code at `phys` was linked at: a paged unit's, else KSEG0."""
    sh = vm.get('shift', 13)
    v = vm.get(phys >> sh)
    return v + (phys & ((1 << sh) - 1)) if v is not None else 0x80000000 | phys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom')
    ap.add_argument('elf')
    ap.add_argument('--warmup', type=float, default=3)
    ap.add_argument('--secs', type=float, default=5)
    ap.add_argument('--top', type=int, default=30)
    ap.add_argument('--port', type=int, default=9133)
    ap.add_argument('--pad', help='player-1 buttons held during the run, e.g. cright')
    ap.add_argument('--func', help='also list the hottest 16-byte buckets inside this function')
    ap.add_argument('--metric', default='exec', help='exec, dmiss, imiss, dline, stall (stall cycles per PC) or time (exec + stall) (kestrel64 prof.cpu)')
    ap.add_argument('--unknown', action='store_true', help="also list the hottest '?' buckets")
    ap.add_argument('--raw', help='write every bucket as "physaddr count function virtaddr" to this file')
    ap.add_argument('--fields', type=int, default=0,
                    help='deterministic window: start paused, advance --warmup*60 fields, profile N fields')
    ap.add_argument('--steps', help='kestrel64 scripts/pad.py steps run before --warmup, e.g. "wait:600 a:4 wait:300"')
    ap.add_argument('--wait-log', help='regex: start the --warmup wait only once a ROM log line matches '
                    '(e.g. "\\[kglide\\] frame 33 "); the ROM runs from its own directory')
    ap.add_argument('--load', type=int, help='kestrel64 savestate slot (next to the ROM) loaded first: profile from a state '
                    'saved by a JIT run, no slow boot with the JIT off')
    ap.add_argument('--wait-n', type=int, default=1, help='--wait-log matches needed (with --fields: warm-up end)')
    ap.add_argument('--until', nargs=2, metavar=('SYMBOL', 'VALUE'),
                    help='with --fields: warm up until the u32 at ELF SYMBOL reaches VALUE (e.g. a frame counter)')
    ap.add_argument('--wait-max', type=float, default=1800, help='give up --wait-log after this many seconds')
    a = ap.parse_args()
    # kestrel64 samples only what its interpreter runs, so the JIT is off unless asked for
    env = dict(os.environ, KESTREL_AUDIO='0')
    env.setdefault('KESTREL_JIT', '0')
    seen = threading.Event()
    if a.wait_log:
        rom = os.path.abspath(a.rom)
        proc = subprocess.Popen([EXE, rom, '--port', str(a.port)] + ([] if a.fields else ['--run']), env=env,
                                cwd=os.path.dirname(rom), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        rx = re.compile(a.wait_log)
        hits = [0]

        def reader():
            for raw in proc.stdout:
                if rx.search(raw.decode('latin-1')):
                    hits[0] += 1
                    if hits[0] >= a.wait_n:
                        seen.set()
        threading.Thread(target=reader, daemon=True).start()
    else:
        proc = subprocess.Popen([EXE, a.rom, '--port', str(a.port)] + ([] if a.fields else ['--run']), env=env,
                                stdout=open(os.environ['PROF_LOG'], 'w') if os.environ.get('PROF_LOG') else subprocess.DEVNULL,
                                stderr=subprocess.STDOUT if os.environ.get('PROF_LOG') else subprocess.DEVNULL)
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
            sys.exit('kestrel64 telemetry did not come up')
        if a.load is not None:
            t.q('state.load', slot=a.load)
        if a.pad:      # held for the whole run
            t.q('pad.set', buttons=a.pad, stick_x=0, stick_y=0, polls=-1)
        if a.fields:
            def advance(n):     # in steps, each well inside the socket timeout
                while n > 0:
                    k = min(n, 60)
                    t.q('frame.advance', fields=k, timeout_ms=25000)
                    n -= k
            if a.wait_log:  # --fields + --wait-log: warm up until the log line was seen --wait-n times
                while not seen.is_set():
                    advance(10)
            elif a.until:     # warm up until a guest counter (ELF symbol, u32) reaches a value
                out = subprocess.run(['llvm-nm', '--defined-only', a.elf], capture_output=True, text=True).stdout
                ua = next(int(p[0], 16) for p in (l.split() for l in out.splitlines()) if len(p) == 3 and p[2] == a.until[0])
                while struct.unpack('>I', read_mem(t, ua & 0x1FFFFFFF, 4))[0] < int(a.until[1], 0):
                    advance(10)
            else:
                advance(int(a.warmup * 60))
            t.q('prof.start')
            advance(a.fields)
        else:
            if a.steps:    # drive the game to the scene first (pad.py counts guest fields)
                pad = os.environ.get('KESTREL_PADPY') or sys.exit('--steps needs kestrel64\'s scripts/pad.py: set KESTREL_PADPY=/path/to/pad.py')
                subprocess.run([sys.executable, pad] + a.steps.split(), check=True, stdout=subprocess.DEVNULL,
                               env=dict(os.environ, KESTREL_TELEMETRY_PORT=str(a.port)))
            if a.wait_log:
                t0 = time.time()
                if not seen.wait(a.wait_max):
                    sys.exit('--wait-log: no match in %.0f s' % a.wait_max)
                print('wait-log matched after %.0f s' % (time.time() - t0), file=sys.stderr)
            time.sleep(a.warmup)
            t.q('prof.start')
            time.sleep(a.secs)
            t.q('pause')
        d = t.q('prof.cpu', top=65536, metric=a.metric)
        t.q('prof.stop')    # writes the I-cache line trace when KESTREL_ITRACE is set
        itr = os.environ.get('KESTREL_ITRACE')
        if itr:             # written by the CPU thread: wait for it before killing the process
            # paused machine (--fields, and --secs after its pause): the CPU thread only sees the stop when it runs again
            t.q('frame.advance', fields=1, timeout_ms=25000)
            last = -1
            for _ in range(300):
                time.sleep(0.1)
                n = os.path.getsize(itr) if os.path.exists(itr) else -1
                if n > 0 and n == last:
                    break
                last = n
        if d.get('warn'):
            print('warning: %s' % d['warn'], file=sys.stderr)
        vm = vm_map(t, a.elf)
    finally:
        proc.kill()     # this PID only
        proc.wait(5)
    ents = d.get('top') or d.get('entries') or d.get('hot') or []
    if not ents:
        sys.exit('no samples: %s' % str(d)[:300])
    key = next((k for k in ('pc', 'addr', 'paddr', 'bucket', 'phys') if k in ents[0]), None)
    if key is None:
        sys.exit('unknown entry format: %s' % ents[0])
    syms = symbols(a.elf)
    starts = [x[0] for x in syms]
    total = sum(e['count'] for e in ents) or 1
    per = {}
    for e in ents:
        e['fn'] = owner(syms, starts, virt(vm, e[key] & 0x1FFFFFFF))
        per[e['fn']] = per.get(e['fn'], 0) + e['count']
    if a.raw:
        with open(a.raw, 'w') as f:
            for e in ents:
                f.write('%x %d %s %x\n' % (e[key] & 0x1FFFFFFF, e['count'], e['fn'], virt(vm, e[key] & 0x1FFFFFFF)))
    print('CPU samples: %d' % total)
    for n, c in sorted(per.items(), key=lambda kv: -kv[1])[:a.top]:
        print('%6.2f%%  %10d  %s' % (100.0 * c / total, c, n))
    if a.func and not any(x[2] == a.func for x in syms):   # substring of a (mangled) name
        a.func = next((n for n in sorted(per, key=lambda n: -per[n]) if a.func in n), a.func)
    for fn in ([a.func] if a.func else []) + (['?'] if a.unknown else []):
        base = next((x[0] for x in syms if x[2] == fn), 0)
        rows = [e for e in ents if e['fn'] == fn]
        print('%s buckets (%s):' % (fn, 'offset from start' if base else 'physical address'))
        for e in sorted(rows, key=lambda e: -e['count'])[:a.top]:
            print('  %s%-8x %6.2f%%' % ('+' if base else '', virt(vm, e[key] & 0x1FFFFFFF) - base if base else e[key] & 0x1FFFFFFF,
                                       100.0 * e['count'] / total))


if __name__ == '__main__':
    main()
