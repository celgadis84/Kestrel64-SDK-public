#!/usr/bin/env python3
# Demo 107 — bullet-pattern kit (docs/BULLETS.md): generates the 64 x 64 CI4 atlas (procedural, original;
# the PNG is committed, rerun to regenerate). 15 colours + transparent.
#   (0, 0)   ship 16 x 16          (16, 0) enemy 16 x 16
#   (0, 16)  player shot 6 x 10    (8, 16) small orb 8 x 8, 2 frames (8, 16) (16, 16)
#   (24, 16) pellet 6 x 6, 2 frames (24, 16) (30, 16)     (36, 16) big orb 12 x 12
#   (48, 16) laser streak 4 x 12
# Bullets are grey ramps: the batch palette (K64_SPR_COLOR) tints them per type.
#   make_assets.py [OUT.png]
import os
import sys

from PIL import Image, ImageDraw

T = (0, 0, 0, 0)
G = [(90, 90, 90, 255), (140, 140, 140, 255), (190, 190, 190, 255), (235, 235, 235, 255), (255, 255, 255, 255)]
NAVY, BLUE, CYAN = (30, 40, 90, 255), (60, 110, 220, 255), (90, 220, 240, 255)
RED, DRED, YEL = (200, 50, 60, 255), (110, 20, 40, 255), (255, 220, 80, 255)


def orb(d, x, y, r, core):
    # concentric grey rings, brightest in the middle
    c = r - 0.5
    steps = [(r, G[0]), (r - 1, G[1]), (r - 2, G[2]), (r - 3, G[3]), (core, G[4])]
    for rad, col in steps:
        if rad <= 0:
            continue
        d.ellipse([x + c - rad + 0.5, y + c - rad + 0.5, x + c + rad - 0.5, y + c + rad - 0.5], fill=col)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'atlas.png')
    im = Image.new('RGBA', (64, 64), T)
    d = ImageDraw.Draw(im)
    # ship, nose up
    d.polygon([(8, 0), (15, 13), (11, 11), (8, 15), (5, 11), (1, 13)], fill=BLUE, outline=NAVY)
    d.polygon([(8, 3), (11, 10), (8, 12), (5, 10)], fill=CYAN)
    d.rectangle([7, 7, 8, 9], fill=G[4])
    d.point((8, 14), fill=YEL)
    # enemy, nose down
    d.polygon([(1, 2), (8, 5), (15, 2), (13, 9), (8, 15), (3, 9)], fill=RED, outline=DRED)
    d.ellipse([5, 5, 10, 10], fill=YEL, outline=DRED)
    d.rectangle([7, 7, 8, 8], fill=DRED)
    # player shot
    d.ellipse([0, 16, 5, 25], fill=G[2])
    d.rectangle([2, 17, 3, 24], fill=G[4])
    # small orb, 2 frames (second one slightly smaller core)
    orb(d, 8, 16, 4, 1.5)
    orb(d, 16, 16, 4, 2.5)
    # pellet 6 x 6, 2 frames
    d.ellipse([24, 16, 29, 21], fill=G[2])
    d.ellipse([25, 17, 28, 20], fill=G[4])
    d.ellipse([30, 16, 35, 21], fill=G[3])
    d.rectangle([32, 18, 33, 19], fill=G[4])
    # big orb 12 x 12
    orb(d, 36, 16, 6, 3)
    # laser streak 4 x 12
    d.rectangle([48, 16, 51, 27], fill=G[1])
    d.rectangle([49, 16, 50, 27], fill=G[3])
    d.line([(49, 18), (49, 26)], fill=G[4])
    im.save(out)


if __name__ == '__main__':
    main()
