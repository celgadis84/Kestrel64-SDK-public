# kestrel64-sdk — tracker module importer: ProTracker .mod, ScreamTracker .s3m, FastTracker II .xm
# -> the in-memory Module that k64mod.py bakes (so the player and the .k64t blob stay one: IT semantics).
#
# Written from the public format descriptions (own code, no third-party player/converter code).
# k64mod.py read_it() calls read() when the file is not an Impulse Tracker module, so
#   k64mod.py bake song.mod|song.s3m|song.xm out.k64t
# just works. What is converted:
#   - notes are re-based to IT notes (MOD C-2 = IT C-5 at 8363 Hz, S3M C-4 = IT C-5, XM C-4 = IT C-5);
#     the sample's relative note / finetune goes into its C5 speed
#   - effects are mapped to the IT effect set (docs/TRACKER.md "Importing .mod / .s3m / .xm"); effects without an
#     IT equivalent (MOD E0x filter / EFx invert loop, XM Lxx / Yxy / G-slide memory differences ...) are dropped
#   - MOD / S3M: sample mode, Amiga slides, old effects (IT flags 0 / 16); XM: instruments with envelopes, fadeout,
#     key map, auto vibrato; linear or Amiga slides as the file says
#   - sample data: 8-bit widened to s16 (<< 8, exact), 16-bit kept, stereo S3M samples downmixed, XM delta decoded
import math
import struct


def _classes():
    import k64mod
    return k64mod.Module, k64mod.Sample, k64mod.Instrument


def _sample(Sample, name, pcm, vol, c5, loop_b=0, loop_e=0, pingpong=False, pan=None, vib=(0, 0, 0, 0)):
    s = Sample()
    s.name = name
    s.gvl = 64
    s.vol = max(0, min(64, vol))
    s.cvt = 1
    s.dfp = 0 if pan is None else 128 | max(0, min(64, pan))
    s.pcm = pcm if pcm else None
    s.length = len(pcm)
    s.loop = loop_e > loop_b and loop_e <= len(pcm)
    s.loop_begin, s.loop_end = (loop_b, loop_e) if s.loop else (0, 0)
    s.pingpong = bool(pingpong and s.loop)
    s.sus = False
    s.sus_begin = s.sus_end = 0
    s.sus_pingpong = False
    s.c5speed = max(1, int(c5))
    s.is16, s.is_stereo, s.compressed = True, False, False
    s.flg = 1 | 2 | (16 if s.loop else 0) | (64 if s.pingpong else 0)
    s.vis, s.vid, s.vir, s.vit = vib
    return s


def _module(Module, name, speed, tempo, nch, orders, patterns, samples, instruments, linear, old_fx, compat_g,
            pans, stereo, gv=128, mv=48):
    m = Module()
    m.name = name
    m.cwt, m.cmwt, m.special = 0x0214, 0x0214, 0
    m.gv, m.mv, m.speed, m.tempo, m.sep, m.pwd = gv, mv, max(1, speed), max(32, min(255, tempo)), 128, 0
    m.chpan = (list(pans) + [32] * 64)[:64]
    m.chvol = [64] * 64
    m.orders = list(orders)
    m.stereo = stereo
    m.use_instruments = bool(instruments)
    m.linear = linear
    m.old_effects = old_fx
    m.compat_g = compat_g
    m.flags = (1 if stereo else 0) | (4 if instruments else 0) | (8 if linear else 0) | (16 if old_fx else 0) | \
        (32 if compat_g else 0)
    m.instruments = instruments
    m.samples = samples
    m.patterns = patterns
    return m


def _rows(rows, grid):
    """grid: {(row, ch): cell dict} -> the (rows, [per row [(ch, cell)]]) form of read_pattern."""
    out = [[] for _ in range(rows)]
    for (r, c) in sorted(grid):
        if grid[(r, c)]:
            out[r].append((c, grid[(r, c)]))
    return (rows, out)


def _clamp_orders(patterns, orders):
    n = len(patterns)
    return [o for o in orders if o < n] or [0]


