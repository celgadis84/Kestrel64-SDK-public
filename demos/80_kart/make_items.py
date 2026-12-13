#!/usr/bin/env python3
# Demo 80 — items sheet and the battle arena (all original, procedural; imported by make_assets.py).
#   items.png   128 x 32 CI4, sixteen 16 x 16 slots (8 per row):
#                0 rocket  1 shield  2 boost  3 oil  4 mine  5 magnet  6 item box  7 balloon   (HUD icons / box)
#                8 missile in flight  9 oil puddle  10 mine on the ground  11 shield ring  12-13 pop frames
#   arena       track4.png: a flat 1024 x 1024 arena (concrete floor, kerb wall, ramps = boost pads, dirt patches),
#               obstacles as scenery objects, a ring of spawn points as "waypoints".
import math
import os
import random

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage

import make_vehicles

SLOT = 16


def outline(im):
    a = np.asarray(im).copy()
    op = a[..., 3] > 0
    grow = ndimage.binary_dilation(op, structure=np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]]))
    edge = grow & ~op
    a[edge] = (20, 20, 28, 255)
    return Image.fromarray(a, 'RGBA')


def slot_rocket(d, up=True):
    d.rectangle((6, 4, 9, 11), fill=(236, 236, 244, 255))
    d.rectangle((8, 4, 9, 11), fill=(190, 196, 214, 255))
    d.polygon([(6, 4), (9, 4), (8, 0), (7, 0)], fill=(230, 50, 40, 255))
    d.polygon([(6, 8), (3, 13), (6, 12)], fill=(230, 50, 40, 255))
    d.polygon([(9, 8), (12, 13), (9, 12)], fill=(230, 50, 40, 255))
    d.rectangle((7, 12, 8, 14), fill=(255, 190, 40, 255))
    d.rectangle((7, 14, 8, 15), fill=(255, 120, 30, 255))
    d.rectangle((6, 6, 9, 6), fill=(60, 120, 230, 255))


def slot_shield(d):
    d.polygon([(2, 1), (13, 1), (13, 8), (8, 14), (7, 14), (2, 8)], fill=(60, 130, 235, 255))
    d.polygon([(8, 1), (13, 1), (13, 8), (8, 14)], fill=(40, 96, 200, 255))
    d.polygon([(4, 3), (11, 3), (11, 7), (8, 11), (7, 11), (4, 7)], fill=(170, 210, 255, 255))
    d.rectangle((7, 4, 8, 9), fill=(255, 255, 255, 255))


def slot_boost(d):
    d.polygon([(3, 8), (8, 1), (8, 5), (13, 5), (8, 15), (8, 10)], fill=(255, 210, 40, 255))
    d.polygon([(8, 1), (8, 5), (13, 5), (8, 15), (8, 10), (7, 8)], fill=(244, 150, 20, 255))
    d.line((4, 8, 8, 2), fill=(255, 250, 190, 255))


def slot_oil(d):
    d.ellipse((2, 7, 13, 14), fill=(40, 40, 52, 255))
    d.polygon([(8, 0), (11, 6), (4, 6)], fill=(40, 40, 52, 255))
    d.rectangle((5, 9, 7, 10), fill=(120, 120, 170, 255))
    d.rectangle((6, 4, 6, 5), fill=(120, 120, 170, 255))


def slot_mine(d):
    d.ellipse((3, 3, 12, 12), fill=(70, 74, 88, 255))
    for (x, y) in ((7, 0), (7, 13), (0, 7), (13, 7), (2, 2), (12, 2), (2, 12), (12, 12)):
        d.rectangle((x, y, x + 2, y + 2), fill=(70, 74, 88, 255))
    d.rectangle((5, 5, 7, 7), fill=(240, 70, 60, 255))
    d.rectangle((9, 9, 10, 10), fill=(150, 154, 170, 255))


def slot_magnet(d):
    d.rectangle((2, 1, 5, 9), fill=(230, 50, 44, 255))
    d.rectangle((10, 1, 13, 9), fill=(230, 50, 44, 255))
    d.rectangle((2, 1, 5, 3), fill=(244, 244, 250, 255))
    d.rectangle((10, 1, 13, 3), fill=(244, 244, 250, 255))
    d.rectangle((2, 9, 13, 13), fill=(150, 154, 170, 255))
    d.rectangle((6, 9, 9, 10), fill=(110, 114, 130, 255))
    d.rectangle((2, 10, 13, 10), fill=(190, 194, 208, 255))


