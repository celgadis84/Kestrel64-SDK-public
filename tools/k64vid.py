#!/usr/bin/env python3
"""kestrel64-sdk video encoder: K64V, a transform codec laid out for the RSP.

    k64vid.py out.k64v --frames DIR [--fps 24] [--q 8] [--gop 48] [--rd 0.85] [--search 12] [--audio clip.wav]
    k64vid.py --decode in.k64v [outdir]     reference decode: checks every frame CRC,
                                            optionally writes the frames as PNG

DIR holds the frames as PNG files, played in name order; width and height must be
multiples of 16. Audio: a 16-bit mono WAV at any rate (the player sets the AI to it),
coded as VADPCM (tools/k64adpcm.py: one codebook of --npred predictors for the clip) and
decoded on the RSP by the kgfx ADPCM overlay, the same decoder as the mixer's.

Codec (docs/VIDEO.md): YUV 4:2:0, 16x16 macroblocks of four 8x8 Y blocks + one U + one V.
I frames code every macroblock intra; P frames choose per macroblock between skip (copy
the previous frame), inter (previous frame + coded residual), motion (previous frame
displaced by a whole- or half-pixel vector + coded residual) and intra. Blocks are an 8x8
integer IDCT of dequantised coefficients, defined as the RSP computes it: two passes of a
Q15 matrix product, each output rounded and saturated like vmulf + 7 x vmacf, so the RSP
microcode and the CPU reference decoder (src/video/video_ref.c) are bit-exact with the
reconstruction this encoder predicts from.

Bitstream, MSB first: frame header {1 bit P, 5 bits qscale}; per macroblock (P frames
only) ue(mode) 0 skip / 1 inter / 2 intra / 3 motion; mode 3 then se(dx - px), se(dy - py)
with (px, py) the vector of the macroblock to the left if that one is mode 3, else (0, 0)
(se(v): ue(2v - 1) for v > 0, else ue(-2v)). The vector moves the 16x16 luma source block,
chroma moves by (dx >> 1, dy >> 1) (arithmetic shift). With header flag 1 (half-pel, the
default; --no-halfpel writes 0) the vector is in half luma pixels and the chroma vector
(dx >> 1, dy >> 1) in half chroma pixels; a fraction predicts (a + b + 1) >> 1 of the pixel
and its right / lower neighbour, both fractions (a + b + c + d + 2) >> 2. The sources, with
the extra column / row of a fraction, lie inside the frame. Skip, inter and motion predict from the previous frame. Unless skip, then 6 bits
coded block pattern (Y0..Y3, U, V,
bit 5 = Y0); per coded block its tokens in zigzag order, each the joint code of (last, run,
|level|) (tools/k64v_vlc.py: canonical codes of at most 10 bits, trained by
tools/k64vid_vlc.py) then the sign bit, or the escape code then last (1 bit), ue(run),
ue(|level| - 1), sign; the token with last = 1 ends the block. Coefficient =
clamp16(level * qscale * (8 + u + v)).

File (big-endian): 64-byte header {'K64V', u16 version 4, u16 flags, u16 width,
u16 height, u32 fps 16.16, u32 frames, u32 audio rate (0 none), u16 channels, u16 npred
(audio predictors), u32 max packet, u32 first packet size, u32 max audio frames per
packet}, the audio codebook (npred x 16 s16, Q11, as in .k64a), then one packet per frame,
each 16-aligned: {u32 next packet size (0 last), u32 bitstream bytes, u32 audio frames, u32
FNV-1a of the decoded Y, U, V planes, u32 FNV-1a of the decoded audio samples (s16
big-endian bytes), 12 bytes 0}, VADPCM frames (9 bytes per 16 samples, padded to 16),
bitstream (padded to 16). The packet of video frame f carries the audio frames that end by
sample round((f + 1) * rate / fps); the decoder state carries over from packet to packet.
Stereo (channels 2): one codebook per channel (left, then right, npred each), and in each
packet the left channel's VADPCM frames followed by the right's (the same count, audio frames
and max audio frames are per channel; the padding to 16 comes after both); the audio FNV-1a
covers the left samples then the right ones.
"""
import collections
import concurrent.futures
import argparse, os, struct, sys, wave
import numpy as np
import k64adpcm
from k64v_vlc import VLC

# ---- transform, defined by the RSP arithmetic ---------------------------------------------
def _basis():
    m = np.zeros((8, 8))
    for i in range(8):
        for k in range(8):
            c = np.sqrt(0.5) if k == 0 else 1.0
            m[i, k] = 0.5 * c * np.cos((2 * i + 1) * k * np.pi / 16)
    return m

BASIS = _basis()                                   # pixel[i] = sum_k BASIS[i,k] coef[k]
M_Q15 = np.round(BASIS * 32768).astype(np.int64)   # IDCT matrix as the microcode holds it

