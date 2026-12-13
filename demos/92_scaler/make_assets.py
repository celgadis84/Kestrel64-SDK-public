#!/usr/bin/env python3
# Demo 92 — "Dune Dash": generates the road racer's images (original, procedural; no input files):
#   scene.png   64 x 64   roadside atlas (CI4): tree 0,0 32x44 · sign 32,0 20x28 · pole 54,0 8x40
#                         rock 32,30 24x16 · bush 32,48 24x14 · shrub 0,44 24x20
#   cars.png    64 x 64   traffic atlas (CI4): four cars 32x16 (0,0 32,0 0,16 32,16),
#                         truck 0,32 32x32, bus 32,32 32x32
#   player.png  96 x 120  the player's car, rear view, three frames of 96 x 40 (CI8, TMEM-bands):
#                         straight, leaning left, hard left (right = mirrored)
#   far.png     512 x 96  distant mountains (CI8, sky transparent, wraps)
#   hills.png   512 x 48  near hills with trees (CI8, wraps)
#
#   make_assets.py OUTDIR
import math
import os
import random
import sys

from PIL import Image, ImageDraw

random.seed(92)
T = (0, 0, 0, 0)

BLACK = (20, 20, 28, 255)
WHITE = (240, 240, 240, 255)
GREY = (150, 150, 160, 255)
DGREY = (80, 80, 92, 255)
LGREEN = (90, 190, 70, 255)
MGREEN = (50, 140, 60, 255)
DGREEN = (28, 90, 50, 255)
BROWN = (120, 80, 44, 255)
DBROWN = (80, 52, 30, 255)
YELLOW = (250, 210, 50, 255)
RED = (220, 50, 40, 255)
ORANGE = (240, 140, 40, 255)


def scene():
    im = Image.new('RGBA', (64, 64), T)
    d = ImageDraw.Draw(im)
    # tree 32 x 44
    d.rectangle([14, 28, 17, 43], fill=BROWN)
    d.rectangle([14, 28, 15, 43], fill=DBROWN)
    d.ellipse([2, 14, 29, 36], fill=DGREEN)
    d.ellipse([4, 6, 27, 28], fill=MGREEN)
    d.ellipse([8, 0, 24, 18], fill=MGREEN)
    d.ellipse([9, 3, 19, 11], fill=LGREEN)
    d.ellipse([6, 12, 14, 20], fill=LGREEN)
    # sign 20 x 28 at 32,0: yellow diamond-ish panel on a post
    d.rectangle([41, 14, 42, 27], fill=GREY)
    d.rectangle([34, 0, 49, 15], fill=BLACK)
    d.rectangle([35, 1, 48, 14], fill=YELLOW)
    d.polygon([(37, 8), (43, 3), (43, 6), (46, 6), (46, 10), (43, 10), (43, 13)], fill=BLACK)
    # pole 8 x 40 at 54,0: a lamp post
    d.rectangle([57, 4, 58, 39], fill=DGREY)
    d.rectangle([54, 0, 61, 4], fill=GREY)
    d.rectangle([55, 4, 60, 5], fill=YELLOW)
    # rock 24 x 16 at 32,30
    d.polygon([(32, 45), (34, 36), (40, 31), (48, 32), (54, 38), (56, 45)], fill=GREY)
    d.polygon([(40, 31), (48, 32), (54, 38), (46, 36)], fill=WHITE)
    d.polygon([(32, 45), (34, 40), (40, 42), (44, 45)], fill=DGREY)
    # bush 24 x 14 at 32,48
    d.ellipse([32, 50, 55, 61], fill=DGREEN)
    d.ellipse([34, 48, 50, 58], fill=MGREEN)
    d.ellipse([38, 49, 46, 54], fill=LGREEN)
    for fx, fy in ((36, 56), (48, 55), (44, 52)):
        d.rectangle([fx, fy, fx + 1, fy + 1], fill=ORANGE)
    # shrub 24 x 20 at 0,44
    d.ellipse([0, 52, 23, 63], fill=DGREEN)
    d.ellipse([3, 46, 20, 60], fill=MGREEN)
    d.ellipse([6, 47, 15, 54], fill=LGREEN)
    d.rectangle([11, 44, 12, 50], fill=BROWN)
    return im


