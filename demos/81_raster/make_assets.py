#!/usr/bin/env python3
# Demo 81 — generates the raster-effects showcase's images (original, procedural; no input files):
#   far.png     512 x 96   far mountains, sky transparent (wraps horizontally)
#   hills.png   512 x 64   near hills with trees, top transparent (wraps)
#   floor.png   512 x 64   arena floor: planks and stone bands (wraps)
#   city.png    512 x 96   night skyline with lit windows, sky transparent (wraps)
#   banner.png  256 x 128  a flag (rows 8-119; transparent margins): column scroll waves it
#   title.png   512 x 32   "RASTER EFFECTS" in big pixel letters, transparent around (wraps)
#   hero.png    32 x 32    a little robot (sprite: flash silhouettes, shadows)
#
#   make_assets.py OUTDIR
import math
import os
import random
import sys

from PIL import Image, ImageDraw

random.seed(81)
T = (0, 0, 0, 0)


def periodic(x, w, terms):
    """Sum of sines with whole periods over w: wraps seamlessly."""
    return sum(a * math.sin(2 * math.pi * (k * x / w) + p) for k, a, p in terms)


def far():
    w, h = 512, 96
    im = Image.new('RGBA', (w, h), T)
    px = im.load()
    back = [(k, random.uniform(4, 10) / k ** 0.5, random.uniform(0, 6.3)) for k in (1, 2, 3, 5, 8)]
    front = [(k, random.uniform(5, 12) / k ** 0.5, random.uniform(0, 6.3)) for k in (2, 3, 4, 7, 11)]
    for x in range(w):
        hb = 34 + periodic(x, w, back) * 1.6
        hf = 58 + periodic(x, w, front) * 1.5
        for y in range(h):
            if y >= hf:
                shade = min(1.0, (y - hf) / 40)
                c = (int(70 - 30 * shade), int(52 - 22 * shade), int(110 - 30 * shade), 255)
            elif y >= hb:
                snow = y < hb + 5 and (x * 7 + y * 3) % 5 != 0
                c = (220, 210, 235, 255) if snow else (120, 92, 150, 255)
            else:
                continue
            px[x, y] = c
    return im


