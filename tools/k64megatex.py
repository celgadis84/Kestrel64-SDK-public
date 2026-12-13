#!/usr/bin/env python3
"""kestrel64-sdk — megatexture baker (k64bake.py megatex, docs/MEGATEX.md).

  k64bake.py megatex in.png out.k64mt [--tile 32] [--fmt ci8|ci4|rgba16] [--preview prefix]

Cuts a square image (side = tile x 2^k) into a mip pyramid of pages. Level 0 is the image,
each next level the 2x2 box average of the previous one, down to a single page. A page holds
(tile + 1) x (tile + 1) texels: the tile plus one gutter column and row copied from the
neighbour (the image edge is repeated), so bilinear filtering across page borders reads the
right texel and a clamped page needs no wrap. Every page is a self-contained TMEM-ready
texture (lines padded to 8 bytes; CI pages carry their own palette, quantised per page).

.k64mt layout (big-endian, 64-byte header, pages from data_off on, one every page_bytes):
  0  'K6MT'      4 u16 width       6 u16 height      (level 0, texels; width == height)
  8  u16 tile   10 u16 stored (tile + 1)
  12 u8 fmt     13 u8 siz         14 u8 tlut_count/16 15 u8 levels
  16 u16 line_bytes               18 u16 flags (1: odd rows word-swapped, TMEM order; 2: packed)
  20 u32 pix_bytes (line_bytes x stored)
  24 u32 page_bytes (pix_bytes padded to 8 + 2 x tlut_count; stride, multiple of 8)
  28 u32 npages  32 u32 data_off (64)  36..63 reserved
Pages: level 0 row-major (y, then x), then level 1, ... Level L has max(1, (width / tile) >> L)
pages per side. Page = pixels, padding to 8, TLUT (RGBA5551, alpha bit set).
Packed (--pack, flags bit 1): at data_off a table of npages + 1 u32 file offsets (padded to 8
bytes), then the pages back to back, each a .k64z (tools/k64pack.py) or, when that would not be
smaller, the raw page_bytes; page i spans offsets [i, i + 1), so its length tells which.
"""
import os, struct, sys
import numpy as np

FMTS = {'rgba16': (0, 2, 16, 0), 'ci8': (2, 1, 8, 256), 'ci4': (2, 0, 4, 16)}   # fmt, siz, bits, colours


def add_args(p):
    p.add_argument('src')
    p.add_argument('dst')
    p.add_argument('--tile', type=int, default=32, help='page content size in texels (power of two)')
    p.add_argument('--fmt', default='ci8', choices=sorted(FMTS), help='page format')
    p.add_argument('--preview', help='write the decoded level 0 as <prefix>_l0.png (quality check)')
    p.add_argument('--pack', action='store_true', help='LZ4-pack each page (flags bit 1, offset table)')


def _pack_one(pg):
    import k64pack
    z = k64pack.pack(pg)
    return z if len(z) < len(pg) else pg


def pack_pages(pages):
    """Pages -> (offset table bytes, page blobs) for a packed .k64mt (offsets from data_off)."""
    from multiprocessing import Pool
    with Pool() as pool:
        blobs = pool.map(_pack_one, pages, chunksize=64)
    tab = (len(pages) + 1) * 4
    tab += (-tab) & 7
    offs, o = [], 64 + tab
    for b in blobs:
        offs.append(o)
        o += len(b)
    offs.append(o)
    t = struct.pack('>%dI' % len(offs), *offs)
    return t + bytes(tab - len(t)), blobs


def to5551(rgb):
    """uint8 (..., 3) -> RGBA5551 (alpha set) as uint16."""
    r, g, b = (rgb[..., 0] >> 3).astype(np.uint16), (rgb[..., 1] >> 3).astype(np.uint16), (rgb[..., 2] >> 3).astype(np.uint16)
    return (r << 11) | (g << 6) | (b << 1) | 1


def from5551(v):
    v = v.astype(np.uint32)
    return np.stack([(v >> 11) & 31, (v >> 6) & 31, (v >> 1) & 31], -1) * 255 // 31


