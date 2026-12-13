#!/usr/bin/env python3
"""kestrel64-sdk SDF baker: fonts and shapes as low-resolution distance-field atlases (.k64s).

    k64bake.py sdf font   in.ttf out.k64s [--size 12] [--spread 2] [--chars 32-126] [--bits 8|4] [--coverage]
    k64bake.py sdf shapes out.k64s [--cell 32] [--spread 4] [--bits 8|4] [--shapes circle,rrect,star,heart]
    k64bake.py sdf png    out.k64s in1.png [in2.png ...] [--cell 32] [--spread 4] [--bits 8|4]
    k64sdf.py --selftest                       EDT checks (no atlas written)

Signed distance field: each texel holds the distance from its centre to the nearest glyph
edge, positive inside, clamped to +-spread texels and stored as 0..255 (I8) or 0..15 (I4) with
the edge at 127.5 / 7.5 (value / 255 = 0.5 + d / (2 spread)). The runtime scales the cell up
with bilinear filtering and thresholds the interpolated value, so the edge stays sharp at any
scale. Every cell carries a border of ceil(spread) + 1 texels of "far outside" (value 0), so
neighbouring cells in a sheet never bleed into each other under bilinear filtering.

--coverage bakes the same cells as plain antialiased coverage (a normal bitmap font at that
size) instead of distances: the comparison atlas of demo 47.

The distance transform is our own (no third-party code): exact squared Euclidean distance as
the separable two-pass min-plus transform (Felzenszwalb & Huttenlocher's formulation; the 1D
pass is the numpy sweep below, the vertical pass is a windowed min-plus evaluated only at the
texel centres we need, a pure-Python lower-envelope version is the selftest's reference).
Glyphs are rendered 9x oversampled (odd, so a texel centre is exactly one high-res pixel),
which bounds the edge position error at 1/18 texel.

.k64s layout (big-endian, 8-byte aligned sections), header 48 bytes:
  0  'K6S1'
  4  u8 bits (4/8)  5 u8 sheets  6 u16 glyphs
  8  u16 line_height  10 u16 ascent  12 u16 kern pairs  14 u16 fallback glyph (index)
  16 u32 off codepoints (u16 x glyphs, ascending)
  20 u32 off glyphs     (12 bytes each: u8 sx, sy, w, h; s8 xoff, yoff; u16 advance (1/16 texel);
                         u8 sheet; 3 pad)  sx,sy,w,h: the cell in the sheet, incl. its border;
                         xoff,yoff: cell top-left from the pen origin / the top of the line
  24 u32 off kerning    (as .k64f: u32 left << 20 | right << 8 | s8 adjust in 1/4 texel, ascending;
                         then u16 x (glyphs + 1) first pair of each left glyph)
  28 u32 off sheets     (8 bytes each: u16 width, u16 height, u32 offset of the texels)
  32 u16 spread x16 (texels)   34 u16 base size (pixels per em at 1 texel = 1 px)
  36 u16 flags (bit 0: coverage atlas, not distances)   38 u16 reserved   40..47 reserved
Sheets: I8 64 wide, I4 128 wide, up to 64 high (a whole TMEM: one load per sheet), rows of 64 bytes.
"""
import math
import struct
import sys

import numpy as np

OS = 9                                   # oversampling of the source mask (odd)
INF = 1.0e18


# ---------------------------------------------------------------- distance transform ----
def _row_dist_sq(seed):
    """Squared distance along each row to the nearest seed pixel (INF where the row has none)."""
    h, w = seed.shape
    x = np.arange(w, dtype=np.int64)[None, :]
    left = np.maximum.accumulate(np.where(seed, x, -10**9), axis=1)
    right = np.minimum.accumulate(np.where(seed, x, 10**9)[:, ::-1], axis=1)[:, ::-1]
    d = np.minimum(x - left, right - x).astype(np.float64)
    return np.where(d > 1e8, INF, d * d)


def edt_sq(seed, rows=None, cols=None, maxd=None):
    """Exact squared Euclidean distance from every pixel to the nearest True pixel of `seed`,
    evaluated at the grid rows x cols (default: all). Distances above `maxd` (default: the
    image height) come out as something larger than maxd^2 (not exact, only a bound)."""
    h, w = seed.shape
    f = _row_dist_sq(seed)
    if cols is not None:
        f = f[:, cols]
    rows = np.arange(h) if rows is None else np.asarray(rows)
    d = h if maxd is None else int(maxd)
    fp = np.pad(f, ((d, d), (0, 0)), constant_values=INF)
    g = np.full((len(rows), f.shape[1]), INF)
    for dy in range(-d, d + 1):
        np.minimum(g, fp[rows + d + dy] + float(dy * dy), out=g)
    return g