ZIGZAG = sorted(((v, u) for v in range(8) for u in range(8)),
                key=lambda p: (p[0] + p[1], p[1] if (p[0] + p[1]) & 1 == 0 else p[0]))
ZZ_INDEX = np.array([v * 8 + u for v, u in ZIGZAG])
WEIGHT = np.array([[8 + u + v for u in range(8)] for v in range(8)], dtype=np.int64)

def _mac_pass(x):
    """vmulf + 7 x vmacf over (n, 8, 8): out[i][j] = sat16((sum_k 2 M[i,k] x[k,j] + 0x8000) >> 16)."""
    s = np.einsum('ik,nkj->nij', M_Q15, x)
    return np.clip((2 * s + 0x8000) >> 16, -32768, 32767)

def idct(coef):
    """(n, 8, 8) s16 coefficients [v][u] -> (n, 8, 8) pixel deltas [row][col] (integers)."""
    t = _mac_pass(coef)                             # vertical pass, lanes = u
    p = _mac_pass(t.transpose(0, 2, 1))             # horizontal pass, lanes = row
    p = p.transpose(0, 2, 1)
    return (p * 0x2000 + 0x8000) >> 16              # vmulf by 0x1000: round(p / 8)

def fdct(blk):
    """(n, 8, 8) float pixel deltas -> coefficients in the decoder's x8 scale."""
    return np.einsum('ki,nij,jl->nkl', BASIS.T, blk * 8.0, BASIS)

# ---- bit writer ---------------------------------------------------------------------------
class Bits:
    def __init__(self):
        self.out = bytearray(); self.acc = 0; self.n = 0
    def put(self, v, n):
        self.acc = (self.acc << n) | v; self.n += n
        while self.n >= 8:
            self.n -= 8
            self.out.append((self.acc >> self.n) & 0xFF)
        self.acc &= (1 << self.n) - 1
    def ue(self, v):
        v += 1; n = v.bit_length()
        self.put(v, 2 * n - 1)
    def se(self, v):
        self.ue(2 * v - 1 if v > 0 else -2 * v)
    def bytes(self):
        b = bytearray(self.out)
        if self.n: b.append((self.acc << (8 - self.n)) & 0xFF)
        return bytes(b)

def ue_len(v):
    return 2 * (v + 1).bit_length() - 1

def se_len(v):
    return ue_len(2 * v - 1 if v > 0 else -2 * v)

# ---- block coding -------------------------------------------------------------------------
def quantize(coef, step, intra):
    """Dead-zone quantiser: rounding offset 1/3 intra, 1/6 inter."""
    off = 1 / 3 if intra else 1 / 6
    a = np.floor(np.abs(coef) / step + off)
    return (np.sign(coef) * a).astype(np.int64)

def dequant(level, step):
    return np.clip(level * step, -32768, 32767)

def tokens(level_zz):
    """Zigzag levels (64,) -> [(run, level)]."""
    out, run = [], 0
    for l in level_zz:
        if l == 0: run += 1
        else: out.append((run, int(l))); run = 0
    return out

# Coefficient code (v4): canonical codes of tools/k64v_vlc.py, {length, last, run, |level|}
# in code order, |level| 0 the escape.
def _canon():
    code, prev, out = 0, None, {}
    for ln, last, run, lvl in VLC:
        if prev is not None: code = (code + 1) << (ln - prev)
        prev = ln
        out[(last, run, lvl) if lvl else 'esc'] = (code, ln)
    return out
CODE = _canon()
ESC = CODE['esc']
# bits of a token by [last, run, |level|] (code + sign), 0: escape
TOKLEN = np.zeros((2, 64, 257), dtype=np.int64)
for (_last, _run, _lvl), (_c, _n) in ((k, v) for k, v in CODE.items() if k != 'esc'):
    TOKLEN[_last, _run, _lvl] = _n + 1

def tok_bits(toks):
    n = len(toks)
    return sum(int(TOKLEN[int(t == n - 1), r, min(abs(l), 256)]) or
               ESC[1] + 1 + ue_len(r) + ue_len(abs(l) - 1) + 1 for t, (r, l) in enumerate(toks))

def _ue_len_np(v):
    return 2 * np.frexp(v + 1)[1] - 1                # frexp exponent = bit length

def block_bits(zz):
    """tok_bits(tokens(z)) for every row of zz ((n, 64) zigzag levels), vectorised."""
    nz = zz != 0
    idx = np.arange(64)
    last = np.maximum.accumulate(np.where(nz, idx, -1), axis=1)          # last nonzero at or before i
    prev = np.concatenate([np.full((len(zz), 1), -1), last[:, :-1]], 1)   # ... strictly before i
    run = np.clip(idx - prev - 1, 0, 63)
    lvl = np.abs(zz)
    islast = nz & (idx == last[:, -1:])
    tl = TOKLEN[islast.astype(np.int64), run, np.minimum(lvl, 256)]
    esc = ESC[1] + 1 + _ue_len_np(run) + _ue_len_np(np.maximum(lvl - 1, 0)) + 1
    return np.where(nz, np.where(tl > 0, tl, esc), 0).sum(1)

