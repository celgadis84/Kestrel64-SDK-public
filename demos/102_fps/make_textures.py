# Generates the demo 102 textures (deterministic, own procedural art, committed):
#   assets/crate.png   32x32  wooden crate: planks, frame and a diagonal brace
#   assets/metal.png   32x32  corrugated sheet metal, light grey (tinted by the vertex colour)
#   assets/fence.png   32x32  chain-link fence, cut out on alpha 0
#   assets/hazard.png  32x8   yellow / black hazard stripes
# Regenerate with `python make_textures.py` (PIL only).
import os
import random

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'assets')
os.makedirs(OUT, exist_ok=True)
random.seed(102)


def clamp(v):
    return max(0, min(255, int(v)))


def crate():
    im = Image.new('RGBA', (32, 32))
    px = im.load()
    for y in range(32):
        for x in range(32):
            plank = y // 8
            grain = 10 * ((x * 7 + plank * 13 + (y % 8) * 3) % 5 == 0) + random.randint(-6, 6)
            r, g, b = 150 + grain - plank * 6, 108 + grain - plank * 5, 62 + grain // 2
            if y % 8 == 0:
                r, g, b = r * 0.55, g * 0.55, b * 0.55            # gaps between planks
            frame = x < 3 or x > 28 or y < 3 or y > 28
            brace = abs(x - y) < 3
            if frame or brace:
                r, g, b = 128 + grain, 90 + grain, 50 + grain // 2
                if frame and (x in (3, 28) or y in (3, 28)) or brace and abs(x - y) == 2:
                    r, g, b = r * 0.6, g * 0.6, b * 0.6
            if (x, y) in ((1, 1), (30, 1), (1, 30), (30, 30), (15, 1), (15, 30)):
                r, g, b = 70, 70, 74                                # nails
            px[x, y] = (clamp(r), clamp(g), clamp(b), 255)
    im.save(os.path.join(OUT, 'crate.png'))


def metal():
    im = Image.new('RGBA', (32, 32))
    px = im.load()
    for y in range(32):
        for x in range(32):
            ridge = (x % 8)
            v = (200, 214, 226, 220, 196, 168, 150, 172)[ridge] + random.randint(-5, 5)
            if y in (0, 31):
                v -= 30                                             # sheet seam
            if random.random() < 0.02:
                v -= 40                                             # rust / dirt specks
            px[x, y] = (clamp(v), clamp(v - 2), clamp(v - 6), 255)
    im.save(os.path.join(OUT, 'metal.png'))


def fence():
    im = Image.new('RGBA', (32, 32), (0, 0, 0, 0))
    px = im.load()
    for y in range(32):
        for x in range(32):
            if (x + y) % 16 in (0, 1) or (x - y) % 16 in (0, 1):
                v = 190 if (x + y) % 16 == 0 or (x - y) % 16 == 0 else 140
                px[x, y] = (v, v + 4, v + 8, 255)
    im.save(os.path.join(OUT, 'fence.png'))


def hazard():
    im = Image.new('RGBA', (32, 8))
    px = im.load()
    for y in range(8):
        for x in range(32):
            px[x, y] = (236, 188, 30, 255) if ((x + y) // 8) % 2 == 0 else (28, 28, 30, 255)
    im.save(os.path.join(OUT, 'hazard.png'))


crate()
metal()
fence()
hazard()
print('textures written to', OUT)
