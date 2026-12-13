#!/usr/bin/env python3
"""High-resolution texture modes for a 4 KB TMEM (docs/TEXTURE-HQ.md).

Called by `k64bake.py tex in.png out.k64h --hq sub|detail|ci4regions|lum [options]`. One source
image becomes a 'K6HQ' blob (see include/k64/tex.h): logical size, PSNR against the source, TMEM
bytes, mode parameters and one or two ordinary .k64t textures.

  sub         full-res I4 + half-res RGBA16 "offset": out = (I4 - offset) * K5 per channel, so the
              I4 carries the detail (here: the largest of R, G, B) and the offset 5-bit colour
              the low-frequency difference V - C. Two 2x2-box passes refine offset and I4.
  detail      full-res I4 + low-res RGBA16 (--lo 2x4: width/2, height/4 = 1/8 of the area):
              out = lerp(colour, intensity, k), k = PRIM_LOD_FRAC searched for the best PSNR.
  ci4regions  CI4 with a 16-colour palette per region (--regions 4x4, up to 16 regions): the
              mesh is split along region borders, one palette select per batch.
  lum         I8 (--lum-bits 4 for I4) of max(R, G, B) x vertex colours (--chroma shade: vertex
              grid of --cell texels, stored in the blob) or x one PRIM tint (--chroma prim).

PSNR is computed by a model of the RDP: bilinear upsampling at texel centres, the combiner's
(A - B) * C + D with 8-bit arithmetic; vertex colours interpolate bilinearly over each cell
(the RDP interpolates linearly over the triangles of the cell) and the final * SHADE (255/256)
is left out. Quality and TMEM bytes are printed.
"""
import os, struct, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))


# ---- helpers ------------------------------------------------------------------------------
def q5(v8):
    """8-bit -> 5-bit (rounded) and back (RGBA5551 expansion): what a 16 bpp texel holds."""
    q = (np.asarray(v8, dtype=np.int32) * 31 + 127) // 255
    return q, (q << 3) | (q >> 2)


