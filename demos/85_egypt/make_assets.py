#!/usr/bin/env python3
# Demo 85 - ancient-Egypt raycaster: ALL art, original and procedural (PIL only, no input files,
# no system fonts). Deterministic (random.seed).
#
#   make_assets.py OUTDIR  ->  OUTDIR/atlas.png, OUTDIR/atlas.h (+ OUTDIR/preview.png for review)
#
# Atlas: every image is drawn upright (64 px tall, W wide), TRANSPOSED (W rows of 64 px) and stacked
# in order into one 64 px wide atlas. Walls first (8 x 64 rows), then the billboards/overlays/HUD.
import math
import os
import random
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

random.seed(85)
N = 64
T = (0, 0, 0, 0)


def C(r, g, b):
    return (r, g, b, 255)


# ---- limited palette -------------------------------------------------------------------------
SAND = C(214, 174, 112)
SAND_L = C(236, 204, 140)
SAND_D = C(176, 136, 84)
MORT = C(128, 96, 60)
LAPIS = C(34, 56, 150)
LAPIS_L = C(76, 110, 210)
TURQ = C(40, 184, 172)
TURQ_D = C(24, 124, 124)
GOLD = C(236, 190, 50)
GOLD_D = C(170, 120, 24)
GOLD_L = C(255, 230, 120)
RED = C(190, 60, 40)
RED_D = C(130, 36, 28)
BLACK = C(30, 28, 36)
BLACK_L = C(70, 68, 90)
OUTL = C(16, 10, 12)
LINEN = C(236, 228, 204)
LINEN_S = C(206, 194, 164)
LINEN_D = C(160, 148, 120)
GREEN = C(56, 142, 64)
GREEN_D = C(30, 92, 46)
GREEN_L = C(110, 190, 90)
BROWN = C(130, 84, 46)
BROWN_L = C(170, 116, 66)
BROWN_D = C(80, 50, 28)
SKIN = C(120, 76, 48)
SKIN_L = C(150, 98, 62)
SKIN_D = C(88, 54, 34)
PHSKIN = C(200, 138, 88)
STEEL = C(206, 214, 230)
STEEL_D = C(130, 140, 170)
BRONZE = C(176, 112, 52)
BRONZE_L = C(214, 150, 74)
BRONZE_D = C(110, 66, 30)
ORANGE = C(240, 130, 30)
YELLOW = C(255, 220, 70)
WHITE = C(250, 250, 250)
BLUEW = C(190, 220, 255)
BLUE_M = C(80, 130, 255)
BLUE_D = C(30, 50, 190)


def canvas(w=N):
    im = Image.new('RGBA', (w, N), T)
    return im, ImageDraw.Draw(im)


# ---- helpers ---------------------------------------------------------------------------------
def nz(c, k=4):
    return tuple(max(0, min(255, v + random.randint(-k, k))) for v in c[:3]) + (255,)


def shade(c, f):
    return tuple(max(0, min(255, int(v * f))) for v in c[:3]) + (255,)


def outline(im, col=OUTL):
    """Dilate alpha 1 px and put a dark outline under the image."""
    a = im.getchannel('A').point(lambda v: 255 if v > 0 else 0)
    dil = a.filter(ImageFilter.MaxFilter(3))
    out = Image.new('RGBA', im.size, T)
    out.paste(Image.new('RGBA', im.size, col), (0, 0), dil)
    out.alpha_composite(im)
    return out


def tint(im, col, k):
    px = im.load()
    for y in range(im.size[1]):
        for x in range(im.size[0]):
            p = px[x, y]
            if p[3]:
                px[x, y] = tuple(int(p[i] * (1 - k) + col[i] * k) for i in range(3)) + (255,)
    return im


def stripe_poly(im, pts, c1, c2, period=4, mode='h'):
    m = Image.new('L', im.size, 0)
    ImageDraw.Draw(m).polygon(pts, fill=255)
    mp = m.load()
    px = im.load()
    h = period // 2
    for y in range(im.size[1]):
        for x in range(im.size[0]):
            if mp[x, y]:
                v = y if mode == 'h' else (x + y if mode == 'd' else x)
                px[x, y] = c1 if (v // h) % 2 == 0 else c2


def lerp(a, b, t):
    return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)


def scale_poly(pts, c, f):
    return [(c[0] + (x - c[0]) * f, c[1] + (y - c[1]) * f) for x, y in pts]


def ell_sh(d, box, base, light=None, dark=None):
    x0, y0, x1, y1 = box
    d.ellipse(box, fill=dark or shade(base, 0.7))
    d.ellipse((x0, y0, x1 - 1, y1 - 1), fill=base)
    w = x1 - x0
    h = y1 - y0
    d.ellipse((x0 + w * 0.15, y0 + h * 0.12, x0 + w * 0.5, y0 + h * 0.42), fill=light or shade(base, 1.3))


