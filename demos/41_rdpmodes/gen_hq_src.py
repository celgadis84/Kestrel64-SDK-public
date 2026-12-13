#!/usr/bin/env python3
"""Procedural 64x64 test image for the high-res texture pages of demo 41 (ours, no assets).

  gen_hq_src.py out.png

A tiled wall: coloured bricks over a smooth gradient, dark mortar lines, a bright ring and a
few diagonal scratches: smooth colour areas plus sharp, nearly grey detail, like a real texture.
"""
import sys
import numpy as np
from PIL import Image


def main():
    out = sys.argv[1]
    W = H = 64
    y, x = np.mgrid[0:H, 0:W].astype(np.float64)
    rng = np.random.RandomState(7)
    # smooth background: diagonal blend of warm and cool
    t = (x + y) / (W + H)
    img = np.stack([200 - 120 * t, 90 + 60 * np.sin(t * 6), 70 + 150 * t], axis=2)
    # bricks: rows of 8 px, staggered every other row, each with its own tint
    row = (y // 8).astype(int)
    off = np.where(row % 2 == 0, 0, 8)
    col = ((x + off) // 16).astype(int)
    tint = rng.uniform(0.65, 1.15, size=(H // 8 + 1, W // 16 + 2, 3))
    img = img * tint[row, col]
    mortar = ((y % 8) < 1) | (((x + off) % 16) < 1)
    img[mortar] = (45, 42, 50)
    # bright ring (fine, high contrast)
    r = np.hypot(x - 32, y - 32)
    ring = np.abs(r - 20) < 1.3
    img[ring] = (250, 245, 200)
    # inner disc with its own colour, plus a cross hair
    img[r < 8] = img[r < 8] * 0.4 + np.array([40, 160, 230]) * 0.6
    img[(np.abs(x - 32) < 0.8) & (r < 20)] = (255, 255, 255)
    img[(np.abs(y - 32) < 0.8) & (r < 20)] = (255, 255, 255)
    # scratches
    for k in range(6):
        x0, y0 = rng.randint(0, 64), rng.randint(0, 64)
        for s in range(rng.randint(6, 14)):
            xx, yy = (x0 + s) % 64, (y0 + s) % 64
            img[yy, xx] = img[yy, xx] * 0.5 + 100
    img = np.clip(img, 0, 255).astype(np.uint8)
    if len(sys.argv) > 2 and sys.argv[2] == '--half':
        # plain half-res baseline: 2x2 box filter (same as the baker's)
        img = ((img.reshape(32, 2, 32, 2, 3).astype(np.int32).sum(axis=(1, 3)) + 2) // 4).astype(np.uint8)
    Image.fromarray(img, 'RGB').save(out)


main()
