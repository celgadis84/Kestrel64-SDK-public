#!/usr/bin/env python3
"""Demo 41/42 screenshots per mode: one headless run per mode, pad movie holds the buttons of that mode.

  rdpmodes_shots.py rom.z64 outdir [--modes 6] [--maxinsn N] [--buttons CUP,CDOWN,..] [--sheet sheet.png]

Runs in parallel (own telemetry port each, only own PIDs are killed), writes outdir/mode<k>.png and
a contact sheet with all modes (thumbnails 160x120) so that one look is enough.
"""
import argparse, os, shutil, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import k64env  # noqa: optional local defaults (env var wins)

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = (os.environ.get("KESTREL_EXE") or shutil.which("kestrel64")
       or sys.exit("kestrel64 not found: put it on PATH or set KESTREL_EXE=/path/to/kestrel64"))
PY = sys.executable


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom")
    ap.add_argument("outdir")
    ap.add_argument("--modes", type=int, default=6)
    ap.add_argument("--maxinsn", default="520000000")
    ap.add_argument("--buttons", default="CUP,CDOWN,CLEFT,CRIGHT,L|CUP,L|CDOWN",
                    type=lambda s: s.split(","), help="buttons held for mode 0,1,2.. (demo 41 direct pick)")
    ap.add_argument("--polls", type=int, default=3000)
    ap.add_argument("--timeout", type=float, default=120)
    ap.add_argument("--sheet", default=None)
    ap.add_argument("--extra", default="", help="extra movie events, e.g. 'A@40+20'")
    a = ap.parse_args()
    os.makedirs(a.outdir, exist_ok=True)
    procs = []
    for k in range(a.modes):
        mv = os.path.join(a.outdir, "m%d.k64m" % k)
        # the buttons of mode k are held for the whole tape (the demos have a direct pick)
        ev = ["%s@0+%d" % (a.buttons[k], a.polls)] + a.extra.split()
        subprocess.check_call([PY, os.path.join(HERE, "..", "k64movie.py"), a.rom, mv] + ev + ["--polls", str(a.polls)],
                              stdout=subprocess.DEVNULL)
        bmp = os.path.join(a.outdir, "mode%d.bmp" % k)
        if os.path.exists(bmp):
            os.remove(bmp)
        env = dict(os.environ, KESTREL_THREADS="0", KESTREL_FBDUMP=bmp, KESTREL_MAXINSN=a.maxinsn,
                   KESTREL_AUDIO="0", KESTREL_MOVIE_PLAY=mv, KESTREL_TELEMETRY_PORT=str(9140 + k))
        procs.append((k, bmp, subprocess.Popen([EXE, a.rom, "--run", "--port", str(9140 + k)], env=env,
                                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)))
    t0 = time.time()
    for k, bmp, p in procs:
        try:
            p.wait(timeout=max(1, a.timeout - (time.time() - t0)))
        except subprocess.TimeoutExpired:
            p.kill()
            print("mode %d: TIMEOUT (killed pid %d)" % (k, p.pid))
    from PIL import Image
    thumbs = []
    for k, bmp, _ in procs:
        if not os.path.exists(bmp):
            print("mode %d: no dump" % k)
            continue
        im = Image.open(bmp).convert("RGB")
        nz = sum(1 for px in im.getdata() if px != (0, 0, 0)) / (im.width * im.height)
        png = os.path.join(a.outdir, "mode%d.png" % k)
        im.save(png)
        thumbs.append(im.resize((im.width // 1, im.height // 1)))
        print("mode %d: %s non-black %.0f%%" % (k, png, nz * 100))
    if a.sheet and thumbs:
        cols = 3
        w, h = thumbs[0].size
        rows = (len(thumbs) + cols - 1) // cols
        sheet = Image.new("RGB", (w * cols, h * rows))
        for i, t in enumerate(thumbs):
            sheet.paste(t, ((i % cols) * w, (i // cols) * h))
        sheet.save(a.sheet)
        print("sheet:", a.sheet)


main()
