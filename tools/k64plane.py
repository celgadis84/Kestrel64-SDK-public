#!/usr/bin/env python3
# kestrel64-sdk — bakes a transformed background plane (k64/plane.h, docs/K2D.md "Planes").
#
#   k64plane.py SRC.png OUT.k64p [--lods N] [--over wrap|tile|none] [--over-cell CX,CY]
#
# The image (RGB, sides multiples of 32 << (lods - 1)) is cut into 32 x 32 cells; one 256-colour
# palette for everything (median cut over the image), the cells become CI8 tiles, identical
# tiles are stored once. An indexed (mode P) image keeps its own palette and indices instead
# (fixed ranges for palette cycling, k64_pal_cycle). Level k (k = 1 .. lods - 1) is the image box-filtered by 2^k, cut and
# deduplicated the same way: a level-k cell covers 2^k x 2^k level-0 cells. --over tile: the
# level-0 cell (CX, CY) of the image is the tile drawn outside the map (repeated, and its
# downsampled repeats for the coarser levels).
#
# Blob (big-endian, offsets from the start, 8-aligned):
#   0 'K64P' | 4 w h (u16, level-0 cells) | 8 nlod over (u8) ntiles (u16) | 12 over_tile[4] (u16)
#   20 tlut offset | 24 tiles offset | 28 map offsets[4] (u32) | 48: TLUT (256 RGBA5551), tiles
#   (1024 bytes each), maps (u16 tile index per cell, row major, level 0 first)
import argparse
import struct
import sys

import numpy as np
from PIL import Image

TILE = 32
OVER = {'wrap': 0, 'tile': 1, 'none': 2}


def rgba5551(rgb):
    r, g, b = (int(c) >> 3 for c in rgb)
    return (r << 11) | (g << 6) | (b << 1) | 1


def box(img, f):
    """Box filter by an integer factor (H, W, 3 float array)."""
    if f == 1:
        return img
    h, w, c = img.shape
    return img.reshape(h // f, f, w // f, f, c).mean(axis=(1, 3))


def to_index(arr, pal_img):
    """RGB float array -> palette indices (nearest colour, no dither)."""
    im = Image.fromarray(np.clip(arr + 0.5, 0, 255).astype(np.uint8), 'RGB')
    return np.asarray(im.quantize(palette=pal_img, dither=Image.Dither.NONE), dtype=np.uint8)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('src')
    ap.add_argument('out')
    ap.add_argument('--lods', type=int, default=3)
    ap.add_argument('--over', choices=OVER, default='wrap')
    ap.add_argument('--over-cell', default='0,0')
    ap.add_argument('--colors', type=int, default=256)
    a = ap.parse_args()
    if not 1 <= a.lods <= 4:
        sys.exit('k64plane: --lods 1..4')

    raw = Image.open(a.src)
    src = raw.convert('RGB')
    img = np.asarray(src, dtype=np.float32)
    h, w = img.shape[:2]
    top = TILE << (a.lods - 1)
    if w % top or h % top:
        sys.exit(f'k64plane: image {w}x{h}: sides must be multiples of {top}')
    # an indexed image keeps its palette and its indices at level 0 (palette cycling ranges)
    fixed = raw.mode == 'P'
    if fixed:
        pal_img = raw
    else:
        pal_img = src.quantize(colors=a.colors, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = pal_img.getpalette()[:3 * 256]
    pal += [0] * (3 * 256 - len(pal))
    tlut = [rgba5551(pal[i * 3:i * 3 + 3]) for i in range(256)]

    ox, oy = (int(x) for x in a.over_cell.split(','))
    over_src = img[oy * TILE:(oy + 1) * TILE, ox * TILE:(ox + 1) * TILE]

    tiles = []
    index = {}

    def add(tile_bytes):
        k = index.get(tile_bytes)
        if k is None:
            k = index[tile_bytes] = len(tiles)
            tiles.append(tile_bytes)
        return k

    maps = []
    over_tiles = [0] * 4
    for lv in range(a.lods):
        f = 1 << lv
        ci = np.asarray(raw, dtype=np.uint8) if fixed and lv == 0 else to_index(box(img, f), pal_img)
        ch, cw = h // f // TILE, w // f // TILE
        m = np.zeros((ch, cw), dtype=np.uint16)
        for cy in range(ch):
            for cx in range(cw):
                m[cy, cx] = add(ci[cy * TILE:(cy + 1) * TILE, cx * TILE:(cx + 1) * TILE].tobytes())
        maps.append(m)
        if a.over == 'tile':
            rep = np.tile(over_src, (f, f, 1))
            over_tiles[lv] = add(to_index(box(rep, f), pal_img).tobytes())
    if len(tiles) > 65535:
        sys.exit('k64plane: too many tiles')

    hdr_len = 48
    tlut_ofs = hdr_len
    tiles_ofs = tlut_ofs + 512
    map_ofs = []
    o = tiles_ofs + len(tiles) * 1024
    for m in maps:
        map_ofs.append(o)
        o += (m.size * 2 + 7) & ~7
    map_ofs += [0] * (4 - len(map_ofs))
    out = bytearray()
    out += b'K64P'
    out += struct.pack('>HHBBH', w // TILE, h // TILE, a.lods, OVER[a.over], len(tiles))
    out += struct.pack('>4H', *over_tiles)
    out += struct.pack('>6I', tlut_ofs, tiles_ofs, *map_ofs)
    out += bytes(hdr_len - len(out))
    out += struct.pack('>256H', *tlut)
    for t in tiles:
        out += t
    for m in maps:
        out += m.astype('>u2').tobytes()
        out += bytes(-len(out) & 7)
    with open(a.out, 'wb') as fh:
        fh.write(out)
    print(f'k64plane: {w}x{h}, {a.lods} levels, {len(tiles)} tiles, {len(out) // 1024} KB')


if __name__ == '__main__':
    main()