def encode_page(px, fmt, line):
    """px: (s, s, 3) uint8 -> (pixel bytes padded to `line` per row, tlut bytes, decoded rgb)."""
    from PIL import Image
    s = px.shape[0]
    _, _, bits, ncol = FMTS[fmt]
    if fmt == 'rgba16':
        v = to5551(px)
        rows = np.zeros((s, line // 2), np.dtype('>u2'))
        rows[:, :s] = v
        return rows.tobytes(), b'', from5551(v)
    # colours as they will land in the palette (RGBA5551): tiles with few of them get an exact one
    key = to5551(px).astype(np.uint32)
    uniq, inv = np.unique(key, return_inverse=True)
    if len(uniq) <= ncol:
        pal = from5551(uniq).astype(np.uint8)
        idx = inv.reshape(s, s).astype(np.uint8)
    else:
        q = Image.fromarray(px, 'RGB').quantize(colors=ncol, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        idx = np.asarray(q, np.uint8)
        pal = np.array(q.getpalette()[:3 * ncol], np.uint8).reshape(-1, 3)
    pal = np.concatenate([pal, np.zeros((ncol - len(pal), 3), np.uint8)])
    tl = to5551(pal)
    dec = from5551(tl)[idx]
    rows = np.zeros((s, line), np.uint8)
    if bits == 8:
        rows[:, :s] = idx
    else:
        w2 = (s + 1) // 2
        p = np.zeros((s, w2 * 2), np.uint8)
        p[:, :s] = idx & 15
        rows[:, :w2] = (p[:, 0::2] << 4) | p[:, 1::2]
    return rows.tobytes(), tl.astype('>u2').tobytes(), dec


def tmem_order(pb, s, line):
    """Swap the 32-bit words of every 64-bit word on odd rows, as LOAD_TILE does in TMEM: the
    page then loads with one LOAD_BLOCK (dxt 0), header flag 1 (K64_TEX_BLOCK)."""
    r = np.frombuffer(pb, np.uint8).reshape(s, line // 8, 2, 4).copy()
    r[1::2] = r[1::2, :, ::-1]
    return r.tobytes()


def bake(a):
    from PIL import Image
    img = np.asarray(Image.open(a.src).convert('RGB'), np.float64)
    h, w = img.shape[:2]
    t = a.tile
    if t & (t - 1) or w != h or w % t or (w // t) & (w // t - 1):
        sys.exit('k64megatex: %s: need a square image whose side is tile x 2^k (got %dx%d, tile %d)' % (a.src, w, h, t))
    fmt, siz, bits, ncol = FMTS[a.fmt]
    s = t + 1
    line = ((s * bits + 7) // 8 + 7) & ~7
    pix = line * s
    page = ((pix + 7) & ~7) + 2 * ncol
    limit = 2048 if ncol else 4096
    if pix > limit:
        sys.exit('k64megatex: %s pages of %dx%d need %d bytes of TMEM (limit %d): use a smaller --tile' % (a.fmt, s, s, pix, limit))
    pages = []
    lvl = img
    n0 = w // t
    levels = n0.bit_length()
    psnr = 0.0
    for L in range(levels):
        n = max(1, n0 >> L)
        q = np.clip(lvl + 0.5, 0, 255).astype(np.uint8)
        pad = np.pad(q, ((0, 1), (0, 1), (0, 0)), mode='edge')     # gutter of the last page: the edge
        dec0 = np.zeros((n * t, n * t, 3), np.uint8) if L == 0 else None
        for y in range(n):
            for x in range(n):
                pb, tb, dec = encode_page(pad[y * t:y * t + s, x * t:x * t + s], a.fmt, line)
                pb = tmem_order(pb, s, line)
                pages.append(pb + bytes((-len(pb)) & 7) + tb)
                if dec0 is not None:
                    dec0[y * t:(y + 1) * t, x * t:(x + 1) * t] = dec[:t, :t]
        if dec0 is not None:
            mse = np.mean((dec0.astype(np.float64) - q) ** 2)
            psnr = 10 * np.log10(255.0 ** 2 / mse) if mse > 0 else 99.0
            if a.preview:
                Image.fromarray(dec0, 'RGB').save(a.preview + '_l0.png')
        if L + 1 < levels:
            lvl = (lvl[0::2, 0::2] + lvl[1::2, 0::2] + lvl[0::2, 1::2] + lvl[1::2, 1::2]) * 0.25
    assert all(len(p) == page for p in pages)
    tab = b''
    if a.pack:
        tab, pages = pack_pages(pages)
    hdr = struct.pack('>4sHHHHBBBBHHIIII28x', b'K6MT', w, h, t, s, fmt, siz, ncol // 16, levels, line,
                      1 | (2 if a.pack else 0), pix, page, len(pages), 64)
    assert len(hdr) == 64
    os.makedirs(os.path.dirname(os.path.abspath(a.dst)), exist_ok=True)
    with open(a.dst, 'wb') as f:
        f.write(hdr + tab)
        for p in pages:
            f.write(p)
        size = f.tell()
    print('k64megatex: %s %dx%d %s tile %d: %d levels, %d pages x %d bytes = %d KB%s, level 0 PSNR %.1f dB'
          % (os.path.basename(a.src), w, h, a.fmt, t, levels, len(pages), page, size // 1024,
             ' (packed)' if a.pack else '', psnr))