WINDOW = (40, 60, 110, 255)
LIGHT = (250, 70, 50, 255)
BODIES = [((210, 50, 45, 255), (150, 30, 30, 255)), ((50, 100, 210, 255), (30, 60, 140, 255)),
          ((240, 200, 50, 255), (170, 130, 30, 255)), ((60, 170, 90, 255), (35, 110, 60, 255))]


def small_car(d, ox, oy, body, shade):
    d.rectangle([ox + 3, oy + 0, ox + 28, oy + 4], fill=shade)         # roof
    d.rectangle([ox + 5, oy + 1, ox + 26, oy + 4], fill=WINDOW)        # rear window
    d.rectangle([ox + 1, oy + 5, ox + 30, oy + 12], fill=body)         # trunk / body
    d.rectangle([ox + 1, oy + 11, ox + 30, oy + 12], fill=shade)
    d.rectangle([ox + 2, oy + 6, ox + 6, oy + 8], fill=LIGHT)          # tail lights
    d.rectangle([ox + 25, oy + 6, ox + 29, oy + 8], fill=LIGHT)
    d.rectangle([ox + 11, oy + 9, ox + 20, oy + 10], fill=GREY)        # plate
    d.rectangle([ox + 2, oy + 13, ox + 7, oy + 15], fill=BLACK)        # wheels
    d.rectangle([ox + 24, oy + 13, ox + 29, oy + 15], fill=BLACK)


def box_truck(d, ox, oy, cab, stripe):
    d.rectangle([ox + 1, oy + 0, ox + 30, oy + 22], fill=WHITE)        # cargo box
    d.rectangle([ox + 1, oy + 0, ox + 30, oy + 1], fill=GREY)
    d.rectangle([ox + 1, oy + 9, ox + 30, oy + 12], fill=stripe)
    d.rectangle([ox + 15, oy + 2, ox + 16, oy + 21], fill=GREY)        # doors seam
    d.rectangle([ox + 2, oy + 18, ox + 6, oy + 20], fill=LIGHT)
    d.rectangle([ox + 25, oy + 18, ox + 29, oy + 20], fill=LIGHT)
    d.rectangle([ox + 3, oy + 23, ox + 9, oy + 31], fill=BLACK)
    d.rectangle([ox + 22, oy + 23, ox + 28, oy + 31], fill=BLACK)
    d.rectangle([ox + 1, oy + 23, ox + 30, oy + 26], fill=cab)