def write_block(bw, toks):
    n = len(toks)
    for t, (r, l) in enumerate(toks):
        last = int(t == n - 1)
        c = CODE.get((last, r, abs(l)))
        if c:
            bw.put(*c)
        else:                                       # escape: last, ue(run), ue(|level| - 1)
            bw.put(*ESC); bw.put(last, 1); bw.ue(r); bw.ue(abs(l) - 1)
        bw.put(1 if l < 0 else 0, 1)

# ---- frames -------------------------------------------------------------------------------
def rgb_to_yuv(rgb):
    """BT.601 studio-swing... full range: Y 0-255, U/V centred on 128, chroma averaged 2x2."""
    r, g, b = [rgb[..., i].astype(np.float64) for i in range(3)]
    y = 0.299 * r + 0.587 * g + 0.114 * b
    u = (b - y) * 0.564 + 128
    v = (r - y) * 0.713 + 128
    sub = lambda c: c.reshape(c.shape[0] // 2, 2, c.shape[1] // 2, 2).mean(axis=(1, 3))
    return y, sub(u), sub(v)

def blocks(plane, bs=8):
    h, w = plane.shape
    return plane.reshape(h // bs, bs, w // bs, bs).transpose(0, 2, 1, 3)   # (by, bx, 8, 8)

def mb_blocks(y, u, v):
    """Planes -> (mbh, mbw, 6, 8, 8) in macroblock block order Y0 Y1 Y2 Y3 U V."""
    yb = blocks(y)
    mbh, mbw = yb.shape[0] // 2, yb.shape[1] // 2
    yb = yb.reshape(mbh, 2, mbw, 2, 8, 8).transpose(0, 2, 1, 3, 4, 5).reshape(mbh, mbw, 4, 8, 8)
    return np.concatenate([yb, blocks(u)[:, :, None], blocks(v)[:, :, None]], axis=2)

def mb_planes(b, mbh, mbw):
    """Inverse of mb_blocks."""
    yb = b[:, :, :4].reshape(mbh, mbw, 2, 2, 8, 8).transpose(0, 2, 4, 1, 3, 5).reshape(mbh * 16, mbw * 16)
    cb = lambda k: b[:, :, k].transpose(0, 2, 1, 3).reshape(mbh * 8, mbw * 8)
    return yb, cb(4), cb(5)

def fnv1a(*planes):
    h = 0x811C9DC5
    for p in planes:
        for byte in p.astype(np.uint8).tobytes():
            h = ((h ^ byte) * 0x01000193) & 0xFFFFFFFF
    return h

def motion_search(sy, ry, rng):
    """Whole-pixel full search of luma SAD (+ a small vector-length penalty) per macroblock,
    source blocks inside the frame. sy, ry: (h, w) planes. Returns (mbh, mbw, 2) of (dx, dy)."""
    h, w = sy.shape
    mbh, mbw = h // 16, w // 16
    pad = np.pad(ry.astype(np.float64), rng, constant_values=1e7)   # outside: never chosen
    best = np.full((mbh, mbw), np.inf)
    mv = np.zeros((mbh, mbw, 2), dtype=np.int64)
    nx = 2 * rng + 1
    for dy in range(-rng, rng + 1):
        # every dx of this row at once: (nx, h, w) windows of the padded reference
        win = np.lib.stride_tricks.sliding_window_view(pad[rng + dy:rng + dy + h], w, axis=1)
        sads = np.abs(sy - win.transpose(1, 0, 2)).reshape(nx, mbh, 16, mbw, 16).sum(axis=(2, 4))
        for i, dx in enumerate(range(-rng, rng + 1)):
            sad = sads[i] + 4 * (abs(dx) + abs(dy))
            better = sad < best
            best = np.where(better, sad, best)
            mv[better] = (dx, dy)
    return mv

def mc_src(mx, my, dx, dy, half):
    """Source of a motion vector: ((x, y, frac) luma, (x, y, frac) chroma), frac = fx << 1 | fy.
    Whole pixels: chroma moves by (dx >> 1, dy >> 1). Half-pel: (dx, dy) in half luma pixels,
    the chroma vector is (dx >> 1, dy >> 1) in half chroma pixels."""
    if not half:
        return (mx * 16 + dx, my * 16 + dy, 0), (mx * 8 + (dx >> 1), my * 8 + (dy >> 1), 0)
    cx, cy = dx >> 1, dy >> 1
    return ((mx * 16 + (dx >> 1), my * 16 + (dy >> 1), (dx & 1) << 1 | (dy & 1)),
            (mx * 8 + (cx >> 1), my * 8 + (cy >> 1), (cx & 1) << 1 | (cy & 1)))

def mc_inside(src, w, h):
    """Both sources, with the extra column / row of a fraction, lie inside the frame."""
    (x, y, f), (cx, cy, cf) = src
    return (x >= 0 and y >= 0 and x + 16 + (f >> 1) <= w and y + 16 + (f & 1) <= h and
            cx >= 0 and cy >= 0 and cx + 8 + (cf >> 1) <= w // 2 and cy + 8 + (cf & 1) <= h // 2)

def interp(p, x, y, n, f):
    """n x n block at (x, y) of plane p with fraction f: copy, (a + b + 1) >> 1 with the right
    or lower neighbour, or (a + b + c + d + 2) >> 2 (the RSP's vmulf / vmacf rounding)."""
    a = p[y:y + n, x:x + n]
    if f == 0: return a
    if f == 3:
        return (a + p[y:y + n, x + 1:x + n + 1] + p[y + 1:y + n + 1, x:x + n] +
                p[y + 1:y + n + 1, x + 1:x + n + 1] + 2) >> 2
    bx, by = f >> 1, f & 1
    return (a + p[y + by:y + by + n, x + bx:x + bx + n] + 1) >> 1

def mc_block(planes, mx, my, dx, dy, half=False):
    """Prediction (6, 8, 8) of macroblock (mx, my) from the planes displaced by (dx, dy)."""
    y, u, v = planes
    (lx, ly, lf), (cx, cy, cf) = mc_src(mx, my, dx, dy, half)
    out = np.empty((6, 8, 8), dtype=np.int64)
    out[:4] = interp(y, lx, ly, 16, lf).reshape(2, 8, 2, 8).transpose(0, 2, 1, 3).reshape(4, 8, 8)
    out[4] = interp(u, cx, cy, 8, cf)
    out[5] = interp(v, cx, cy, 8, cf)
    return out

def halfpel_refine(sy, ry, mv):
    """Half-pel refinement of whole-pixel vectors: the 8 half-pel neighbours of each, on
    interpolated luma SAD (+ the same length penalty). Returns vectors in half pixels."""
    # All macroblocks at once per neighbour (same order and test as mc_src / mc_inside / interp).
    h, w = sy.shape
    mbh, mbw = h // 16, w // 16
    cur = sy.reshape(mbh, 16, mbw, 16).transpose(0, 2, 1, 3).reshape(-1, 16, 16)
    mx = np.tile(np.arange(mbw), mbh)
    my = np.repeat(np.arange(mbh), mbw)
    bx, by = 2 * mv[..., 0].reshape(-1), 2 * mv[..., 1].reshape(-1)
    best = np.full(len(mx), np.inf)
    out = np.stack([bx, by], 1)
    k16 = np.arange(16)
    for ey in (0, -1, 1):
        for ex in (0, -1, 1):
            dx, dy = bx + ex, by + ey
            lx, ly, fx, fy = mx * 16 + (dx >> 1), my * 16 + (dy >> 1), dx & 1, dy & 1
            cx, cy = dx >> 1, dy >> 1
            ux, uy, cfx, cfy = mx * 8 + (cx >> 1), my * 8 + (cy >> 1), cx & 1, cy & 1
            ok = ((lx >= 0) & (ly >= 0) & (lx + 16 + fx <= w) & (ly + 16 + fy <= h) &
                  (ux >= 0) & (uy >= 0) & (ux + 8 + cfx <= w // 2) & (uy + 8 + cfy <= h // 2))
            r = np.clip(ly[:, None] + k16, 0, h - 1)[:, :, None]
            c = np.clip(lx[:, None] + k16, 0, w - 1)[:, None, :]
            r1, c1 = np.minimum(r + 1, h - 1), np.minimum(c + 1, w - 1)
            a = ry[r, c]
            fxb, fyb = fx[:, None, None], fy[:, None, None]
            p = np.where(fxb & fyb, (a + ry[r, c1] + ry[r1, c] + ry[r1, c1] + 2) >> 2,
                np.where(fxb, (a + ry[r, c1] + 1) >> 1,
                np.where(fyb, (a + ry[r1, c] + 1) >> 1, a)))
            sad = np.abs(cur - p).sum(axis=(1, 2)) + 2 * (np.abs(dx) + np.abs(dy))
            better = ok & (sad < best)
            best = np.where(better, sad, best)
            out[better] = np.stack([dx, dy], 1)[better]
    return out.reshape(mv.shape)

def encode_frame(src, ref, q, is_p, lam, rng=12, half=True):
    """src: (mbh, mbw, 6, 8, 8) float; ref: same shape uint8 recon or None.
    Returns (bitstream bytes, recon (mbh, mbw, 6, 8, 8) int)."""
    mbh, mbw = src.shape[:2]
    step = q * WEIGHT
    n = mbh * mbw * 6
    flat = src.reshape(n, 8, 8)

    def code(delta, base, intra):
        lev = quantize(fdct(delta), step, intra)
        rec = np.clip(idct(dequant(lev, step)) + base, 0, 255)
        return lev, rec

    lev_i, rec_i = code(flat - 128, 128, True)
    cand = [('intra', lev_i, rec_i)]
    if is_p:
        rf = ref.reshape(n, 8, 8).astype(np.int64)
        lev_p, rec_p = code(flat - rf, rf, False)
        cand.append(('inter', lev_p, rec_p))
        if rng:
            planes = mb_planes(ref.astype(np.int64), mbh, mbw)
            sy = mb_planes(src, mbh, mbw)[0]
            mv = motion_search(sy, planes[0], rng)
            if half: mv = halfpel_refine(sy, planes[0], mv)
            mp = np.stack([mc_block(planes, mx, my, *mv[my, mx], half)
                           for my in range(mbh) for mx in range(mbw)]).reshape(n, 8, 8)
            lev_m, rec_m = code(flat - mp, mp, False)
            cand.append(('motion', lev_m, rec_m))

    # Per candidate, over all blocks at once: zigzag levels, token bits, the reconstruction
    # (an uncoded block reconstructs as its base: 128 or the prediction) and the macroblock SSE.
    nmb = mbh * mbw
    flat_mb = flat.reshape(nmb, 384)
    prep = []
    for name, lev, rec in cand:
        zz = lev.reshape(n, 64)[:, ZZ_INDEX]
        coded = (zz != 0).any(1)
        base = 128 if name == 'intra' else (rf if name == 'inter' else mp)
        r = np.where(coded[:, None, None], rec, base)
        bits = block_bits(zz).reshape(nmb, 6).sum(1) + 6
        sse = ((flat_mb - r.reshape(nmb, 384)) ** 2).sum(1)
        prep.append((name, zz, r, bits, sse))
    if is_p:
        sse_skip = ((flat_mb - rf.reshape(nmb, 384)) ** 2).sum(1)

    bw = Bits()
    bw.put(1 if is_p else 0, 1); bw.put(q, 5)
    recon = np.zeros((n, 8, 8), dtype=np.int64)
    pv = (0, 0)
    for m in range(nmb):
        if m % mbw == 0: pv = (0, 0)
        sl = slice(m * 6, m * 6 + 6)
        best = None
        if is_p:   # skip: no bits beyond the mode
            best = (float(sse_skip[m]) + lam * ue_len(0), 'skip', None, rf[sl], None)
        for name, zz, r, bits, sse in prep:
            d = None
            if name == 'motion':
                d = (int(mv[m // mbw, m % mbw, 0]), int(mv[m // mbw, m % mbw, 1]))
                if d == (0, 0): continue                # that is inter
                nbits = ue_len(3) + se_len(d[0] - pv[0]) + se_len(d[1] - pv[1])
            else:
                nbits = ue_len(1 if name == 'inter' else 2) if is_p else 0
            nbits += int(bits[m])
            j = float(sse[m]) + lam * nbits
            if best is None or j < best[0]: best = (j, name, zz, r[sl], d)
        _, name, zz, r, d = best
        toks = [tokens(z) for z in zz[sl]] if zz is not None else None
        if is_p: bw.ue({'skip': 0, 'inter': 1, 'intra': 2, 'motion': 3}[name])
        if d is not None:
            bw.se(d[0] - pv[0]); bw.se(d[1] - pv[1])
        pv = d if d is not None else (0, 0)
        if name != 'skip':
            cbp = 0
            for k in range(6):
                if toks[k]: cbp |= 0x20 >> k
            bw.put(cbp, 6)
            for k in range(6):
                if toks[k]: write_block(bw, toks[k])
        recon[sl] = r
    return bw.bytes(), recon.reshape(mbh, mbw, 6, 8, 8)

def encode_audio(pcm, nframes, npred):
    """VADPCM: (codebook bytes, frames bytes, decoded samples) for the whole clip."""
    x = [int(v) for v in pcm] + [0] * (nframes * 16 - len(pcm))
    book = k64adpcm.design_book(x, nframes, npred)
    # greedy frame encoder (the C kernel when there is a host compiler, else Python); the
    # decoded samples come from the reference decoder, which is what the encoder targets
    ctls, nibs, _ = k64adpcm.encode_all(x, nframes, book)
    frames = bytearray()
    for f in range(nframes):
        frames.append(ctls[f])
        nib = nibs[f * 16:f * 16 + 16]
        for j in range(0, 16, 2):
            frames.append((nib[j] & 15) << 4 | (nib[j + 1] & 15))
    dec, _ = decode_audio(book, frames, [0] * 8)
    cb = b''.join(struct.pack('>16h', *(p0 + p1)) for p0, p1 in book)
    return cb, bytes(frames), dec

def decode_audio(book, frames, state):
    """Decodes VADPCM frames (the RSP's arithmetic); returns (samples, final state)."""
    out = []
    for f in range(0, len(frames), 9):
        ctl = frames[f]
        p0, p1 = book[ctl & 15]
        res = []
        for b in frames[f + 1:f + 9]:
            for nib in (b >> 4, b & 15):
                res.append(k64adpcm.clamp16(((nib ^ 8) - 8) << (ctl >> 4)))
        for h in range(2):
            state = k64adpcm.decode_half(p0, p1, state[6], state[7], res[h * 8:h * 8 + 8])
            out += state
    return out, state

def fnv1a_s16(samples):
    h = 0x811C9DC5
    for byte in struct.pack('>%dh' % len(samples), *samples):
        h = ((h ^ byte) * 0x01000193) & 0xFFFFFFFF
    return h

def load_wav(path):
    with wave.open(path, 'rb') as w:
        if w.getsampwidth() != 2 or w.getnchannels() not in (1, 2):
            sys.exit("k64vid: audio must be 16-bit mono or stereo WAV")
        pcm = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(np.int64)
        return w.getframerate(), pcm.reshape(-1, 2) if w.getnchannels() == 2 else pcm

# ---- reference decoder (independent of the encoder state: parses the file) ----------------
class BitReader:
    def __init__(self, b):
        self.v = int.from_bytes(b, 'big'); self.n = len(b) * 8; self.p = 0
    def get(self, n):
        self.p += n
        if self.p > self.n: raise ValueError("bitstream overrun")
        return (self.v >> (self.n - self.p)) & ((1 << n) - 1)
    def ue(self):
        z = 0
        while self.get(1) == 0: z += 1
        return ((1 << z) | self.get(z)) - 1
    def se(self):
        k = self.ue()
        return (k + 1) // 2 if k & 1 else -(k // 2)

def yuv_to_rgb(y, u, v):
    up = lambda c: c.repeat(2, 0).repeat(2, 1).astype(np.float64) - 128
    y = y.astype(np.float64); u = up(u); v = up(v)
    r = y + 1.402 * v; g = y - 0.344 * u - 0.714 * v; b = y + 1.772 * u
    return np.clip(np.stack([r, g, b], -1) + 0.5, 0, 255).astype(np.uint8)

DEC = {v: k for k, v in CODE.items()}

def vlc_read(br):
    """(last, run, |level|) of the next token, sign not read."""
    c = n = 0
    while (c, n) not in DEC:
        c = c << 1 | br.get(1); n += 1
        if n > 10: raise ValueError("bad coefficient code")
    k = DEC[(c, n)]
    if k != 'esc': return k
    last = br.get(1)
    return last, br.ue(), br.ue() + 1

def decode_file(path, outdir=None):
    data = open(path, 'rb').read()
    magic, ver, flags, w, h, fps, nframes, rate, ch, npred, maxp, size, maxaf = \
        struct.unpack('>4sHHHHIIIHHIII', data[:40])
    if magic != b'K64V' or ver != 4: sys.exit("k64vid: not a K64V v4 file")
    if flags & ~1: sys.exit("k64vid: unknown header flags %#x" % flags)
    half = bool(flags & 1)
    nch = ch if rate else 0
    if rate and ch not in (1, 2): sys.exit("k64vid: %d audio channels" % ch)
    books = []
    for c in range(nch):
        book = []
        for i in range(npred):
            o = 64 + 32 * (c * npred + i)
            e = struct.unpack('>16h', data[o:o + 32])
            book.append((list(e[:8]), list(e[8:])))
        books.append(book)
    astate = [[0] * 8 for _ in range(nch)]
    mbh, mbw = h // 16, w // 16
    ref = np.zeros((mbh, mbw, 6, 8, 8), dtype=np.int64)
    pos, bad = 64 + 32 * npred * nch, 0
    zz = np.array(ZIGZAG)
    for f in range(nframes):
        nxt, nbits, naf, crc, acrc = struct.unpack('>IIIII', data[pos:pos + 20])
        astart = pos + 32
        if naf > maxaf: raise ValueError("audio frames over the header's maximum")
        smp = []
        for c in range(nch):
            o = astart + c * naf * 9
            s, astate[c] = decode_audio(books[c], data[o:o + naf * 9], astate[c])
            smp += s
        if nch and fnv1a_s16(smp) != acrc:
            bad += 1; print("frame %d audio crc mismatch" % f)
        bits = data[astart + (max(nch, 1) * naf * 9 + 15) // 16 * 16:][:nbits]
        br = BitReader(bits)
        is_p = br.get(1); q = br.get(5)
        step = q * WEIGHT
        cur = np.empty_like(ref)
        planes = mb_planes(ref, mbh, mbw)
        for my in range(mbh):
            pv = (0, 0)
            for mx in range(mbw):
                mode = br.ue() if is_p else 2
                if mode > 3: raise ValueError("bad mode")
                prev = ref[my, mx]
                if mode == 3:
                    dx, dy = pv[0] + br.se(), pv[1] + br.se()
                    if not mc_inside(mc_src(mx, my, dx, dy, half), w, h):
                        raise ValueError("motion vector points outside the frame")
                    prev = mc_block(planes, mx, my, dx, dy, half)
                    pv = (dx, dy)
                else:
                    pv = (0, 0)
                if mode == 0:
                    cur[my, mx] = prev; continue
                cbp = br.get(6)
                for k in range(6):
                    base = 128 if mode == 2 else prev[k]
                    if not cbp & (0x20 >> k):
                        cur[my, mx, k] = base; continue
                    lev = np.zeros((8, 8), dtype=np.int64)
                    i, last = -1, 0
                    while not last:
                        last, r, l = vlc_read(br)
                        if br.get(1): l = -l
                        i += r + 1
                        if i > 63: raise ValueError("coefficient index past 63")
                        lev[zz[i][0], zz[i][1]] = l
                    cur[my, mx, k] = np.clip(idct(dequant(lev, step)[None])[0] + base, 0, 255)
        ref = cur
        planes = mb_planes(ref, mbh, mbw)
        got = fnv1a(*planes)
        if got != crc:
            bad += 1; print("frame %d crc %08x want %08x" % (f, got, crc))
        if outdir:
            from PIL import Image
            os.makedirs(outdir, exist_ok=True)
            Image.fromarray(yuv_to_rgb(*planes)).save(os.path.join(outdir, 'd%04d.png' % f))
        pos += size; size = nxt
    print("k64vid: decoded %d frames, %d crc mismatches" % (nframes, bad))
    return bad

def _encode_gop(rgbs, q, lam, search, half):
    """[(bitstream, recon crc, squared error)] of one GOP (the first frame is the I frame)."""
    out, ref = [], None
    for f, rgb in enumerate(rgbs):
        h, w = rgb.shape[:2]
        src = mb_blocks(*rgb_to_yuv(rgb))
        bits, ref = encode_frame(src, ref, q, f != 0, lam, search, half)
        out.append((bits, fnv1a(*mb_planes(ref, h // 16, w // 16)), float(((src - ref) ** 2).sum())))
    return out

def encode(frames, nframes, fps, rate=0, pcm=None, q=8, gop=48, rd=0.85, search=12, npred=4, half=True):
    """Encode nframes RGB frames (iterable of uint8 [h, w, 3] arrays, w and h multiples of 16)
    and optional s16 audio (pcm: int array at rate Hz, [n] mono or [n, 2] stereo) into K64V file bytes.
    Returns (bytes, stats dict)."""
    lam = rd * q * q                     # SSE per bit; the step is q in pixel units

    # Audio frames of video frame f: those that end by sample round((f + 1) * rate / fps); the
    # last packet takes the rest (the tail padded with silence to a whole frame).
    # Stereo pcm: [n, 2] (left, right); each channel gets its own codebook and VADPCM frames.
    cb, achan, af_end, nch = b'', [], [], 0
    if pcm is not None:
        pcm = np.asarray(pcm, dtype=np.int64)
        chans = [pcm] if pcm.ndim == 1 else [pcm[:, c] for c in range(pcm.shape[1])]
        nch = len(chans)
        if nch not in (1, 2): raise ValueError("k64vid: audio must be mono or stereo")
        ends = [int(round((f + 1) * rate / fps)) // 16 for f in range(nframes)]
        ends[-1] = max(ends[-1], (len(chans[0]) + 15) // 16)
        af_end = ends
        for c in chans:
            ccb, cfr, cdec = encode_audio(c, ends[-1], npred)
            cb += ccb
            achan.append((cfr, cdec))
    # Every GOP starts with an I frame and depends on nothing before it: GOPs encode in parallel
    # processes (same bytes). K64VID_JOBS=1 keeps everything in this process.
    packets, sse = [], 0.0
    jobs = int(os.environ.get('K64VID_JOBS') or 0) or os.cpu_count() or 1
    jobs = min(jobs, (nframes + gop - 1) // gop)

    def check(rgbs):
        size = None
        for f, rgb in enumerate(rgbs):
            if f >= nframes: break
            if size is None:
                size = rgb.shape[:2]
                if size[1] % 16 or size[0] % 16: raise ValueError("k64vid: frame size must be a multiple of 16")
            elif rgb.shape[:2] != size: raise ValueError("k64vid: frame %d has a different size" % f)
            yield rgb

    def gops():
        chunk = []
        for rgb in check(frames):
            chunk.append(rgb)
            if len(chunk) == gop:
                yield chunk
                chunk = []
        if chunk:
            yield chunk

    args = (q, lam, search, half)
    def results():
        nonlocal w, h
        pool = concurrent.futures.ProcessPoolExecutor(jobs) if jobs > 1 else None
        pending = collections.deque()
        try:
            for chunk in gops():
                h, w = chunk[0].shape[:2]
                if pool is None:
                    yield from _encode_gop(chunk, *args)
                    continue
                pending.append(pool.submit(_encode_gop, chunk, *args))
                if len(pending) > 2 * jobs:
                    yield from pending.popleft().result()
            while pending:
                yield from pending.popleft().result()
        finally:
            if pool is not None:
                pool.shutdown(cancel_futures=True)

    w = h = None
    for f, (bits, crc, err) in enumerate(results()):
        sse += err
        aud, naf, acrc = b'', 0, 0
        if pcm is not None:
            f0 = af_end[f - 1] if f else 0
            naf = af_end[f] - f0
            aud = b''.join(cfr[f0 * 9:af_end[f] * 9] for cfr, _ in achan)
            acrc = fnv1a_s16([s for _, cdec in achan for s in cdec[f0 * 16:af_end[f] * 16]])
        aud += b'\0' * (-len(aud) % 16)
        body = aud + bits
        body += b'\0' * (-len(body) % 16)
        packets.append([len(bits), naf, crc, acrc, body])
        print("frame %3d %s %6d bytes" % (f, 'P' if f % gop else 'I', len(bits)), file=sys.stderr) if os.environ.get('K64VID_VERBOSE') else None
    if len(packets) != nframes: raise ValueError("k64vid: got %d frames, expected %d" % (len(packets), nframes))

    sizes = [32 + len(p[4]) for p in packets]
    npred = len(cb) // 32 // max(nch, 1)
    out = bytearray(struct.pack('>4sHHHHIIIHHIII', b'K64V', 4, 1 if half else 0, w, h, int(round(fps * 65536)),
                                len(packets), rate if pcm is not None else 0, nch,
                                npred, max(sizes), sizes[0], max(p[1] for p in packets)))
    out += b'\0' * (64 - len(out)) + cb
    for i, (nbits, naf, crc, acrc, body) in enumerate(packets):
        nxt = sizes[i + 1] if i + 1 < len(packets) else 0
        out += struct.pack('>IIIII12x', nxt, nbits, naf, crc, acrc) + body
    tot = sum(p[0] for p in packets)
    st = dict(width=w, height=h, frames=len(packets), video_bytes=tot, audio_bytes=sum(len(c[0]) for c in achan),
              channels=nch, file_bytes=len(out), psnr=10 * np.log10(255 ** 2 * len(packets) * w * h * 1.5 / max(sse, 1e-9)))
    if pcm is not None:
        sig = err = 0.0
        for c, (_, cdec) in zip(chans, achan):
            x = c.astype(np.float64)
            d = np.array(cdec[:len(c)], dtype=np.float64)
            sig += (x ** 2).sum(); err += ((x - d) ** 2).sum()
        st['audio_snr'] = 10 * np.log10(sig / max(err, 1e-9))
    return bytes(out), st

def main():
    if len(sys.argv) >= 3 and sys.argv[1] == '--decode':
        sys.exit(1 if decode_file(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None) else 0)
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out')
    ap.add_argument('--frames', required=True)
    ap.add_argument('--fps', type=float, default=24.0)
    ap.add_argument('--rd', type=float, default=0.85, help='rate-distortion weight (x q^2 SSE per bit)')
    ap.add_argument('--q', type=int, default=8, help='quantiser scale 1..31 (higher = smaller, blurrier)')
    ap.add_argument('--gop', type=int, default=48, help='frames between I frames')
    ap.add_argument('--search', type=int, default=12, help='motion search range in pixels (0: no motion vectors)')
    ap.add_argument('--no-halfpel', action='store_true', help='whole-pixel motion vectors only (header flag 0)')
    ap.add_argument('--audio')
    ap.add_argument('--npred', type=int, default=4, help='VADPCM predictors 1..8')
    a = ap.parse_args()
    if not 1 <= a.q <= 31: sys.exit("k64vid: --q must be 1..31")
    if not 1 <= a.npred <= 8: sys.exit("k64vid: --npred must be 1..8")
    from PIL import Image
    names = sorted(f for f in os.listdir(a.frames) if f.lower().endswith('.png'))
    if not names: sys.exit("k64vid: no PNG frames in " + a.frames)
    rate, pcm = load_wav(a.audio) if a.audio else (0, None)
    frames = (np.asarray(Image.open(os.path.join(a.frames, n)).convert('RGB')) for n in names)
    try:
        out, st = encode(frames, len(names), a.fps, rate, pcm, a.q, a.gop, a.rd, a.search, a.npred, not a.no_halfpel)
    except ValueError as e:
        sys.exit(str(e))
    with open(a.out, 'wb') as fo: fo.write(out)
    print("k64vid: %s %dx%d %d frames, video %d KB (%.1f KB/s), audio %d KB, file %d KB, YUV PSNR %.2f dB" %
          (a.out, st['width'], st['height'], st['frames'], st['video_bytes'] >> 10,
           st['video_bytes'] / 1024 * a.fps / st['frames'], st['audio_bytes'] >> 10, st['file_bytes'] >> 10, st['psnr']))
    if pcm is not None:
        print("k64vid: audio %d Hz, %d VADPCM frames, SNR %.1f dB" % (rate, st['audio_bytes'] // 9, st['audio_snr']))

if __name__ == '__main__':
    main()