def hills():
    w, h = 512, 64
    im = Image.new('RGBA', (w, h), T)
    d = ImageDraw.Draw(im)
    terms = [(k, random.uniform(3, 8) / k ** 0.4, random.uniform(0, 6.3)) for k in (2, 3, 5, 9)]
    top = [int(26 + periodic(x, w, terms)) for x in range(w)]
    for x in range(w):
        for y in range(top[x], h):
            g = 120 - (y - top[x]) * 2
            stripe = ((x + y * 2) // 6) % 2
            im.putpixel((x, y), (40 + stripe * 8, max(50, g), 50, 255))
    for i in range(18):                       # round trees on the ridge (wrapping)
        x = int(i * w / 18 + random.uniform(-6, 6)) % w
        y = top[x]
        r = random.randint(6, 9)
        for dx in (-w, 0, w):
            d.rectangle([x + dx - 1, y - 4, x + dx + 1, y + 2], fill=(90, 60, 40, 255))
            d.ellipse([x + dx - r, y - 4 - 2 * r, x + dx + r, y - 4], fill=(30, 110, 60, 255))
            d.ellipse([x + dx - r + 3, y - 4 - 2 * r + 2, x + dx + r - 5, y - 8], fill=(60, 150, 80, 255))
    return im


def floor():
    w, h = 512, 64
    im = Image.new('RGBA', (w, h), (0, 0, 0, 255))
    px = im.load()
    for y in range(h):
        band = (y * y) // 160                 # bands thicker towards the viewer
        for x in range(w):
            plank = (x // 32) % 2
            seam = x % 32 == 0
            base = 150 + 30 * plank - (band % 2) * 25
            if seam:
                base = 70
            grain = int(8 * math.sin(x * 0.7 + y * 0.3 + plank * 3))
            px[x, y] = (min(255, base + grain), int((base + grain) * 0.7), int((base + grain) * 0.45), 255)
    return im


def city():
    w, h = 512, 96
    im = Image.new('RGBA', (w, h), T)
    d = ImageDraw.Draw(im)
    x = 0
    while x < w:
        bw = random.choice((24, 32, 40, 48))
        bw = min(bw, w - x)
        top = random.randint(20, 70)
        d.rectangle([x, top, x + bw - 2, h - 1], fill=(28, 26, 52, 255))
        for wy in range(top + 4, h - 4, 7):
            for wx in range(x + 3, x + bw - 5, 6):
                if random.random() < 0.45:
                    d.rectangle([wx, wy, wx + 2, wy + 3], fill=random.choice(((250, 220, 120, 255), (200, 230, 255, 255), (255, 170, 90, 255))))
        x += bw
    return im


def banner():
    w, h, m = 256, 128, 8                     # flag rows m .. h - m - 1, transparent margins
    im = Image.new('RGBA', (w, h), T)
    fl = Image.new('RGBA', (w, h - 2 * m), (200, 40, 60, 255))
    d = ImageDraw.Draw(fl)
    fh = h - 2 * m
    for i in range(0, fh, 16):
        d.rectangle([0, i, w - 1, i + 7], fill=(240, 220, 90, 255))
    d.ellipse([88, 16, 168, 96], fill=(30, 60, 150, 255))
    d.ellipse([96, 24, 160, 88], fill=(250, 250, 250, 255))
    # emblem: a bird-ish chevron (original)
    d.polygon([(104, 70), (128, 36), (152, 70), (128, 58)], fill=(30, 60, 150, 255))
    d.rectangle([0, 0, 5, fh - 1], fill=(90, 70, 50, 255))
    im.paste(fl, (0, m))
    return im


FONT = {   # 5 x 7 capitals, own design
    'R': ['1111 ', '1   1', '1   1', '1111 ', '1 1  ', '1  1 ', '1   1'],
    'A': [' 111 ', '1   1', '1   1', '11111', '1   1', '1   1', '1   1'],
    'S': [' 1111', '1    ', '1    ', ' 111 ', '    1', '    1', '1111 '],
    'T': ['11111', '  1  ', '  1  ', '  1  ', '  1  ', '  1  ', '  1  '],
    'E': ['11111', '1    ', '1    ', '1111 ', '1    ', '1    ', '11111'],
    'F': ['11111', '1    ', '1    ', '1111 ', '1    ', '1    ', '1    '],
    'C': [' 1111', '1    ', '1    ', '1    ', '1    ', '1    ', ' 1111'],
    ' ': ['     '] * 7,
}


def title():
    w, h, s = 512, 32, 3
    im = Image.new('RGBA', (w, h), T)
    d = ImageDraw.Draw(im)
    text = 'RASTER EFFECTS'
    tw = len(text) * 6 * s
    x0 = (w - tw) // 2
    for i, ch in enumerate(text):
        for r, row in enumerate(FONT[ch]):
            for c, bit in enumerate(row):
                if bit == '1':
                    x, y = x0 + (i * 6 + c) * s, 2 + r * s
                    d.rectangle([x + 1, y + 1, x + s, y + s], fill=(40, 20, 60, 255))     # drop shadow
                    top = (255, 240 - r * 18, 120 + r * 12, 255)
                    d.rectangle([x, y, x + s - 1, y + s - 1], fill=top)
    return im


def hero():
    im = Image.new('RGBA', (32, 32), T)
    d = ImageDraw.Draw(im)
    d.rectangle([9, 4, 22, 15], fill=(90, 170, 230, 255))        # head
    d.rectangle([12, 8, 14, 10], fill=(255, 255, 255, 255))
    d.rectangle([18, 8, 20, 10], fill=(255, 255, 255, 255))
    d.rectangle([15, 0, 16, 3], fill=(240, 80, 80, 255))         # antenna
    d.rectangle([7, 16, 24, 25], fill=(60, 120, 200, 255))       # body
    d.rectangle([11, 18, 20, 22], fill=(250, 200, 60, 255))
    d.rectangle([3, 17, 6, 23], fill=(90, 170, 230, 255))        # arms
    d.rectangle([25, 17, 28, 23], fill=(90, 170, 230, 255))
    d.rectangle([9, 26, 13, 31], fill=(40, 70, 130, 255))        # legs
    d.rectangle([18, 26, 22, 31], fill=(40, 70, 130, 255))
    return im


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    for name, fn in (('far', far), ('hills', hills), ('floor', floor), ('city', city), ('banner', banner),
                     ('title', title), ('hero', hero)):
        fn().save(os.path.join(out, name + '.png'))


if __name__ == '__main__':
    main()
