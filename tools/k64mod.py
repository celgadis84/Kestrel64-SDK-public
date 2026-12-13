# kestrel64-sdk — tracker module baker: Impulse Tracker (.it) -> .k64t (docs/TRACKER.md).
#
# Written from the public ITTECH format description. Reads the module (header, orders,
# instruments, samples, patterns), decodes the IT 2.14 / 2.15 compressed samples and writes
# a compact big-endian blob the tracker player (include/k64/tracker.h) reads in place:
#   - PCM samples are kept bit for bit (8-bit samples are widened to s16 by << 8, which is
#     exact; the baked signal is the original one). Stereo samples are downmixed to mono.
#   - Samples with a loop are cut at the loop end (what follows is never played), ping-pong
#     loops are unrolled into a forward loop, every sample ends with the guard sample the
#     mixer needs; a sustain loop gets its own prefix copy (see docs/TRACKER.md).
#   - Patterns are stored sparse: only the cells that have data.
#
# Usage:
#   k64mod.py bake  in.it out.k64t [--stats]     (in: .it, or .mod / .s3m / .xm via k64mod_import.py)
#   k64mod.py info  in.it                 effects, volume column commands, sample / pattern usage
#   k64mod.py check out.k64t in.it        decodes the blob again and compares it with the module
#   k64mod.py synth out.it                writes a small synthetic module (public demo, no data)
#
# Blob layout (big-endian), see docs/TRACKER.md for the full description:
#   0   'K6T1'
#   4   u16 flags: 1 stereo, 2 instruments, 4 linear slides, 8 old effects, 16 compat Gxx
#   6   u8 speed, u8 tempo, 8 u8 global vol (0..128), u8 mix vol, u8 pan separation, u8 pitch wheel depth
#   12  u16 norders, u16 ninst, u16 nsamples, u16 npatterns, u16 nchannels, u16 0
#   24  u32 orders, u32 instruments (offsets table), u32 samples (40-byte records),
#       u32 patterns (offsets table), u32 total size
#   64  u8 channel pan[64], u8 channel volume[64]            (192-byte header)
import struct
import sys

# ---- reading ----------------------------------------------------------------------------------


class Reader:
    def __init__(self, d):
        self.d = d
        self.p = 0


def u16(d, o):
    return d[o] | d[o + 1] << 8


def u32(d, o):
    return d[o] | d[o + 1] << 8 | d[o + 2] << 16 | d[o + 3] << 24


class BitStream:
    """Bits from LSB first, as the IT sample compressor writes them."""

    def __init__(self, d):
        self.d = d
        self.pos = 0   # bit position

    def read(self, n):
        v = 0
        for i in range(n):
            byte = self.pos >> 3
            if byte >= len(self.d):
                raise ValueError('compressed sample: bit stream ended')
            v |= ((self.d[byte] >> (self.pos & 7)) & 1) << i
            self.pos += 1
        return v


