# kestrel64-sdk — synthetic Impulse Tracker module for the tracker player tests and demo.
#
# Generated from scratch (sine / click samples made here), no third-party data. Used by
#   k64mod.py synth out.it        the public demo module and the host validation
#   tools/trackerhost/validate_synth.py   which renders it and checks every effect
#
# Instrument mode, linear slides, speed 6, tempo 125 (tick = 20 ms = 640 frames at 32 kHz,
# row = 120 ms). One pattern (16 rows) per effect group; ORDER lists them. Samples:
#   1 sine, 32 samples looped, C-5 speed 16000 -> C-5 = 500 Hz
#   2 click: 100 samples decaying sine burst, one shot
#   3 sustain loop: 32-sample sine looped until key off, then a 2400-sample tail at 2x pitch
# Instruments: 1 -> sample 1, 2 -> sample 2, 3 -> sample 3, 4 -> sample 1 with a volume
# envelope fading in, 5 -> sample 1 with NNA continue.
import math
import struct

RATE_C5 = 16000
SPEED, TEMPO = 6, 125
ROW_SEC = SPEED * 2.5 / TEMPO
TICK_SEC = 2.5 / TEMPO
ROWS = 16

FX = {c: i + 1 for i, c in enumerate('ABCDEFGHIJKLMNOPQRSTUVWXYZ')}


def sine(n, cycles=1, amp=30000):
    return [int(round(amp * math.sin(2 * math.pi * cycles * i / n))) for i in range(n)]


def samples():
    s1 = sine(32)
    s2 = [int(30000 * math.exp(-i / 18.0) * math.sin(2 * math.pi * i / 12)) for i in range(100)]
    s3 = sine(32) + sine(32, cycles=2)[:0]
    tail = [int(24000 * math.sin(2 * math.pi * 2 * i / 32)) for i in range(2400)]
    s3 = sine(32) + tail
    # loop / sustain loop: (flags, loop begin, loop end, sus begin, sus end)
    return [
        (s1, 16, 0, 32, 0, 0),         # looped
        (s2, 0, 0, 0, 0, 0),           # one shot
        (s3, 32, 0, 0, 0, 32),         # sustain loop 0..32
    ]


def sample_header(idx, pcm, flg_loop, lb, le, sb, se, dataptr):
    flg = 1 | 2 | flg_loop      # data present, 16 bit
    h = b'IMPS' + b'synth%03d.smp' % idx + b'\0'
    h += bytes([64, flg, 64]) + (b'synth sample %d' % idx).ljust(26, b'\0')
    h += bytes([1, 0])          # cvt: signed
    h += struct.pack('<IIIIIII', len(pcm), lb, le, RATE_C5, sb, se, dataptr)
    h += bytes([0, 0, 0, 0])
    assert len(h) == 80, len(h)
    return h


def env(points, flags=1, lpb=0, lpe=0, slb=0, sle=0):
    b = bytes([flags, len(points), lpb, lpe, slb, sle])
    for y, t in points:
        b += bytes([y & 255]) + struct.pack('<H', t)
    b += b'\0\0\0' * (25 - len(points))
    return b


def instrument(idx, smp, nna=0, fadeout=0, vol_env=None):
    h = b'IMPI' + b'synth%03d.ins' % idx + b'\0'
    h = h + bytes([nna, 0, 0]) + struct.pack('<H', fadeout)
    h += bytes([0, 60, 128, 32 + 0, 0, 0, 0])      # pps, ppc, gbv, dfp, rv, rp, tbd
    h = h[:0x20].ljust(0x20, b'\0') + (b'synth instrument %d' % idx).ljust(26, b'\0')
    h = h.ljust(0x40, b'\0')
    for n in range(120):
        h += bytes([n, smp])
    off = 0x130
    assert len(h) <= off
    h = h.ljust(off, b'\0')
    if vol_env:
        h += env(*vol_env) if isinstance(vol_env[0], list) else env(vol_env)
    else:
        h += env([(64, 0), (64, 10)], flags=0)
    h += env([(0, 0), (0, 10)], flags=0)
    h += env([(0, 0), (0, 10)], flags=0)
    h = h.ljust(554, b'\0')
    return h


def pattern(cells):
    """cells: {(row, chan): (note, ins, vol, 'X', par)} -> IT packed pattern"""
    body = bytearray()
    for r in range(ROWS):
        for (rr, ch) in sorted(k for k in cells if k[0] == r):
            note, ins, vol, cmd, par = cells[(rr, ch)]
            mask = (1 if note is not None else 0) | (2 if ins else 0) | (4 if vol is not None else 0) | \
                (8 if cmd else 0)
            body.append((ch + 1) | 128)
            body.append(mask)
            if note is not None:
                body.append(note)
            if ins:
                body.append(ins)
            if vol is not None:
                body.append(vol)
            if cmd:
                body.append(FX[cmd])
                body.append(par)
        body.append(0)
    return struct.pack('<HHI', len(body), ROWS, 0) + bytes(body)


C5, OFF, CUT = 60, 255, 254