FX = {c: i + 1 for i, c in enumerate('ABCDEFGHIJKLMNOPQRSTUVWXYZ')}


def _bcd(p):
    return min(255, (p >> 4) * 10 + (p & 15))


def _ext(sub, x):
    """IT S-command (Sxy) cell."""
    return FX['S'], (sub << 4) | (x & 15)


# ---- MOD --------------------------------------------------------------------------------------

_PERIODS = [856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
            428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
            214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113]


def _period_note(p):
    best = min(range(36), key=lambda i: abs(math.log(_PERIODS[i]) - math.log(p)))
    return 48 + best


def _mod_effect(cmd, par):
    """-> (IT cmd, IT param, volume or None); cmd None: nothing."""
    if cmd == 0:
        return (FX['J'], par, None) if par else (None, 0, None)
    simple = {1: 'F', 2: 'E', 3: 'G', 4: 'H', 5: 'L', 6: 'K', 7: 'R', 8: 'X', 9: 'O', 0xA: 'D', 0xB: 'B'}
    if cmd in simple:
        return FX[simple[cmd]], par, None
    if cmd == 0xC:
        return None, 0, min(64, par)
    if cmd == 0xD:
        return FX['C'], _bcd(par), None
    if cmd == 0xF:
        return (FX['A'], par, None) if par < 32 else (FX['T'], par, None)
    if cmd == 0xE:
        x, y = par >> 4, par & 15
        if x == 1:
            return FX['F'], 0xF0 | y, None
        if x == 2:
            return FX['E'], 0xF0 | y, None
        if x == 3:
            return (*_ext(1, y), None)
        if x == 4:
            return (*_ext(3, y), None)
        if x == 5:
            return (*_ext(2, y), None)
        if x == 6:
            return (*_ext(0xB, y), None)
        if x == 7:
            return (*_ext(4, y), None)
        if x == 8:
            return (*_ext(8, y), None)
        if x == 9:
            return FX['Q'], y, None
        if x == 0xA and y:
            return FX['D'], (y << 4) | 0xF, None
        if x == 0xB and y:
            return FX['D'], 0xF0 | y, None
        if x == 0xC:
            return (*_ext(0xC, y), None)
        if x == 0xD:
            return (*_ext(0xD, y), None)
        if x == 0xE:
            return (*_ext(0xE, y), None)
    return None, 0, None


def read_mod(d):
    Module, Sample, Instrument = _classes()
    sig = bytes(d[1080:1084])
    if sig in (b'M.K.', b'M!K!', b'FLT4', b'4CHN', b'FLT8'):
        nch = 8 if sig == b'FLT8' else 4
    elif sig[1:4] == b'CHN' and sig[:1].isdigit():
        nch = int(sig[:1])
    elif sig[2:4] == b'CH' and sig[:2].isdigit():
        nch = int(sig[:2])
    else:
        raise SystemExit('.mod: unknown signature %r (only 31-sample modules)' % sig)
    if nch > 32:
        raise SystemExit('.mod: %d channels (max 32)' % nch)
    name = d[:20].split(b'\0')[0].decode('latin-1')
    smp = []
    for i in range(31):
        o = 20 + 30 * i
        nm = d[o:o + 22].split(b'\0')[0].decode('latin-1')
        ln, ft, vol, ls, ll = struct.unpack('>HbBHH', d[o + 22:o + 30])
        ft = (d[o + 24] & 15) - (16 if d[o + 24] & 8 else 0)
        smp.append((nm, ln * 2, ft, vol, ls * 2, ll * 2))
    songlen = d[950]
    orders = list(d[952:952 + 128])[:max(1, songlen)]
    npat = max(orders) + 1
    pos = 1084
    pats = []
    for p in range(npat):
        grid = {}
        for r in range(64):
            for c in range(nch):
                b = d[pos:pos + 4]
                pos += 4
                if len(b) < 4:
                    b = b'\0\0\0\0'
                ins = (b[0] & 0xF0) | (b[2] >> 4)
                per = ((b[0] & 15) << 8) | b[1]
                cmd, par = b[2] & 15, b[3]
                cell = {}
                if per:
                    cell['note'] = _period_note(per)
                if ins:
                    cell['ins'] = ins
                icmd, ipar, vol = _mod_effect(cmd, par)
                if vol is not None:
                    cell['vol'] = vol
                if icmd:
                    cell['cmd'], cell['par'] = icmd, ipar
                grid[(r, c)] = cell
        pats.append(_rows(64, grid))
    samples = []
    for nm, ln, ft, vol, ls, ll in smp:
        raw = d[pos:pos + ln]
        pos += ln
        pcm = [(b - 256 if b > 127 else b) << 8 for b in raw]
        lb, le = (ls, min(ls + ll, len(pcm))) if ll > 2 else (0, 0)
        samples.append(_sample(Sample, nm, pcm, vol, 8363 * 2 ** (ft / 96.0), lb, le))
    pans = [[0, 64, 64, 0][c % 4] for c in range(nch)]            # Amiga: LRRL
    return _module(Module, name, 6, 125, nch, _clamp_orders(pats, orders), pats, samples, [], False, True, False,
                   pans, True)