QUESTION = ['.xxx.', 'x...x', '....x', '..xx.', '..x..', '.....', '..x..']


def slot_box(d):
    d.polygon([(8, 0), (15, 4), (8, 8), (1, 4)], fill=(255, 236, 120, 255))
    d.polygon([(1, 4), (8, 8), (8, 15), (1, 11)], fill=(244, 170, 30, 255))
    d.polygon([(15, 4), (8, 8), (8, 15), (15, 11)], fill=(204, 120, 20, 255))
    d.rectangle((7, 2, 8, 4), fill=(250, 250, 255, 255))
    d.rectangle((4, 7, 5, 9), fill=(250, 250, 255, 255))
    d.rectangle((10, 7, 11, 9), fill=(250, 250, 255, 255))
    d.line((8, 8, 8, 15), fill=(160, 90, 16, 255))


def slot_balloon(d):
    d.ellipse((3, 0, 12, 10), fill=(240, 60, 70, 255))
    d.ellipse((4, 1, 7, 4), fill=(255, 170, 180, 255))
    d.polygon([(7, 10), (9, 10), (8, 12)], fill=(200, 40, 50, 255))
    d.line((8, 12, 7, 15), fill=(230, 230, 240, 255))


def slot_puddle(d):
    d.ellipse((1, 4, 14, 12), fill=(40, 40, 52, 255))
    d.ellipse((4, 6, 9, 9), fill=(70, 70, 100, 255))
    d.rectangle((5, 7, 6, 7), fill=(130, 130, 180, 255))


def slot_ring(d):
    d.ellipse((0, 0, 15, 15), outline=(110, 230, 255, 255), width=2)
    for (x, y) in ((3, 3), (12, 3), (3, 12), (12, 12)):
        d.rectangle((x - 1, y - 1, x + 1, y + 1), fill=(240, 252, 255, 255))


def slot_pop(d, big):
    r = 5 if big else 3
    pts = []
    for i in range(16):
        a = i * math.pi / 8
        rr = r + 3 if i & 1 == 0 else r
        pts.append((8 + math.cos(a) * rr, 8 + math.sin(a) * rr))
    d.polygon(pts, fill=(255, 220, 60, 255))
    d.ellipse((6, 6, 10, 10), fill=(255, 255, 230, 255))


