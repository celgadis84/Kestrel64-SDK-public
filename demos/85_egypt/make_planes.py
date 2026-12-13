#!/usr/bin/env python3
# Demo 85 - floor and ceiling of the map as k64/plane.h images (original, procedural, PIL only).
#
#   make_planes.py MAIN_C OUTDIR  ->  OUTDIR/floor.png, OUTDIR/ceil.png (32 x 32 px per map cell)
#
# The map is read from main.c's `rows` table, so the art follows the level: sand in the open
# courtyard, a lapis / gold mosaic with a sun disk in the arena, sandstone flags in the halls,
# dark slabs in the tomb rooms; painted night-blue ceilings with gold stars over the halls and
# tombs, cedar beams over the passages. Few variants per kind (k64plane.py stores equal tiles once).
import os
import random
import re
import sys

from PIL import Image, ImageDraw

random.seed(8585)
S = 32


def read_rows(path):
    src = open(path, encoding='utf-8').read()
    body = src[src.index('rows[MH][MW + 1]'):]
    body = body[:body.index('};')]
    return re.findall(r'"([^"]+)"', body)


def jit(c, k):
    return tuple(max(0, min(255, v + random.randint(-k, k))) for v in c)


def noise_fill(d, x0, y0, w, h, base, k, step=1):
    for y in range(y0, y0 + h, step):
        for x in range(x0, x0 + w, step):
            d.rectangle((x, y, x + step - 1, y + step - 1), fill=jit(base, k))


# ---- floor tiles (32 x 32) -------------------------------------------------------------------
def sand_tile():
    im = Image.new('RGB', (S, S))
    d = ImageDraw.Draw(im)
    noise_fill(d, 0, 0, S, S, (206, 166, 104), 10, 2)
    for _ in range(4):
        x, y = random.randrange(S - 2), random.randrange(S - 2)
        d.rectangle((x, y, x + 1, y), fill=(150, 116, 74))
    for _ in range(2):                     # ripples
        y = random.randrange(4, S - 4)
        d.line((random.randrange(8), y, random.randrange(20, S), y + random.choice((-1, 1))),
               fill=(226, 190, 128))
    return im


def flags_tile(base, mortar, k=8):
    im = Image.new('RGB', (S, S), mortar)
    d = ImageDraw.Draw(im)
    for by in (0, 16):
        off = 8 if by else 0
        for bx in (-16, 0, 16):
            x0 = bx + off
            c = jit(base, 14)
            noise_fill(d, max(0, x0 + 1), by + 1, min(S, x0 + 16) - max(0, x0 + 1) - 1, 14, c, k, 2)
            if 0 <= x0 + 1 < S:
                d.line((x0 + 1, by + 1, min(S - 1, x0 + 14), by + 1), fill=jit(base, 4))
    return im


def mosaic_tile(cx, cy):
    """Arena: lapis / gold diamonds, a sun disk at the centre (cells 14..17)."""
    im = Image.new('RGB', (S, S), (196, 160, 92))
    d = ImageDraw.Draw(im)
    gold, lapis, red = (226, 184, 70), (36, 60, 150), (150, 52, 36)
    d.polygon([(16, 2), (30, 16), (16, 30), (2, 16)], fill=lapis if (cx + cy) & 1 else red)
    d.polygon([(16, 8), (24, 16), (16, 24), (8, 16)], fill=gold)
    d.rectangle((0, 0, S - 1, S - 1), outline=(120, 92, 52))
    # sun disk centred on the arena middle (map point 16, 16)
    for py in range(S):
        for px in range(S):
            mx, my = cx + (px + 0.5) / S - 16.0, cy + (py + 0.5) / S - 16.0
            r = (mx * mx + my * my) ** 0.5
            if r < 1.7:
                im.putpixel((px, py), (240, 196, 64) if r < 1.3 else (180, 60, 30))
    return im


# ---- ceiling tiles -----------------------------------------------------------------------------
def stars_tile():
    im = Image.new('RGB', (S, S))
    d = ImageDraw.Draw(im)
    noise_fill(d, 0, 0, S, S, (24, 34, 92), 6, 2)
    for _ in range(3):
        x, y = random.randrange(3, S - 3), random.randrange(3, S - 3)
        g = (232, 196, 80)
        d.line((x - 2, y, x + 2, y), fill=g)
        d.line((x, y - 2, x, y + 2), fill=g)
        d.point((x - 1, y - 1), fill=g)
        d.point((x + 1, y + 1), fill=g)
    return im


def beams_tile():
    im = Image.new('RGB', (S, S), (70, 50, 34))
    d = ImageDraw.Draw(im)
    for bx in (0, 16):
        noise_fill(d, bx + 1, 0, 12, S, (128, 88, 52), 8, 2)
        d.line((bx + 1, 0, bx + 1, S - 1), fill=(156, 112, 70))
        d.line((bx + 12, 0, bx + 12, S - 1), fill=(84, 58, 36))
    return im


def slab_tile():
    return flags_tile((112, 92, 70), (60, 46, 34), 6)


def main():
    rows = read_rows(sys.argv[1])
    out = sys.argv[2]
    os.makedirs(out, exist_ok=True)
    h, w = len(rows), len(rows[0])
    sand = [sand_tile() for _ in range(6)]
    flags = [flags_tile((196, 160, 106), (120, 92, 58)) for _ in range(6)]
    tomb = [flags_tile((132, 110, 84), (70, 54, 38), 6) for _ in range(4)]
    stars = [stars_tile() for _ in range(6)]
    beams = [beams_tile() for _ in range(2)]
    slabs = [slab_tile() for _ in range(3)]
    floor = Image.new('RGB', (w * S, h * S))
    ceil = Image.new('RGB', (w * S, h * S))
    for y in range(h):
        for x in range(w):
            hsh = (x * 7 + y * 13 + (x * y) % 5)
            court = y >= 27
            arena = 10 <= x <= 21 and 10 <= y <= 21
            hall = y <= 6
            tombr = x <= 8 and 8 <= y <= 21 or x >= 23 and 8 <= y <= 21
            if court:
                f = sand[hsh % len(sand)]
            elif arena:
                f = mosaic_tile(x, y)
            elif tombr:
                f = tomb[hsh % len(tomb)]
            else:
                f = flags[hsh % len(flags)]
            if hall or tombr or arena or court:
                c = stars[hsh % len(stars)]
            elif x in (3, 4, 5) or y in (7, 26):
                c = beams[hsh % len(beams)]
            else:
                c = slabs[hsh % len(slabs)]
            floor.paste(f, (x * S, y * S))
            ceil.paste(c, (x * S, y * S))
    floor.save(os.path.join(out, 'floor.png'))
    ceil.save(os.path.join(out, 'ceil.png'))


if __name__ == '__main__':
    main()
