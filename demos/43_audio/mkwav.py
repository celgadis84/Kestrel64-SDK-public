#!/usr/bin/env python3
"""Procedural test sounds for demo 43 (no recorded audio), 22050 Hz:

stereo.wav  33600 samples: left a 441 Hz sine (50 samples/period, amplitude 12000), right a
            735 Hz sine (30 samples/period, amplitude 9000). 33600 = 28 x lcm(50, 30, 16), so a
            loop is seamless and each channel's pitch is easy to measure.
mono.wav    the left channel alone
once.wav    10001 samples of the right channel (not a multiple of 16: padded tail)
small.wav   4000 samples of the left channel (80 periods: loops, fits a stream's ring)

    mkwav.py outdir
"""
import math, os, struct, sys, wave


def sine(n, period, amp):
    return [int(round(amp * math.sin(2 * math.pi * i / period))) for i in range(n)]


def write(path, chans):
    n = len(chans[0])
    inter = [chans[c][i] for i in range(n) for c in range(len(chans))]
    with wave.open(path, 'wb') as w:
        w.setnchannels(len(chans)); w.setsampwidth(2); w.setframerate(22050)
        w.writeframes(struct.pack('<%dh' % len(inter), *inter))


out = sys.argv[1]
os.makedirs(out, exist_ok=True)
left, right = sine(33600, 50, 12000), sine(33600, 30, 9000)
write(os.path.join(out, 'stereo.wav'), [left, right])
write(os.path.join(out, 'mono.wav'), [left])
write(os.path.join(out, 'once.wav'), [right[:10001]])
write(os.path.join(out, 'small.wav'), [left[:4000]])