def lay(im, nh=20):
    """Lay an upright figure on the ground (head left): rotate and squash, feet on row 62."""
    bb = im.getbbox()
    f = im.crop(bb).rotate(90, expand=True)
    w = min(f.size[0], 62)
    f = f.resize((w, nh), Image.NEAREST)
    f = tint(f, (30, 20, 30), 0.25)
    out = Image.new('RGBA', (N, N), T)
    out.paste(f, ((N - w) // 2, 62 - nh))
    return out


def poly_line(d, pts, col, w):
    d.line(pts, fill=col, width=w, joint='curve')
    for p in (pts[0], pts[-1]):
        r = w / 2 - 0.5
        if r >= 1:
            d.ellipse((p[0] - r, p[1] - r, p[0] + r, p[1] + r), fill=col)


# ---- walls -----------------------------------------------------------------------------------
def bricks(base, mortar, bw=16, bh=8, var=5, hl=True):
    im = Image.new('RGBA', (N, N))
    px = im.load()
    nb = N // bw
    for y in range(N):
        row = y // bh
        off = (bw // 2) * (row & 1)
        for x in range(N):
            col = ((x + off) // bw) % nb
            tone = ((row * 7 + col * 13) % 3 - 1) * var
            ry = y % bh
            rx = (x + off) % bw
            if ry == 0 or rx == 0:
                px[x, y] = nz(mortar, 3)
                continue
            f = 1.0
            if hl and (ry == 1 or rx == 1):
                f = 1.08
            elif hl and (ry == bh - 1 or rx == bw - 1):
                f = 0.9
            c = tuple(max(0, min(255, int(v * f) + tone)) for v in base[:3])
            px[x, y] = nz(c, 3)
    return im


def wall_bricks():
    return bricks(SAND, MORT)


def eye_g(d, x, y, col):
    d.ellipse((x - 5, y - 2, x + 5, y + 2), outline=col)
    d.rectangle((x - 1, y - 1, x + 1, y + 1), fill=col)
    d.line((x, y + 3, x - 2, y + 7), fill=col)
    d.line((x + 2, y + 2, x + 5, y + 6), fill=col)


def ankh_g(d, x, y, col):
    d.ellipse((x - 3, y, x + 3, y + 7), outline=col)
    d.line((x, y + 7, x, y + 17), fill=col, width=2)
    d.line((x - 4, y + 10, x + 4, y + 10), fill=col, width=2)


def wave_g(d, x, y, n, col):
    d.line([(x + k * 3, y + (k & 1) * 2) for k in range(n)], fill=col)


def bird_g(d, x, y, col, col2):
    d.ellipse((x - 5, y, x + 5, y + 6), fill=col)
    d.ellipse((x + 3, y - 3, x + 7, y + 1), fill=col)
    d.line((x + 7, y - 1, x + 9, y + 1), fill=col2)
    d.line((x - 5, y + 4, x - 10, y + 8), fill=col2, width=2)
    d.line((x - 2, y + 6, x - 2, y + 10), fill=col2)
    d.line((x + 2, y + 6, x + 2, y + 10), fill=col2)


def cobra_g(d, x, y, col, col2):
    d.ellipse((x - 3, y, x + 3, y + 5), fill=col)
    d.polygon([(x - 5, y + 4), (x + 5, y + 4), (x + 1, y + 10), (x - 1, y + 10)], fill=col)
    d.line([(x, y + 10), (x - 3, y + 14), (x + 3, y + 18), (x, y + 22)], fill=col, width=2)
    d.point((x - 1, y + 2), fill=col2)


def person_g(d, x, y, col, col2):
    d.ellipse((x - 2, y, x + 2, y + 4), fill=col)
    d.line((x, y + 5, x, y + 13), fill=col, width=3)
    d.polygon([(x - 2, y + 12), (x + 3, y + 12), (x + 5, y + 18), (x - 3, y + 18)], fill=col2)
    d.line((x + 1, y + 6, x + 6, y + 3), fill=col, width=2)
    d.line((x - 1, y + 7, x - 4, y + 11), fill=col, width=2)
    d.line((x - 1, y + 18, x - 2, y + 23), fill=col, width=2)
    d.line((x + 2, y + 18, x + 4, y + 23), fill=col, width=2)


def slab(base):
    im = bricks(base, MORT, 64, 32, var=3)
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, 63, 2), fill=MORT)
    return im


def wall_panel_a():
    im = slab(SAND_L)
    d = ImageDraw.Draw(im)
    # border band
    for x in range(4, 60, 4):
        d.rectangle((x, 5, x + 2, 7), fill=RED if (x // 4) % 2 else LAPIS)
    d.line((3, 10, 60, 10), fill=GOLD_D)
    # winged sun disc
    d.ellipse((28, 14, 36, 22), fill=RED_D)
    d.ellipse((29, 15, 35, 21), fill=RED)
    d.polygon([(27, 18), (14, 14), (10, 18), (14, 20), (27, 21)], fill=LAPIS)
    d.polygon([(37, 18), (50, 14), (54, 18), (50, 20), (37, 21)], fill=LAPIS)
    for k in range(3):
        d.line((16 + k * 3, 17 + k, 26, 19), fill=TURQ)
        d.line((47 - k * 3, 17 + k, 38, 19), fill=TURQ)
    # glyph columns
    eye_g(d, 14, 32, LAPIS)
    ankh_g(d, 14, 42, RED)
    cobra_g(d, 32, 28, RED, GOLD)
    bird_g(d, 32, 52, LAPIS, RED_D)
    eye_g(d, 50, 32, RED)
    ankh_g(d, 50, 42, LAPIS)
    wave_g(d, 8, 50, 3, GOLD_D)
    wave_g(d, 46, 50, 3, GOLD_D)
    d.line((3, 59, 60, 59), fill=GOLD_D)
    return im


def wall_panel_b():
    im = slab(SAND)
    d = ImageDraw.Draw(im)
    d.rectangle((4, 4, 59, 6), fill=TURQ_D)
    for x in range(5, 59, 3):
        d.point((x, 5), fill=GOLD_L)
    # procession of figures
    person_g(d, 12, 14, RED_D, LINEN_S)
    person_g(d, 28, 14, LAPIS, LINEN_S)
    person_g(d, 44, 14, RED_D, LINEN_S)
    d.line((16, 24, 24, 19), fill=GOLD_D, width=2)
    d.line((32, 24, 40, 19), fill=GOLD_D, width=2)
    d.line((5, 40, 58, 40), fill=GOLD_D)
    for x in (10, 24, 38, 52):
        d.ellipse((x - 3, 44, x + 3, 50), outline=LAPIS)
        d.point((x, 47), fill=LAPIS)
        d.line((x, 51, x, 57), fill=RED_D)
    d.line((4, 59, 59, 59), fill=TURQ_D)
    return im


def wall_dark():
    im = bricks(C(100, 90, 82), C(48, 42, 38), 32, 16, var=6)
    d = ImageDraw.Draw(im)
    # a few cracks
    d.line((10, 20, 13, 25, 11, 30), fill=C(52, 46, 42))
    d.line((46, 4, 44, 9, 47, 13), fill=C(52, 46, 42))
    return im


def wall_torch():
    im = bricks(SAND, MORT)
    d = ImageDraw.Draw(im)
    d.ellipse((14, 4, 50, 52), fill=nz(SAND_L, 0))
    d.ellipse((20, 10, 44, 46), fill=C(244, 214, 150))
    # bracket
    d.rectangle((29, 34, 35, 52), fill=BRONZE_D)
    d.rectangle((26, 32, 38, 36), fill=BRONZE)
    d.polygon([(28, 52), (36, 52), (38, 58), (26, 58)], fill=BRONZE_D)
    d.rectangle((31, 36, 32, 52), fill=BRONZE_L)
    # flame
    d.polygon([(26, 32), (27, 20), (30, 24), (32, 10), (35, 22), (38, 18), (38, 32)], fill=RED)
    d.polygon([(28, 32), (29, 24), (32, 16), (35, 25), (37, 32)], fill=ORANGE)
    d.polygon([(30, 32), (32, 22), (35, 32)], fill=YELLOW)
    d.ellipse((31, 27, 34, 32), fill=WHITE)
    return im


def wall_arena():
    im = Image.new('RGBA', (N, N), SAND_L)
    px = im.load()
    for y in range(N):
        for x in range(N):
            px[x, y] = nz(SAND_L, 3)
    d = ImageDraw.Draw(im)
    # bands
    d.rectangle((0, 0, 63, 5), fill=GOLD)
    d.rectangle((0, 6, 63, 9), fill=TURQ)
    d.line((0, 10, 63, 10), fill=GOLD_D)
    d.rectangle((0, 54, 63, 57), fill=TURQ)
    d.rectangle((0, 58, 63, 63), fill=GOLD)
    d.line((0, 53, 63, 53), fill=GOLD_D)
    d.line((0, 5, 63, 5), fill=GOLD_D)
    # zigzag red between columns
    for cx0 in (16, 48):
        pts = [(cx0 - 5 + k * 5, 24 + (k & 1) * 6) for k in range(3)]
        d.line(pts, fill=RED, width=2)
        pts = [(cx0 - 5 + k * 5, 38 + (k & 1) * 6) for k in range(3)]
        d.line(pts, fill=LAPIS, width=2)
    # columns
    for x0 in (4, 36):
        d.rectangle((x0 + 1, 12, x0 + 9, 52), fill=SAND_D)
        d.rectangle((x0 + 1, 12, x0 + 4, 52), fill=SAND)
        d.line((x0 + 3, 14, x0 + 3, 50), fill=SAND_L)
        d.line((x0 + 7, 14, x0 + 7, 50), fill=MORT)
        d.rectangle((x0, 11, x0 + 10, 14), fill=GOLD)
        d.rectangle((x0, 49, x0 + 10, 52), fill=GOLD)
        d.rectangle((x0 + 1, 12, x0 + 9, 12), fill=GOLD_L)
        d.rectangle((x0 + 2, 28, x0 + 8, 30), fill=LAPIS)
    return im


def wall_gate():
    im = Image.new('RGBA', (N, N), C(40, 28, 22))
    d = ImageDraw.Draw(im)
    # vertical bars
    for x in range(2, 64, 8):
        d.rectangle((x, 0, x + 5, 63), fill=BRONZE_D)
        d.rectangle((x, 0, x + 2, 63), fill=BRONZE)
        d.rectangle((x + 1, 0, x + 1, 63), fill=BRONZE_L)
    # cross bands
    for y in (6, 28, 50):
        d.rectangle((0, y, 63, y + 5), fill=BRONZE_D)
        d.rectangle((0, y, 63, y + 2), fill=BRONZE)
        d.line((0, y, 63, y), fill=BRONZE_L)
        for x in range(4, 64, 8):
            d.ellipse((x - 1, y + 1, x + 2, y + 4), fill=GOLD)
            d.point((x - 1, y + 1), fill=GOLD_L)
    return im


def wall_pillar():
    im = Image.new('RGBA', (N, N), SAND)
    px = im.load()
    for y in range(N):
        for x in range(N):
            k = x % 16
            f = 1.08 if k < 3 else (1.0 if k < 10 else 0.86)
            px[x, y] = nz(tuple(int(v * f) for v in SAND[:3]) + (255,), 3)
    d = ImageDraw.Draw(im)
    # capital: lotus petals
    d.rectangle((0, 0, 63, 3), fill=GOLD)
    d.rectangle((0, 3, 63, 4), fill=GOLD_D)
    d.rectangle((0, 4, 63, 21), fill=SAND_L)
    for x0 in range(0, 64, 16):
        d.polygon([(x0 + 1, 21), (x0 + 3, 9), (x0 + 8, 5), (x0 + 13, 9), (x0 + 15, 21)], fill=GREEN)
        d.polygon([(x0 + 4, 21), (x0 + 5, 12), (x0 + 8, 8), (x0 + 11, 12), (x0 + 12, 21)], fill=GREEN_L)
        d.line((x0 + 8, 9, x0 + 8, 21), fill=GREEN_D)
        d.line((x0, 5, x0, 21), fill=GOLD_D)
    d.rectangle((0, 21, 63, 23), fill=LAPIS)
    d.rectangle((0, 24, 63, 25), fill=GOLD)
    # shaft bands
    d.rectangle((0, 38, 63, 39), fill=GOLD_D)
    for x in range(2, 64, 8):
        d.rectangle((x, 40, x + 2, 41), fill=TURQ)
    # base
    d.rectangle((0, 56, 63, 57), fill=GOLD)
    d.rectangle((0, 58, 63, 63), fill=SAND_D)
    d.line((0, 58, 63, 58), fill=SAND_L)
    return im


WALLS = [wall_bricks, wall_panel_a, wall_panel_b, wall_dark, wall_torch, wall_arena, wall_gate, wall_pillar]


# ---- humanoid figures ------------------------------------------------------------------------
def jackal_head(im, cx, t):
    d = ImageDraw.Draw(im)
    d.polygon([(cx - 10, t + 10), (cx - 8, t - 1), (cx - 2, t + 6)], fill=BLACK)
    d.polygon([(cx + 10, t + 10), (cx + 8, t - 1), (cx + 2, t + 6)], fill=BLACK)
    d.polygon([(cx - 8, t + 8), (cx - 8, t + 2), (cx - 5, t + 6)], fill=GOLD_D)
    d.polygon([(cx + 8, t + 8), (cx + 8, t + 2), (cx + 5, t + 6)], fill=GOLD_D)
    d.ellipse((cx - 8, t + 4, cx + 8, t + 19), fill=BLACK)
    d.ellipse((cx - 4, t + 12, cx + 4, t + 23), fill=BLACK_L)
    d.ellipse((cx - 2, t + 20, cx + 2, t + 23), fill=C(8, 6, 10))
    d.rectangle((cx - 6, t + 6, cx - 4, t + 8), fill=BLACK_L)
    d.rectangle((cx - 6, t + 10, cx - 3, t + 11), fill=GOLD)
    d.rectangle((cx + 3, t + 10, cx + 6, t + 11), fill=GOLD)
    d.point((cx - 5, t + 10), fill=WHITE)
    d.point((cx + 4, t + 10), fill=WHITE)
    d.line((cx - 1, t + 22, cx + 1, t + 22), fill=LINEN_D)


def falcon_head(im, cx, t):
    d = ImageDraw.Draw(im)
    ell_sh(d, (cx - 8, t + 3, cx + 8, t + 19), C(116, 76, 44))
    d.ellipse((cx - 6, t + 12, cx + 6, t + 20), fill=LINEN)
    d.polygon([(cx - 3, t + 3), (cx, t - 2), (cx + 3, t + 3)], fill=LAPIS)
    for s in (-1, 1):
        ex = cx + 5 * s
        d.ellipse((ex - 2, t + 7, ex + 2, t + 11), fill=WHITE)
        d.rectangle((ex - 1, t + 8, ex + 1, t + 10), fill=C(10, 8, 10))
        d.line((ex, t + 11, ex + 2 * s, t + 17), fill=C(10, 8, 10))
    d.polygon([(cx - 3, t + 10), (cx + 3, t + 10), (cx + 2, t + 18), (cx, t + 22), (cx - 2, t + 18)], fill=GOLD)
    d.line((cx, t + 17, cx, t + 22), fill=GOLD_D)
    d.point((cx, t + 22), fill=C(60, 40, 10))


def pharaoh_head(im, cx, t):
    d = ImageDraw.Draw(im)
    pts = [(cx - 9, t + 3), (cx - 5, t), (cx + 5, t), (cx + 9, t + 3), (cx + 12, t + 23), (cx + 6, t + 23),
           (cx + 6, t + 10), (cx - 6, t + 10), (cx - 6, t + 23), (cx - 12, t + 23)]
    stripe_poly(im, pts, GOLD, LAPIS, 4, 'h')
    d.ellipse((cx - 6, t + 4, cx + 6, t + 18), fill=PHSKIN)
    d.ellipse((cx - 6, t + 4, cx + 3, t + 13), fill=C(220, 160, 104))
    d.rectangle((cx - 5, t + 9, cx - 2, t + 10), fill=C(10, 8, 10))
    d.rectangle((cx + 2, t + 9, cx + 5, t + 10), fill=C(10, 8, 10))
    d.line((cx - 2, t + 15, cx + 2, t + 15), fill=RED_D)
    d.rectangle((cx - 1, t + 18, cx + 1, t + 24), fill=LAPIS)
    d.point((cx, t + 19), fill=GOLD)
    d.ellipse((cx - 1, t + 1, cx + 1, t + 4), fill=GOLD_L)
    d.point((cx, t + 2), fill=RED)


ARM_L = [(-9, 27), (-12, 35), (-12, 42)]
ARM_R = [(9, 27), (12, 35), (12, 42)]


def humanoid(im, head, dx=0, dy=0, lift=(0, 0), larm=ARM_L, rarm=ARM_R, skin=SKIN, skin_l=SKIN_L,
             kilt=LINEN, trim=LAPIS, collar=True, hdx=0, back=None, front=None):
    d = ImageDraw.Draw(im)
    cx = 32 + dx
    if back:
        back(d, cx)
    for i, s in enumerate((-4, 4)):
        x = cx + s
        fy = 62 - lift[i]
        d.rectangle((x - 2, 46, x + 2, fy - 2), fill=skin)
        d.line((x - 2, 46, x - 2, fy - 2), fill=skin_l)
        d.rectangle((x - 4, fy - 3, x + 3, fy), fill=BROWN_D)
        d.line((x - 4, fy - 3, x + 3, fy - 3), fill=BROWN)
    d.polygon([(cx - 8, 25 + dy), (cx + 8, 25 + dy), (cx + 7, 38 + dy), (cx - 7, 38 + dy)], fill=skin)
    d.polygon([(cx - 8, 25 + dy), (cx - 3, 25 + dy), (cx - 3, 38 + dy), (cx - 7, 38 + dy)], fill=skin_l)
    d.polygon([(cx - 9, 37 + dy), (cx + 9, 37 + dy), (cx + 12, 52), (cx - 12, 52)], fill=kilt)
    d.polygon([(cx + 4, 37 + dy), (cx + 9, 37 + dy), (cx + 12, 52), (cx + 6, 52)], fill=shade(kilt, 0.84))
    d.line((cx - 3, 40 + dy, cx - 5, 52), fill=trim)
    d.line((cx + 1, 40 + dy, cx + 1, 52), fill=trim)
    d.rectangle((cx - 9, 36 + dy, cx + 9, 39 + dy), fill=GOLD)
    d.line((cx - 9, 36 + dy, cx + 9, 36 + dy), fill=GOLD_L)
    d.rectangle((cx - 1, 37 + dy, cx + 1, 39 + dy), fill=TURQ)
    if collar:
        d.polygon([(cx - 10, 24 + dy), (cx + 10, 24 + dy), (cx + 7, 32 + dy), (cx - 7, 32 + dy)], fill=GOLD)
        d.line((cx - 7, 29 + dy, cx + 7, 29 + dy), fill=TURQ)
        d.line((cx - 5, 31 + dy, cx + 5, 31 + dy), fill=LAPIS)
        d.line((cx - 10, 24 + dy, cx + 10, 24 + dy), fill=GOLD_L)
    for arm in (larm, rarm):
        pts = [(cx + ox, y + dy) for ox, y in arm]
        poly_line(d, pts, skin, 4)
        d.line([(pts[0][0] - 1, pts[0][1]), (pts[1][0] - 1, pts[1][1])], fill=skin_l)
        hx, hy = pts[-1]
        d.ellipse((hx - 2, hy - 2, hx + 2, hy + 2), fill=skin)
    d.rectangle((cx - 3, 22 + dy, cx + 3, 26 + dy), fill=skin)
    if front:
        front(d, cx)
    head(im, cx + hdx, 2 + dy)
    return cx


def khopesh(d, p0, curve, w=4):
    pts = [(p0[0] + x, p0[1] + y) for x, y in curve]
    poly_line(d, pts, STEEL_D, w + 1)
    poly_line(d, pts, STEEL, w - 1)
    d.line([(x - 1, y - 1) for x, y in pts[1:]], fill=WHITE)
    a, b = pts[0], pts[1]
    L = math.hypot(b[0] - a[0], b[1] - a[1]) or 1
    u = ((b[0] - a[0]) / L, (b[1] - a[1]) / L)
    e = (a[0] + u[0] * 6, a[1] + u[1] * 6)
    d.line((a, e), fill=GOLD_D, width=w)
    pr = (-u[1], u[0])
    d.line((e[0] + pr[0] * 4, e[1] + pr[1] * 4, e[0] - pr[0] * 4, e[1] - pr[1] * 4), fill=GOLD, width=2)


SWORD_CURVE = [(0, 4), (0, -8), (1, -18), (5, -24), (11, -25)]
SWORD_ATK = [(0, 8), (3, -2), (10, -6), (16, 0), (17, 10), (14, 18)]


def jackal(pose):
    im, d = canvas()
    if pose == 'walk0':
        humanoid(im, jackal_head, lift=(3, 0), larm=[(-9, 27), (-13, 34), (-14, 40)],
                 rarm=[(9, 27), (12, 35), (13, 41)], front=lambda d, cx: khopesh(d, (cx + 13, 40), SWORD_CURVE))
    elif pose == 'walk1':
        humanoid(im, jackal_head, lift=(0, 3), larm=[(-9, 27), (-12, 36), (-11, 43)],
                 rarm=[(9, 27), (12, 34), (13, 40)], front=lambda d, cx: khopesh(d, (cx + 13, 39), SWORD_CURVE))
    elif pose == 'attack':
        humanoid(im, jackal_head, dy=1, larm=[(-9, 28), (-14, 34), (-15, 40)],
                 rarm=[(9, 28), (14, 22), (15, 13)],
                 front=lambda d, cx: khopesh(d, (cx + 15, 14), SWORD_ATK))
    elif pose == 'hurt':
        humanoid(im, jackal_head, dx=-2, hdx=-3, lift=(0, 0), larm=[(-9, 27), (-16, 24), (-20, 18)],
                 rarm=[(9, 27), (15, 31), (18, 38)],
                 front=lambda d, cx: khopesh(d, (cx + 18, 44), [(0, 0), (4, 8), (8, 14), (13, 17)]))
        tint(im, (230, 40, 30), 0.22)
    else:
        a = jackal('walk0')
        a2 = Image.new('RGBA', (N, N), T)
        a2.paste(a, (0, 0))
        return lay(a2)
    return im


def falcon(pose):
    def bow_idle(d, cx):
        bowarc(d, cx - 17, 12, 52, 6, BROWN, BROWN_L)
        d.line((cx - 17, 12, cx - 17, 52), fill=LINEN_S)

    def bow_shoot(d, cx):
        bowarc(d, cx - 24, 8, 52, 9, BROWN, BROWN_L)
        d.line((cx - 24, 8, cx - 2, 29), fill=LINEN_S)
        d.line((cx - 24, 52, cx - 2, 29), fill=LINEN_S)
        d.line((cx - 26, 29, cx - 2, 29), fill=BROWN_L, width=2)
        d.polygon([(cx - 29, 29), (cx - 24, 26), (cx - 24, 32)], fill=STEEL)
        d.polygon([(cx - 3, 26), (cx + 1, 29), (cx - 3, 32)], fill=RED)
    if pose == 'idle':
        im, d = canvas()
        humanoid(im, falcon_head, larm=[(-9, 27), (-14, 33), (-15, 38)], rarm=ARM_R,
                 kilt=LINEN, trim=TURQ, back=bow_idle)
    elif pose == 'shoot':
        im, d = canvas()
        humanoid(im, falcon_head, larm=[(-9, 27), (-18, 28), (-24, 29)],
                 rarm=[(9, 27), (10, 22), (1, 28)], trim=TURQ, front=bow_shoot)
    else:
        return lay(falcon('idle'))
    return im


def bowarc(d, x, y0, y1, bulge, col, col2, w=3):
    pts = []
    for i in range(13):
        t = -1 + 2 * i / 12
        pts.append((x - bulge * (1 - t * t), (y0 + y1) / 2 + t * (y1 - y0) / 2))
    poly_line(d, pts, col, w)
    d.line([(px - 1, py) for px, py in pts[2:-2]], fill=col2)


def pharaoh(pose):
    def staff(d, cx):
        d.line((cx + 13, 20, cx + 13, 62), fill=BROWN_D, width=2)
        d.line((cx + 12, 22, cx + 12, 60), fill=BROWN_L)
        poly_line(d, [(cx + 13, 21), (cx + 10, 17), (cx + 6, 19), (cx + 6, 23)], GOLD, 3)
        d.line((cx + 11, 30, cx + 15, 30), fill=LAPIS, width=2)
    im, d = canvas()
    if pose == 'idle':
        humanoid(im, pharaoh_head, skin=PHSKIN, skin_l=C(220, 160, 104), kilt=LINEN, trim=GOLD,
                 larm=[(-9, 27), (-13, 33), (-8, 36)], rarm=[(9, 27), (13, 32), (13, 36)], front=staff)
    elif pose == 'cast':
        def zig(d, cx):
            pts = [(cx - 18, 9), (cx - 12, 4), (cx - 7, 8), (cx - 2, 3), (cx + 3, 8), (cx + 8, 3), (cx + 13, 7),
                   (cx + 18, 9)]
            d.line(pts, fill=BLUE_M, width=3)
            d.line(pts, fill=WHITE, width=1)

        def glow(d, cx):
            for s in (-1, 1):
                x = cx + 18 * s
                d.ellipse((x - 6, 3, x + 6, 15), fill=BLUE_D)
                d.ellipse((x - 4, 5, x + 4, 13), fill=BLUE_M)
                d.ellipse((x - 2, 7, x + 2, 11), fill=WHITE)
                for k in range(4):
                    a = k * math.pi / 2 + 0.7
                    d.line((x, 9, x + 9 * math.cos(a), 9 + 9 * math.sin(a)), fill=BLUEW)
        humanoid(im, pharaoh_head, skin=PHSKIN, skin_l=C(220, 160, 104), kilt=LINEN, trim=GOLD,
                 larm=[(-9, 27), (-15, 20), (-18, 11)], rarm=[(9, 27), (15, 20), (18, 11)],
                 back=zig, front=glow)
    elif pose == 'hurt':
        humanoid(im, pharaoh_head, dx=-2, hdx=-3, skin=PHSKIN, skin_l=C(220, 160, 104), kilt=LINEN, trim=GOLD,
                 larm=[(-9, 27), (-16, 25), (-19, 20)], rarm=[(9, 27), (15, 31), (17, 38)], front=staff)
        tint(im, (230, 40, 30), 0.22)
    else:
        return lay(pharaoh('idle'))
    return im


def mummy(pose):
    im, d = canvas()

    def head(im, cx, t):
        d = ImageDraw.Draw(im)
        d.ellipse((cx - 8, t + 2, cx + 8, t + 19), fill=LINEN_S)
        d.ellipse((cx - 8, t + 2, cx + 5, t + 15), fill=LINEN)
        d.rectangle((cx - 6, t + 8, cx - 2, t + 11), fill=C(40, 30, 20))
        d.rectangle((cx + 2, t + 8, cx + 6, t + 11), fill=C(40, 30, 20))
        d.rectangle((cx - 5, t + 9, cx - 3, t + 10), fill=C(130, 255, 130))
        d.rectangle((cx + 3, t + 9, cx + 5, t + 10), fill=C(130, 255, 130))
        d.line((cx - 3, t + 15, cx + 3, t + 15), fill=C(60, 44, 30))
        d.polygon([(cx + 7, t + 6), (cx + 11, t + 14), (cx + 9, t + 18)], fill=LINEN_D)

    def hang(d, cx):
        d.polygon([(cx - 8, 30), (cx - 14, 46), (cx - 12, 54), (cx - 9, 40)], fill=LINEN_D)
    if pose == 'walk0':
        humanoid(im, head, lift=(3, 0), skin=LINEN, skin_l=LINEN_S, kilt=LINEN_S, trim=LINEN_D, collar=False,
                 larm=[(-9, 27), (-14, 32), (-13, 36)], rarm=[(9, 27), (14, 31), (13, 35)], back=hang)
    elif pose == 'walk1':
        humanoid(im, head, lift=(0, 3), skin=LINEN, skin_l=LINEN_S, kilt=LINEN_S, trim=LINEN_D, collar=False,
                 larm=[(-9, 27), (-14, 30), (-13, 34)], rarm=[(9, 27), (14, 33), (13, 37)], back=hang)
    else:
        humanoid(im, head, dy=1, skin=LINEN, skin_l=LINEN_S, kilt=LINEN_S, trim=LINEN_D, collar=False,
                 larm=[(-9, 28), (-16, 22), (-17, 14)], rarm=[(9, 28), (16, 22), (17, 14)], back=hang)
    # bandage stripes on the linen tones
    px = im.load()
    mp = {LINEN: LINEN_D, LINEN_S: C(170, 156, 124), SKIN: LINEN_D, SKIN_L: LINEN_D}
    for y in range(N):
        for x in range(N):
            p = px[x, y]
            if p in mp and (y + x // 4) % 4 == 0:
                px[x, y] = mp[p]
    return im


def mummy_dead():
    im, d = canvas()
    d.ellipse((6, 48, 58, 63), fill=LINEN_D)
    d.ellipse((8, 44, 56, 62), fill=LINEN_S)
    d.ellipse((14, 40, 50, 58), fill=LINEN)
    d.ellipse((22, 36, 42, 50), fill=LINEN)
    for k in range(6):
        y = 40 + k * 3
        d.line((10 + k * 2, y + 6, 54 - k * 2, y), fill=LINEN_D)
    d.line((8, 58, 2, 61, 10, 62), fill=LINEN_D, width=2)
    d.line((54, 58, 62, 60), fill=LINEN_D, width=2)
    d.rectangle((26, 42, 29, 44), fill=C(40, 30, 20))
    d.rectangle((34, 42, 37, 44), fill=C(40, 30, 20))
    d.point((27, 43), fill=C(130, 255, 130))
    d.point((35, 43), fill=C(130, 255, 130))
    return im


def cat(pose):
    im, d = canvas()
    CAT = C(44, 42, 58)
    CAT_L = C(86, 84, 110)
    if pose == 'dead':
        d.ellipse((12, 52, 52, 62), fill=CAT)
        d.ellipse((12, 52, 40, 58), fill=CAT_L)
        d.ellipse((6, 50, 24, 62), fill=CAT)
        d.polygon([(8, 52), (8, 46), (13, 51)], fill=CAT)
        d.polygon([(20, 52), (21, 46), (16, 51)], fill=CAT)
        d.line((10, 55, 13, 58), fill=GOLD)
        d.line((13, 55, 10, 58), fill=GOLD)
        d.line((52, 58, 61, 56), fill=CAT, width=3)
        d.line((30, 60, 34, 56), fill=GOLD, width=2)
        return im
    if pose == 'pounce':
        d.line((46, 44, 54, 34, 60, 36), fill=CAT, width=4)
        d.ellipse((14, 38, 50, 58), fill=CAT)
        d.ellipse((16, 39, 34, 47), fill=CAT_L)
        d.ellipse((44, 48, 56, 58), fill=CAT)
        d.ellipse((20, 26, 44, 48), fill=CAT)
        d.ellipse((22, 27, 34, 36), fill=CAT_L)
        d.polygon([(20, 32), (21, 22), (28, 28)], fill=CAT)
        d.polygon([(44, 32), (43, 22), (36, 28)], fill=CAT)
        d.polygon([(22, 30), (22, 25), (26, 28)], fill=RED_D)
        d.polygon([(42, 30), (42, 25), (38, 28)], fill=RED_D)
        for x in (25, 35):
            d.ellipse((x, 32, x + 5, 36), fill=GOLD)
            d.rectangle((x + 2, 32, x + 3, 36), fill=BLACK)
        d.ellipse((27, 38, 37, 46), fill=RED_D)
        d.polygon([(28, 38), (30, 38), (29, 42)], fill=WHITE)
        d.polygon([(34, 38), (36, 38), (35, 42)], fill=WHITE)
        for x0 in (10, 40):
            d.ellipse((x0, 44, x0 + 14, 56), fill=CAT)
            for k in range(3):
                d.line((x0 + 2 + k * 4, 54, x0 + 2 + k * 4, 59), fill=WHITE)
        d.rectangle((22, 47, 42, 49), fill=GOLD)
        return im
    lf = 3 if pose == 'walk0' else 0
    rf = 0 if pose == 'walk0' else 3
    d.line((42, 56, 50, 52, 52, 42, 49, 36), fill=CAT, width=3)
    d.point((49, 36), fill=GOLD)
    d.rectangle((23, 53, 28, 62 - lf), fill=CAT)
    d.rectangle((36, 53, 41, 62 - rf), fill=CAT)
    d.line((23, 53, 23, 62 - lf), fill=CAT_L)
    d.ellipse((21, 42, 43, 60), fill=CAT)
    d.ellipse((22, 43, 31, 50), fill=CAT_L)
    d.ellipse((22, 33, 42, 48), fill=CAT)
    d.ellipse((23, 34, 31, 40), fill=CAT_L)
    d.polygon([(22, 38), (23, 29), (29, 34)], fill=CAT)
    d.polygon([(42, 38), (41, 29), (35, 34)], fill=CAT)
    d.polygon([(24, 36), (24, 32), (27, 35)], fill=GOLD_D)
    d.polygon([(40, 36), (40, 32), (37, 35)], fill=GOLD_D)
    for x in (26, 35):
        d.ellipse((x, 38, x + 4, 41), fill=GOLD)
        d.rectangle((x + 2, 38, x + 2, 41), fill=BLACK)
    d.rectangle((31, 43, 33, 44), fill=C(210, 120, 130))
    d.line((14, 42, 22, 43), fill=LINEN_S)
    d.line((42, 43, 50, 42), fill=LINEN_S)
    d.rectangle((24, 47, 40, 49), fill=GOLD)
    d.rectangle((31, 47, 33, 50), fill=TURQ)
    return im


def scarab(pose):
    im, d = canvas()
    BODY = C(32, 150, 150)
    BODY_L = C(120, 220, 200)
    BODY_D = C(20, 70, 120)
    if pose == 'dead':
        for i, (x0, y0) in enumerate([(18, 52), (14, 54), (16, 58)]):
            d.line((x0, y0 + 4, x0 - 5, y0 - 8, x0 - 9, y0 - 12), fill=BODY_D, width=2)
            d.line((64 - x0, y0 + 4, 64 - x0 + 5, y0 - 8, 64 - x0 + 9, y0 - 12), fill=BODY_D, width=2)
        d.ellipse((16, 48, 48, 63), fill=C(30, 44, 70))
        d.ellipse((18, 50, 46, 62), fill=C(60, 80, 110))
        for y in (53, 56, 59):
            d.line((20, y, 44, y), fill=C(30, 44, 70))
        d.ellipse((28, 44, 36, 51), fill=BODY_D)
        return im
    k = 0 if pose == 'walk0' else 1
    for i, y0 in enumerate((50, 55, 60)):
        o = 3 if (i + k) % 2 else 0
        d.line((18, y0, 10, y0 - 4 + o, 6, y0 + 1 + o), fill=BODY_D, width=2)
        d.line((46, y0, 54, y0 - 4 + (3 - o), 58, y0 + 1 + (3 - o)), fill=BODY_D, width=2)
    d.ellipse((16, 44, 48, 63), fill=BODY_D)
    d.ellipse((17, 44, 47, 61), fill=BODY)
    d.ellipse((19, 46, 31, 54), fill=BODY_L)
    d.line((32, 46, 32, 62), fill=BODY_D)
    d.line((22, 56, 28, 60), fill=BODY_D)
    d.line((42, 56, 36, 60), fill=BODY_D)
    d.ellipse((24, 40, 40, 49), fill=BODY_D)
    d.ellipse((25, 41, 39, 48), fill=C(26, 100, 120))
    d.polygon([(25, 42), (22, 37), (28, 41)], fill=GOLD)
    d.polygon([(39, 42), (42, 37), (36, 41)], fill=GOLD)
    d.point((28, 44), fill=GOLD_L)
    d.point((36, 44), fill=GOLD_L)
    return im


# ---- boss: horse + chariot -------------------------------------------------------------------
HORSE_LEGS = {
    0: [[(20, 40), (13, 48), (8, 56)], [(24, 40), (20, 50), (18, 60)],
        [(44, 40), (50, 48), (56, 56)], [(40, 40), (44, 50), (44, 61)]],
    1: [[(20, 40), (22, 50), (22, 61)], [(24, 40), (16, 46), (10, 52)],
        [(44, 40), (40, 50), (38, 61)], [(40, 40), (48, 46), (55, 52)]],
    2: [[(20, 40), (10, 46), (2, 50)], [(24, 40), (16, 50), (10, 58)],
        [(44, 40), (54, 46), (62, 48)], [(42, 40), (52, 52), (58, 60)]],
}


def horse(im, ox=0, ph=0):
    d = ImageDraw.Draw(im)
    HC = C(150, 96, 52)
    HL = C(196, 136, 80)
    HD = C(104, 64, 34)

    def P(pts):
        return [(x + ox, y) for x, y in pts]
    legs = HORSE_LEGS[ph]
    for i in (1, 3):
        poly_line(d, P(legs[i]), HD, 4)
        e = legs[i][-1]
        d.rectangle((e[0] + ox - 2, e[1] - 1, e[0] + ox + 2, e[1] + 1), fill=BLACK)
    # tail
    poly_line(d, P([(49, 27), (56, 24), (62, 29), (60, 38)]), BLACK, 4)
    d.line(P([(50, 27), (56, 25), (61, 29)]), fill=BLACK_L)
    # body
    d.ellipse((14 + ox, 22, 50 + ox, 44), fill=HD)
    d.ellipse((14 + ox, 21, 50 + ox, 42), fill=HC)
    d.ellipse((19 + ox, 23, 36 + ox, 30), fill=HL)
    # neck + head
    d.polygon(P([(14, 28), (26, 25), (19, 8), (9, 8)]), fill=HC)
    d.polygon(P([(14, 28), (19, 24), (14, 10), (10, 9)]), fill=HL)
    d.polygon(P([(9, 7), (19, 6), (21, 11), (11, 21), (3, 23), (1, 17)]), fill=HC)
    d.polygon(P([(9, 8), (14, 7), (8, 17), (3, 20), (2, 16)]), fill=HL)
    d.polygon(P([(16, 6), (18, 0), (21, 6)]), fill=HD)
    poly_line(d, P([(19, 5), (24, 14), (28, 24)]), BLACK, 3)
    d.point((14 + ox, 10), fill=BLACK)
    d.rectangle((2 + ox, 20, 4 + ox, 22), fill=BLACK)
    # harness
    d.line(P([(26, 25), (29, 42)]), fill=RED, width=3)
    d.line(P([(11, 14), (6, 20)]), fill=GOLD, width=1)
    d.ellipse((27 + ox, 30, 31 + ox, 34), fill=GOLD)
    # near legs
    for i in (0, 2):
        poly_line(d, P(legs[i]), HC, 4)
        d.line(P([(legs[i][0][0] - 1, legs[i][0][1]), (legs[i][1][0] - 1, legs[i][1][1])]), fill=HL)
        e = legs[i][-1]
        d.rectangle((e[0] + ox - 2, e[1] - 1, e[0] + ox + 2, e[1] + 1), fill=BLACK)


def wheel(d, cx, cy, r, ang):
    d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=BROWN_D, width=3)
    d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=GOLD_D, width=1)
    for k in range(8):
        a = ang + k * math.pi / 4
        d.line((cx, cy, cx + (r - 2) * math.cos(a), cy + (r - 2) * math.sin(a)), fill=BROWN_L, width=1)
    d.ellipse((cx - 2, cy - 2, cx + 2, cy + 2), fill=GOLD)


def chariot(ph):
    im, d = Image.new('RGBA', (128, N), T), None
    horse(im, 0, ph)
    d = ImageDraw.Draw(im)
    by = 1 if ph else 0
    d.line((40, 36, 80, 48), fill=BROWN_D, width=3)
    d.line((40, 35, 80, 47), fill=BROWN_L, width=1)
    # pharaoh
    cx = 98
    d.rectangle((cx - 6, 22, cx + 6, 36), fill=PHSKIN)
    d.rectangle((cx - 6, 22, cx - 2, 36), fill=C(220, 160, 104))
    d.polygon([(cx - 8, 22), (cx + 8, 22), (cx + 6, 30), (cx - 6, 30)], fill=GOLD)
    d.line((cx - 6, 27, cx + 6, 27), fill=TURQ)
    pharaoh_head(im, cx, 0)
    d = ImageDraw.Draw(im)
    # bow arm + bow + string
    bowarc(d, 80, 10, 40, 7, BROWN, BROWN_L)
    poly_line(d, [(cx - 6, 25), (88, 25), (80, 25)], PHSKIN, 4)
    d.line((80, 10, cx - 6, 25), fill=LINEN_S)
    d.line((80, 40, cx - 6, 25), fill=LINEN_S)
    d.line((70, 25, cx - 6, 25), fill=BROWN_L)
    d.polygon([(66, 25), (71, 22), (71, 28)], fill=STEEL)
    poly_line(d, [(cx + 6, 24), (cx + 4, 26), (cx - 6, 25)], PHSKIN, 3)
    # car
    d.polygon([(72, 32 + by), (80, 36 + by), (116, 34 + by), (116, 52 + by), (78, 52 + by), (72, 46 + by)],
              fill=GOLD_D)
    d.polygon([(74, 33 + by), (80, 37 + by), (115, 35 + by), (115, 42 + by), (76, 42 + by)], fill=GOLD)
    d.rectangle((77, 44 + by, 115, 50 + by), fill=RED)
    d.line((77, 36 + by, 115, 34 + by), fill=GOLD_L)
    for x in (86, 98, 110):
        d.polygon([(x, 38 + by), (x + 3, 41 + by), (x, 44 + by), (x - 3, 41 + by)], fill=LAPIS)
    d.polygon([(104, 28), (110, 28), (112, 38), (104, 38)], fill=BROWN_D)
    d.line((105, 26, 105, 30), fill=RED)
    d.line((108, 26, 108, 30), fill=LINEN)
    wheel(d, 96, 53, 10, ph * 0.45)
    return outline(im)


def horse_run():
    im = Image.new('RGBA', (128, N), T)
    horse(im, 34, 2)
    d = ImageDraw.Draw(im)
    # broken reins streaming back
    d.line((46, 14, 60, 18, 72, 24, 80, 22), fill=RED, width=1)
    d.line((46, 14, 58, 22, 68, 30, 74, 36), fill=RED_D, width=1)
    d.line((104, 24, 112, 26, 118, 24), fill=BROWN_L, width=1)
    # dust
    for x, y in ((12, 60), (20, 62), (6, 58), (110, 60), (118, 62)):
        d.ellipse((x - 3, y - 2, x + 3, y + 1), fill=SAND_D)
    return outline(im)


def chariot_wreck():
    im, d = canvas()
    d.polygon([(10, 52), (40, 38), (52, 46), (22, 62)], fill=GOLD_D)
    d.polygon([(11, 52), (40, 39), (46, 43), (16, 57)], fill=GOLD)
    d.polygon([(16, 57), (46, 43), (49, 45), (22, 61)], fill=RED)
    d.line((12, 52, 40, 39), fill=GOLD_L)
    d.polygon([(26, 52), (29, 48), (32, 51), (29, 55)], fill=LAPIS)
    # broken wheel
    d.ellipse((38, 40, 60, 62), outline=BROWN_D, width=3)
    d.rectangle((38, 48, 62, 63), fill=T)
    d.arc((38, 40, 60, 62), 180, 360, fill=BROWN_D, width=3)
    d.arc((38, 40, 60, 62), 250, 330, fill=GOLD_D, width=1)
    d.line((49, 51, 49, 62), fill=BROWN_L)
    d.line((49, 51, 41, 58), fill=BROWN_L)
    d.line((49, 51, 57, 56), fill=BROWN_L)
    d.ellipse((47, 49, 51, 53), fill=GOLD)
    # splinters + pole
    d.line((4, 61, 24, 55), fill=BROWN_D, width=3)
    d.line((2, 58, 8, 60), fill=BROWN_L)
    d.line((30, 62, 36, 58), fill=BROWN_L, width=2)
    d.line((56, 60, 62, 56), fill=BROWN_L, width=2)
    return outline(im)


# ---- projectiles / effects -------------------------------------------------------------------
def spear(d, base, tip, hl=11, w=3, hw=4, shaft=BROWN, shaft_l=BROWN_L):
    L = math.hypot(tip[0] - base[0], tip[1] - base[1]) or 1
    u = ((tip[0] - base[0]) / L, (tip[1] - base[1]) / L)
    pr = (-u[1], u[0])
    hb = (tip[0] - u[0] * hl, tip[1] - u[1] * hl)
    d.line((base, hb), fill=shaft, width=w)
    d.line(((base[0] - 1, base[1]), (hb[0] - 1, hb[1])), fill=shaft_l, width=1)
    mid = (tip[0] - u[0] * hl * 0.55, tip[1] - u[1] * hl * 0.55)
    d.polygon([tip, (mid[0] + pr[0] * hw, mid[1] + pr[1] * hw), (hb[0], hb[1]),
               (mid[0] - pr[0] * hw, mid[1] - pr[1] * hw)], fill=BRONZE_L)
    d.polygon([tip, (mid[0] - pr[0] * hw, mid[1] - pr[1] * hw), (hb[0], hb[1])], fill=BRONZE_D)
    d.line((tip, hb), fill=GOLD_L)
    d.line((hb[0] + pr[0] * 3, hb[1] + pr[1] * 3, hb[0] - pr[0] * 3, hb[1] - pr[1] * 3), fill=RED, width=2)


def fx_arrow():
    im, d = canvas()
    d.line((18, 42, 44, 29), fill=BROWN_D, width=3)
    d.line((18, 41, 44, 28), fill=BROWN_L, width=1)
    d.polygon([(52, 25), (42, 24), (45, 33)], fill=STEEL)
    d.polygon([(52, 25), (45, 33), (47, 29)], fill=STEEL_D)
    d.polygon([(14, 38), (22, 38), (20, 43), (12, 46)], fill=RED)
    d.polygon([(14, 44), (20, 42), (22, 47), (13, 48)], fill=LINEN)
    return outline(im)


def fx_end_on(tail, spear_=False):
    # a shaft seen along its length: flying away shows the fletching (or the spear's ribbons)
    # around the butt, flying at the eye the point over the shaft
    im, d = canvas()
    cx, cy = 32, 32
    if tail:
        cols = (RED, LINEN) if spear_ else (RED, LINEN, RED)
        n = 2 if spear_ else 3
        for k in range(n):
            a = -math.pi / 2 + k * 2 * math.pi / n + (0.5 if spear_ else 0)
            ex, ey = cx + 9 * math.cos(a), cy + 9 * math.sin(a)
            px, py = -math.sin(a) * 2.5, math.cos(a) * 2.5
            d.polygon([(cx + px, cy + py), (ex + px, ey + py), (ex - px, ey - py), (cx - px, cy - py)],
                      fill=cols[k % len(cols)])
        r = 3 if spear_ else 2
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=BROWN_D)
        d.point((cx, cy), fill=BROWN_L)
    else:
        r = 5 if spear_ else 3
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=BROWN_D)
        s = 8 if spear_ else 6
        d.polygon([(cx, cy - s), (cx + s - 2, cy), (cx, cy + s), (cx - s + 2, cy)], fill=STEEL_D)
        d.polygon([(cx, cy - s), (cx + s - 2, cy), (cx, cy)], fill=STEEL)
        d.polygon([(cx, cy), (cx - s + 2, cy), (cx, cy + s)], fill=STEEL)
        d.point((cx, cy), fill=WHITE)
    return outline(im)


def fx_spear():
    im, d = canvas()
    spear(d, (6, 60), (58, 6), hl=14, w=4, hw=5)
    d.line((8, 56, 14, 51), fill=RED, width=2)
    d.line((10, 58, 16, 54), fill=LINEN, width=1)
    return outline(im)


def fx_bolt(v):
    im, d = canvas()
    if v == 0:
        pts = [(32, 0), (24, 12), (36, 20), (22, 34), (38, 44), (28, 54), (34, 63)]
        fork = [(36, 20), (46, 28), (44, 38)]
    else:
        pts = [(34, 0), (42, 10), (28, 22), (40, 32), (26, 44), (36, 54), (30, 63)]
        fork = [(28, 22), (18, 30), (20, 40)]
    for p in (pts, fork):
        d.line(p, fill=BLUE_D, width=7 if p is pts else 5)
    for p in (pts, fork):
        d.line(p, fill=BLUE_M, width=5 if p is pts else 3)
    for p in (pts, fork):
        d.line(p, fill=BLUEW, width=3 if p is pts else 1)
    d.line(pts, fill=WHITE, width=1)
    return im


def fx_orb():
    im, d = canvas()
    for r, c in ((17, LAPIS), (14, BLUE_D), (11, BLUE_M), (7, BLUEW), (4, WHITE)):
        d.ellipse((32 - r, 32 - r, 32 + r, 32 + r), fill=c)
    for k in range(8):
        a = k * math.pi / 4 + 0.4
        d.line((32 + 17 * math.cos(a), 32 + 17 * math.sin(a), 32 + 23 * math.cos(a), 32 + 23 * math.sin(a)),
               fill=BLUE_M)
    d.ellipse((25, 25, 29, 29), fill=WHITE)
    return im


def fx_spark():
    im, d = canvas()
    pts = []
    for k in range(16):
        r = 28 if k % 2 == 0 else 8
        a = k * math.pi / 8
        pts.append((32 + r * math.cos(a), 32 + r * math.sin(a)))
    d.polygon(pts, fill=ORANGE)
    d.polygon(scale_poly(pts, (32, 32), 0.66), fill=YELLOW)
    d.polygon(scale_poly(pts, (32, 32), 0.3), fill=WHITE)
    return im


def fx_blood():
    im, d = canvas()
    for x, y, r in ((32, 44, 8), (22, 50, 5), (42, 52, 5), (30, 56, 4), (46, 42, 3), (18, 40, 3), (38, 34, 3)):
        d.ellipse((x - r, y - r, x + r, y + r), fill=RED_D)
        d.ellipse((x - r + 1, y - r + 1, x + r - 2, y + r - 2), fill=RED)
    d.ellipse((29, 41, 33, 44), fill=C(240, 90, 70))
    return im


# ---- pickups ---------------------------------------------------------------------------------
def pk_ankh():
    im, d = canvas()
    d.ellipse((24, 32, 40, 50), outline=GOLD_D, width=5)
    d.ellipse((25, 33, 39, 49), outline=GOLD, width=3)
    d.rectangle((29, 48, 35, 62), fill=GOLD_D)
    d.rectangle((29, 48, 33, 62), fill=GOLD)
    d.rectangle((20, 51, 44, 55), fill=GOLD_D)
    d.rectangle((20, 51, 44, 53), fill=GOLD)
    d.ellipse((30, 49, 34, 53), fill=TURQ)
    d.point((31, 50), fill=WHITE)
    d.line((26, 33, 30, 33), fill=GOLD_L)
    return outline(im)


def pk_quiver():
    im, d = canvas()
    for x, c in ((26, RED), (30, LINEN), (34, RED), (38, LINEN)):
        d.line((x, 34, x + 1, 46), fill=BROWN_L)
        d.polygon([(x - 2, 30), (x + 2, 30), (x + 2, 38), (x - 2, 38)], fill=c)
    d.polygon([(22, 44), (42, 44), (40, 62), (24, 62)], fill=BROWN)
    d.polygon([(22, 44), (28, 44), (30, 62), (24, 62)], fill=BROWN_L)
    d.rectangle((22, 44, 42, 46), fill=GOLD_D)
    d.rectangle((24, 54, 40, 56), fill=GOLD)
    d.ellipse((30, 49, 34, 53), fill=TURQ)
    return outline(im)


def pk_spears():
    im, d = canvas()
    spear(d, (18, 62), (29, 28), hl=9, w=3, hw=3)
    spear(d, (46, 62), (35, 30), hl=9, w=3, hw=3)
    spear(d, (32, 62), (32, 24), hl=9, w=3, hw=3)
    d.rectangle((24, 50, 40, 53), fill=RED_D)
    d.rectangle((24, 50, 40, 51), fill=RED)
    return outline(im)


def pk_key():
    im, d = canvas()
    d.ellipse((23, 32, 41, 48), outline=GOLD_D, width=4)
    d.ellipse((24, 33, 40, 47), outline=GOLD, width=2)
    d.ellipse((29, 37, 35, 43), fill=TURQ)
    d.point((30, 38), fill=WHITE)
    d.rectangle((30, 47, 34, 62), fill=GOLD_D)
    d.rectangle((30, 47, 32, 62), fill=GOLD)
    d.rectangle((34, 54, 40, 56), fill=GOLD)
    d.rectangle((34, 59, 38, 61), fill=GOLD)
    d.rectangle((38, 54, 40, 60), fill=GOLD_D)
    return outline(im)


# ---- decor -----------------------------------------------------------------------------------
def dc_palm():
    im, d = canvas()
    for i in range(40):
        y = 62 - i
        x = 32 + int(3 * math.sin(i / 9.0))
        c = BROWN_D if i % 5 == 0 else BROWN
        d.line((x - 2, y, x + 2, y), fill=c)
        d.point((x - 2, y), fill=BROWN_L)
    d.ellipse((24, 58, 40, 63), fill=SAND_D)
    top = (32 + int(3 * math.sin(39 / 9.0)), 24)
    for a in range(9):
        ang = -math.pi * (0.04 + 0.92 * a / 8)
        pts = []
        for k in range(14):
            t = k / 13
            pts.append((top[0] + math.cos(ang) * 29 * t, top[1] + math.sin(ang) * 14 * t + 22 * t * t))
        poly_line(d, pts, GREEN_D, 5)
        poly_line(d, pts, GREEN, 3)
        d.line([(x, y - 1) for x, y in pts[2:]], fill=GREEN_L)
    for x, y in ((top[0] - 3, top[1] + 3), (top[0] + 3, top[1] + 3)):
        d.ellipse((x - 2, y - 2, x + 2, y + 2), fill=BROWN_D)
    return outline(im)


def dc_urn():
    im, d = canvas()
    for s in (0, 1):
        x = 12 if s == 0 else 44
        d.arc((x, 16, x + 8, 34), 90 + 180 * s, 270 + 180 * s, fill=RED_D, width=3)
    d.ellipse((16, 24, 48, 62), fill=C(130, 64, 34))
    d.ellipse((16, 24, 45, 61), fill=C(176, 90, 46))
    d.ellipse((20, 28, 30, 40), fill=C(206, 124, 70))
    d.rectangle((26, 12, 38, 28), fill=C(160, 80, 40))
    d.rectangle((26, 12, 30, 28), fill=C(190, 100, 52))
    d.rectangle((22, 8, 42, 13), fill=C(130, 64, 34))
    d.rectangle((22, 8, 40, 10), fill=C(200, 110, 60))
    d.rectangle((17, 38, 47, 42), fill=LAPIS)
    d.line((17, 38, 47, 38), fill=LAPIS_L)
    d.line([(18 + k * 4, 47 + (k & 1) * 3) for k in range(8)], fill=GOLD, width=1)
    d.rectangle((24, 52, 40, 54), fill=TURQ_D)
    d.rectangle((24, 59, 40, 62), fill=C(130, 64, 34))
    return outline(im)


def dc_obelisk():
    im, d = canvas()
    d.polygon([(25, 12), (39, 12), (43, 58), (21, 58)], fill=C(150, 110, 90))
    d.polygon([(25, 12), (32, 12), (32, 58), (21, 58)], fill=C(190, 146, 112))
    d.polygon([(32, 2), (39, 12), (25, 12)], fill=GOLD)
    d.polygon([(32, 2), (25, 12), (32, 12)], fill=GOLD_L)
    d.line((25, 12, 39, 12), fill=GOLD_D)
    for y, c in ((20, LAPIS), (30, RED_D), (40, LAPIS), (50, RED_D)):
        d.ellipse((28, y, 36, y + 4), outline=c)
        d.line((32, y + 6, 32, y + 8), fill=c)
    d.rectangle((17, 58, 47, 62), fill=SAND_D)
    d.rectangle((17, 58, 47, 59), fill=SAND_L)
    return outline(im)


def dc_brazier(v):
    im, d = canvas()
    d.line((24, 48, 19, 62), fill=BRONZE_D, width=3)
    d.line((40, 48, 45, 62), fill=BRONZE_D, width=3)
    d.line((32, 50, 32, 62), fill=BRONZE_D, width=3)
    d.rectangle((16, 61, 48, 62), fill=BRONZE_D)
    d.polygon([(17, 38), (47, 38), (40, 51), (24, 51)], fill=BRONZE)
    d.polygon([(17, 38), (27, 38), (27, 51), (24, 51)], fill=BRONZE_L)
    d.rectangle((15, 36, 49, 39), fill=GOLD_D)
    d.rectangle((15, 36, 49, 37), fill=GOLD)
    d.line((22, 43, 42, 43), fill=GOLD_D)
    if v == 0:
        fl = [(21, 37), (20, 28), (25, 31), (26, 20), (31, 28), (33, 12), (37, 26), (41, 22), (43, 30), (44, 37)]
    else:
        fl = [(21, 37), (23, 24), (26, 30), (29, 16), (33, 27), (37, 14), (38, 26), (43, 28), (42, 33), (44, 37)]
    d.polygon(fl, fill=RED)
    d.polygon(scale_poly(fl, (32, 37), 0.72), fill=ORANGE)
    d.polygon(scale_poly(fl, (32, 37), 0.45), fill=YELLOW)
    d.ellipse((29, 30, 35, 37), fill=WHITE)
    return outline(im)


def dc_cat_statue():
    im, d = canvas()
    ST = C(44, 42, 58)
    STL = C(88, 86, 112)
    d.rectangle((14, 58, 50, 62), fill=GOLD_D)
    d.rectangle((14, 58, 50, 59), fill=GOLD)
    d.polygon([(23, 28), (41, 28), (47, 58), (17, 58)], fill=ST)
    d.polygon([(23, 28), (30, 28), (28, 58), (17, 58)], fill=STL)
    d.rectangle((27, 42, 31, 58), fill=BLACK)
    d.rectangle((33, 42, 37, 58), fill=BLACK)
    d.line((22, 58, 22, 50), fill=STL)
    d.line((47, 58, 52, 52, 52, 42), fill=ST, width=3)
    d.ellipse((22, 10, 42, 30), fill=ST)
    d.ellipse((23, 11, 31, 18), fill=STL)
    d.polygon([(22, 16), (23, 3), (30, 10)], fill=ST)
    d.polygon([(42, 16), (41, 3), (34, 10)], fill=ST)
    d.polygon([(24, 13), (24, 7), (28, 11)], fill=GOLD)
    d.polygon([(40, 13), (40, 7), (36, 11)], fill=GOLD)
    for x in (26, 35):
        d.rectangle((x, 17, x + 3, 19), fill=GOLD)
        d.point((x + 1, 18), fill=BLACK)
    d.rectangle((30, 23, 34, 24), fill=GOLD_D)
    d.polygon([(25, 28), (39, 28), (36, 36), (28, 36)], fill=GOLD)
    d.line((27, 31, 37, 31), fill=TURQ)
    d.rectangle((30, 32, 34, 36), fill=LAPIS)
    return outline(im)


def dc_sarco():
    im, d = canvas()
    body = [(24, 6), (40, 6), (44, 14), (47, 34), (43, 62), (21, 62), (17, 34), (20, 14)]
    d.polygon(body, fill=GOLD_D)
    d.polygon([(24, 7), (32, 7), (32, 62), (21, 62), (18, 34), (21, 14)], fill=GOLD)
    stripe_poly(im, [(21, 7), (43, 7), (45, 24), (41, 24), (41, 14), (23, 14), (23, 24), (19, 24)],
                GOLD, LAPIS, 4, 'h')
    d.ellipse((26, 8, 38, 22), fill=GOLD_L)
    d.ellipse((26, 8, 34, 16), fill=C(255, 240, 160))
    d.rectangle((27, 13, 30, 14), fill=BLACK)
    d.rectangle((34, 13, 37, 14), fill=BLACK)
    d.line((30, 18, 34, 18), fill=RED_D)
    d.rectangle((31, 22, 33, 28), fill=LAPIS)
    d.line((22, 28, 42, 36), fill=LAPIS, width=3)
    d.line((42, 28, 22, 36), fill=TURQ_D, width=3)
    d.ellipse((20, 26, 24, 30), fill=GOLD_L)
    d.ellipse((40, 26, 44, 30), fill=GOLD_L)
    for y in (40, 48, 56):
        d.line([(19 + k * 4, y + (k & 1) * 3) for k in range(7)], fill=LAPIS if y != 48 else TURQ_D, width=2)
    return outline(im)


# ---- first-person weapons --------------------------------------------------------------------
def forearm(d, base, hand, w=14):
    d.line((base, hand), fill=SKIN_D, width=w)
    d.line(((base[0] - 2, base[1]), (hand[0] - 2, hand[1])), fill=SKIN, width=w - 4)
    d.line(((base[0] - 4, base[1]), (hand[0] - 4, hand[1])), fill=SKIN_L, width=2)
    t = 0.55
    bx, by = lerp(base, hand, t)
    d.rectangle((bx - w // 2 - 1, by - 2, bx + w // 2 + 1, by + 2), fill=GOLD)
    d.line((bx - w // 2 - 1, by - 2, bx + w // 2 + 1, by - 2), fill=GOLD_L)
    d.ellipse((hand[0] - w // 2 - 1, hand[1] - w // 2 - 2, hand[0] + w // 2 + 1, hand[1] + w // 2 + 2), fill=SKIN)
    d.ellipse((hand[0] - w // 2 - 1, hand[1] - w // 2 - 2, hand[0] + 1, hand[1] + 1), fill=SKIN_L)


def fingers(d, x, y, n=4, w=3, col=SKIN_D):
    for k in range(n):
        d.line((x - 6, y + k * w - 4, x + 6, y + k * w - 4), fill=col)


def fp_sword(swing):
    im, d = canvas()
    if not swing:
        forearm(d, (48, 72), (45, 50))
        khopesh(d, (45, 48), [(0, 2), (0, -12), (-1, -26), (-6, -38), (-15, -43), (-22, -39)], 6)
        fingers(d, 45, 49)
    else:
        # motion streak first (behind blade)
        d.polygon([(4, 14), (14, 4), (36, 2), (54, 14), (58, 30), (50, 24), (36, 14), (16, 14), (8, 26)],
                  fill=C(190, 200, 225))
        d.polygon([(10, 16), (18, 8), (36, 6), (50, 16), (36, 12), (18, 12)], fill=WHITE)
        forearm(d, (40, 74), (30, 54))
        khopesh(d, (30, 50), [(0, 2), (-8, -4), (-18, -12), (-24, -22), (-24, -32), (-18, -40)], 6)
        fingers(d, 30, 53)
    return outline(im)


def fp_spear(thrust):
    im, d = canvas()
    if not thrust:
        forearm(d, (48, 74), (44, 52))
        spear(d, (52, 66), (28, 0), hl=16, w=5, hw=6)
        fingers(d, 44, 53)
    else:
        forearm(d, (38, 76), (36, 62), 12)
        spear(d, (38, 68), (31, 14), hl=12, w=3, hw=4)
        d.line((26, 46, 26, 52), fill=C(190, 200, 225))
        d.line((44, 40, 44, 48), fill=C(190, 200, 225))
        fingers(d, 36, 63, 3)
    return outline(im)


def fp_bow(draw):
    # seen from behind the archer: the bow stands upright (canted a little) in the left hand,
    # its curve points away from the eye, so it reads as a near-straight stave; drawing pulls
    # the string back towards the eye and the arrow points into the screen
    im, d = canvas()
    top, bot, grip = (27, -4), (11, 70), (19, 34)
    bulge = 9 if draw else 4

    def stave_pts():
        pts = []
        L = math.hypot(bot[0] - top[0], bot[1] - top[1])
        nx, ny = -(bot[1] - top[1]) / L, (bot[0] - top[0]) / L   # normal pointing left
        for i in range(15):
            t = i / 14
            s = 1 - (2 * t - 1) ** 2
            x, y = lerp(top, bot, t)
            pts.append((x + nx * bulge * s, y + ny * bulge * s))
        return pts

    pts = stave_pts()
    tip0, tip1 = pts[0], pts[-1]
    nock = (46, 60) if draw else (21, 36)
    # string (behind the stave when slack, pulled to the right hand when drawn)
    d.line((tip0, nock), fill=LINEN_S)
    d.line((tip1, nock), fill=LINEN_S)
    poly_line(d, pts, BROWN_D, 5)
    poly_line(d, pts, BROWN, 3)
    d.line([(x - 1, y) for x, y in pts[2:-2]], fill=BROWN_L)
    # recurved tips, bound in gold
    for (x, y), dy in ((tip0, 1), (tip1, -1)):
        d.line((x, y, x + 3, y + 3 * dy), fill=BROWN_D, width=2)
        d.rectangle((x - 1, y + 4 * dy - 1, x + 1, y + 4 * dy + 1), fill=GOLD)
    if draw:
        # arrow from the nock to just past the grip, foreshortened: the head is small and far
        head = (grip[0] + 1, grip[1] - 6)
        d.line((nock, head), fill=BROWN_D, width=3)
        d.line((nock, head), fill=BROWN_L, width=1)
        d.polygon([(head[0] - 2, head[1] + 2), (head[0] + 1, head[1] - 4), (head[0] + 3, head[1] + 1)], fill=STEEL)
        # fletching near the eye: big
        d.polygon([(nock[0] - 6, nock[1] - 10), (nock[0] - 1, nock[1] - 1), (nock[0] - 9, nock[1] - 3)], fill=RED)
        d.polygon([(nock[0] - 4, nock[1] - 12), (nock[0] + 1, nock[1] - 2), (nock[0] + 2, nock[1] - 11)], fill=C(150, 40, 30))
    # left hand on the grip, then the right one at the nock
    forearm(d, (2, 78), (grip[0] - 2, grip[1] + 8))
    d.rectangle((grip[0] - 4, grip[1] - 4, grip[0] + 3, grip[1] + 6), fill=BROWN_D)
    fingers(d, grip[0] + 1, grip[1] + 2, 3)
    if draw:
        forearm(d, (64, 80), (nock[0] + 3, nock[1] + 5), 12)
        fingers(d, nock[0] + 2, nock[1] + 3, 3)
    return outline(im)


# ---- sky -------------------------------------------------------------------------------------
def sky():
    # 360-degree dusk panorama, 256 columns, seamless: gradient, sun, cloud streaks, pyramids
    SW = 256
    im = Image.new('RGBA', (SW, N), T)
    px = im.load()
    top, mid, low = (34, 40, 96), (150, 84, 96), (250, 170, 80)
    for y in range(N):
        t = y / (N - 1)
        a, b, u = (top, mid, t / 0.6) if t < 0.6 else (mid, low, (t - 0.6) / 0.4)
        c = tuple(int(a[i] + (b[i] - a[i]) * u) for i in range(3))
        c = tuple(v - v % 6 for v in c)       # banded: keeps the palette small
        for x in range(SW):
            px[x, y] = c + (255,)
    d = ImageDraw.Draw(im)
    sx, sy = 70, 46
    d.ellipse((sx - 9, sy - 9, sx + 9, sy + 9), fill=C(255, 220, 140))
    d.ellipse((sx - 6, sy - 6, sx + 6, sy + 6), fill=C(255, 244, 200))
    for cx, cy, w in ((30, 18, 40), (120, 12, 56), (180, 24, 36), (230, 16, 44), (95, 30, 30)):
        for k in range(-1, 2):
            d.line((cx - w // 2 + k * SW, cy, cx + w // 2 + k * SW, cy), fill=C(196, 120, 120), width=2)
            d.line((cx - w // 3 + k * SW + 6, cy + 3, cx + w // 3 + k * SW + 6, cy + 3), fill=C(170, 100, 110))
    for cx, h in ((40, 14), (58, 9), (150, 18), (172, 11), (215, 13)):
        for k in range(-1, 2):
            x = cx + k * SW
            d.polygon([(x - h, N - 1), (x, N - 1 - h), (x + h, N - 1)], fill=C(96, 56, 52))
            d.polygon([(x, N - 1 - h), (x + h, N - 1), (x + h // 3, N - 1)], fill=C(70, 40, 44))
    return im


# ---- assembly --------------------------------------------------------------------------------
def hud(col):
    return Image.new('RGBA', (1, N), col)


def build():
    imgs = []
    walls = [w() for w in WALLS]
    jw0, jw1 = jackal('walk0'), jackal('walk1')
    items = [
        ('JACKAL_WALK0', outline(jw0)), ('JACKAL_WALK1', outline(jw1)),
        ('JACKAL_ATTACK', outline(jackal('attack'))), ('JACKAL_HURT', outline(jackal('hurt'))),
        ('JACKAL_DEAD', outline(jackal('dead'))),
        ('CAT_WALK0', outline(cat('walk0'))), ('CAT_WALK1', outline(cat('walk1'))),
        ('CAT_POUNCE', outline(cat('pounce'))), ('CAT_DEAD', outline(cat('dead'))),
        ('MUMMY_WALK0', outline(mummy('walk0'))), ('MUMMY_WALK1', outline(mummy('walk1'))),
        ('MUMMY_ATTACK', outline(mummy('attack'))), ('MUMMY_DEAD', outline(mummy_dead())),
        ('SCARAB0', outline(scarab('walk0'))), ('SCARAB1', outline(scarab('walk1'))),
        ('SCARAB_DEAD', outline(scarab('dead'))),
        ('FALCON_IDLE', outline(falcon('idle'))), ('FALCON_SHOOT', outline(falcon('shoot'))),
        ('FALCON_DEAD', outline(falcon('dead'))),
        ('CHARIOT0', chariot(0)), ('CHARIOT1', chariot(1)), ('HORSE_RUN', horse_run()),
        ('CHARIOT_WRECK', chariot_wreck()),
        ('PHARAOH_IDLE', outline(pharaoh('idle'))), ('PHARAOH_CAST', outline(pharaoh('cast'))),
        ('PHARAOH_HURT', outline(pharaoh('hurt'))), ('PHARAOH_DEAD', outline(pharaoh('dead'))),
        ('ARROW', fx_arrow()), ('SPEAR_FLY', fx_spear()),
        ('ARROW_TAIL', fx_end_on(True)), ('ARROW_HEAD', fx_end_on(False)),
        ('SPEAR_TAIL', fx_end_on(True, True)), ('SPEAR_HEAD', fx_end_on(False, True)),
        ('BOLT0', fx_bolt(0)), ('BOLT1', fx_bolt(1)),
        ('ORB', fx_orb()), ('SPARK', fx_spark()), ('BLOOD', fx_blood()),
        ('ANKH', pk_ankh()), ('QUIVER', pk_quiver()), ('SPEARS', pk_spears()), ('KEY', pk_key()),
        ('PALM', dc_palm()), ('URN', dc_urn()), ('OBELISK', dc_obelisk()),
        ('BRAZIER0', dc_brazier(0)), ('BRAZIER1', dc_brazier(1)),
        ('CAT_STATUE', dc_cat_statue()), ('SARCOPHAGUS', dc_sarco()),
        ('SWORD_IDLE', fp_sword(False)), ('SWORD_SWING', fp_sword(True)),
        ('SPEAR_IDLE', fp_spear(False)), ('SPEAR_THRUST', fp_spear(True)),
        ('BOW_IDLE', fp_bow(False)), ('BOW_DRAW', fp_bow(True)),
        ('HUD_RED', hud(C(200, 30, 30))), ('HUD_GOLD', hud(GOLD)), ('HUD_DARK', hud(C(24, 20, 28))),
        ('HUD_WHITE', hud(C(240, 236, 224))), ('HUD_BLUE', hud(LAPIS)),
        ('SKY', sky()),
    ]
    return walls, items


def preview(walls, items, path):
    cells = [('W%d' % i, w) for i, w in enumerate(walls)] + items
    S = 2
    maxw = 1500
    x = y = 0
    rowh = 0
    placed = []
    for name, im in cells:
        w = im.size[0] * S
        if w < 40:
            w = 40
        if x + w + 8 > maxw:
            x = 0
            y += rowh + 6
            rowh = 0
        placed.append((name, im, x, y))
        x += w + 8
        rowh = max(rowh, N * S + 12)
    H = y + rowh + 6
    pv = Image.new('RGBA', (maxw, H), (255, 0, 255, 255))
    d = ImageDraw.Draw(pv)
    f = ImageFont.load_default()
    for name, im, px, py in placed:
        big = im.resize((im.size[0] * S, im.size[1] * S), Image.NEAREST)
        pv.alpha_composite(big, (px, py))
        d.text((px, py + N * S + 1), name, fill=(255, 255, 255, 255), font=f)
    pv.save(path)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    walls, items = build()
    seq = [('', w) for w in walls] + items
    rows = sum(im.size[0] for _, im in seq)
    atlas = Image.new('RGBA', (N, rows), T)
    r = 0
    lines = ['#pragma once', '// Generated by demos/85_egypt/make_assets.py - do not edit.',
             '#define A_WALLS 8']
    for name, im in seq:
        w = im.size[0]
        atlas.paste(im.transpose(Image.TRANSPOSE), (0, r))
        if name:
            lines.append('#define A_%s %d' % (name, r))
            lines.append('#define A_%s_W %d' % (name, w))
        r += w
    lines.append('#define A_ROWS %d' % rows)
    atlas.save(os.path.join(out, 'atlas.png'))
    with open(os.path.join(out, 'atlas.h'), 'w', newline='\n') as fh:
        fh.write('\n'.join(lines) + '\n')
    preview(walls, items, os.path.join(out, 'preview.png'))
    print('rows', rows)


if __name__ == '__main__':
    main()
