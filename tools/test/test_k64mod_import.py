#!/usr/bin/env python3
"""Test of tools/k64mod_import.py: builds tiny synthetic .mod / .s3m / .xm files here (no third-party data), imports and
bakes each with k64mod.py and checks notes, effects, samples and the blob.   test_k64mod_import.py -> PASS / FAIL"""
import math
import os
import struct
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOOLS)
import k64mod          # noqa: E402
import k64mod_import   # noqa: E402

SINE = [int(100 * math.sin(2 * math.pi * i / 32)) for i in range(64)]


def make_mod():
    h = b'synthetic mod'.ljust(20, b'\0')
    smp = b'sine'.ljust(22, b'\0') + struct.pack('>HBBHH', 32, 2, 48, 0, 32)       # 64 bytes, finetune 2, loop whole
    h += smp + (b'\0' * 22 + struct.pack('>HBBHH', 0, 0, 0, 0, 1)) * 30
    h += bytes([2, 127]) + bytes([0, 1]) + bytes(126) + b'M.K.'
    pats = b''
    for p in range(2):
        rows = [b'\0\0\0\0'] * (64 * 4)
        if p == 0:
            rows[0] = bytes([0x01, 0xAC, 0x10, 0x00])            # period 428 (C-2), sample 1
            rows[4] = bytes([0, 0, 0x0C, 0x20])            # C20 set volume 32 (effect C)
            rows[8] = bytes([0x01, 0x90, 0x0F, 0x03])            # period 400 -> nearest, F03 speed
            rows[12] = bytes([0, 0, 0x0D, 0x16])                 # D16 break to row 16
            rows[16] = bytes([0, 0, 0x0E, 0x93])                 # E93 retrigger
            rows[20] = bytes([0, 0, 0x0F, 0x90])                 # F90 tempo 144
        pats += b''.join(rows)
    return h + pats + bytes((v & 255) for v in SINE[:64])


