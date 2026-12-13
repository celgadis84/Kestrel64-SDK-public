"""rspq block cache counters of a compat ROM after N fields (see compat/libdragon/src/k64c_block.c).
Usage: t3d_cachestat.py <rom> <elf> [--fields 300] [--port 9149]"""
import argparse, os, shutil, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(__file__))
from t3d_ab import EXE, Tel, q_blob

NM = (shutil.which('llvm-nm', path=os.path.join(os.environ['K64_LLVM_DIR'], '') if os.environ.get('K64_LLVM_DIR') else None)
      or sys.exit('llvm-nm not found: put LLVM on PATH or set K64_LLVM_DIR'))
NAMES = ['replay', 'record', 'recfail', 'new', 'dead', 'nokey', 'full', 'why', 'fast', 'evict']


def main():
    p = argparse.ArgumentParser()
    p.add_argument('rom')
    p.add_argument('elf')
    p.add_argument('--fields', type=int, default=300)
    p.add_argument('--port', type=int, default=9149)
    a = p.parse_args()
    out = subprocess.run([NM, '--defined-only', a.elf], capture_output=True, text=True).stdout
    addr = next(int(l.split()[0], 16) for l in out.splitlines() if l.endswith(' __k64c_cache_stats'))
    env = dict(os.environ, KESTREL_AUDIO='0')
    proc = subprocess.Popen([EXE, a.rom, '--port', str(a.port)], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        t = None
        for _ in range(100):
            try:
                t = Tel(a.port); t.q('status'); break
            except OSError:
                time.sleep(0.1)
        t.q('frame.advance', fields=a.fields, timeout_ms=120000)
        _, blob = q_blob(t, 'mem.read', region='RDRAM', addr=addr & 0x1FFFFFFF, len=4 * len(NAMES), coherent=1)
        v = struct.unpack('>%dI' % len(NAMES), blob)
        print(f'{os.path.basename(a.rom)}: ' + ' '.join(f'{n}={x}' for n, x in zip(NAMES, v)))
        vs = [l for l in out.splitlines() if l.endswith(' __t3d_vstat')]
        if vs:
            _, blob = q_blob(t, 'mem.read', region='RDRAM', addr=int(vs[0].split()[0], 16) & 0x1FFFFFFF, len=16, coherent=1)
            ld, sent, nvtx, ntri = struct.unpack('>4I', blob)
            print(f'  interpreted: t3d verts {ld}  sent {sent} ({sent / max(ld, 1):.2f}x)  VTX {nvtx} ({sent / max(nvtx, 1):.1f}/VTX)  tris {ntri}')
    finally:
        proc.kill(); proc.wait()


if __name__ == '__main__':
    main()