def box(a, fx, fy):
    h, w = a.shape[:2]
    return a.reshape(h // fy, fy, w // fx, fx, -1).mean(axis=(1, 3))


def up(a, fx, fy):
    """Bilinear upsample at texel centres (clamped edges), like the RDP sampling a shifted tile."""
    h, w = a.shape[:2]
    def axis(n, f):
        s = np.clip((np.arange(n * f) + 0.5) / f - 0.5, 0, n - 1)
        i0 = np.floor(s).astype(int)
        i1 = np.minimum(i0 + 1, n - 1)
        return i0, i1, (s - i0)
    y0, y1, fy_ = axis(h, fy)
    x0, x1, fx_ = axis(w, fx)
    a = a.astype(np.float64)
    top = a[y0][:, x0] * (1 - fx_)[None, :, None] + a[y0][:, x1] * fx_[None, :, None]
    bot = a[y1][:, x0] * (1 - fx_)[None, :, None] + a[y1][:, x1] * fx_[None, :, None]
    return top * (1 - fy_)[:, None, None] + bot * fy_[:, None, None]


def psnr(a, b):
    mse = np.mean((np.asarray(a, dtype=np.float64) - np.asarray(b, dtype=np.float64)) ** 2)
    return 99.0 if mse < 1e-9 else 10 * np.log10(255.0 * 255.0 / mse)


def k64t(fmt, bits, rows, w, h, tlut=None):
    """Raw .k64t: rows = list of lists of texel values (see k64bake.tex_blob for the layout)."""
    import k64bake
    f = {'rgba': 0, 'ci': 2, 'i': 4}[fmt]
    siz = {4: 0, 8: 1, 16: 2}[bits]
    data, line = k64bake.pack_rows(rows, bits, w, 8)
    tlut = tlut or []
    hdr = struct.pack('>4sHHBBBBHHI12x', b'K6T1', w, h, f, siz, len(tlut) // 16, 0, line, 0, len(data))
    body = data + bytes((-len(data)) & 7)
    for c in tlut:
        body += struct.pack('>H', c)
    return hdr + body, line * h


def rgba16_rows(c8):
    h, w = c8.shape[:2]
    r, g, b = (q5(c8[..., k])[0] for k in range(3))
    v = (r << 11) | (g << 6) | (b << 1) | 1
    return [[int(x) for x in row] for row in v]


def blob(mode, w, h, psnr_db, tmem, texs, param=0, cols=0, rows=0, cell=0, prim=0, extra=b''):
    hdr = struct.pack('>4sBBBBHHHHBBBBIII', b'K6HQ', mode, len(texs), param, 0, w, h,
                      int(round(psnr_db * 100)), tmem, cols, rows, cell, 0, prim, len(extra), 0)
    out = hdr + extra + bytes((-len(extra)) & 7)
    for t in texs:
        out += struct.pack('>II', len(t), 0) + t + bytes((-len(t)) & 7)
    return out


def pick(cands, C, rec_fn):
    """Per pixel, the candidate with the smallest squared error: returns (index, recon)."""
    best, bi, br = None, None, None
    for i, v in enumerate(cands):
        r = rec_fn(v)
        e = ((r - C) ** 2).sum(axis=2)
        if best is None:
            best, bi, br = e, np.zeros(e.shape, int), r.copy()
        else:
            m = e < best
            best = np.where(m, e, best)
            bi = np.where(m, i, bi)
            br = np.where(m[..., None], r, br)
    return bi, br


# ---- modes --------------------------------------------------------------------------------
def baseline(C):
    """What fits plain: RGBA16 at half size (2 KB for 64x64)."""
    lo = box(C.astype(np.float64), 2, 2)
    lo8 = q5(np.rint(lo))[1]
    return np.clip(np.rint(up(lo8, 2, 2)), 0, 255), 0


def mode_sub(C):
    H, W = C.shape[:2]
    V = C.max(axis=2)
    Dlo = box((V[..., None] - C).astype(np.float64), 2, 2)
    best = None
    for _ in range(4):
        d5, d8 = q5(np.rint(Dlo))
        Dup = np.rint(up(d8, 2, 2)).astype(np.int32)
        I, rec = pick(range(16), C, lambda n: np.clip(((n * 17 - Dup) * 255 + 128) >> 8, 0, 255))
        p = psnr(rec, C)
        if best is None or p > best[0]:
            best = (p, d5, I.copy())
        Dlo = box(np.clip(I[..., None] * 17 - C, 0, 255).astype(np.float64), 2, 2)
    p, d5, I = best
    t0, b0 = k64t('i', 4, [[int(x) for x in r] for r in I], W, H)
    t1, b1 = k64t('rgba', 16, [[int(x) for x in r] for r in
                  ((d5[..., 0] << 11) | (d5[..., 1] << 6) | (d5[..., 2] << 1) | 1)], W // 2, H // 2)
    return p, blob(1, W, H, p, b0 + b1, [t0, t1]), b0 + b1, 'I4 %dx%d + RGBA16 %dx%d' % (W, H, W // 2, H // 2)


def mode_detail(C, lo):
    H, W = C.shape[:2]
    fx, fy = lo
    Clo = q5(np.rint(box(C.astype(np.float64), fx, fy)))[1]
    Cup = np.rint(up(Clo, fx, fy)).astype(np.int32)
    best = None
    for kk in list(range(24, 256, 8)) + [255]:
        tgt = Cup + (C.astype(np.int32) - Cup) * 256.0 / kk
        I = np.clip(np.rint(np.clip(tgt, 0, 255).mean(axis=2) / 17), 0, 15).astype(int)
        I8 = (I * 17)[..., None]
        rec = np.clip(((I8 - Cup) * kk + Cup * 256 + 128) >> 8, 0, 255)
        p = psnr(rec, C)
        if best is None or p > best[0]:
            best = (p, kk, I)
    p, kk, I = best
    t0, b0 = k64t('i', 4, [[int(x) for x in r] for r in I], W, H)
    lw, lh = W // fx, H // fy
    t1, b1 = k64t('rgba', 16, rgba16_rows(Clo), lw, lh)
    return p, blob(2, W, H, p, b0 + b1, [t0, t1], param=kk), b0 + b1, \
        'I4 %dx%d + RGBA16 %dx%d, PRIM_LOD_FRAC %d' % (W, H, lw, lh, kk)


def mode_ci4regions(C, regs):
    from PIL import Image
    H, W = C.shape[:2]
    cols, rows = regs
    n = cols * rows
    if n > 16:
        sys.exit('k64hq: at most 16 regions (16 palettes of 16)')
    rw, rh = W // cols, H // rows
    idx = np.zeros((H, W), int)
    rec = np.zeros(C.shape, np.float64)
    tlut = []
    for r in range(n):
        y0, x0 = (r // cols) * rh, (r % cols) * rw
        blk = C[y0:y0 + rh, x0:x0 + rw]
        q = Image.fromarray(blk.astype(np.uint8), 'RGB').quantize(colors=16, method=Image.Quantize.MEDIANCUT,
                                                                   dither=Image.Dither.NONE)
        pal = np.array(q.getpalette()[:48], dtype=np.float64).reshape(-1, 3)
        pal = np.vstack([pal, np.zeros((16 - len(pal), 3))])
        px = blk.reshape(-1, 3).astype(np.float64)
        for _ in range(6):                          # Lloyd refinement
            a = ((px[:, None] - pal[None]) ** 2).sum(2).argmin(1)
            for k in range(16):
                if (a == k).any():
                    pal[k] = px[a == k].mean(0)
            pal = q5(np.rint(pal))[1].astype(np.float64)
        a = ((px[:, None] - pal[None]) ** 2).sum(2).argmin(1)
        idx[y0:y0 + rh, x0:x0 + rw] = a.reshape(rh, rw)
        rec[y0:y0 + rh, x0:x0 + rw] = pal[a].reshape(rh, rw, 3)
        for k in range(16):
            c = [int(v) for v in pal[k]]
            tlut.append(((q5(c[0])[0] << 11) | (q5(c[1])[0] << 6) | (q5(c[2])[0] << 1) | 1).item())
    p = psnr(rec, C)
    t0, b0 = k64t('ci', 4, [[int(x) for x in r] for r in idx], W, H, tlut)
    tm = b0 + 2048                                   # the 256-entry TLUT fills the upper TMEM half
    return p, blob(3, W, H, p, tm, [t0], cols=cols, rows=rows), tm, \
        'CI4 %dx%d, %d palettes of 16 (%d x %d regions of %dx%d)' % (W, H, n, cols, rows, rw, rh)


def mode_lum(C, bits, chroma, cell):
    H, W = C.shape[:2]
    V = C.max(axis=2).astype(np.int32)
    if bits == 4:
        I = (V * 15 + 127) // 255
        I8 = I * 17
    else:
        I = I8 = V
    t0, b0 = k64t('i', bits, [[int(x) for x in r] for r in I], W, H)
    I8f = I8.astype(np.float64)
    if chroma == 'shade':
        gx, gy = W // cell, H // cell
        num = np.zeros((gy + 1, gx + 1, 3)); den = np.zeros((gy + 1, gx + 1, 1))
        for j in range(gy + 1):
            for i in range(gx + 1):
                ys, xs = slice(max(0, (j - 1) * cell), min(H, (j + 1) * cell)), slice(max(0, (i - 1) * cell), min(W, (i + 1) * cell))
                num[j, i] = (C[ys, xs] * I8f[ys, xs, None]).sum((0, 1))
                den[j, i] = (I8f[ys, xs] ** 2).sum()
        grid = np.clip(np.rint(255 * np.where(den > 0, num / np.maximum(den, 1), 1.0)), 0, 255).astype(int)
        # RDP: Gouraud over each cell's triangles ~ bilinear over the cell's four vertices
        gup = np.zeros((H, W, 3))
        ys = (np.arange(H) + 0.5) / cell; xs = (np.arange(W) + 0.5) / cell
        j0 = np.minimum(ys.astype(int), gy - 1); i0 = np.minimum(xs.astype(int), gx - 1)
        fy_ = (ys - j0)[:, None, None]; fx_ = (xs - i0)[None, :, None]
        g = grid.astype(np.float64)
        gup = (g[j0][:, i0] * (1 - fx_) * (1 - fy_) + g[j0][:, i0 + 1] * fx_ * (1 - fy_)
               + g[j0 + 1][:, i0] * (1 - fx_) * fy_ + g[j0 + 1][:, i0 + 1] * fx_ * fy_)
        rec = np.clip((I8[..., None] * np.rint(gup) + 128) // 256, 0, 255)
        extra = bytes(np.concatenate([grid, np.full(grid.shape[:2] + (1,), 255)], axis=2).astype(np.uint8).tobytes())
        p = psnr(rec, C)
        return p, blob(4, W, H, p, b0, [t0], param=1, cell=cell, extra=extra), b0, \
            'I%d %dx%d x vertex colours (%dx%d grid of %d-texel cells, %d bytes)' % (bits, W, H, gx + 1, gy + 1, cell, len(extra))
    ratio = np.clip((C * I8f[..., None]).sum((0, 1)) / max(1.0, (I8f ** 2).sum()), 0, 1)
    tint = [int(round(255 * v)) for v in ratio]
    rec = np.clip((I8[..., None] * np.array(tint) + 128) // 256, 0, 255)
    p = psnr(rec, C)
    prim = (tint[0] << 24) | (tint[1] << 16) | (tint[2] << 8) | 255
    return p, blob(4, W, H, p, b0, [t0], param=0, prim=prim), b0, \
        'I%d %dx%d x PRIM tint (%d,%d,%d)' % (bits, W, H, *tint)


def parse_pair(s, name):
    try:
        a, b = s.lower().split('x')
        return int(a), int(b)
    except Exception:
        sys.exit('k64hq: %s wants AxB, got %r' % (name, s))


def add_args(t):
    t.add_argument('--hq', choices=['sub', 'detail', 'ci4regions', 'lum'],
                   help='high-resolution mode: bake a K6HQ blob (docs/TEXTURE-HQ.md)')
    t.add_argument('--lo', default='2x4', help='detail: low-res colour = width/A x height/B')
    t.add_argument('--regions', default='4x4', help='ci4regions: COLSxROWS regions (<= 16)')
    t.add_argument('--cell', type=int, default=8, help='lum: vertex grid cell in texels')
    t.add_argument('--lum-bits', type=int, choices=[4, 8], default=8, help='lum: I4 or I8')
    t.add_argument('--chroma', choices=['shade', 'prim'], default='shade', help='lum: vertex colours or one PRIM tint')


def bake(a):
    from PIL import Image
    C = np.asarray(Image.open(a.src).convert('RGB'), dtype=np.int32)
    H, W = C.shape[:2]
    if W % 16 or H % 16:
        sys.exit('k64hq: image size must be a multiple of 16 (%dx%d)' % (W, H))
    if a.hq == 'sub':
        res = mode_sub(C)
    elif a.hq == 'detail':
        res = mode_detail(C, parse_pair(a.lo, '--lo'))
    elif a.hq == 'ci4regions':
        res = mode_ci4regions(C, parse_pair(a.regions, '--regions'))
    else:
        res = mode_lum(C, a.lum_bits, a.chroma, a.cell)
    p, data, tmem, desc = res
    bp, _ = baseline(C)
    print('k64hq %s: %s' % (a.hq, desc))
    print('k64hq %s: PSNR %.2f dB (plain half-res RGBA16: %.2f dB), TMEM %d bytes%s' %
          (a.hq, p, psnr(bp, C), tmem, ' (OVER 4096!)' if tmem > 4096 else ''))
    os.makedirs(os.path.dirname(os.path.abspath(a.dst)), exist_ok=True)
    with open(a.dst, 'wb') as f:
        f.write(data)