# ---- S3M --------------------------------------------------------------------------------------

def read_s3m(d):
    Module, Sample, Instrument = _classes()
    if d[0x2C:0x30] != b'SCRM':
        raise SystemExit('.s3m: missing SCRM signature')
    name = d[:28].split(b'\0')[0].decode('latin-1')
    nord, nins, npat, flags, cwt, ffi = struct.unpack('<HHHHHH', d[0x20:0x2C])
    gv, speed, tempo, mv, uc, dp = d[0x30:0x36]
    stereo = bool(mv & 128)
    chset = list(d[0x40:0x60])
    raw_orders = list(d[0x60:0x60 + nord])
    o = 0x60 + nord
    ipar = [struct.unpack('<H', d[o + 2 * i:o + 2 * i + 2])[0] * 16 for i in range(nins)]
    o += 2 * nins
    ppar = [struct.unpack('<H', d[o + 2 * i:o + 2 * i + 2])[0] * 16 for i in range(npat)]
    o += 2 * npat
    pans = []
    for c in range(32):
        if stereo:
            pans.append(12 if chset[c] < 8 else 52)
        else:
            pans.append(32)
    if dp == 252:
        for c in range(32):
            b = d[o + c]
            if b & 0x20:
                pans[c] = (b & 15) * 64 // 15
    # order list without markers (254 skip, 255 end); Bxx targets are remapped to the new indices
    orders, remap = [], {}
    for i, v in enumerate(raw_orders):
        if v == 255:
            break
        if v < 254:
            remap[i] = len(orders)
            orders.append(v)
    last = len(orders)
    for i in range(len(raw_orders) - 1, -1, -1):          # a jump to a marker goes to the next real order
        if i in remap:
            last = remap[i]
        else:
            remap[i] = last
    samples = []
    for off in ipar:
        if off == 0 or d[off] != 1:
            samples.append(None)
            continue
        seg = ((d[off + 0x0D] << 16) | struct.unpack('<H', d[off + 0x0E:off + 0x10])[0]) * 16
        ln, lb, le = struct.unpack('<III', d[off + 0x10:off + 0x1C])
        vol, _pack, fl = d[off + 0x1C], d[off + 0x1E], d[off + 0x1F]
        c2 = struct.unpack('<I', d[off + 0x20:off + 0x24])[0]
        nm = d[off + 0x30:off + 0x4C].split(b'\0')[0].decode('latin-1')
        ln = min(ln, 4 << 20)
        chans = 2 if fl & 2 else 1
        if fl & 4:
            vals = list(struct.unpack('<%dh' % (ln * chans), d[seg:seg + 2 * ln * chans].ljust(2 * ln * chans, b'\0')))
            if ffi == 2:
                vals = [v - 32768 if v >= 0 else v for v in
                        struct.unpack('<%dH' % (ln * chans), d[seg:seg + 2 * ln * chans].ljust(2 * ln * chans, b'\0'))]
        else:
            b = d[seg:seg + ln * chans].ljust(ln * chans, b'\x80' if ffi == 2 else b'\0')
            vals = [((x - 128) if ffi == 2 else (x - 256 if x > 127 else x)) << 8 for x in b]
        if chans == 2:
            vals = [(vals[i] + vals[ln + i]) >> 1 for i in range(ln)]
        loop = fl & 1
        samples.append(_sample(Sample, nm, vals, vol, c2 or 8363, lb if loop else 0, min(le, ln) if loop else 0))
    pats = []
    for off in ppar:
        grid = {}
        if off:
            plen = struct.unpack('<H', d[off:off + 2])[0]
            p, end = off + 2, off + plen
            for r in range(64):
                while p < end:
                    w = d[p]
                    p += 1
                    if w == 0:
                        break
                    ch = w & 31
                    cell = {}
                    if w & 32:
                        n, ins = d[p], d[p + 1]
                        p += 2
                        if n == 254:
                            cell['note'] = 254
                        elif n != 255:
                            cell['note'] = (n >> 4) * 12 + (n & 15) + 12
                        if ins:
                            cell['ins'] = ins
                    if w & 64:
                        v = d[p]
                        p += 1
                        if v != 255:
                            cell['vol'] = min(64, v)
                    if w & 128:
                        c, par = d[p], d[p + 1]
                        p += 2
                        if c and c <= 26:
                            if c == 3:                       # Cxx: BCD in S3M, binary in IT
                                par = _bcd(par)
                            elif c == 2:
                                par = remap.get(par, par)
                            elif c == 22:                    # Vxx global volume 0..64 -> 0..128
                                par = min(128, par * 2)
                            cell['cmd'], cell['par'] = c, par
                    if chset[ch] < 16 and cell:
                        grid[(r, ch)] = cell
        pats.append(_rows(64, grid))
    return _module(Module, name, speed if speed else 6, tempo if tempo >= 32 else 125, 32, _clamp_orders(pats, orders),
                   pats, samples, [], False, True, True, pans, stereo, gv=min(128, (gv & 127) * 2), mv=mv & 127)