def felzenszwalb_1d(f):
    """Reference lower-envelope transform of one line: min_q (f[q] + (p - q)^2) for every p."""
    n = len(f)
    d = [0.0] * n
    v = [0] * n                       # parabola vertices of the lower envelope
    z = [0.0] * (n + 1)               # where each one starts to win
    k = 0
    z[0], z[1] = -INF, INF
    for q in range(1, n):
        while True:
            p = v[k]
            s = ((f[q] + q * q) - (f[p] + p * p)) / (2.0 * q - 2.0 * p)
            if s <= z[k]:
                k -= 1
            else:
                break
        k += 1
        v[k] = q
        z[k], z[k + 1] = s, INF
    k = 0
    for p in range(n):
        while z[k + 1] < p:
            k += 1
        d[p] = (p - v[k]) ** 2 + f[v[k]]
    return d


def signed_distance(mask, rows, cols, maxd):
    """Signed distance in high-res pixels (positive inside) at rows x cols; the edge lies half
    a pixel from the nearest pixel centre of the other side."""
    inside = mask[np.ix_(rows, cols)]
    d_to_in = np.sqrt(edt_sq(mask, rows, cols, maxd))          # to the nearest inside pixel
    d_to_out = np.sqrt(edt_sq(~mask, rows, cols, maxd))        # to the nearest outside pixel
    return np.where(inside, d_to_out - 0.5, -(d_to_in - 0.5))


def sdf_cell(mask, w, h, spread, os=OS):
    """Texel-centre signed distances (in texels) of a w x h cell from an os-times mask."""
    rows = np.arange(h) * os + os // 2
    cols = np.arange(w) * os + os // 2
    maxd = int(math.ceil(spread * os)) + 2
    return signed_distance(mask, rows, cols, maxd) / os


def encode(d, spread, bits):
    v = 255.0 * (0.5 + d / (2.0 * spread))
    v = np.clip(np.floor(v + 0.5), 0, 255)
    if bits == 4:
        v = np.clip(np.floor(v / 17.0 + 0.5), 0, 15)
    return v.astype(np.uint8)


def coverage_cell(mask, w, h, bits, os=OS):
    c = mask.reshape(h, os, w, os).mean(axis=(1, 3)) * 255.0
    v = np.clip(np.floor(c + 0.5), 0, 255)
    if bits == 4:
        v = np.clip(np.floor(v / 17.0 + 0.5), 0, 15)
    return v.astype(np.uint8)


# ---------------------------------------------------------------- shapes ----------------
def _grid(w, h, os):
    ys, xs = np.mgrid[0:h * os, 0:w * os]
    return (xs + 0.5) / os, (ys + 0.5) / os                # texel units


def shape_mask(name, w, h, os, r):
    """Boolean os-times mask of a procedural shape centred in the cell, half-size r texels."""
    x, y = _grid(w, h, os)
    x, y = x - w / 2.0, y - h / 2.0
    if name == 'circle':
        return x * x + y * y <= r * r
    if name == 'rrect':                                    # rounded rectangle, wider than tall
        hx, hy, rr = r, r * 0.62, r * 0.4
        qx, qy = np.abs(x) - (hx - rr), np.abs(y) - (hy - rr)
        out = np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - rr
        return out <= 0
    if name == 'star':                                     # 5-point star: polygon, even-odd fill
        pts = []
        for i in range(10):
            a = -math.pi / 2 + i * math.pi / 5
            rad = r if i % 2 == 0 else r * 0.42
            pts.append((rad * math.cos(a), rad * math.sin(a)))
        return _polygon_mask(pts, x, y)
    if name == 'heart':                                    # implicit heart curve
        u, v = x / (r * 1.05), -(y + 0.1 * r) / (r * 1.05)
        return (u * u + v * v - 1) ** 3 - u * u * v ** 3 <= 0
    raise SystemExit('k64sdf: unknown shape %r (circle, rrect, star, heart)' % name)


def _polygon_mask(pts, x, y):
    inside = np.zeros(x.shape, bool)
    n = len(pts)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        if y0 == y1:
            continue
        cross = ((y0 > y) != (y1 > y)) & (x < (x1 - x0) * (y - y0) / (y1 - y0) + x0)
        inside ^= cross
    return inside


# ---------------------------------------------------------------- packing / output ------
def sheet_dims(bits):
    return (64 if bits == 8 else 128), 64


