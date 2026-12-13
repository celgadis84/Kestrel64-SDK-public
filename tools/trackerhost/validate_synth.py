# kestrel64-sdk — validation of the tracker player against the synthetic module.
#
#   validate_synth.py <wav rendered by trackerhost from k64mod.py synth> 
#
# Measures pitch (zero crossings with sub-sample interpolation), per-tick pitch (arpeggio,
# vibrato), amplitude (volume slide, channel / global volume, envelope), pan (L / R), energy
# per tick (retrigger, cut, delay), partials (Goertzel: NNA continue, sustain loop) and the
# total length (pattern break, speed change). Exit status 1 if a check fails.
import math
import struct
import sys
import wave

sys.path.insert(0, __file__.rsplit('tools', 1)[0] + 'tools')
from k64mod_synth import ROW_SEC, TICK_SEC, ROWS  # noqa: E402

PAT = ROWS * ROW_SEC
fails = 0


def load(path):
    w = wave.open(path, 'rb')
    n, ch, rate = w.getnframes(), w.getnchannels(), w.getframerate()
    raw = w.readframes(n)
    s = struct.unpack('<%dh' % (n * ch), raw)
    return list(s[0::2]), list(s[1::2]), rate


L, R, RATE = load(sys.argv[1])
M = [(a + b) / 2 for a, b in zip(L, R)]


def win(x, t0, t1):
    return x[int(t0 * RATE):int(t1 * RATE)]


def freq(x, t0, t1):
    """frequency (Hz) by positive zero crossings, interpolated to sub-sample"""
    seg = win(x, t0, t1)
    c = []
    for i in range(1, len(seg)):
        if seg[i - 1] < 0 <= seg[i]:
            c.append(i - 1 + (-seg[i - 1]) / (seg[i] - seg[i - 1]))
    if len(c) < 3:
        return 0.0
    return (len(c) - 1) * RATE / (c[-1] - c[0])


def peak(x, t0, t1):
    seg = win(x, t0, t1)
    return max((abs(v) for v in seg), default=0)


def energy(x, t0, t1):
    seg = win(x, t0, t1)
    return sum(v * v for v in seg) / max(1, len(seg))


def goertzel(x, t0, t1, f):
    seg = win(x, t0, t1)
    n = len(seg)
    k = 2 * math.cos(2 * math.pi * f / RATE)
    s1 = s2 = 0.0
    for v in seg:
        s0 = v + k * s1 - s2
        s2, s1 = s1, s0
    p = s1 * s1 + s2 * s2 - k * s1 * s2
    return math.sqrt(max(p, 0)) * 2 / n


def check(name, ok, detail=''):
    global fails
    print('%-34s %s  %s' % (name, 'ok  ' if ok else 'FAIL', detail))
    if not ok:
        fails += 1


def near(name, got, want, tol):
    check(name, abs(got - want) <= tol * want, 'got %.2f want %.2f' % (got, want))


def tick(k, tk):
    """start of tick tk of row-of-pattern k (k = absolute tick index within pattern k)"""
    return PAT * k


# ---- P0 pitch -------------------------------------------------------------------------------
base = 0 * PAT
f0 = 500.0
near('pitch C-5', freq(M, base + 0.03, base + 0.45), f0, 0.01)
near('pitch C-6', freq(M, base + 4 * ROW_SEC + 0.03, base + 8 * ROW_SEC - 0.02), 2 * f0, 0.01)
near('pitch A-4', freq(M, base + 8 * ROW_SEC + 0.03, base + 12 * ROW_SEC - 0.02), f0 * 2 ** (-3 / 12), 0.01)
ref_peak = peak(L, base + 0.03, base + 0.45)
ref_peak_r = peak(R, base + 0.03, base + 0.45)
check('note cut silences', peak(M, base + 12 * ROW_SEC + 0.05, base + 16 * ROW_SEC) < 20,
      'peak %d' % peak(M, base + 12 * ROW_SEC + 0.05, base + 16 * ROW_SEC))
check('centre pan equal L/R', abs(ref_peak - ref_peak_r) <= 0.02 * ref_peak, '%d %d' % (ref_peak, ref_peak_r))

# ---- P1 volume slide D04 ---------------------------------------------------------------------
base = 1 * PAT
exp = [64, 44, 24, 4, 0]
for r, v in enumerate(exp[:4]):
    end = base + (r + 1) * ROW_SEC
    got = peak(L, end - 0.006, end) / ref_peak
    check('volume slide row %d' % r, abs(got - v / 64) < 0.07, 'got %.3f want %.3f' % (got, v / 64))

# ---- P2 tone portamento G01 ------------------------------------------------------------------
base = 2 * PAT
for r in range(1, 6):
    end = base + (r + 1) * ROW_SEC
    fr = freq(M, end - TICK_SEC + 0.002, end - 0.002)
    want = 500 * 2 ** (20 * r / 192)
    near('tone portamento row %d' % r, fr, want, 0.015)
near('tone portamento target', freq(M, base + 8 * ROW_SEC - 0.05, base + 8 * ROW_SEC - 0.003),
     500 * 2 ** (7 / 12), 0.015)

# ---- P3 vibrato H48 --------------------------------------------------------------------------
base = 3 * PAT
fs = [freq(M, base + k * TICK_SEC + 0.002, base + (k + 1) * TICK_SEC - 0.002) for k in range(8, 40)]
check('vibrato range', 0.97 * 500 < min(fs) and max(fs) < 1.03 * 500 and max(fs) - min(fs) > 0.04 * 500,
      'min %.1f max %.1f' % (min(fs), max(fs)))