# ---- XM ---------------------------------------------------------------------------------------

_XM_VIBWAVE = {0: 0, 1: 2, 2: 1, 3: 1}


def _xm_effect(cmd, par):
    """-> (IT cmd, IT param) or (None, 0)."""
    simple = {0x1: 'F', 0x2: 'E', 0x3: 'G', 0x4: 'H', 0x5: 'L', 0x6: 'K', 0x7: 'R', 0x8: 'X', 0x9: 'O', 0xA: 'D',
              0xB: 'B', 0x19: 'P', 0x1B: 'Q', 0x1D: 'I'}
    if cmd == 0:
        return (FX['J'], par) if par else (None, 0)
    if cmd in simple:
        return FX[simple[cmd]], par
    if cmd == 0xD:
        return FX['C'], _bcd(par)
    if cmd == 0xF:
        return (FX['A'], par) if par < 32 else (FX['T'], par)
    if cmd == 0x10:
        return FX['V'], min(128, par * 2)
    if cmd == 0x11:
        return FX['W'], par
    if cmd == 0x21:
        x, y = par >> 4, par & 15
        if x == 1:
            return FX['F'], 0xE0 | y
        if x == 2:
            return FX['E'], 0xE0 | y
        return None, 0
    if cmd == 0xE:
        x, y = par >> 4, par & 15
        tab = {1: ('F', 0xF0 | y), 2: ('E', 0xF0 | y), 9: ('Q', y)}
        if x in tab:
            return FX[tab[x][0]], tab[x][1]
        sub = {3: 1, 4: 3, 5: 2, 6: 0xB, 7: 4, 8: 8, 0xC: 0xC, 0xD: 0xD, 0xE: 0xE}
        if x in sub:
            return _ext(sub[x], y)
        if x == 0xA and y:
            return FX['D'], (y << 4) | 0xF
        if x == 0xB and y:
            return FX['D'], 0xF0 | y
    return None, 0


