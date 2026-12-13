#!/usr/bin/env python3
# Demo 84 — the raycaster's atlas (original, procedural; no input files):
#   atlas.png  64 x 384: six 64 x 64 images, each transposed (row r = column r, top to bottom),
#              stacked: 0 sandstone bricks, 1 carved panel, 2 dark stone, 3 door, 4 palm
#              (billboard, transparent around), 5 urn (billboard).
#
#   make_assets.py OUTDIR
import math
import os
import random
import sys

from PIL import Image, ImageDraw

random.seed(84)
N = 64
T = (0, 0, 0, 0)


def noise(c, k):
    return tuple(max(0, min(255, v + random.randint(-k, k))) for v in c[:3]) + (255,)


def bricks(base, mortar, bw=16, bh=8):
    im = Image.new('RGBA', (N, N))
    px = im.load()
    for y in range(N):
        row = y // bh
        off = (bw // 2) * (row & 1)
        for x in range(N):
            if y % bh == 0 or (x + off) % bw == 0:
                px[x, y] = noise(mortar, 6)
            else:
                sh = 1.0 - 0.15 * ((y % bh) / bh)
                px[x, y] = noise(tuple(int(v * sh) for v in base), 10)
    return im


def panel():
    im = bricks((196, 160, 104), (120, 96, 60), 32, 16)
    d = ImageDraw.Draw(im)
    d.rectangle((8, 6, 55, 57), fill=(176, 140, 90, 255), outline=(90, 66, 40, 255))
    # abstract carved glyphs: an eye, waves, a reed, a circle (own shapes)
    d.ellipse((14, 12, 30, 20), outline=(40, 60, 120, 255))
    d.ellipse((20, 14, 24, 18), fill=(40, 60, 120, 255))
    for i in range(3):
        y = 28 + i * 4
        d.line([(34 + k * 4, y + (k & 1) * 2) for k in range(5)], fill=(40, 90, 140, 255))
    d.line((18, 26, 18, 50), fill=(120, 40, 30, 255), width=2)
    d.polygon([(14, 26), (22, 26), (18, 32)], fill=(150, 120, 30, 255))
    d.ellipse((34, 42, 48, 54), outline=(150, 40, 30, 255), width=2)
    return im


def door():
    im = Image.new('RGBA', (N, N), (70, 46, 26, 255))
    px = im.load()
    for y in range(N):
        for x in range(N):
            plank = x // 8
            c = (92 + plank * 3, 60 + plank * 2, 32, 255)
            if x % 8 == 0:
                c = (50, 32, 18, 255)
            px[x, y] = noise(c, 8)
    d = ImageDraw.Draw(im)
    for y in (10, 52):
        d.rectangle((0, y, 63, y + 3), fill=(150, 120, 40, 255))
    d.ellipse((48, 30, 54, 36), fill=(200, 170, 60, 255))
    return im


def palm():
    im = Image.new('RGBA', (N, N), T)
    d = ImageDraw.Draw(im)
    for i in range(40):
        y = 63 - i
        x = 32 + int(3 * math.sin(i / 9))
        d.line((x - 2, y, x + 2, y), fill=(120 + (i % 4) * 8, 84, 40, 255))
    for a in range(7):
        ang = -math.pi * (0.1 + 0.8 * a / 6)
        pts = []
        for k in range(12):
            t = k / 11
            pts.append((32 + math.cos(ang) * 28 * t, 24 + math.sin(ang) * 14 * t + 18 * t * t))
        d.line(pts, fill=(40, 130 + a * 8, 50, 255), width=3)
    return im


def urn():
    im = Image.new('RGBA', (N, N), T)
    d = ImageDraw.Draw(im)
    d.ellipse((16, 26, 48, 62), fill=(160, 80, 40, 255))
    d.rectangle((24, 14, 40, 30), fill=(150, 74, 36, 255))
    d.rectangle((20, 10, 44, 14), fill=(120, 60, 30, 255))
    d.line((18, 44, 46, 44), fill=(40, 30, 20, 255), width=2)
    d.line((20, 50, 44, 50), fill=(220, 190, 80, 255), width=1)
    return im


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    imgs = [bricks((210, 172, 110), (140, 112, 70)), panel(),
            bricks((112, 96, 80), (60, 50, 40), 32, 16), door(), palm(), urn()]
    atlas = Image.new('RGBA', (N, N * len(imgs)), T)
    for i, im in enumerate(imgs):
        atlas.paste(im.transpose(Image.TRANSPOSE), (0, i * N))
    atlas.save(os.path.join(out, 'atlas.png'))


if __name__ == '__main__':
    main()
