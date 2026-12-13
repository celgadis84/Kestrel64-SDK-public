#!/usr/bin/env python3
"""Procedural test sounds for demo 37 (no recorded audio): pure 441 Hz sines at 22050 Hz,
exactly 50 samples per period, so a loop is seamless and the pitch is easy to measure.

    mkwav.py outdir

tone.wav  33200 samples (a multiple of 400 = lcm(50, 16)), amplitude 12000
short.wav 10001 samples (not a multiple of 16: exercises the padded tail), amplitude 9000

data/short.k64s (committed, read through the ROM file system) was baked from short.wav:
    k64bake.py stream short.wav data/short.k64s --format adpcm
"""
import math, os, struct, sys, wave


def write(path, n, amp):
    x = [int(round(amp * math.sin(2 * math.pi * i / 50.0))) for i in range(n)]
    with wave.open(path, 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(22050)
        w.writeframes(struct.pack('<%dh' % n, *x))


out = sys.argv[1]
os.makedirs(out, exist_ok=True)
write(os.path.join(out, 'tone.wav'), 33200, 12000)
write(os.path.join(out, 'short.wav'), 10001, 9000)
