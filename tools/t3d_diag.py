"""Why does a ROM not draw: run it, then print flips, the CPU pc/ra as symbols, RSP state and the
emulator's console tail. Usage: t3d_diag.py <rom> <elf> [--fields 180] [--port 9149]"""
import argparse, bisect, os, shutil, subprocess, sys, time
sys.path.insert(0, os.path.dirname(__file__))
from t3d_ab import EXE, Tel

NM = (shutil.which('llvm-nm', path=os.path.join(os.environ['K64_LLVM_DIR'], '') if os.environ.get('K64_LLVM_DIR') else None)
      or sys.exit('llvm-nm not found: put LLVM on PATH or set K64_LLVM_DIR'))


def syms(elf):
    out = subprocess.run([NM, '-n', '--defined-only', elf], capture_output=True, text=True).stdout
    tab = []
    for ln in out.splitlines():
        p = ln.split()
        if len(p) == 3 and p[1] in 'tTwW':
            tab.append((int(p[0], 16) & 0x1FFFFFFF, p[2]))
    return tab


def name(tab, addr):
    a = addr & 0x1FFFFFFF
    i = bisect.bisect_right([x[0] for x in tab], a) - 1
    return f'{tab[i][1]}+0x{a - tab[i][0]:x}' if i >= 0 else hex(addr)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('rom')
    p.add_argument('elf')
    p.add_argument('--fields', type=int, default=180)
    p.add_argument('--port', type=int, default=9149)
    a = p.parse_args()
    tab = syms(a.elf)
    log = open(os.path.join(os.environ.get('TEMP', '.'), f'diag_{a.port}.log'), 'w+')
    proc = subprocess.Popen([EXE, a.rom, '--port', str(a.port)], env=dict(os.environ, KESTREL_AUDIO='0'),
                            stdout=log, stderr=subprocess.STDOUT)
    try:
        t = None
        for _ in range(100):
            try:
                t = Tel(a.port); t.q('status'); break
            except OSError:
                time.sleep(0.1)
        t.q('frame.advance', fields=a.fields, timeout_ms=60000)
        d = t.q('rdp.stats')
        print('flips', d.get('flips'), 'ops', sum(d.get('ops', {}).values()))
        r = t.q('cpu.regs')
        pc = r.get('pc'); pc = int(pc, 16) if isinstance(pc, str) else pc
        gpr = r.get('gpr') or r.get('regs') or {}
        ra = gpr[31] if isinstance(gpr, list) else gpr.get('ra')
        ra = int(ra, 16) if isinstance(ra, str) else ra
        print('pc', name(tab, pc), ' ra', name(tab, ra) if ra else ra)
        for k in ('cause', 'epc', 'badvaddr', 'status'):
            if k in r:
                print(k, r[k])
        s = t.q('rsp.regs')
        print('rsp', {k: s[k] for k in list(s)[:6]})
    finally:
        proc.kill(); proc.wait()
    log.seek(0)
    tail = log.read().splitlines()[-15:]
    print('--- console tail'); print('\n'.join(tail))


if __name__ == '__main__':
    main()