near('vibrato peak', max(fs), 500 * 2 ** (8 / 192), 0.012)

# ---- P4 arpeggio J37 -------------------------------------------------------------------------
base = 4 * PAT
for k in range(0, 12):
    semis = [0, 3, 7][k % 3]
    fr = freq(M, base + k * TICK_SEC + 0.002, base + (k + 1) * TICK_SEC - 0.002)
    near('arpeggio tick %d' % k, fr, 500 * 2 ** (semis / 12), 0.01)

# ---- P5 retrigger / cut / delay --------------------------------------------------------------
base = 5 * PAT
E = [energy(M, base + k * TICK_SEC, base + (k + 1) * TICK_SEC) for k in range(6)]
hi = min(E[0], E[3])
lo = max(E[1], E[2], E[4], E[5])
check('retrigger Q03 clicks at ticks 0, 3', hi > 50 * (lo + 1e-3), 'E %s' % ['%.0f' % e for e in E])
b1 = base + 4 * ROW_SEC
e = [energy(M, b1 + k * TICK_SEC, b1 + (k + 1) * TICK_SEC) for k in range(6)]
check('note cut SC3', e[1] > 1000 and e[4] < 0.01 * e[1], 'E1 %.0f E4 %.0f' % (e[1], e[4]))
b2 = base + 8 * ROW_SEC
e = [energy(M, b2 + k * TICK_SEC, b2 + (k + 1) * TICK_SEC) for k in range(6)]
check('note delay SD3', e[1] < 1 and e[4] > 1000, 'E1 %.0f E4 %.0f' % (e[1], e[4]))

# ---- P6 pan / channel volume / global volume -------------------------------------------------
base = 6 * PAT
pl = peak(L, base + 0.05, base + 0.3)
pr = peak(R, base + 0.05, base + 0.3)
check('pan X00 hard left', pr < 0.02 * pl and abs(pl - 2 * ref_peak) < 0.05 * 2 * ref_peak,
      'L %d R %d (centre %d)' % (pl, pr, ref_peak))
b1 = base + 4 * ROW_SEC
check('channel volume M32', abs(peak(L, b1 + 0.05, b1 + 0.3) / ref_peak - 0.5) < 0.03,
      '%.3f' % (peak(L, b1 + 0.05, b1 + 0.3) / ref_peak))
b2 = base + 8 * ROW_SEC
check('global volume V40', abs(peak(L, b2 + 0.05, b2 + 0.3) / ref_peak - 0.5) < 0.03,
      '%.3f' % (peak(L, b2 + 0.05, b2 + 0.3) / ref_peak))

# ---- P7 volume envelope ----------------------------------------------------------------------
base = 7 * PAT
for k in (10, 20, 30):
    got = peak(L, base + (k + 1) * TICK_SEC - 0.006, base + (k + 1) * TICK_SEC) / ref_peak
    check('volume envelope tick %d' % k, abs(got - (k + 1) / 40) < 0.07, 'got %.3f want %.3f' % (got, (k + 1) / 40))

# ---- P8 NNA continue -------------------------------------------------------------------------
base = 8 * PAT
a1 = goertzel(M, base + 0.2, base + 0.44, 500)
a2 = goertzel(M, base + 0.2, base + 0.44, 500 * 2 ** (7 / 12))
check('before 2nd note: only 500 Hz', a1 > 1000 and a2 < 0.02 * a1, '%.0f %.0f' % (a1, a2))
b = base + 5 * ROW_SEC
a1 = goertzel(M, b, b + 0.4, 500)
a2 = goertzel(M, b, b + 0.4, 500 * 2 ** (7 / 12))
check('NNA continue: both notes sound', a1 > 1000 and a2 > 1000, '%.0f %.0f' % (a1, a2))
b = base + 13 * ROW_SEC
check('S70 cuts background voices', peak(M, b + 0.05, base + PAT) < 20, 'peak %d' % peak(M, b + 0.05, base + PAT))

# ---- P9 sustain loop + key off ---------------------------------------------------------------
base = 9 * PAT
near('sustain loop holds 500 Hz', freq(M, base + 0.05, base + 4 * ROW_SEC - 0.02), 500, 0.01)
ko = base + 4 * ROW_SEC
a1 = goertzel(M, ko + 0.004, ko + 0.12, 1000)
a0 = goertzel(M, ko + 0.004, ko + 0.12, 500)
check('key off plays the tail (1000 Hz)', a1 > 1000 and a1 > 5 * a0, '%.0f %.0f' % (a1, a0))
check('tail ends (one shot)', peak(M, ko + 0.25, base + PAT) < 20, 'peak %d' % peak(M, ko + 0.25, base + PAT))

# ---- length: pattern break (C04) + speed change (A03) ----------------------------------------
exp_end = 10 * PAT + 3 * ROW_SEC + 12 * (3 * TICK_SEC)
dur = len(L) / RATE
check('song length (break + speed)', exp_end - 0.05 <= dur - 3.0 <= exp_end + 0.3,
      'got %.2f s of song+3 s tail, want %.2f' % (dur, exp_end))
check('no clipping', max(peak(L, 0, dur), peak(R, 0, dur)) < 32767)

print('FAILED %d' % fails if fails else 'ALL OK')
sys.exit(1 if fails else 0)