def cars():
    im = Image.new('RGBA', (64, 64), T)
    d = ImageDraw.Draw(im)
    for i, (body, shade) in enumerate(BODIES):
        small_car(d, (i % 2) * 32, (i // 2) * 16, body, shade)
    box_truck(d, 0, 32, BODIES[0][1], RED)
    box_truck(d, 32, 32, BODIES[1][1], YELLOW)
    return im


def player():
    """Three 96 x 40 frames. Rear view of a low sports car; the lean frames shear the body and
    show a strip of the side."""
    im = Image.new('RGBA', (96, 120), T)
    body = (235, 235, 240, 255)
    stripe = (30, 130, 220, 255)
    shade = (170, 175, 190, 255)
    glass = (35, 50, 90, 255)
    for f, (lean, side) in enumerate(((0, 0), (5, 6), (10, 12))):
        d = ImageDraw.Draw(im)
        oy = f * 40

        def sh(x, y):          # shear: upper rows lean towards the turn
            return x + int(lean * (40 - y) / 40.0)

        def poly(pts, col):
            d.polygon([(sh(x, y), oy + y) for x, y in pts], fill=col)

        # shadow under the car
        d.rectangle([4, oy + 36, 91, oy + 38], fill=(30, 30, 30, 255))
        # side strip (visible when leaning): right side of the car, drawn first
        if side:
            poly([(88, 14), (88 + side, 18), (88 + side, 33), (88, 33)], shade)
        # wheels
        for wx in (6, 76):
            poly([(wx, 20), (wx + 14, 20), (wx + 14, 37), (wx, 37)], BLACK)
            poly([(wx + 2, 22), (wx + 12, 22), (wx + 12, 24), (wx + 2, 24)], DGREY)
        # lower body and bumper
        poly([(6, 18), (90, 18), (92, 32), (4, 32)], body)
        poly([(4, 30), (92, 30), (92, 34), (4, 34)], shade)
        poly([(14, 33), (82, 33), (82, 36), (14, 36)], BLACK)          # diffuser
        # cabin
        poly([(22, 3), (74, 3), (84, 18), (12, 18)], body)
        poly([(26, 5), (70, 5), (78, 16), (18, 16)], glass)
        poly([(46, 5), (50, 5), (50, 16), (46, 16)], DGREY)
        # spoiler
        poly([(8, 8), (88, 8), (88, 11), (8, 11)], stripe)
        poly([(14, 11), (18, 11), (18, 18), (14, 18)], DGREY)
        poly([(78, 11), (82, 11), (82, 18), (78, 18)], DGREY)
        # stripe and tail lights
        poly([(44, 18), (52, 18), (52, 32), (44, 32)], stripe)
        poly([(8, 21), (30, 21), (30, 27), (8, 27)], LIGHT)
        poly([(66, 21), (88, 21), (88, 27), (66, 27)], LIGHT)
        poly([(34, 24), (62, 24), (62, 29), (34, 29)], GREY)           # plate
    return im


def periodic(x, w, terms):
    return sum(a * math.sin(2 * math.pi * (k * x / w) + p) for k, a, p in terms)


def far():
    w, h = 512, 96
    im = Image.new('RGBA', (w, h), T)
    px = im.load()
    back = [(k, random.uniform(5, 11) / k ** 0.5, random.uniform(0, 6.3)) for k in (1, 2, 3, 5, 8)]
    front = [(k, random.uniform(4, 9) / k ** 0.5, random.uniform(0, 6.3)) for k in (2, 3, 4, 7, 11)]
    for x in range(w):
        hb = 36 + periodic(x, w, back) * 1.5
        hf = 62 + periodic(x, w, front) * 1.2
        for y in range(h):
            if y >= hf:
                px[x, y] = (110, 140, 170, 255)
            elif y >= hb:
                snow = y < hb + 4 and (x * 5 + y * 3) % 4 != 0
                px[x, y] = (245, 245, 250, 255) if snow else (130, 150, 190, 255)
    return im


def hills():
    w, h = 512, 48
    im = Image.new('RGBA', (w, h), T)
    d = ImageDraw.Draw(im)
    terms = [(k, random.uniform(2, 6) / k ** 0.4, random.uniform(0, 6.3)) for k in (2, 3, 5, 9)]
    top = [int(18 + periodic(x, w, terms)) for x in range(w)]
    for x in range(w):
        for y in range(top[x], h):
            stripe = ((x + y * 2) // 5) % 2
            im.putpixel((x, y), (60 + stripe * 8, 150 - stripe * 12, 70, 255))
    for i in range(22):
        x = int(i * w / 22 + random.uniform(-8, 8)) % w
        y = top[x]
        r = random.randint(4, 7)
        for dx in (-w, 0, w):
            d.rectangle([x + dx - 1, y - 3, x + dx, y + 2], fill=(90, 62, 40, 255))
            d.ellipse([x + dx - r, y - 3 - 2 * r, x + dx + r, y - 3], fill=(30, 105, 60, 255))
            d.ellipse([x + dx - r + 2, y - 3 - 2 * r + 1, x + dx + r - 3, y - 6], fill=(60, 150, 80, 255))
    return im


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    for name, fn in (('scene', scene), ('cars', cars), ('player', player), ('far', far), ('hills', hills)):
        fn().save(os.path.join(out, name + '.png'))


if __name__ == '__main__':
    main()