def _xm_volcol(v):
    if v < 0x10:
        return None
    if v <= 0x50:
        return v - 0x10
    hi, x = v >> 4, v & 15
    n9 = min(x, 9)
    if hi == 0x6:
        return 95 + n9
    if hi == 0x7:
        return 85 + n9
    if hi == 0x8:
        return 75 + n9
    if hi == 0x9:
        return 65 + n9
    if hi == 0xB:
        return 203 + n9
    if hi == 0xC:
        return 128 + x * 64 // 15
    if hi == 0xF:
        return 193 + (x * 9 + 14) // 15
    return None


def _xm_env(pts, n, sus, ls, le, typ, pan):
    flags = (1 if typ & 1 else 0) | (4 if typ & 2 else 0) | (2 if typ & 4 else 0)
    nodes = []
    for i in range(min(n, 12)):
        t, v = pts[i]
        nodes.append(((v - 32) if pan else v, t))
    if len(nodes) < 2:
        nodes = [(32 if pan else 64, 0), (32 if pan else 64, 10)]
        flags = 0
    return {'flags': flags, 'num': len(nodes), 'lpb': ls if ls < len(nodes) else 0, 'lpe': le if le < len(nodes) else 0,
            'slb': sus if sus < len(nodes) else 0, 'sle': sus if sus < len(nodes) else 0, 'nodes': nodes}