def pack_sheets(cells, sw, sh):
    """Shelf packing, tallest first. cells: dicts with w, h (0 = empty); sets sheet, sx, sy.
    Returns the used height of each sheet."""
    order = sorted((c for c in cells if c['w']), key=lambda c: (c.get('late', 0), -c['h'], -c['w']))
    heights = []
    x = y = shelf = 0
    for c in order:
        if c['w'] > sw or c['h'] > sh:
            raise SystemExit('k64sdf: cell %dx%d does not fit a %dx%d sheet: smaller --size / --spread'
                             % (c['w'], c['h'], sw, sh))
        if not heights:
            heights.append(0)
        if x + c['w'] > sw:
            x, y, shelf = 0, y + shelf, 0
        if y + c['h'] > sh:
            heights.append(0)
            x = y = shelf = 0
        c['sheet'], c['sx'], c['sy'] = len(heights) - 1, x, y
        x += c['w']
        shelf = max(shelf, c['h'])
        heights[-1] = max(heights[-1], y + c['h'])
    for c in cells:
        if not c['w']:
            c['sheet'] = c['sx'] = c['sy'] = 0
    return heights


def write_blob(dst, bits, cells, heights, meta, pairs, spread, size, coverage, preview=None):
    sw, sh = sheet_dims(bits)
    imgs = [np.zeros((max(h, 1), sw), np.uint8) for h in heights]
    for c in cells:
        if c['w']:
            imgs[c['sheet']][c['sy']:c['sy'] + c['h'], c['sx']:c['sx'] + c['w']] = c['px']

    def align8(b):
        b += bytes(-len(b) % 8)

    body = bytearray(48)
    off_cp = len(body)
    for c in cells:
        body += struct.pack('>H', c['cp'])
    align8(body)
    off_gl = len(body)
    for c in cells:
        adv = int(round(c['adv'] * 16))
        for v in (c['xoff'], c['yoff']):
            if not -128 <= v < 128:
                raise SystemExit('k64sdf: metrics of U+%04X out of range' % c['cp'])
        if not 0 <= adv < 65536 or max(c['sx'], c['sy'], c['w'], c['h']) > 255:
            raise SystemExit('k64sdf: cell record of U+%04X out of range' % c['cp'])
        body += struct.pack('>BBBBbbHB3x', c['sx'], c['sy'], c['w'], c['h'], c['xoff'], c['yoff'], adv, c['sheet'])
    align8(body)
    off_kn = len(body)
    pairs.sort()
    for i, j, k in pairs:
        body += struct.pack('>I', i << 20 | j << 8 | (k & 0xFF))
    first = 0
    for g in range(len(cells) + 1):
        while first < len(pairs) and pairs[first][0] < g:
            first += 1
        body += struct.pack('>H', first)
    align8(body)
    off_sh = len(body)
    body += bytes(8 * len(heights))
    for n, im in enumerate(imgs):
        align8(body)
        struct.pack_into('>HHI', body, off_sh + 8 * n, sw, im.shape[0], len(body))
        if bits == 8:
            body += im.tobytes()
        else:
            body += ((im[:, 0::2] << 4) | im[:, 1::2]).astype(np.uint8).tobytes()
    align8(body)
    fallback = next((i for i, c in enumerate(cells) if c['cp'] == ord('?')), 0)
    struct.pack_into('>4sBBHHHHHIIII', body, 0, b'K6S1', bits, len(heights), len(cells),
                     meta['line'], meta['ascent'], len(pairs), fallback, off_cp, off_gl, off_kn, off_sh)
    struct.pack_into('>HHHH', body, 32, int(round(spread * 16)), size, 1 if coverage else 0, 0)
    with open(dst, 'wb') as f:
        f.write(body)
    if preview:
        from PIL import Image
        for n, im in enumerate(imgs):
            Image.fromarray(im * (17 if bits == 4 else 1)).save('%s_sheet%d.png' % (preview, n))
    return len(body)


# ---------------------------------------------------------------- fonts -----------------
def parse_chars(spec):
    out = []
    for part in spec.split(','):
        if '-' in part:
            a, b = part.split('-')
            out += range(int(a, 0), int(b, 0) + 1)
        else:
            out.append(int(part, 0))
    return sorted(set(out))


