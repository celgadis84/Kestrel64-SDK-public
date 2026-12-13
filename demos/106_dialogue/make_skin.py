# Demo 106 — procedural art for the dialogue box: assets/skin.png (the box skin atlas, 64x32) and
# assets/portraits.png (two 32x32 portraits). Original, drawn with code; run it to regenerate.
#
#   skin atlas (texels):  panel (0,0,40,32) corner 8 | tab (40,0,24,16) corner 6
#                         arrow (40,16,8,8) | cursor (48,16,8,8)
#   usage: make_skin.py [out_dir]   (default: assets/ next to this script)
import math
import os
import sys

from PIL import Image, ImageDraw

OUTLINE = (12, 14, 30, 255)
GOLD = (226, 184, 92, 255)
INNER = (52, 70, 140, 255)


def frame(img, ox, oy, w, h, r, fill_a, fill_b, check):
    """Rounded frame over the region (ox, oy, w, h): outline, gold line, inner line, fill.
    The fill alternates fill_a / fill_b in 4-texel diagonal checks (period 8) when `check`, so the
    parts that get tiled at 1:1 repeat without a seam; otherwise it is flat."""
    px = img.load()
    for y in range(h):
        for x in range(w):
            # distance to the border; in the corners it is measured from the corner circle
            cx = r - 0.5 if x < r else (w - r - 0.5 if x >= w - r else None)
            cy = r - 0.5 if y < r else (h - r - 0.5 if y >= h - r else None)
            if cx is not None and cy is not None:
                d = r - 0.5 - math.hypot(x - cx, y - cy)
            else:
                d = min(x, y, w - 1 - x, h - 1 - y)
            if d < -0.5:
                continue
            if d < 0.5:
                c = OUTLINE
            elif d < 1.5:
                c = GOLD
            elif d < 2.5:
                c = INNER
            else:
                c = fill_b if check and ((x + y) // 4) % 2 else fill_a
            px[ox + x, oy + y] = c


def arrow_down(img, ox, oy):
    d = ImageDraw.Draw(img)
    d.polygon([(ox + 0, oy + 1), (ox + 7, oy + 1), (ox + 3.5, oy + 7)], fill=OUTLINE)
    d.polygon([(ox + 1, oy + 1), (ox + 6, oy + 1), (ox + 3.5, oy + 5)], fill=GOLD)


def cursor_right(img, ox, oy):
    d = ImageDraw.Draw(img)
    d.polygon([(ox + 0, oy + 0), (ox + 7, oy + 3.5), (ox + 0, oy + 7)], fill=OUTLINE)
    d.polygon([(ox + 1, oy + 2), (ox + 4, oy + 3.5), (ox + 1, oy + 5)], fill=GOLD)


def make_skin():
    img = Image.new('RGBA', (64, 32), (0, 0, 0, 0))
    frame(img, 0, 0, 40, 32, 7, (24, 34, 82, 255), (30, 42, 98, 255), True)
    frame(img, 40, 0, 24, 16, 5, (40, 56, 120, 255), None, False)
    arrow_down(img, 40, 16)
    cursor_right(img, 48, 16)
    return img


def face(img, ox, hair, skin, cap, eye):
    d = ImageDraw.Draw(img)
    d.rectangle([ox, 0, ox + 31, 31], fill=OUTLINE)
    d.rectangle([ox + 1, 1, ox + 30, 30], fill=GOLD)
    d.rectangle([ox + 2, 2, ox + 29, 29], fill=(34, 60, 74, 255))          # backdrop
    d.ellipse([ox + 6, 22, ox + 25, 40], fill=cap)                          # shoulders
    d.rectangle([ox + 13, 18, ox + 18, 24], fill=skin)                      # neck
    d.ellipse([ox + 8, 6, ox + 23, 22], fill=skin)                          # head
    if hair:
        d.pieslice([ox + 6, 3, ox + 25, 22], 180, 360, fill=hair)           # hair on top
        d.rectangle([ox + 6, 11, ox + 8, 20], fill=hair)
        d.rectangle([ox + 23, 11, ox + 25, 20], fill=hair)
    d.rectangle([ox + 12, 13, ox + 13, 14], fill=eye)                       # eyes
    d.rectangle([ox + 18, 13, ox + 19, 14], fill=eye)
    d.line([(ox + 13, 18), (ox + 18, 18)], fill=(150, 70, 60, 255))         # mouth


def make_portraits():
    img = Image.new('RGBA', (64, 32), (0, 0, 0, 0))
    face(img, 0, (150, 52, 40, 255), (240, 196, 160, 255), (176, 60, 70, 255), (20, 20, 30, 255))
    face(img, 32, None, (214, 160, 120, 255), (60, 120, 80, 255), (20, 20, 30, 255))
    d = ImageDraw.Draw(img)
    d.pieslice([32 + 7, 3, 32 + 24, 18], 180, 360, fill=(70, 90, 170, 255))   # cap on the second face
    d.rectangle([32 + 6, 10, 32 + 25, 11], fill=(50, 66, 130, 255))
    return img


if __name__ == '__main__':
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'assets')
    os.makedirs(out, exist_ok=True)
    make_skin().save(os.path.join(out, 'skin.png'))
    make_portraits().save(os.path.join(out, 'portraits.png'))
    print('make_skin: wrote skin.png, portraits.png in', out)
