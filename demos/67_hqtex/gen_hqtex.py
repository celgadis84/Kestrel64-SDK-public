#!/usr/bin/env python3
"""Procedural 64x64 source images for demo 67 (ours, no assets).

  gen_hqtex.py sign|board out.png [--half]

Chosen so that the half-res baseline visibly fails: one-texel lines and small text (luminance
detail that 32x32 cannot hold) over strong colour (that a plain intensity texture cannot hold).
  sign   rainbow field, big outlined "64", small "KESTREL", a thin ring and a fine grid
  board  circuit board: dark green, one-texel copper traces, pads, coloured chips with pins
--half writes the 32x32 box-filtered image (the plain RGBA16 baseline at 2 KB).
"""
import colorsys
import sys
import numpy as np
from PIL import Image

# 5x7 glyphs, own design: only the characters used here
GLYPHS = {
    '6': ["01110", "10000", "10000", "11110", "10001", "10001", "01110"],
    '4': ["00010", "00110", "01010", "10010", "11111", "00010", "00010"],
    'K': ["10001", "10010", "10100", "11000", "10100", "10010", "10001"],
    'E': ["11111", "10000", "10000", "11110", "10000", "10000", "11111"],
    'S': ["01111", "10000", "10000", "01110", "00001", "00001", "11110"],
    'T': ["11111", "00100", "00100", "00100", "00100", "00100", "00100"],
    'R': ["11110", "10001", "10001", "11110", "10100", "10010", "10001"],
    'L': ["10000", "10000", "10000", "10000", "10000", "10000", "11111"],
}


def text_mask(H, W, s, x0, y0, scale=1):
    m = np.zeros((H, W), bool)
    for n, ch in enumerate(s):
        g = GLYPHS[ch]
        for gy in range(7):
            for gx in range(5):
                if g[gy][gx] == '1':
                    y, x = y0 + gy * scale, x0 + (n * 6 + gx) * scale
                    m[y:y + scale, x:x + scale] = True
    return m


def dilate(m):
    o = m.copy()
    o[1:] |= m[:-1]; o[:-1] |= m[1:]; o[:, 1:] |= m[:, :-1]; o[:, :-1] |= m[:, 1:]
    return o


def sign():
    H = W = 64
    y, x = np.mgrid[0:H, 0:W].astype(np.float64)
    img = np.zeros((H, W, 3))
    for j in range(H):
        for i in range(W):
            hue = (i / W * 0.85 + j / H * 0.25) % 1.0
            img[j, i] = colorsys.hsv_to_rgb(hue, 0.9, 0.95)
    img *= 255
    # fine dark grid every 8 texels
    grid = ((x % 8) == 0) | ((y % 8) == 0)
    img[grid] *= 0.55
    # thin white ring
    r = np.hypot(x - 31.5, y - 31.5)
    img[np.abs(r - 29) < 0.6] = (255, 255, 255)
    # big "64" (3x scale, 27x21) with a black outline, small "KESTREL" (1x) on a dark band
    big = text_mask(H, W, "64", 16, 12, 3)
    img[dilate(big) & ~big] = (0, 0, 0)
    img[big] = (255, 255, 255)
    img[42:51, 10:54] *= 0.25
    small = text_mask(H, W, "KESTREL", 11, 43)
    img[small] = (255, 240, 120)
    return img


def board():
    H = W = 64
    rng = np.random.RandomState(3)
    y, x = np.mgrid[0:H, 0:W].astype(np.float64)
    img = np.stack([10 + 20 * y / H, 70 + 50 * x / W, 35 + 20 * y / H], axis=2)
    copper = np.array([235, 190, 80])
    # traces: random walks on a 4-texel lattice, one texel wide
    for _ in range(14):
        cx, cy = rng.randint(1, 15) * 4, rng.randint(1, 15) * 4
        for _ in range(6):
            d = rng.randint(4)
            n = rng.randint(2, 6) * 4
            nx = int(np.clip(cx + (n if d == 0 else -n if d == 1 else 0), 2, 61))
            ny = int(np.clip(cy + (n if d == 2 else -n if d == 3 else 0), 2, 61))
            img[min(cy, ny):max(cy, ny) + 1, min(cx, nx):max(cx, nx) + 1] = copper
            cx, cy = nx, ny
        img[cy - 1:cy + 2, cx - 1:cx + 2] = (250, 230, 160)          # pad at the end
        img[cy, cx] = (20, 20, 20)                                    # drill hole
    # chips: coloured bodies with a light rim and white pins every 2 texels
    for (x0, y0, w, h, c) in ((6, 8, 20, 10, (200, 40, 40)), (38, 6, 18, 18, (40, 80, 220)),
                              (10, 38, 14, 16, (150, 60, 200)), (36, 42, 20, 10, (230, 130, 20))):
        for px in range(x0 + 1, x0 + w - 1, 2):
            img[y0 - 2:y0, px] = (230, 230, 230)
            img[y0 + h:y0 + h + 2, px] = (230, 230, 230)
        img[y0:y0 + h, x0:x0 + w] = c
        img[y0, x0:x0 + w] = np.minimum(np.array(c) + 90, 255)
        img[y0 + 2, x0 + 2] = (255, 255, 255)                         # pin-1 dot
    return img


def main():
    kind, out = sys.argv[1], sys.argv[2]
    img = np.clip(np.rint({'sign': sign, 'board': board}[kind]()), 0, 255)
    if '--half' in sys.argv:
        img = np.rint(img.reshape(32, 2, 32, 2, 3).mean(axis=(1, 3)))
    Image.fromarray(img.astype(np.uint8), 'RGB').save(out)


if __name__ == '__main__':
    main()