def bake_font(src, dst, size=12, spread=2.0, chars='32-126', bits=8, coverage=False, preview=None):
    from PIL import Image, ImageDraw, ImageFont
    import k64font
    hi = ImageFont.truetype(src, size * OS)
    asc_hi, desc_hi = hi.getmetrics()
    ascent, descent = int(round(asc_hi / OS)), int(round(desc_hi / OS))
    pad = int(math.ceil(spread)) + 1
    cells = []
    for cp in parse_chars(chars):
        ch = chr(cp)
        if hi.getmask(ch).size == (0, 0) and not ch.isspace() and cp != 0xA0:
            continue                                        # not in the font
        adv = hi.getlength(ch) / OS
        c = dict(cp=cp, adv=adv, w=0, h=0, xoff=0, yoff=0, late=1 if cp > 126 else 0)
        l, t, r, b = hi.getbbox(ch, anchor='ls')
        if r > l and b > t:
            x0, y0 = int(math.floor(l / OS)) - pad, int(math.floor(t / OS)) - pad
            x1, y1 = int(math.ceil(r / OS)) + pad, int(math.ceil(b / OS)) + pad
            w, h = x1 - x0, y1 - y0
            img = Image.new('L', (w * OS, h * OS), 0)
            ImageDraw.Draw(img).text((-x0 * OS, -y0 * OS), ch, font=hi, fill=255, anchor='ls')
            mask = np.asarray(img) >= 128
            if mask.any():
                px = coverage_cell(mask, w, h, bits) if coverage else encode(sdf_cell(mask, w, h, spread), spread, bits)
                c.update(w=w, h=h, xoff=x0, yoff=ascent + y0, px=px)
        cells.append(c)
    if not cells:
        raise SystemExit('k64sdf: no glyphs')
    pairs = k64font.kerning(src, size, cells)
    sw, sh = sheet_dims(bits)
    heights = pack_sheets(cells, sw, sh)
    n = write_blob(dst, bits, cells, heights, dict(line=ascent + descent, ascent=ascent), pairs, spread, size,
                   coverage, preview)
    print('k64sdf: %s %dpx spread %g I%d%s  %d glyphs, %d kern pairs, %d sheet(s) -> %d bytes'
          % (src, size, spread, bits, ' coverage' if coverage else '', len(cells), len(pairs), len(heights), n))


# ---------------------------------------------------------------- shapes / png ----------
def bake_shapes(dst, cell=32, spread=4.0, bits=8, names='circle,rrect,star,heart', coverage=False, preview=None):
    names = [s for s in names.split(',') if s]
    r = cell / 2.0 - math.ceil(spread) - 1
    cells = []
    for i, nm in enumerate(names):
        mask = shape_mask(nm, cell, cell, OS, r)
        px = coverage_cell(mask, cell, cell, bits) if coverage else encode(sdf_cell(mask, cell, cell, spread), spread, bits)
        cells.append(dict(cp=i, adv=cell, w=cell, h=cell, xoff=0, yoff=0, px=px))
    heights = pack_sheets(cells, *sheet_dims(bits))
    n = write_blob(dst, bits, cells, heights, dict(line=cell, ascent=cell), [], spread, cell, coverage, preview)
    print('k64sdf: shapes %s, cell %d spread %g I%d -> %d bytes, %d sheet(s)' % (','.join(names), cell, spread, bits, n, len(heights)))


