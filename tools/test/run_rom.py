#!/usr/bin/env python3
"""Run a ROM headless in kestrel64 with a hard timeout and print a short verdict.

  run_rom.py rom.z64 [--out dump.bmp] [--maxinsn N] [--timeout S] [--movie f.k64m] [--grep REGEX]
              [--lines N] [--png out.png]

Env: KESTREL_THREADS=0 (deterministic), own PID only is killed on timeout.
Prints: exit state, wall time, whether the last framebuffer is non-black (and the non-black
fraction), and the ISViewer lines that match --grep (default '^\\[').
"""
import argparse, os, re, shutil, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import k64env  # noqa: optional local defaults (env var wins)

EXE = (os.environ.get("KESTREL_EXE") or shutil.which("kestrel64")
       or sys.exit("kestrel64 not found: put it on PATH or set KESTREL_EXE=/path/to/kestrel64"))


def bmp_stats(path):
    try:
        from PIL import Image
        im = Image.open(path).convert("RGB")
    except Exception as e:  # pragma: no cover
        return None, "no image (%s)" % e
    px = im.getdata()
    n = len(px)
    nz = sum(1 for p in px if p != (0, 0, 0))
    return nz / n, im


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom")
    ap.add_argument("--out", default=None)
    ap.add_argument("--maxinsn", default="300000000")
    ap.add_argument("--timeout", type=float, default=25)
    ap.add_argument("--movie", default=None)
    ap.add_argument("--grep", default=r"^\[")
    ap.add_argument("--lines", type=int, default=60)
    ap.add_argument("--png", default=None)
    a = ap.parse_args()
    out = a.out or os.path.splitext(a.rom)[0] + "_dump.bmp"
    if os.path.exists(out):
        os.remove(out)
    env = dict(os.environ)
    env.update(KESTREL_THREADS="0", KESTREL_FBDUMP=out, KESTREL_MAXINSN=a.maxinsn, KESTREL_AUDIO="0")
    if a.movie:
        env["KESTREL_MOVIE_PLAY"] = a.movie
    t0 = time.time()
    p = subprocess.Popen([EXE, a.rom, "--run"], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    state = "exited"
    try:
        data, _ = p.communicate(timeout=a.timeout)
    except subprocess.TimeoutExpired:
        p.kill()  # our own PID only
        data, _ = p.communicate()
        state = "TIMEOUT (killed)"
    dt = time.time() - t0
    text = data.replace(b"\0", b"").decode("latin-1")
    rx = re.compile(a.grep)
    lines = [l for l in text.splitlines() if rx.search(l) and not re.match(r"^\[(det|threads|exchist|exl|statehash|telemetry|cpu|system)\]", l)]
    for l in lines[: a.lines]:
        print(l)
    frac, im = bmp_stats(out) if os.path.exists(out) else (None, "no dump")
    if frac is None:
        print("verdict: %s in %.1fs, rc=%s, framebuffer: %s" % (state, dt, p.returncode, im))
    else:
        print("verdict: %s in %.1fs, rc=%s, framebuffer non-black %.1f%% -> %s" % (state, dt, p.returncode, frac * 100, "OK" if frac > 0.01 else "BLACK"))
        if a.png:
            im.save(a.png)
            print("png:", a.png)


main()
