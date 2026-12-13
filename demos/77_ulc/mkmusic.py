#!/usr/bin/env python3
"""Procedural test music for demo 77 (no recorded audio): 8 bars at 120 bpm, 44100 Hz stereo,
16 s. Pads (detuned saws, panned), bass, kick, hi-hat noise (seeded), so the codec sees tones,
transients and noise.

    mkmusic.py out.wav

data/music.k64u (committed, so the build does not need the encoder) was baked from it:
    K64_ULCENC=<ulcencodetool> tools/k64ulc.py music.wav demos/77_ulc/data/music.k64u --kbps 96 --loop 0
"""
import math, random, struct, sys, wave

RATE = 44100
BEAT = RATE // 2                        # 120 bpm
BARS = 8
N = BEAT * 4 * BARS
CHORDS = [(57, 60, 64), (53, 57, 60), (48, 52, 55), (55, 59, 62)]   # Am F C G
BASS = [45, 41, 36, 43]


def hz(m):
    return 440.0 * 2 ** ((m - 69) / 12.0)


def saw(ph):
    return 2.0 * (ph - math.floor(ph + 0.5))


L = [0.0] * N
R = [0.0] * N
rnd = random.Random(77)
for bar in range(BARS):
    c = CHORDS[bar % 4]
    b0 = bar * BEAT * 4
    for k, m in enumerate(c):
        f = hz(m)
        pan = (k - 1) * 0.6
        for i in range(BEAT * 4):
            env = min(1.0, i / 2000.0) * min(1.0, (BEAT * 4 - i) / 4000.0)
            t = (b0 + i) / RATE
            v = 0.07 * env * (saw(f * t) + saw(f * 1.004 * t))
            L[b0 + i] += v * (1 - pan) * 0.7
            R[b0 + i] += v * (1 + pan) * 0.7
    fb = hz(BASS[bar % 4])
    for beat in range(4):
        s0 = b0 + beat * BEAT
        for i in range(BEAT):
            t = i / RATE
            env = math.exp(-t * 3.0)
            v = 0.25 * env * math.sin(2 * math.pi * fb * t)
            v += 0.5 * math.exp(-t * 25.0) * math.sin(2 * math.pi * (50 + 120 * math.exp(-t * 40)) * t)  # kick
            L[s0 + i] += v
            R[s0 + i] += v
        for h in range(2):                              # hi-hats on the off eighths
            s1 = s0 + BEAT // 2 * h + BEAT // 4
            for i in range(3000):
                v = 0.12 * math.exp(-i / 500.0) * (rnd.random() * 2 - 1)
                L[s1 + i] += v * (0.6 if h else 1.0)
                R[s1 + i] += v * (1.0 if h else 0.6)

out = []
for l, r in zip(L, R):
    out.append(max(-32768, min(32767, int(round(l * 26000)))))
    out.append(max(-32768, min(32767, int(round(r * 26000)))))
with wave.open(sys.argv[1], 'wb') as w:
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes(struct.pack('<%dh' % len(out), *out))