def bake_png(dst, srcs, cell=32, spread=4.0, bits=8, coverage=False, preview=None):
    from PIL import Image
    inner = cell - 2 * (int(math.ceil(spread)) + 1)
    pad = (cell - inner) // 2
    cells = []
    for i, p in enumerate(srcs):
        im = Image.open(p)
        if im.mode in ('RGBA', 'LA') or 'transparency' in im.info:
            a = np.asarray(im.convert('RGBA'))[:, :, 3].astype(np.float64)
        else:
            a = np.asarray(im.convert('L')).astype(np.float64)
        ys, xs = np.nonzero(a >= 128)
        if not len(xs):
            raise SystemExit('k64sdf: %s has no opaque / bright pixels' % p)
        a = a[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
        sc = inner * OS / max(a.shape)                        # fit the shape into the inner square, OS x
        big = Image.fromarray(a.astype(np.uint8)).resize((max(1, round(a.shape[1] * sc)), max(1, round(a.shape[0] * sc))),
                                                         Image.BILINEAR)
        mask = np.zeros((cell * OS, cell * OS), bool)
        bw, bh = big.size
        ox, oy = (cell * OS - bw) // 2, (cell * OS - bh) // 2
        mask[oy:oy + bh, ox:ox + bw] = np.asarray(big) >= 128
        px = coverage_cell(mask, cell, cell, bits) if coverage else encode(sdf_cell(mask, cell, cell, spread), spread, bits)
        cells.append(dict(cp=i, adv=cell, w=cell, h=cell, xoff=0, yoff=0, px=px))
    del pad
    heights = pack_sheets(cells, *sheet_dims(bits))
    n = write_blob(dst, bits, cells, heights, dict(line=cell, ascent=cell), [], spread, cell, coverage, preview)
    print('k64sdf: %d image(s), cell %d spread %g I%d -> %d bytes, %d sheet(s)' % (len(srcs), cell, spread, bits, n, len(heights)))


# ---------------------------------------------------------------- selftest ---------------
def selftest():
    rng = np.random.default_rng(1234)
    ok = True
    # 1. numpy EDT vs brute force vs pure-Python Felzenszwalb on random masks
    for trial in range(6):
        h, w = rng.integers(8, 24), rng.integers(8, 24)
        seed = rng.random((h, w)) < (0.02 + 0.1 * trial)
        if not seed.any():
            seed[h // 2, w // 2] = True
        a = edt_sq(seed)
        py, px = np.nonzero(seed)
        yy, xx = np.mgrid[0:h, 0:w]
        b = np.min((yy[..., None] - py) ** 2 + (xx[..., None] - px) ** 2, axis=-1)
        f = np.minimum(_row_dist_sq(seed), 1.0e9)           # the reference needs finite values
        c = np.array([felzenszwalb_1d(list(f[:, x])) for x in range(w)]).T
        a = np.minimum(a, 1.0e9)
        e1, e2 = np.abs(a - b).max(), np.abs(a - c).max()
        if e1 != 0 or e2 != 0:
            ok = False
            print('FAIL edt trial %d: vs brute %g, vs felzenszwalb %g' % (trial, e1, e2))
    # 2. circle: baked distances vs the analytic signed distance
    cell, spread, r = 32, 4.0, 11.0
    mask = shape_mask('circle', cell, cell, OS, r)
    d = sdf_cell(mask, cell, cell, spread)
    ys, xs = np.mgrid[0:cell, 0:cell]
    ref = r - np.hypot(xs + 0.5 - cell / 2.0, ys + 0.5 - cell / 2.0)
    sel = np.abs(ref) < spread - 0.5
    err = np.abs(d - ref)[sel].max()
    print('circle r=%g: max |baked - analytic| = %.3f texel (%d samples)' % (r, err, sel.sum()))
    if err > 0.12:
        ok = False
        print('FAIL circle distance error')
    # 3. encoding: edge -> 127/128, centre -> 255, far outside -> 0
    v = encode(np.array([0.0, spread, -spread, 100.0, -100.0]), spread, 8)
    if list(v) != [128, 255, 0, 255, 0]:
        ok = False
        print('FAIL encode', list(v))
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


def add_args(sp):
    sp.add_argument('kind', choices=['font', 'shapes', 'png'])
    sp.add_argument('files', nargs='+', help='font: in.ttf out.k64s | shapes: out.k64s | png: out.k64s in.png ...')
    sp.add_argument('--size', type=int, default=12, help='font size in texels per em (font)')
    sp.add_argument('--spread', type=float, default=None, help='distance range in texels each side (default 2 font, 4 shapes)')
    sp.add_argument('--chars', default='32-126')
    sp.add_argument('--bits', type=int, choices=[4, 8], default=8)
    sp.add_argument('--coverage', action='store_true', help='antialiased coverage instead of distances (bitmap reference)')
    sp.add_argument('--cell', type=int, default=32, help='cell size in texels (shapes, png)')
    sp.add_argument('--shapes', default='circle,rrect,star,heart')
    sp.add_argument('--preview', help='write the sheets as PNGs with this path prefix')


def bake(a):
    if a.kind == 'font':
        if len(a.files) != 2:
            raise SystemExit('k64sdf: font needs in.ttf out.k64s')
        bake_font(a.files[0], a.files[1], a.size, 2.0 if a.spread is None else a.spread, a.chars, a.bits,
                  a.coverage, a.preview)
    elif a.kind == 'shapes':
        bake_shapes(a.files[0], a.cell, 4.0 if a.spread is None else a.spread, a.bits, a.shapes, a.coverage, a.preview)
    else:
        if len(a.files) < 2:
            raise SystemExit('k64sdf: png needs out.k64s in.png ...')
        bake_png(a.files[0], a.files[1:], a.cell, 4.0 if a.spread is None else a.spread, a.bits, a.coverage, a.preview)


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--selftest':
        sys.exit(selftest())
    import argparse
    ap = argparse.ArgumentParser()
    add_args(ap)
    bake(ap.parse_args())