def read_xm(d):
    Module, Sample, Instrument = _classes()
    if d[:17] != b'Extended Module: ':
        raise SystemExit('.xm: missing signature')
    name = d[17:37].split(b'\0')[0].decode('latin-1').rstrip()
    ver = struct.unpack('<H', d[58:60])[0]
    if ver != 0x0104:
        raise SystemExit('.xm: version %04X not supported (only 1.04)' % ver)
    hsize = struct.unpack('<I', d[60:64])[0]
    songlen, _rst, nch, npat, nins, fl, speed, bpm = struct.unpack('<8H', d[64:80])
    orders = list(d[80:80 + 256])[:max(1, songlen)]
    if nch > 32:
        raise SystemExit('.xm: %d channels (max 32)' % nch)
    pos = 60 + hsize
    pats = []
    for p in range(npat):
        phl, _pk, rows, psz = struct.unpack('<IBHH', d[pos:pos + 9])
        pos += phl
        body = d[pos:pos + psz]
        pos += psz
        grid, q = {}, 0
        for r in range(rows):
            for c in range(nch):
                if q >= len(body):
                    break
                b = body[q]
                q += 1
                note = ins = vol = eff = par = 0
                if b & 0x80:
                    if b & 1:
                        note = body[q]; q += 1
                    if b & 2:
                        ins = body[q]; q += 1
                    if b & 4:
                        vol = body[q]; q += 1
                    if b & 8:
                        eff = body[q]; q += 1
                    if b & 16:
                        par = body[q]; q += 1
                else:
                    note = b
                    ins, vol, eff, par = body[q:q + 4]
                    q += 4
                cell = {}
                if note == 97:
                    cell['note'] = 255
                elif note:
                    cell['note'] = note - 1 + 12
                if ins:
                    cell['ins'] = ins
                vc = _xm_volcol(vol)
                if vc is not None:
                    cell['vol'] = vc
                if eff == 0x14 and 'note' not in cell:             # Kxx key off
                    cell['note'] = 255
                else:
                    icmd, ipar = _xm_effect(eff, par)
                    if icmd:
                        cell['cmd'], cell['par'] = icmd, ipar
                if cell:
                    grid[(r, c)] = cell
        pats.append(_rows(rows, grid))
    samples, insts = [], []
    for i in range(nins):
        isz = struct.unpack('<I', d[pos:pos + 4])[0]
        nsm = struct.unpack('<H', d[pos + 27:pos + 29])[0]
        inst = None
        if nsm:
            shs = struct.unpack('<I', d[pos + 29:pos + 33])[0]
            kmap = list(d[pos + 33:pos + 129])
            vp = [struct.unpack('<HH', d[pos + 129 + 4 * k:pos + 133 + 4 * k]) for k in range(12)]
            pp = [struct.unpack('<HH', d[pos + 177 + 4 * k:pos + 181 + 4 * k]) for k in range(12)]
            nv, np_, vsus, vls, vle, psus, pls, ple, vty, pty, vt, vsw, vd, vr = d[pos + 225:pos + 239]
            fade = struct.unpack('<H', d[pos + 239:pos + 241])[0]
            base = len(samples)
            q = pos + isz
            heads = []
            for k in range(nsm):
                heads.append(struct.unpack('<IIIBbBBb', d[q:q + 17]) + (d[q + 18:q + 40].split(b'\0')[0].decode('latin-1'),))
                q += shs
            for (ln, ls, ll, vol, ft, ty, pan, rel, nm) in heads:
                is16 = bool(ty & 16)
                raw = d[q:q + ln]
                q += ln
                if is16:
                    n = ln // 2
                    vals = list(struct.unpack('<%dh' % n, raw[:2 * n]))
                    acc = 0
                    for k in range(n):
                        acc = (acc + vals[k]) & 0xFFFF
                        vals[k] = acc - 65536 if acc > 32767 else acc
                    ls, ll = ls // 2, ll // 2
                else:
                    acc = 0
                    vals = []
                    for b in raw:
                        acc = (acc + b) & 255
                        vals.append((acc - 256 if acc > 127 else acc) << 8)
                loop = ty & 3
                lb, le = (ls, min(ls + ll, len(vals))) if loop and ll > 0 else (0, 0)
                c5 = 8363 * 2 ** ((rel * 128 + ft) / (12 * 128.0))
                samples.append(_sample(Sample, nm, vals, vol, c5, lb, le, loop == 2, pan * 64 // 255,
                                       (vsw, vd, vr, _XM_VIBWAVE.get(vt, 0))))
            inst = Instrument()
            inst.name = d[pos + 4:pos + 26].split(b'\0')[0].decode('latin-1')
            inst.nna, inst.dct, inst.dca = 0, 0, 0
            inst.fadeout = min(256, fade // 16)
            inst.pps, inst.ppc, inst.gbv, inst.dfp, inst.rv, inst.rp = 0, 60, 128, 128 | 32, 0, 0
            inst.keyboard = []
            for t in range(120):
                n = t - 12
                sm = (base + min(kmap[n], nsm - 1) + 1) if 0 <= n < 96 else 0
                inst.keyboard.append((t, sm))
            inst.vol_env = _xm_env(vp, nv, vsus, vls, vle, vty, False)
            inst.pan_env = _xm_env(pp, np_, psus, pls, ple, pty, True)
            inst.pitch_env = {'flags': 0, 'num': 2, 'lpb': 0, 'lpe': 0, 'slb': 0, 'sle': 0, 'nodes': [(0, 0), (0, 10)]}
            pos = q
        else:
            pos += isz
        insts.append(inst)
    return _module(Module, name, speed, bpm, nch, _clamp_orders(pats, orders), pats, samples, insts, bool(fl & 1), False,
                   False, [32] * nch, True)


# ---- entry ------------------------------------------------------------------------------------

def detect(d):
    """'mod' / 's3m' / 'xm' / None from the content."""
    if d[:17] == b'Extended Module: ':
        return 'xm'
    if len(d) > 0x30 and d[0x2C:0x30] == b'SCRM':
        return 's3m'
    if len(d) > 1084 and (d[1080:1084] in (b'M.K.', b'M!K!', b'FLT4', b'FLT8', b'4CHN') or
                          d[1081:1084] == b'CHN' or d[1082:1084] == b'CH'):
        return 'mod'
    return None


def read(d):
    kind = detect(d)
    if kind == 'mod':
        return read_mod(d)
    if kind == 's3m':
        return read_s3m(d)
    if kind == 'xm':
        return read_xm(d)
    raise SystemExit('not a supported tracker module (.it, .mod, .s3m, .xm)')
