#!/usr/bin/env python3
# Demo 96 — generates the two wide raster layers (original, procedural; no input files):
#   wide2048.png  2048 x 64    cells of 16 x 16 texels, one of 97 colours per cell
#   wide1600.png  1600 x 64    the same, 1600 wide
# Marker stripes sit on the 1024 / 512 boundaries so a wrong strip shows up at once.
#
#   make_assets.py OUTDIR
import os
import sys

from PIL import Image


def pal():
    return [((i * 53 + 20) % 256, (i * 97 + 60) % 256, (i * 29 + 140) % 256) for i in range(97)]


def wide(w, h):
    p = pal()
    im = Image.new('RGB', (w, h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            c = p[(x // 16 + 3 * (y // 16)) % 97]
            if y % 20 < 3 and x % 512 in (0, 511):
                c = (255, 255, 255)
            px[x, y] = c
    return im


out = sys.argv[1]
os.makedirs(out, exist_ok=True)
wide(2048, 64).save(os.path.join(out, 'wide2048.png'))
wide(1600, 64).save(os.path.join(out, 'wide1600.png'))