def patterns():
    P = []
    # 0 pitch: C-5, C-6, A-4 then note cut
    P.append({(0, 0): (C5, 1, None, None, 0), (4, 0): (C5 + 12, 1, None, None, 0),
              (8, 0): (C5 - 3, 1, None, None, 0), (12, 0): (CUT, 0, None, None, 0)})
    # 1 volume slide D04 from row 1
    c = {(0, 0): (C5, 1, 64, None, 0)}
    for r in range(1, 8):
        c[(r, 0)] = (None, 0, None, 'D', 0x04)
    c[(8, 0)] = (CUT, 0, None, None, 0)
    P.append(c)
    # 2 tone portamento G01 toward G-5 (n=67)
    c = {(0, 0): (C5, 1, None, None, 0), (1, 0): (C5 + 7, 0, None, 'G', 0x01)}
    for r in range(2, 8):
        c[(r, 0)] = (None, 0, None, 'G', 0x00)
    c[(8, 0)] = (CUT, 0, None, None, 0)
    P.append(c)
    # 3 vibrato H48
    c = {(0, 0): (C5, 1, None, 'H', 0x48)}
    for r in range(1, 8):
        c[(r, 0)] = (None, 0, None, 'H', 0x00)
    c[(8, 0)] = (CUT, 0, None, None, 0)
    P.append(c)
    # 4 arpeggio J37
    c = {(0, 0): (C5, 1, None, 'J', 0x37)}
    for r in range(1, 4):
        c[(r, 0)] = (None, 0, None, 'J', 0x00)
    c[(4, 0)] = (CUT, 0, None, None, 0)
    P.append(c)
    # 5 retrigger Q03 on a click, SC3 cut, SD3 delay
    c = {(0, 0): (C5, 2, None, 'Q', 0x03), (1, 0): (None, 0, None, 'Q', 0x00),
         (4, 1): (C5, 1, None, 'S', 0xC3), (6, 1): (CUT, 0, None, None, 0),
         (8, 2): (C5, 1, None, 'S', 0xD3), (10, 2): (CUT, 0, None, None, 0)}
    P.append(c)
    # 6 pan X00 (left), channel volume M32, global volume V40
    c = {(0, 0): (C5, 1, None, 'X', 0x00), (3, 0): (CUT, 0, None, None, 0),
         (4, 1): (C5, 1, None, 'M', 0x20), (7, 1): (CUT, 0, None, None, 0),
         (8, 2): (C5, 1, None, 'V', 0x40), (11, 2): (CUT, 0, None, None, 0)}
    P.append(c)
    # 7 volume envelope fade in (instrument 4)
    c = {(0, 0): (C5, 4, None, 'V', 0x80), (8, 0): (CUT, 0, None, None, 0)}
    P.append(c)
    # 8 NNA continue: C-5 then (continue) G-5 on the same channel; both sound
    c = {(0, 0): (C5, 5, None, None, 0), (4, 0): (C5 + 7, 5, None, None, 0),
         (10, 0): (CUT, 0, None, None, 0), (12, 0): (None, 0, None, 'S', 0x70)}
    P.append(c)
    # 9 sustain loop sample, key off at row 4
    c = {(0, 0): (C5, 3, None, None, 0), (4, 0): (OFF, 0, None, None, 0)}
    P.append(c)
    # 10 pattern break: row 2 of this pattern jumps to row 4 of the next (rows 2,3 skipped there)
    c = {(0, 0): (C5, 1, None, None, 0), (2, 0): (None, 0, None, 'C', 0x04)}
    P.append(c)
    # 11 (target of the break) CUT at row 6 of this pattern, speed change A03 at row 4
    c = {(4, 0): (None, 0, None, 'A', 0x03), (6, 0): (CUT, 0, None, None, 0)}
    P.append(c)
    return P


ORDER = list(range(12))


def build():
    smps = samples()
    pats = [pattern(p) for p in patterns()]
    insts = [instrument(1, 1), instrument(2, 2), instrument(3, 3),
             instrument(4, 1, vol_env=[(0, 0), (64, 40)]),   # fade in over 40 ticks
             instrument(5, 1, nna=1)]
    nord, nins, nsmp, npat = len(ORDER), len(insts), len(smps), len(pats)
    h = bytearray(b'IMPM' + b'k64 synthetic test'.ljust(26, b'\0') + b'\x04\x10')
    h += struct.pack('<HHHH', nord, nins, nsmp, npat)
    h += struct.pack('<HHHH', 0x0214, 0x0214, 4 | 8, 0)        # cwt cmwt flags(inst, linear) special
    h += bytes([128, 48, SPEED, TEMPO, 128, 0])
    h += struct.pack('<HII', 0, 0, 0)
    h = h.ljust(64, b'\0')
    h += bytes([32] * 64) + bytes([64] * 64)
    h += bytes(ORDER)
    tab = len(h)
    pos = tab + 4 * (nins + nsmp + npat)
    ioffs, soffs, poffs = [], [], []
    body = bytearray()
    for b in insts:
        ioffs.append(pos + len(body))
        body += b
    for i in range(nsmp):
        soffs.append(pos + len(body))
        body += b'\0' * 80
    pcm_ptr = []
    for pcm, *_ in smps:
        pcm_ptr.append(pos + len(body))
        body += struct.pack('<%dh' % len(pcm), *pcm)
    for p in pats:
        poffs.append(pos + len(body))
        body += p
    # fill sample headers now that the data pointers are known
    for i, (pcm, flg_loop, lb, le, sb, se) in enumerate(smps):
        so = soffs[i] - pos
        body[so:so + 80] = sample_header(i + 1, pcm, flg_loop, lb, le, sb, se, pcm_ptr[i])
    out = h + b''.join(struct.pack('<I', o) for o in ioffs + soffs + poffs) + body
    return bytes(out)


def write(path):
    data = build()
    open(path, 'wb').write(data)
    return len(data)
