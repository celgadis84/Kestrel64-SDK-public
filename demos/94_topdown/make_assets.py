#!/usr/bin/env python3
# Demo 94 — "Ember Run": generates the shooter's single 64 x 64 CI4 atlas (original, procedural;
# no input files). 15 colours + transparent, so the CI4 bake loses nothing.
#   row 0  (y 0)   floor A, floor B, wall A, wall B                      16 x 16 each
#   row 1  (y 16)  player ship pointing N, NE, E, SE                      16 x 16 each
#   row 2  (y 32)  drone, heavy, pickup gem, mine orb                     16 x 16 each
#   row 3  (y 48)  player bullet (0), enemy bullet (8), puff (16), glow (24), spark 4 x 4 (32)
#
#   make_assets.py OUTDIR
import math
import os
import random
import sys

from PIL import Image, ImageDraw

random.seed(94)
T = (0, 0, 0, 0)
PAL = {
    'navy': (20, 24, 40, 255), 'floor0': (40, 56, 72, 255), 'floor1': (52, 72, 92, 255),
    'wall0': (90, 70, 110, 255), 'wall1': (140, 116, 160, 255), 'wall2': (190, 170, 210, 255),
    'white': (240, 240, 240, 255), 'cyan': (80, 220, 240, 255), 'blue': (50, 110, 220, 255),
    'red': (230, 60, 60, 255), 'orange': (250, 150, 40, 255), 'yellow': (255, 230, 80, 255),
    'green': (80, 200, 100, 255), 'grey': (150, 150, 160, 255), 'magenta': (220, 80, 200, 255),
}
C = PAL


def floor_tiles(im, d):
    d.rectangle([0, 0, 15, 15], fill=C['floor0'])
    for _ in range(10):
        x, y = random.randrange(14), random.randrange(14)
        d.point((x, y), fill=C['floor1'])
    d.rectangle([16, 0, 31, 15], fill=C['floor0'])
    d.rectangle([16, 0, 31, 0], fill=C['floor1'])
    d.rectangle([16, 0, 16, 15], fill=C['floor1'])
    d.rectangle([23, 7, 24, 8], fill=C['floor1'])


def wall_tiles(im, d):
    for ox, variant in ((32, 0), (48, 1)):
        d.rectangle([ox, 0, ox + 15, 15], fill=C['wall0'])
        d.rectangle([ox, 0, ox + 15, 2], fill=C['wall2'])
        d.rectangle([ox, 3, ox + 15, 4], fill=C['wall1'])
        d.rectangle([ox, 15, ox + 15, 15], fill=C['navy'])
        d.rectangle([ox + 15, 0, ox + 15, 15], fill=C['navy'])
        if variant == 0:
            for rx, ry in ((3, 8), (11, 8)):
                d.rectangle([ox + rx, ry, ox + rx + 1, ry + 1], fill=C['wall2'])
        else:
            for k in range(0, 16, 4):
                d.line([ox + k, 14, ox + k + 5, 6], fill=C['wall1'])


def ship(d, ox, oy, deg):
    a = math.radians(deg)

    def rot(px, py):
        return (ox + 8 + px * math.cos(a) - py * math.sin(a) + 0.0,
                oy + 8 + px * math.sin(a) + py * math.cos(a) + 0.0)
    pts = [rot(0, -7), rot(6, 6), rot(0, 3), rot(-6, 6)]
    d.polygon(pts, fill=C['blue'], outline=C['navy'])
    d.polygon([rot(0, -5), rot(3, 3), rot(0, 2), rot(-3, 3)], fill=C['cyan'])
    cx, cy = rot(0, -1)
    d.ellipse([cx - 1.5, cy - 1.5, cx + 1.5, cy + 1.5], fill=C['white'])
    fx, fy = rot(0, 5)
    d.point((int(fx), int(fy)), fill=C['yellow'])


def enemies(d):
    # drone: red diamond with an eye
    d.polygon([(8, 1), (15, 8), (8, 15), (1, 8)], fill=C['red'], outline=C['navy'])
    d.rectangle([5, 6, 10, 9], fill=C['yellow'])
    d.rectangle([7, 7, 8, 8], fill=C['navy'])
    # heavy: orange octagon with a gun
    ox = 16
    d.polygon([(ox + 4, 1), (ox + 11, 1), (ox + 15, 5), (ox + 15, 11), (ox + 11, 15), (ox + 4, 15),
               (ox + 1, 11), (ox + 1, 5)], fill=C['orange'], outline=C['navy'])
    d.ellipse([ox + 4, 4, ox + 11, 11], fill=C['grey'], outline=C['navy'])
    d.rectangle([ox + 7, 8, ox + 8, 15], fill=C['navy'])
    # pickup gem
    ox = 32
    d.polygon([(ox + 8, 2), (ox + 13, 8), (ox + 8, 14), (ox + 3, 8)], fill=C['green'], outline=C['navy'])
    d.polygon([(ox + 8, 4), (ox + 10, 8), (ox + 8, 8)], fill=C['white'])
    # mine orb
    ox = 48
    d.ellipse([ox + 2, 2, ox + 13, 13], fill=C['magenta'], outline=C['navy'])
    d.ellipse([ox + 5, 5, ox + 10, 10], fill=C['white'])
    for k in range(0, 16, 5):
        d.point((ox + k, 0), fill=C['magenta'])
        d.point((ox + k, 15), fill=C['magenta'])


def small(d):
    # player bullet 8 x 8 at (0, 48): vertical streak head
    d.ellipse([2, 50, 5, 55], fill=C['yellow'])
    d.rectangle([3, 51, 4, 54], fill=C['white'])
    # enemy bullet at (8, 48)
    d.ellipse([10, 50, 13, 53], fill=C['magenta'])
    d.rectangle([11, 51, 12, 52], fill=C['white'])
    # puff at (16, 48): soft disc
    d.ellipse([16, 48, 23, 55], fill=C['grey'])
    d.ellipse([18, 50, 21, 53], fill=C['white'])
    # glow at (24, 48)
    d.ellipse([24, 48, 31, 55], fill=C['white'])
    # spark 4 x 4 at (32, 48)
    d.rectangle([33, 49, 34, 50], fill=C['white'])


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    im = Image.new('RGBA', (64, 64), T)
    d = ImageDraw.Draw(im)
    floor_tiles(im, d)
    wall_tiles(im, d)
    for i, deg in enumerate((0, 45, 90, 135)):
        ship(d, i * 16, 16, deg)
    # enemies draw into row 2: shift the coordinate system by drawing on a sub-image
    sub = Image.new('RGBA', (64, 16), T)
    enemies(ImageDraw.Draw(sub))
    im.paste(sub, (0, 32))
    small(d)
    im.save(os.path.join(out, 'atlas.png'))


if __name__ == '__main__':
    main()