def _sx(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def decompress_it(d, off, length, is16, it215):
    """IT 2.14 / 2.15 sample decompression, length in samples. Blocks of 0x8000 samples
    (8-bit) / 0x4000 samples (16-bit), each prefixed with its u16 byte size; the running
    sums restart in every block. Width coding (ITTECH): a value of `width` bits is either a
    sample delta or, in the escape cases, a new width."""
    out = []
    bits = 16 if is16 else 8
    blk = 0x4000 if is16 else 0x8000
    half = 1 << (bits - 1)
    full = 1 << bits
    pos = off
    while len(out) < length:
        n = min(blk, length - len(out))
        csize = u16(d, pos)
        bs = BitStream(d[pos + 2:pos + 2 + csize])
        pos += 2 + csize
        width = bits + 1
        d1 = d2 = 0
        got = 0
        while got < n:
            value = bs.read(width)
            if width < 7:                                   # method 1: widths 1..6
                if value == 1 << (width - 1):
                    nw = bs.read(4 if is16 else 3) + 1
                    width = nw if nw < width else nw + 1
                    continue
                v = _sx(value, width)
            elif width < bits + 1:                          # method 2: widths 7..bits
                border = ((0xFFFF if is16 else 0xFF) >> (bits + 1 - width)) - (8 if is16 else 4)
                if border < value <= border + (16 if is16 else 8):
                    value -= border
                    width = value if value < width else value + 1
                    continue
                v = _sx(value, width)
            else:                                           # method 3: width bits + 1
                if value & full:
                    width = (value + 1) & 0xFF
                    continue
                v = _sx(value, bits)
            d1 = ((d1 + v + half) & (full - 1)) - half
            if it215:
                d2 = ((d2 + d1 + half) & (full - 1)) - half
                out.append(d2)
            else:
                out.append(d1)
            got += 1
    return out[:length]


class Sample:
    pass


class Instrument:
    pass


class Module:
    pass


def read_envelope(d, o):
    e = {'flags': d[o], 'num': d[o + 1], 'lpb': d[o + 2], 'lpe': d[o + 3], 'slb': d[o + 4], 'sle': d[o + 5],
         'nodes': []}
    for i in range(25):
        y = d[o + 6 + i * 3]
        e['nodes'].append((y - 256 if y > 127 else y, u16(d, o + 7 + i * 3)))
    e['nodes'] = e['nodes'][:e['num']]
    return e


def read_it(path_or_bytes):
    d = path_or_bytes if isinstance(path_or_bytes, (bytes, bytearray)) else open(path_or_bytes, 'rb').read()
    if d[:4] != b'IMPM':
        import k64mod_import          # .mod / .s3m / .xm (docs/TRACKER.md)
        return k64mod_import.read(bytes(d))
    m = Module()
    m.name = d[4:30].split(b'\0')[0].decode('latin-1')
    nord, nins, nsmp, npat = struct.unpack('<HHHH', d[32:40])
    m.cwt, m.cmwt, m.flags, m.special = struct.unpack('<HHHH', d[40:48])
    m.gv, m.mv, m.speed, m.tempo, m.sep, m.pwd = d[48:54]
    m.chpan = list(d[64:128])
    m.chvol = list(d[128:192])
    m.orders = list(d[192:192 + nord])
    o = 192 + nord
    ioff = [u32(d, o + 4 * i) for i in range(nins)]
    o += 4 * nins
    soff = [u32(d, o + 4 * i) for i in range(nsmp)]
    o += 4 * nsmp
    poff = [u32(d, o + 4 * i) for i in range(npat)]
    m.stereo = bool(m.flags & 1)
    m.use_instruments = bool(m.flags & 4)
    m.linear = bool(m.flags & 8)
    m.old_effects = bool(m.flags & 16)
    m.compat_g = bool(m.flags & 32)
    # instruments (new format, Cmwt >= 0x200)
    m.instruments = []
    for off in ioff:
        if off == 0 or d[off:off + 4] != b'IMPI':
            m.instruments.append(None)
            continue
        if m.cmwt < 0x200:
            raise SystemExit('old (pre 2.00) instrument format not supported')
        i = Instrument()
        i.nna, i.dct, i.dca = d[off + 0x11], d[off + 0x12], d[off + 0x13]
        i.fadeout = u16(d, off + 0x14)
        i.pps = d[off + 0x16] - 256 if d[off + 0x16] > 127 else d[off + 0x16]
        i.ppc, i.gbv, i.dfp, i.rv, i.rp = d[off + 0x17:off + 0x1C]
        i.name = d[off + 0x20:off + 0x3A].split(b'\0')[0].decode('latin-1')
        i.keyboard = [(d[off + 0x40 + 2 * k], d[off + 0x41 + 2 * k]) for k in range(120)]
        i.vol_env = read_envelope(d, off + 0x130)
        i.pan_env = read_envelope(d, off + 0x181)
        i.pitch_env = read_envelope(d, off + 0x1D2)
        m.instruments.append(i)
    # samples
    m.samples = []
    for off in soff:
        if off == 0 or d[off:off + 4] != b'IMPS':
            m.samples.append(None)
            continue
        s = Sample()
        s.name = d[off + 0x14:off + 0x2E].split(b'\0')[0].decode('latin-1')
        s.gvl, s.flg, s.vol, s.cvt, s.dfp = d[off + 0x11], d[off + 0x12], d[off + 0x13], d[off + 0x2E], d[off + 0x2F]
        s.length, s.loop_begin, s.loop_end, s.c5speed, s.sus_begin, s.sus_end, ptr = struct.unpack('<IIIIIII', d[off + 0x30:off + 0x4C])
        s.vis, s.vid, s.vir, s.vit = d[off + 0x4C:off + 0x50]
        s.is16 = bool(s.flg & 2)
        s.is_stereo = bool(s.flg & 4)
        s.compressed = bool(s.flg & 8)
        s.loop = bool(s.flg & 16)
        s.sus = bool(s.flg & 32)
        s.pingpong = bool(s.flg & 64)
        s.sus_pingpong = bool(s.flg & 128)
        s.pcm = None
        if s.flg & 1 and s.length:
            s.pcm = read_sample_data(d, s, ptr)
        m.samples.append(s)
    # patterns
    m.patterns = []
    for off in poff:
        m.patterns.append(read_pattern(d, off) if off else (64, []))
    return m


def read_sample_data(d, s, ptr):
    chans = 2 if s.is_stereo else 1
    signed = bool(s.cvt & 1)
    delta = bool(s.cvt & 4)
    big = bool(s.cvt & 2)
    out = []
    for c in range(chans):
        if s.compressed:
            # a compressed stereo sample stores each channel as its own run of blocks
            # (the second one follows the first): find where the first ends by decoding
            raise_pos = ptr
            if c == 0:
                vals, endp = decompress_run(d, raise_pos, s)
                ptr = endp
            else:
                vals, endp = decompress_run(d, ptr, s)
            out.append(vals)
        else:
            n = s.length
            if s.is16:
                raw = d[ptr:ptr + 2 * n]
                vals = list(struct.unpack('>' if big else '<', b'')[:0]) if False else \
                    list(struct.unpack(('>' if big else '<') + '%dh' % n if signed else
                                       ('>' if big else '<') + '%dH' % n, raw))
                if not signed:
                    vals = [v - 32768 for v in vals]
                ptr += 2 * n
            else:
                raw = d[ptr:ptr + n]
                vals = [b - 128 for b in raw] if not signed else [b - 256 if b > 127 else b for b in raw]
                vals = [v << 8 for v in vals]
                ptr += n
            if delta:
                acc = 0
                nv = []
                for v in vals:
                    acc = (acc + v) & 0xFFFF
                    nv.append(acc - 65536 if acc > 32767 else acc)
                vals = nv
            out.append(vals)
    if chans == 2:
        return [(a + b) >> 1 for a, b in zip(out[0], out[1])]
    return out[0]


def decompress_run(d, ptr, s):
    """Decodes one compressed channel (s.length samples) and returns (samples16, end position)."""
    it215 = None
    vals = decompress_it(d, ptr, s.length, s.is16, s.cvt & 4 != 0)
    # walk the block sizes to find the end
    n = s.length
    blk = 0x4000 if s.is16 else 0x8000
    pos = ptr
    done = 0
    while done < n:
        pos += 2 + u16(d, pos)
        done += min(blk, n - done)
    if not s.is16:
        vals = [v << 8 for v in vals]
    # unsigned-converted compressed samples are not used by the compressor (always signed)
    return vals, pos


def read_pattern(d, off):
    length, rows = struct.unpack('<HH', d[off:off + 4])
    p = off + 8
    end = p + length
    cells = []     # per row: list of (chan, note, ins, vol, cmd, par) with None for absent
    last_mask = [0] * 64
    last = [[0, 0, 0, 0, 0, 0] for _ in range(64)]
    for r in range(rows):
        row = []
        while True:
            if p >= end:
                break
            cv = d[p]
            p += 1
            if cv == 0:
                break
            ch = (cv - 1) & 63
            if cv & 128:
                last_mask[ch] = d[p]
                p += 1
            mask = last_mask[ch]
            c = [None] * 5
            L = last[ch]
            if mask & 1:
                L[0] = d[p]
                p += 1
            if mask & 2:
                L[1] = d[p]
                p += 1
            if mask & 4:
                L[2] = d[p]
                p += 1
            if mask & 8:
                L[3], L[4] = d[p], d[p + 1]
                p += 2
            cell = {}
            if mask & 0x11:
                cell['note'] = L[0]
            if mask & 0x22:
                cell['ins'] = L[1]
            if mask & 0x44:
                cell['vol'] = L[2]
            if mask & 0x88:
                cell['cmd'] = L[3]
                cell['par'] = L[4]
            if cell:
                row.append((ch, cell))
        cells.append(row)
    return (rows, cells)


# ---- baking -----------------------------------------------------------------------------------

def be16(v):
    return struct.pack('>H', v)


def be32(v):
    return struct.pack('>I', v)


def bake_sample(s):
    """-> (main s16 list incl. guard, loop_begin, len, alt s16 list or None, flags)"""
    pcm = s.pcm
    n = len(pcm)
    lb, le = s.loop_begin, min(s.loop_end, n)
    sb, se = s.sus_begin, min(s.sus_end, n)
    loop = s.loop and le > lb
    sus = s.sus and se > sb
    main = list(pcm)
    loop_begin = 0xFFFFFFFF
    if loop:
        main = main[:le]
        if s.pingpong:
            # forward part, then the same samples backwards without repeating the end points
            main = main + main[le - 2:lb:-1] if le - lb > 2 else main
        loop_begin = lb
        guard = main[lb]
    else:
        guard = 0
    # a sustain loop with no normal loop: after key off the sample plays on to the end
    ln = len(main)
    main.append(guard)
    alt = None
    if sus:
        alt = list(pcm[:se])
        if s.sus_pingpong and se - sb > 2:
            alt = alt + alt[se - 2:sb:-1]
        alt.append(alt[sb])
    return main, loop_begin, ln, alt, sb, len(alt) - 1 if alt else 0


def adpcm_blob(main, lbeg, npred=4):
    """VADPCM sample blob (K6A1, tools/k64adpcm.py) of `main` (s16 list without the guard
    sample): loop start aligned to 16 samples (silence before the attack), loop length made a
    multiple of 16 by repeating the loop (short) or trimming it (long, < 0.5 % off). Returns
    (blob, length, loop start) as the mixer plays them."""
    import k64adpcm
    x = list(main)
    loop = lbeg if lbeg != 0xFFFFFFFF else None
    if loop is not None:
        pad = (-loop) % 16
        x = [0] * pad + x
        loop += pad
        body = x[loop:]
        if len(body) % 16:
            if len(body) >= 512:
                body = body[:len(body) // 16 * 16]
            else:
                body = body * (16 // __import__('math').gcd(len(body), 16))
        x = x[:loop] + body
        nframes = len(x) // 16
        length = len(x)
    else:
        length = len(x)
        nframes = length // 16 + 1
        x = x + [0] * (nframes * 16 - length)
    book = k64adpcm.design_book(x, nframes, npred)
    ctls, nibs, states = k64adpcm.encode_all(x, nframes, book)
    st = [0] * 8 if loop is None else states[loop // 2:loop // 2 + 8]
    frames = k64adpcm.pack_frames(ctls, nibs)
    cb = b''.join(struct.pack('>16h', *(p0 + p1)) for p0, p1 in book)
    hdr = struct.pack('>4s7I8h', b'K6A1', 32000, length, loop if loop is not None else 0xFFFFFFFF,
                      nframes, npred, 48, 48 + len(cb), *st)
    return hdr + cb + bytes(frames), length, loop if loop is not None else 0xFFFFFFFF


def bake(m, adpcm=False):
    body = bytearray()
    out_samples = []
    sample_recs = []
    # sample data first (after the header and tables, 8-byte aligned)
    chunks = []

    al = 15 if adpcm else 7

    def add_chunk(vals, raw=None):
        pos = sum(len(c) for c in chunks)
        b = raw if raw is not None else struct.pack('>%dh' % len(vals), *vals)
        pad = (-len(b)) & al
        chunks.append(b + b'\0' * pad)
        return pos

    sample_info = []
    for s in m.samples:
        if s is None or s.pcm is None:
            sample_info.append(None)
            continue
        main, lbeg, ln, alt, sb, alen = bake_sample(s)
        if adpcm:
            if lbeg == 0xFFFFFFFF and alt:             # sustain loop only: it is the loop
                main, lbeg = alt[:-1], sb
            else:
                main = main[:-1]
            blob, ln, lbeg = adpcm_blob(main, lbeg)
            mo = add_chunk(None, blob)
            sample_info.append((mo, ln, lbeg, None, 0, 0, s))
            continue
        mo = add_chunk(main)
        ao = add_chunk(alt) if alt else None
        sample_info.append((mo, ln, lbeg, ao, sb, alen, s))
    # patterns
    pat_blobs = []
    maxch = 0
    for rows, cells in m.patterns:
        b = bytearray(struct.pack('>HH', rows, 0))
        for row in cells:
            b.append(len(row))
            for ch, c in row:
                maxch = max(maxch, ch + 1)
                mask = (1 if 'note' in c else 0) | (2 if 'ins' in c else 0) | (4 if 'vol' in c else 0) | \
                    (8 if 'cmd' in c else 0)
                b.append(ch)
                b.append(mask)
                if mask & 1:
                    b.append(c['note'])
                if mask & 2:
                    b.append(c['ins'])
                if mask & 4:
                    b.append(c['vol'])
                if mask & 8:
                    b.append(c['cmd'])
                    b.append(c['par'])
        b[2:4] = be16(len(b) - 4)
        b += b'\0' * ((-len(b)) & 3)
        pat_blobs.append(bytes(b))
    # instruments
    inst_blobs = []
    for i in m.instruments:
        if i is None:
            inst_blobs.append(None)
            continue
        b = bytearray()
        b += bytes([i.nna, i.dct, i.dca, i.gbv]) + be16(i.fadeout)
        b += bytes([i.dfp, i.pps & 255, i.ppc, i.rv, i.rp, 0, 0, 0, 0, 0])   # 16 bytes so far
        for note, smp in i.keyboard:
            b += bytes([note, smp])
        for e in (i.vol_env, i.pan_env, i.pitch_env):
            b += bytes([e['flags'], e['num'], e['lpb'], e['lpe'], e['slb'], e['sle'], 0, 0])
            nodes = e['nodes'] + [(0, 0)] * (25 - len(e['nodes']))
            for y, t in nodes:
                b += bytes([y & 255]) + be16(t)
        inst_blobs.append(bytes(b))
    # layout
    nord = len(m.orders)
    ninst, nsmp, npat = len(m.instruments), len(m.samples), len(pat_blobs)
    pos = 192
    orders_off = pos
    pos += (nord + 3) & ~3
    inst_tab = pos
    pos += 4 * ninst
    samp_tab = pos
    pos += 40 * nsmp
    pat_tab = pos
    pos += 4 * npat
    pos = (pos + 7) & ~7
    inst_data = pos
    inst_offs = []
    for b in inst_blobs:
        if b is None:
            inst_offs.append(0)
        else:
            inst_offs.append(pos)
            pos += len(b)
    pos = (pos + 3) & ~3
    pat_offs = []
    for b in pat_blobs:
        pat_offs.append(pos)
        pos += len(b)
    pos = (pos + (15 if adpcm else 7)) & ~(15 if adpcm else 7)
    pcm_base = pos
    total = pcm_base + sum(len(c) for c in chunks)
    flags = (1 if m.stereo else 0) | (2 if m.use_instruments else 0) | (4 if m.linear else 0) | \
        (8 if m.old_effects else 0) | (16 if m.compat_g else 0)
    h = bytearray(b'K6T1')
    h += be16(flags) + bytes([m.speed, m.tempo, m.gv, m.mv, m.sep, m.pwd])
    h += struct.pack('>HHHHHH', nord, ninst, nsmp, npat, maxch, 0)
    h += struct.pack('>IIIII', orders_off, inst_tab, samp_tab, pat_tab, total)
    h += b'\0' * (64 - len(h))
    h += bytes(m.chpan) + bytes(m.chvol)
    assert len(h) == 192
    blob = bytearray(h)
    blob += bytes(m.orders) + b'\0' * ((-nord) & 3)
    for o in inst_offs:
        blob += be32(o)
    for info in sample_info:
        if info is None:
            blob += b'\0' * 40
            continue
        mo, ln, lbeg, ao, sb, alen, s = info
        sflags = (1 if lbeg != 0xFFFFFFFF else 0) | (2 if ao is not None else 0) | (4 if s.dfp & 128 else 0) | (8 if adpcm else 0)
        blob += struct.pack('>IIIIIIIBBBBBBBB', pcm_base + mo, ln, lbeg, ln if lbeg != 0xFFFFFFFF else 0,
                            sb if ao is not None else 0, alen, s.c5speed,
                            sflags, s.vol, s.gvl, s.dfp & 127, s.vis, s.vid, s.vir, s.vit)
        blob += be32(pcm_base + ao if ao is not None else 0)
    for o in pat_offs:
        blob += be32(o)
    blob += b'\0' * (inst_data - len(blob))
    for b in inst_blobs:
        if b:
            blob += b
    blob += b'\0' * (pat_offs[0] - len(blob)) if pat_offs else b''
    for b in pat_blobs:
        blob += b
    blob += b'\0' * (pcm_base - len(blob))
    for c in chunks:
        blob += c
    assert len(blob) == total, (len(blob), total)
    return bytes(blob)


# ---- analysis ---------------------------------------------------------------------------------

def effect_name(cmd, par):
    c = chr(64 + cmd) if 1 <= cmd <= 26 else '?'
    if c == 'S':
        return 'S%X' % (par >> 4)
    return c


def volcol_kind(v):
    if v <= 64:
        return 'vol set'
    if v <= 74:
        return 'fine vol up'
    if v <= 84:
        return 'fine vol down'
    if v <= 94:
        return 'vol slide up'
    if v <= 104:
        return 'vol slide down'
    if v <= 114:
        return 'pitch slide down'
    if v <= 124:
        return 'pitch slide up'
    if 128 <= v <= 192:
        return 'pan'
    if 193 <= v <= 202:
        return 'tone portamento'
    if 203 <= v <= 212:
        return 'vibrato'
    return 'other(%d)' % v


def info(m):
    print('name: %r  Cwt/v %04X Cmwt %04X flags %04X special %04X' % (m.name, m.cwt, m.cmwt, m.flags, m.special))
    print('flags: stereo=%d instruments=%d linear=%d old_effects=%d compat_g=%d' %
          (m.stereo, m.use_instruments, m.linear, m.old_effects, m.compat_g))
    print('gv %d mv %d speed %d tempo %d sep %d pwd %d' % (m.gv, m.mv, m.speed, m.tempo, m.sep, m.pwd))
    print('orders %d (%s...) patterns %d instruments %d samples %d' %
          (len(m.orders), m.orders[:12], len(m.patterns), len([i for i in m.instruments if i]),
           len([s for s in m.samples if s and s.pcm])))
    fx = {}
    vc = {}
    notes = ins = 0
    chans = set()
    used_pat = set(o for o in m.orders if o < 200)
    for pi in used_pat:
        rows, cells = m.patterns[pi]
        for row in cells:
            for ch, c in row:
                chans.add(ch)
                if 'note' in c:
                    notes += 1
                if 'ins' in c:
                    ins += 1
                if 'cmd' in c and c['cmd']:
                    k = effect_name(c['cmd'], c['par'])
                    fx[k] = fx.get(k, 0) + 1
                if 'vol' in c:
                    k = volcol_kind(c['vol'])
                    vc[k] = vc.get(k, 0) + 1
    print('channels used: %d (max %d), note cells %d, instrument cells %d' % (len(chans), max(chans) + 1 if chans else 0, notes, ins))
    print('effects (count): ' + ', '.join('%s=%d' % kv for kv in sorted(fx.items())))
    print('volume column: ' + ', '.join('%s=%d' % kv for kv in sorted(vc.items())))
    nna = {}
    for i in m.instruments:
        if i:
            nna[i.nna] = nna.get(i.nna, 0) + 1
    print('NNA per instrument (0 cut,1 continue,2 off,3 fade): %s' % nna)
    envs = [0, 0, 0]
    for i in m.instruments:
        if i:
            for k, e in enumerate((i.vol_env, i.pan_env, i.pitch_env)):
                if e['flags'] & 1:
                    envs[k] += 1
    print('instruments with envelope: vol %d pan %d pitch/filter %d' % tuple(envs))
    tot = 0
    kinds = {'8bit': 0, '16bit': 0, 'stereo': 0, 'compressed': 0, 'loop': 0, 'pingpong': 0, 'sus': 0, 'suspp': 0}
    for s in m.samples:
        if s and s.pcm:
            tot += len(s.pcm)
            kinds['16bit' if s.is16 else '8bit'] += 1
            kinds['stereo'] += s.is_stereo
            kinds['compressed'] += s.compressed
            kinds['loop'] += s.loop
            kinds['pingpong'] += s.loop and s.pingpong
            kinds['sus'] += s.sus
            kinds['suspp'] += s.sus and s.sus_pingpong
    print('samples: %d total samples (%d KB as s16) %s' % (tot, tot * 2 // 1024, kinds))
    vib = [s for s in m.samples if s and s.pcm and s.vid and s.vis]
    print('samples with auto-vibrato: %d' % len(vib))
    return fx, vc


def verify(blob, m):
    """Reads the blob back (as the player does) and compares samples and patterns."""
    assert blob[:4] == b'K6T1'
    nord, ninst, nsmp, npat = struct.unpack('>HHHH', blob[12:20])
    orders_off, inst_tab, samp_tab, pat_tab, total = struct.unpack('>IIIII', blob[24:44])
    assert total == len(blob)
    bad = 0
    for i, s in enumerate(m.samples):
        r = blob[samp_tab + 40 * i:samp_tab + 40 * i + 40]
        off, ln, lbeg = struct.unpack('>III', r[:12])
        if s is None or s.pcm is None:
            assert off == 0
            continue
        got = struct.unpack('>%dh' % ln, blob[off:off + 2 * ln])
        ref = s.pcm
        if s.loop and s.loop_end > s.loop_begin:
            ref = ref[:min(s.loop_end, len(ref))]
        if s.loop and s.pingpong:
            n0 = min(s.loop_end, len(s.pcm))
            ok = list(got[:n0]) == list(ref) and ln >= n0
        else:
            ok = list(got) == list(ref)
        if not ok:
            bad += 1
            print('sample %d differs' % (i + 1))
    nrows = 0
    for p in range(npat):
        po = struct.unpack('>I', blob[pat_tab + 4 * p:pat_tab + 4 * p + 4])[0]
        rows, nb = struct.unpack('>HH', blob[po:po + 4])
        assert rows == m.patterns[p][0]
        nrows += rows
    print('check: %d samples compared, %d differ; %d patterns, %d rows' % (nsmp, bad, npat, nrows))
    return bad == 0


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 1
    cmd = argv[1]
    if cmd == 'info':
        info(read_it(argv[2]))
    elif cmd == 'bake':
        m = read_it(argv[2])
        blob = bake(m, '--adpcm' in argv)
        open(argv[3], 'wb').write(blob)
        if '--stats' in argv:
            src = len(open(argv[2], 'rb').read())
            print('baked %d bytes from %d (%.2fx)' % (len(blob), src, len(blob) / src))
    elif cmd == 'check':
        blob = open(argv[2], 'rb').read()
        return 0 if verify(blob, read_it(argv[3])) else 1
    elif cmd == 'synth':
        import k64mod_synth
        k64mod_synth.write(argv[2])
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