def make_items(out):
    sheet = Image.new('RGBA', (128, 32), (0, 0, 0, 0))
    fns = [slot_rocket, slot_shield, slot_boost, slot_oil, slot_mine, slot_magnet, slot_box, slot_balloon,
           slot_rocket, slot_puddle, slot_mine, slot_ring, lambda d: slot_pop(d, False), lambda d: slot_pop(d, True)]
    for i, fn in enumerate(fns):
        tile = Image.new('RGBA', (SLOT, SLOT), (0, 0, 0, 0))
        fn(ImageDraw.Draw(tile))
        if i not in (9, 11, 12, 13):
            tile = outline(tile)
        sheet.paste(tile, ((i % 8) * SLOT, (i // 8) * SLOT), tile)
    sheet, n = make_vehicles.limit_colours(sheet, 15)
    sheet.save(os.path.join(out, 'items.png'))
    return n


# ---------------------------------------------------------------------- arena
def make_arena(out, pal_slots):
    """Returns the same tuple as make_course: wp, total, s8, objs, pads, hw."""
    N = 1024
    (G_A, G_B, ASP, K_R, K_W, DIRT, LINE_W, LINE_B, SAND, PAL_BOOST, build_pal, noise_tile, THEME_A) = pal_slots
    pal = build_pal(THEME_A)
    yy, xx = np.mgrid[0:N, 0:N]
    tx, ty = xx & 31, yy & 31
    img = np.zeros((N, N), dtype=np.uint8)
    surf = np.full((N, N), 3, dtype=np.uint8)           # S_GRASS
    gn = noise_tile(11, 8)[ty, tx]
    chk = ((xx >> 4) + (yy >> 4)) & 1
    img[:] = np.where(chk == 0, G_A, G_B) + gn
    # the arena floor: a rounded square of concrete with a kerb wall around it
    x0, x1 = 64, 960
    box = np.maximum.reduce([x0 - xx, xx - x1, x0 - yy, yy - x1])   # < 0 inside the square
    floor = box < 0
    tile = noise_tile(12, 8)[ty, tx]
    img[floor] = (ASP + np.minimum(tile // 2 + (((xx >> 5) + (yy >> 5)) & 1) * 3, 7))[floor]
    surf[floor] = 0                                     # S_ROAD
    ring = floor & (np.abs(np.hypot(xx - 512, yy - 512) - 250) < 2.5)
    img[ring] = LINE_W
    for a in (0, 1):
        lane = floor & (np.abs((xx if a else yy) - 512) < 2) & (np.hypot(xx - 512, yy - 512) > 40)
        img[lane] = LINE_W
    kstripe = ((xx + yy) >> 4) & 1
    kn = noise_tile(13, 4)[ty, tx]
    km = (box >= -12) & (box < 8)
    img[km] = (np.where(kstripe == 0, K_R, K_W) + kn)[km]
    surf[km] = 1                                        # S_KERB
    # dirt patches (slow) and ramps (boost pads)
    rnd = random.Random(404)
    dn = noise_tile(14, 8)[ty, tx]
    patches = [(300, 300), (724, 300), (300, 724), (724, 724)]
    for (px, py) in patches:
        m = floor & (np.hypot(xx - px, yy - py) < 46)
        img[m] = (DIRT + dn)[m]
        surf[m] = 2                                     # S_DIRT
    pads = []
    pad_pos = [(512, 150, 0), (512, 874, 0), (150, 512, 1), (874, 512, 1), (400, 400, 0), (624, 624, 0),
               (400, 624, 1), (624, 400, 1)]
    for (px, py, hz) in pad_pos:
        w, h = (14, 34) if hz == 0 else (34, 14)
        m = floor & (np.abs(xx - px) < w) & (np.abs(yy - py) < h)
        v = PAL_BOOST + (((xx + yy) >> 2) & 7)
        img[m] = v[m]
        surf[m] = 5                                     # S_BOOST
        pads.append(px)
    from PIL import Image as _I
    im = _I.fromarray(img, 'P')
    im.putpalette([c for rgb in pal for c in rgb])
    im.save(os.path.join(out, 'track4.png'))
    im.convert('RGB').resize((256, 256), _I.NEAREST).save(os.path.join(out, 'track4_preview.png'))
    s8 = surf[4::8, 4::8]
    # obstacles: tyre walls, cone lines, trees outside
    objs = []
    for (cx0, cy0) in [(300, 512), (724, 512), (512, 300), (512, 724), (190, 190), (834, 190), (190, 834), (834, 834),
                       (420, 200), (604, 824), (200, 604), (824, 420)]:
        for k in range(3):
            ang = rnd.random() * 6.28
            objs.append((int(cx0 + math.cos(ang) * 12 * k), int(cy0 + math.sin(ang) * 12 * k), 3))
    for i in range(18):
        a = i * 2 * math.pi / 18
        objs.append((int(512 + math.cos(a) * 140), int(512 + math.sin(a) * 140), 2))
    for (fx, fy) in ((90, 90), (934, 90), (90, 934), (934, 934)):
        objs.append((fx, fy, 4))
    for i in range(56):
        side = i % 4
        t = 30 + (i // 4) * 62 + rnd.randrange(0, 20)
        o = rnd.randrange(8, 44)
        pos = [(t, o), (t, 1023 - o), (o, t), (1023 - o, t)][side]
        objs.append((min(1000, pos[0]), min(1000, pos[1]), 0 if rnd.random() < 0.7 else 1))
    wp = []
    for i in range(16):
        a = i * 2 * math.pi / 16
        wp.append(np.array([512 + math.cos(a) * 330, 512 + math.sin(a) * 330]))
    return np.array(wp), 2 * math.pi * 330, s8, objs, pads, np.zeros(16)