def make_s3m():
    nord, nins, npat = 3, 1, 1
    h = bytearray(b'synthetic s3m'.ljust(28, b'\0') + b'\x1a\x10\0\0')
    h += struct.pack('<HHHHHH', nord, nins, npat, 0, 0x1320, 2)      # ffi 2 = unsigned
    h += b'SCRM' + bytes([64, 4, 120, 0xB0, 16, 252]) + bytes(10)
    h += bytes([0, 8] + [255] * 30)
    h += bytes([0, 254, 255]) + b''
    # parapointers: instrument at 0x80, pattern after the sample
    base_ins = 0x100
    h += struct.pack('<H', base_ins // 16)
    base_pat = base_ins + 0x50 + 64
    base_pat = (base_pat + 15) & ~15
    h += struct.pack('<H', base_pat // 16)
    h += bytes([0x20 | 3, 0x20 | 12] + [0] * 30)                      # pan table: ch0 left-ish, ch1 right-ish
    h = h.ljust(base_ins, b'\0')
    ins = bytearray(0x50)
    ins[0] = 1
    ins[0x0D] = 0
    struct.pack_into('<H', ins, 0x0E, (base_ins + 0x50) // 16)
    struct.pack_into('<III', ins, 0x10, 64, 0, 64)
    ins[0x1C] = 50
    ins[0x1F] = 1                                                      # loop
    struct.pack_into('<I', ins, 0x20, 12000)
    ins[0x4C:0x50] = b'SCRS'
    ins[0x30:0x30 + 4] = b'sine'
    h += ins + bytes((v + 128) & 255 for v in SINE)
    h = h.ljust(base_pat, b'\0')
    rows = bytearray()
    for r in range(64):
        if r == 0:
            rows += bytes([32 | 64 | 128 | 0, 0x40, 1, 40, 3, 0x16])          # note C-4 (0x40 -> oct 4 note 0), vol 40, C16 break
        elif r == 2:
            rows += bytes([32 | 1, 0x4A, 1])                                  # A#? key 0x4A
        rows.append(0)
    h += struct.pack('<H', len(rows) + 2) + rows
    return bytes(h)


def make_xm():
    h = bytearray(b'Extended Module: ' + b'synthetic xm'.ljust(20, b' ') + b'\x1a' + b'test'.ljust(20, b' ') + struct.pack('<H', 0x104))
    h += struct.pack('<I', 276)
    h += struct.pack('<8H', 1, 0, 2, 1, 1, 1, 5, 130) + bytes([0]) + bytes(255)
    # pattern: 8 rows x 2 channels, packed
    body = bytearray()
    for r in range(8):
        for c in range(2):
            if r == 0 and c == 0:
                body += bytes([0x80 | 1 | 2 | 4 | 8 | 16, 49, 1, 0x40, 0x0F, 0x04])   # C-4, inst 1, vol 0x40-0x10=48, F04
            elif r == 2 and c == 1:
                body += bytes([55, 1, 0, 0x0C, 0, ])                                 # full: note, ins, vol 0, eff C?, par 0
            elif r == 4 and c == 0:
                body += bytes([0x80 | 1, 97])                                        # key off
            else:
                body += bytes([0x80])
    h += struct.pack('<IBHH', 9, 0, 8, len(body)) + body
    # instrument with 1 sample
    ihead = bytearray(263)
    struct.pack_into('<I', ihead, 0, 263)
    ihead[4:4 + 4] = b'inst'
    struct.pack_into('<H', ihead, 27, 1)
    struct.pack_into('<I', ihead, 29, 40)
    for k, (t, v) in enumerate([(0, 0), (10, 64), (20, 32)]):
        struct.pack_into('<HH', ihead, 129 + 4 * k, t, v)
    ihead[225] = 3
    ihead[227] = 1                                                                    # sustain at node 1
    ihead[233] = 1 | 2                                                                # envelope on + sustain
    struct.pack_into('<H', ihead, 239, 800)                                           # fadeout
    h += ihead
    data = [int(v) & 255 for v in SINE[:64]]
    delta, prev = [], 0
    for v in data:
        delta.append((v - prev) & 255)
        prev = v
    sh = struct.pack('<IIIBbBBb', 64, 0, 64, 40, 16, 1, 200, 3) + b'\0' + b'xmsine'.ljust(22, b'\0')
    h += sh + bytes(delta)
    return bytes(h)


fails = 0


def check(name, ok, info=''):
    global fails
    print('%s %s %s' % ('ok  ' if ok else 'FAIL', name, info))
    if not ok:
        fails += 1


def bake(d, ext):
    tmp = tempfile.mkdtemp()
    src, out = os.path.join(tmp, 'x.' + ext), os.path.join(tmp, 'x.k64t')
    open(src, 'wb').write(d)
    r = subprocess.run([sys.executable, os.path.join(TOOLS, 'k64mod.py'), 'bake', src, out], capture_output=True, text=True)
    ok = r.returncode == 0 and os.path.exists(out)
    blob = open(out, 'rb').read() if ok else b''
    if not ok:
        print(r.stdout, r.stderr)
    return ok, blob


def cell(m, pat, row, ch):
    for c, v in m.patterns[pat][1][row]:
        if c == ch:
            return v
    return None


def main():
    # MOD
    d = make_mod()
    check('mod detect', k64mod_import.detect(d) == 'mod')
    m = k64mod.read_it(d)
    check('mod channels/orders', m.orders == [0, 1] and m.chpan[:4] == [0, 64, 64, 0] and len(m.patterns[0][1]) == 64)
    c0 = cell(m, 0, 0, 0)
    check('mod note period 428 -> IT 60, sample 1', c0 and c0['note'] == 60 and c0['ins'] == 1, str(c0))
    check('mod C20 -> volume 32', cell(m, 0, 1, 0)['vol'] == 32)
    check('mod F03 -> A03', cell(m, 0, 2, 0)['cmd'] == 1 and cell(m, 0, 2, 0)['par'] == 3)
    check('mod D16 -> C16 binary', cell(m, 0, 3, 0)['cmd'] == 3 and cell(m, 0, 3, 0)['par'] == 16)
    check('mod E93 -> Q03', cell(m, 0, 4, 0)['cmd'] == 17 and cell(m, 0, 4, 0)['par'] == 3)
    check('mod F90 -> T90', cell(m, 0, 5, 0)['cmd'] == 20 and cell(m, 0, 5, 0)['par'] == 0x90)
    s = m.samples[0]
    check('mod sample', len(s.pcm) == 64 and s.loop and s.loop_end == 64 and s.vol == 48 and abs(s.c5speed - 8363 * 2 ** (2 / 96)) < 2,
          'c5=%d' % s.c5speed)
    ok, blob = bake(d, 'mod')
    check('mod bake + verify', ok and k64mod.verify(blob, m))
    # S3M
    d = make_s3m()
    check('s3m detect', k64mod_import.detect(d) == 's3m')
    m = k64mod.read_it(d)
    check('s3m orders (markers dropped)', m.orders == [0, 0][:len(m.orders)] and len(m.orders) == 1, str(m.orders))
    c0 = cell(m, 0, 0, 0)
    check('s3m note C-4 -> IT 60, vol 40, C16', c0 and c0['note'] == 60 and c0['vol'] == 40 and c0['cmd'] == 3 and c0['par'] == 16, str(c0))
    check('s3m channel pan', m.chpan[0] == 3 * 64 // 15 and m.chpan[1] == 12 * 64 // 15, str(m.chpan[:2]))
    s = m.samples[0]
    check('s3m sample (unsigned)', s.pcm[0] == (SINE[0]) << 8 and s.vol == 50 and s.c5speed == 12000 and s.loop, str(s.pcm[:2]))
    ok, blob = bake(d, 's3m')
    check('s3m bake + verify', ok and k64mod.verify(blob, m))
    # XM
    d = make_xm()
    check('xm detect', k64mod_import.detect(d) == 'xm')
    m = k64mod.read_it(d)
    c0 = cell(m, 0, 0, 0)
    check('xm cell C-4 inst 1 -> IT 60', c0 and c0['note'] == 60 and c0['ins'] == 1 and c0['vol'] == 48, str(c0))
    check('xm F04 -> A04', c0['cmd'] == 1 and c0['par'] == 4)
    check('xm key off', cell(m, 0, 4, 0)['note'] == 255)
    s = m.samples[0]
    check('xm sample data (delta decoded)', [v >> 8 for v in s.pcm[:64]] == SINE[:64])
    check('xm c5speed finetune/relative', abs(s.c5speed - 8363 * 2 ** ((3 * 128 + 16) / 1536.0)) < 2, str(s.c5speed))
    ins = m.instruments[0]
    check('xm instrument env + fadeout', ins.vol_env['flags'] == 1 | 4 and ins.vol_env['num'] == 3 and ins.fadeout == 50 and ins.keyboard[60] == (60, 1),
          str((ins.vol_env['flags'], ins.fadeout)))
    ok, blob = bake(d, 'xm')
    check('xm bake + verify', ok and k64mod.verify(blob, m))
    print('k64mod_import: %s' % ('FAIL' if fails else 'PASS'))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
