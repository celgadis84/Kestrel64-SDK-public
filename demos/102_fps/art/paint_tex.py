#!/usr/bin/env python3
"""Paints the first-person weapon textures (own work) at their final size, 16 colours each.

Every visible zone of a weapon gets its own small texture (32x32 .. 64x32 CI4) with the detail
painted in: panel lines, recesses, pins, stipple, edge wear, contact shadow. The geometry only
carries the silhouette. Run with the host Python (Pillow + numpy); writes art/tex/*.png.
"""
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'tex')
S = 4   # supersampling

# palette anchors
BLACK = (54, 56, 60)
BLACK_HI = (112, 116, 122)
BLACK_LO = (20, 21, 24)
FDE = (158, 136, 98)
FDE_HI = (202, 182, 144)
FDE_LO = (92, 76, 52)
STEEL = (120, 124, 132)
STEEL_HI = (200, 206, 214)
STEEL_LO = (40, 42, 48)
BRASS = (196, 158, 74)
RED = (214, 44, 32)
WHITE = (216, 216, 206)


class Cv:
    def __init__(self, w, h, seed):
        self.w, self.h = w, h
        self.a = np.zeros((h * S, w * S, 3), np.float64)
        self.r = np.random.default_rng(seed)

    def fill(self, c):
        self.a[:] = c
        return self

    def vgrad(self, c0, c1, y0=0, y1=None):
        y1 = self.h if y1 is None else y1
        a, b = int(y0 * S), int(y1 * S)
        t = np.linspace(0, 1, b - a)[:, None, None]
        self.a[a:b] = np.array(c0) * (1 - t) + np.array(c1) * t
        return self

    def hgrad(self, stops):
        """stops: [(x 0..1, colour)] across the width (a cylinder's shine)."""
        xs = np.linspace(0, 1, self.w * S)
        for c in range(3):
            v = np.interp(xs, [p for p, _ in stops], [k[c] for _, k in stops])
            self.a[:, :, c] = v
        return self

    def noise(self, amp, cell=4.0):
        gw, gh = max(2, int(self.w / cell) + 1), max(2, int(self.h / cell) + 1)
        g = self.r.random((gh, gw)).astype(np.float32)
        im = Image.fromarray(g, 'F').resize((self.w * S, self.h * S), Image.BICUBIC)
        self.a += (np.asarray(im, np.float64)[:, :, None] - 0.5) * amp * 2
        return self

    def rect(self, x0, y0, x1, y1, c, a=1.0):
        X0, Y0, X1, Y1 = int(x0 * S), int(y0 * S), int(x1 * S), int(y1 * S)
        self.a[Y0:Y1, X0:X1] = self.a[Y0:Y1, X0:X1] * (1 - a) + np.array(c) * a
        return self

    def circle(self, cx, cy, r, c, a=1.0):
        yy, xx = np.ogrid[:self.h * S, :self.w * S]
        m = (xx - cx * S) ** 2 + (yy - cy * S) ** 2 <= (r * S) ** 2
        self.a[m] = self.a[m] * (1 - a) + np.array(c) * a
        return self

    def recess(self, x0, y0, x1, y1, inner, lo, hi, t=0.75):
        """Sunken panel: shadowed top/left inside, lit bottom/right lip."""
        self.rect(x0, y0, x1, y1, inner)
        self.rect(x0, y0, x1, y0 + t, lo)
        self.rect(x0, y0, x0 + t, y1, lo)
        self.rect(x0, y1, x1 + t, y1 + t, hi)
        self.rect(x1, y0, x1 + t, y1 + t, hi)
        return self

    def raised(self, x0, y0, x1, y1, face, lo, hi, t=0.75):
        """Proud panel: lit top/left edge, shadow under it."""
        self.rect(x0, y0, x1, y1, face)
        self.rect(x0, y0, x1, y0 + t, hi)
        self.rect(x0, y0, x0 + t, y1, hi)
        self.rect(x0, y1, x1 + t, y1 + t, lo)
        self.rect(x1, y0, x1 + t, y1 + t, lo)
        return self

    def pin(self, cx, cy, r, face, lo, hi):
        self.circle(cx + 0.35, cy + 0.35, r + 0.3, hi)
        self.circle(cx - 0.2, cy - 0.2, r + 0.3, lo)
        self.circle(cx, cy, r, face)
        return self

    def edges(self, lo, hi, t=1.0, a=0.8):
        """Worked border: light catch along the top, contact shadow along the bottom."""
        self.rect(0, 0, self.w, t, hi, a)
        self.rect(0, self.h - t, self.w, self.h, lo, a)
        return self

    def wear(self, n, c, y=None, rw=(0.8, 3.0), rh=(0.3, 0.8), a=0.7):
        """Scuffs: short light dashes, along row y (edge) or anywhere."""
        for _ in range(n):
            w = self.r.uniform(*rw)
            h = self.r.uniform(*rh)
            x = self.r.uniform(0, self.w - w)
            yy = self.r.uniform(0, self.h - h) if y is None else self.r.uniform(y[0], y[1])
            self.rect(x, yy, x + w, yy + h, c, a)
        return self

    def save(self, name, colours=16):
        os.makedirs(OUT, exist_ok=True)
        rgb = np.clip(self.a, 0, 255).astype(np.uint8)
        im = Image.fromarray(rgb, 'RGB').resize((self.w, self.h), Image.BOX)
        q = im.quantize(colors=colours, method=Image.MEDIANCUT, dither=Image.NONE)
        q.convert('RGBA').save(os.path.join(OUT, name + '.png'))


def blk(w, h, seed):
    return Cv(w, h, seed).vgrad((74, 76, 81), (42, 44, 48)).noise(5, 5)


def upper_side():
    c = blk(64, 32, 1)
    c.rect(0, 0, 64, 3, (92, 95, 101))                                # top rounding catches the sky
    c.rect(0, 3, 64, 3.8, BLACK_LO)                                   # rail seam
    c.rect(0, 28.5, 64, 30, BLACK_LO).rect(0, 30, 64, 32, (34, 35, 39))        # joint to the lower
    # ejection port with its open cover and the bolt inside
    c.recess(25, 9, 45, 22, (26, 27, 30), BLACK_LO, BLACK_HI)
    c.rect(27, 11.5, 43, 19.5, (96, 98, 104)).rect(27, 11.5, 43, 13, (150, 154, 160))
    c.rect(32, 13, 39, 18, BRASS).rect(32, 13, 39, 14.5, (232, 202, 120))
    c.rect(25, 22.8, 45, 25.2, (66, 68, 73)).rect(25, 22.8, 45, 23.6, BLACK_HI)   # cover hanging open
    # forward assist boss
    c.pin(14, 14, 3.2, (72, 74, 78), BLACK_LO, BLACK_HI)
    c.circle(14, 14, 1.3, (36, 37, 40))
    # rear of the receiver: charging handle channel, pins
    c.recess(50, 6, 62, 10, (30, 31, 34), BLACK_LO, BLACK_HI, 0.5)
    c.pin(55, 22, 1.5, (86, 88, 94), BLACK_LO, BLACK_HI)
    c.pin(6, 23, 1.5, (86, 88, 94), BLACK_LO, BLACK_HI)
    # panel lines, machining steps
    c.rect(20, 3.8, 20.7, 28.5, BLACK_LO, 0.8).rect(20.7, 3.8, 21.2, 28.5, BLACK_HI, 0.5)
    c.rect(47.5, 3.8, 48.2, 28.5, BLACK_LO, 0.8).rect(48.2, 3.8, 48.7, 28.5, BLACK_HI, 0.5)
    c.wear(16, BLACK_HI, y=(0.2, 3), a=0.8).wear(6, (130, 134, 140), a=0.45)
    c.wear(8, BLACK_HI, y=(26, 28), a=0.6)
    c.save('upper_side')


def lower_side():
    c = blk(64, 32, 2)
    c.rect(0, 0, 64, 1.5, BLACK_LO).rect(0, 1.5, 64, 2.3, BLACK_HI, 0.6)
    # magazine well: proud panel, flared bottom
    c.raised(36, 4, 58, 28, (64, 66, 71), BLACK_LO, BLACK_HI)
    c.rect(38, 7, 56, 9, (44, 46, 50)).rect(38, 11, 56, 13, (44, 46, 50))
    c.rect(38, 23, 56, 28, (78, 80, 85))
    # selector with its white and red marks
    c.pin(16, 11, 3.5, (82, 84, 90), BLACK_LO, BLACK_HI)
    c.rect(15.3, 7.5, 16.7, 11, WHITE)
    c.rect(9, 6, 11, 7.2, WHITE).rect(21, 6, 23, 7.2, RED).rect(9, 15, 11, 16.2, RED)
    # roll marks
    for x, y, w in ((6, 21, 11), (6, 24, 8), (20, 22, 6)):
        c.rect(x, y, x + w, y + 1, (150, 152, 150), 0.8)
    c.pin(29, 8, 1.4, (96, 98, 104), BLACK_LO, BLACK_HI)
    c.pin(29, 19, 1.4, (96, 98, 104), BLACK_LO, BLACK_HI)
    c.wear(14, BLACK_HI, a=0.5).edges((24, 25, 28), (92, 96, 102), 0.8, 0.7)
    c.save('lower_side')


def rail():
    # one repeat is 16 texels: rib, recoil groove
    c = Cv(32, 16, 3).fill((58, 60, 64)).noise(4, 4)
    for i in range(2):
        x = i * 16
        c.rect(x + 2, 0, x + 10, 16, (88, 91, 97))
        c.rect(x + 2, 0, x + 3, 16, (146, 150, 156))
        c.rect(x + 10, 0, x + 11, 16, (24, 25, 28))
        c.rect(x + 11, 0, x + 16, 16, (34, 35, 38))
    c.rect(0, 0, 32, 2, (30, 31, 34)).rect(0, 14, 32, 16, (30, 31, 34))
    c.save('rail')


def hg_side():
    c = Cv(64, 32, 4).vgrad((176, 154, 114), (116, 98, 70)).noise(6, 5)
    c.rect(0, 0, 64, 2, FDE_HI, 0.8).rect(0, 30, 64, 32, FDE_LO)
    for x in (4, 20, 36, 52):                                         # slot rows
        for y in (6, 15):
            c.circle(x + 1.5, y + 2.5, 2.5, (32, 28, 22))
            c.circle(x + 8.5, y + 2.5, 2.5, (32, 28, 22))
            c.rect(x + 1.5, y, x + 8.5, y + 5, (32, 28, 22))
            c.rect(x + 1.5, y, x + 8.5, y + 1, (14, 12, 10))
            c.rect(x + 1.5, y + 5, x + 8.5, y + 5.7, FDE_HI)
    c.rect(0, 24, 64, 24.8, FDE_LO).rect(0, 24.8, 64, 25.5, FDE_HI, 0.7)
    for x in range(2, 64, 4):                                         # grip ribs along the bottom
        c.rect(x, 26, x + 1.5, 30, FDE_LO, 0.8)
    c.wear(16, (222, 208, 176), a=0.55).wear(10, (70, 62, 50), a=0.5)
    c.save('hg_side')


def hg_diag():
    c = Cv(32, 16, 5).vgrad((184, 162, 122), (130, 112, 80)).noise(6, 4)
    for x in (2, 12, 22):
        c.rect(x, 4, x + 7, 11, (40, 34, 26))
        c.rect(x, 4, x + 7, 5, (16, 14, 11))
        c.rect(x, 11, x + 7, 11.8, FDE_HI)
    c.wear(8, (222, 208, 176), a=0.5)
    c.save('hg_diag')


def mag():
    c = Cv(32, 64, 6).hgrad([(0, (118, 100, 72)), (0.3, FDE), (0.6, (168, 146, 106)), (1, (104, 88, 62))])
    c.noise(5, 5)
    for x in (7, 15, 23):                                             # long ribs
        c.rect(x, 12, x + 1.5, 56, FDE_HI, 0.7)
        c.rect(x + 1.5, 12, x + 3, 56, FDE_LO, 0.8)
    for y in (20, 30, 40):                                            # witness windows
        c.recess(11, y, 21, y + 5, (46, 38, 28), (20, 16, 12), FDE_HI, 0.6)
    c.rect(0, 0, 32, 8, (76, 66, 50)).rect(0, 8, 32, 9, FDE_LO)       # lips area, in the well
    c.rect(0, 58, 32, 64, (96, 82, 58)).rect(0, 58, 32, 59, FDE_HI)   # base plate
    c.wear(14, (226, 212, 180), a=0.6).wear(6, (60, 52, 40), a=0.5)
    c.save('mag')


def grip():
    c = Cv(32, 32, 7).vgrad((168, 146, 106), (108, 92, 66)).noise(5, 3)
    for y in range(3, 30, 3):                                         # stipple
        for x in range(2 + (y // 3) % 2 * 2, 32, 4):
            c.circle(x, y, 0.9, (80, 66, 46))
            c.circle(x - 0.4, y - 0.5, 0.45, FDE_HI)
    c.rect(0, 0, 32, 1.5, FDE_HI, 0.7).rect(0, 30, 32, 32, FDE_LO)
    c.save('grip')


def stock():
    c = Cv(64, 32, 8).vgrad((170, 148, 108), (104, 88, 62)).noise(6, 6)
    c.raised(6, 5, 44, 17, (166, 144, 106), FDE_LO, FDE_HI)           # cheek panel
    for x in range(9, 42, 5):
        c.rect(x, 7, x + 2.5, 15, (120, 102, 74))
        c.rect(x, 7, x + 2.5, 7.7, FDE_LO)
    c.recess(8, 21, 26, 26, (70, 58, 42), FDE_LO, FDE_HI, 0.6)        # sling slot
    c.pin(36, 24, 2.6, STEEL, (30, 28, 24), STEEL_HI)                 # QD cup
    c.circle(36, 24, 1.2, (28, 26, 22))
    c.rect(48, 0, 64, 32, (66, 58, 46)).rect(48, 0, 48.8, 32, FDE_HI, 0.7)
    for y in range(2, 32, 4):                                         # rubber pad ribs
        c.rect(50, y, 64, y + 2, (42, 38, 32))
    c.wear(16, (226, 212, 180), a=0.55).edges(FDE_LO, FDE_HI, 0.8, 0.7)
    c.save('stock')


def barrel():
    Cv(32, 16, 9).hgrad([(0, (70, 72, 80)), (0.25, (168, 172, 180)), (0.4, (214, 218, 224)),
                         (0.6, (96, 98, 106)), (1, (56, 58, 64))]).noise(3, 4).save('barrel')


def muzzle():
    c = Cv(32, 32, 10).vgrad((84, 86, 92), (44, 46, 50)).noise(4, 3)
    for x in (4, 13, 22):
        c.rect(x, 5, x + 6, 22, (14, 14, 16))
        c.rect(x, 5, x + 6, 6, (6, 6, 8))
        c.rect(x, 22, x + 6, 23, (120, 124, 130))
    c.rect(0, 24, 32, 26, BLACK_LO).rect(0, 26, 32, 27, BLACK_HI, 0.8)
    c.wear(8, BLACK_HI, a=0.55)
    c.save('muzzle')


def dark():
    c = Cv(32, 32, 11).vgrad((70, 72, 77), (34, 35, 39)).noise(6, 3)
    c.wear(12, BLACK_HI, a=0.5).edges(BLACK_LO, BLACK_HI, 1.0, 0.7)
    c.save('dark')


def optic():
    c = blk(32, 32, 12)
    c.raised(3, 4, 29, 22, (62, 64, 69), BLACK_LO, BLACK_HI)
    c.pin(9, 13, 3.0, (92, 94, 100), BLACK_LO, BLACK_HI)              # adjustment turret
    c.rect(8.4, 10.5, 9.6, 15.5, BLACK_LO)
    c.rect(16, 8, 27, 9, WHITE, 0.8).rect(16, 11, 24, 12, WHITE, 0.6)
    c.rect(0, 25, 32, 32, (34, 35, 39)).rect(0, 25, 32, 26, BLACK_HI, 0.7)
    c.wear(8, BLACK_HI, a=0.5)
    c.save('optic')


def lens():
    c = Cv(16, 16, 13).vgrad((150, 22, 20), (130, 18, 18))
    c.circle(8, 8, 7, (214, 44, 34)).circle(8, 8, 4.4, (255, 104, 70)).circle(8, 8, 2, (255, 236, 214))
    c.save('lens')


def glove():
    # u around the hand, v from the knuckles to the wrist
    c = Cv(32, 32, 14).vgrad((74, 72, 66), (52, 50, 46)).noise(6, 4)
    for x in (2, 10, 18, 26):                                         # knuckle pads
        c.raised(x, 3, x + 5.5, 10, (96, 92, 82), (30, 28, 25), (146, 140, 124))
    c.rect(0, 12, 32, 12.8, (28, 26, 24)).rect(0, 12.8, 32, 13.4, (130, 124, 108), 0.7)
    c.raised(6, 16, 26, 25, (88, 84, 74), (30, 28, 25), (136, 130, 114))
    for x in range(8, 25, 3):                                         # stitching
        c.rect(x, 26.5, x + 1.6, 27.2, (170, 162, 138))
    c.wear(10, (140, 134, 118), a=0.5)
    c.save('glove')


def finger():
    c = Cv(16, 32, 15).hgrad([(0, (58, 56, 50)), (0.4, (92, 88, 78)), (1, (50, 48, 44))]).noise(5, 3)
    for y in (9, 20):                                                 # joints
        c.rect(0, y, 16, y + 1, (30, 28, 25)).rect(0, y + 1, 16, y + 1.6, (140, 134, 118), 0.7)
    c.rect(0, 27, 16, 32, (112, 106, 92)).rect(0, 27, 16, 27.7, (32, 30, 27))    # finger tip
    c.save('finger')


def cuff():
    c = Cv(32, 16, 16).vgrad((70, 76, 56), (40, 44, 32)).noise(5, 3)
    c.rect(0, 2, 32, 3, (26, 28, 22)).rect(0, 13, 32, 14, (26, 28, 22))
    c.recess(11, 5, 21, 11, (34, 36, 28), (20, 22, 16), (116, 122, 96), 0.6)   # velcro tab
    c.save('cuff')


def sleeve():
    c = Cv(64, 32, 17).vgrad((122, 120, 88), (88, 86, 62)).noise(10, 6)
    r = c.r
    for col, n, sz in (((88, 96, 60), 18, (6, 15)), ((142, 128, 92), 13, (5, 12)), ((58, 54, 40), 14, (3, 9))):
        for _ in range(n):                                            # camouflage blotches
            x, y, w = r.uniform(0, 64), r.uniform(0, 32), r.uniform(*sz)
            c.circle(x, y, w / 2, col)
            c.circle(x + w * 0.6, y + r.uniform(-2, 2), w / 3, col)
    c.noise(5, 2)
    for y in (0, 15):                                                 # fabric folds
        c.rect(0, y, 64, y + 1, (44, 44, 32), 0.5)
    c.save('sleeve', 16)


def pump():
    c = Cv(32, 32, 20).vgrad((58, 60, 64), (34, 35, 39)).noise(3, 4)
    for y in range(3, 30, 4):                                         # grip ribs
        c.rect(0, y, 32, y + 1.6, (86, 88, 94)).rect(0, y + 1.6, 32, y + 2.5, BLACK_LO)
    c.rect(0, 0, 3, 32, BLACK_LO, 0.7).rect(29, 0, 32, 32, BLACK_LO, 0.7)
    c.wear(8, BLACK_HI, a=0.5)
    c.save('pump')


def shell():
    c = Cv(32, 32, 21).vgrad((46, 48, 44), (28, 30, 28)).noise(3, 4)
    for x in (2, 12.5, 23):                                           # three shells on the carrier
        c.rect(x, 3, x + 7.5, 22, (168, 34, 28)).rect(x, 3, x + 2.5, 22, (222, 76, 60))
        c.rect(x + 5.5, 3, x + 7.5, 22, (104, 20, 18))
        c.rect(x, 22, x + 7.5, 29, BRASS).rect(x, 22, x + 2.5, 29, (236, 208, 128))
        c.rect(x, 22, x + 7.5, 22.7, (92, 66, 26))
    c.rect(0, 12, 32, 15, (38, 40, 38))                               # elastic band across them
    c.rect(0, 12, 32, 12.6, (88, 92, 86))
    c.save('shell')


def scope():
    c = Cv(64, 16, 22).hgrad([(0, (40, 42, 46)), (0.3, (98, 102, 110)), (0.42, (150, 154, 160)),
                              (0.6, (70, 72, 78)), (1, (34, 35, 39))]).noise(3, 4)
    for y in (3, 12):
        c.rect(0, y, 64, y + 0.7, BLACK_LO, 0.8)
    c.rect(20, 6, 44, 7, WHITE, 0.7).rect(20, 9, 34, 9.8, WHITE, 0.5)
    c.save('scope')


def scope_end():
    c = Cv(16, 16, 23).fill((22, 23, 26))
    c.circle(8, 8, 7.2, (70, 72, 78)).circle(8, 8, 6, (20, 40, 72))
    c.circle(8, 8, 4.4, (42, 92, 150)).circle(6, 6, 1.8, (190, 220, 240), 0.8)
    c.save('scope_end')


def jacket():
    c = Cv(32, 32, 24).hgrad([(0, (40, 42, 46)), (0.35, (112, 116, 122)), (0.6, (66, 68, 74)),
                              (1, (32, 33, 37))]).noise(3, 4)
    for j, y in enumerate(range(3, 31, 6)):                           # cooling holes, staggered
        for x in range(2 + 4 * (j & 1), 31, 8):
            c.pin(x + 2, y, 1.7, (14, 15, 17), (80, 83, 90), BLACK_LO)
    c.save('jacket')


def box():
    c = Cv(32, 32, 25).vgrad((98, 106, 70), (60, 66, 44)).noise(5, 4)
    c.rect(0, 0, 32, 4, (116, 124, 84)).rect(0, 4, 32, 4.8, (34, 38, 26))
    c.raised(4, 8, 28, 26, (82, 90, 60), (36, 40, 28), (134, 142, 98))
    for x in (8, 12, 16, 20):                                         # stencilled markings
        c.rect(x, 12, x + 2.4, 15, (226, 216, 150))
    c.rect(8, 18, 24, 19.2, (226, 216, 150)).rect(8, 21, 19, 22.2, (226, 216, 150))
    c.rect(13, 1, 19, 7, (46, 50, 36)).rect(13, 1, 19, 1.8, (168, 176, 130))   # latch
    c.wear(10, (158, 164, 120), a=0.6)
    c.save('box')


def belt():
    c = Cv(32, 16, 26).fill((30, 30, 28))
    for x in range(1, 31, 5):                                         # rounds side by side
        c.rect(x, 1, x + 3.6, 14, BRASS).rect(x, 1, x + 1.3, 14, (238, 210, 130))
        c.rect(x, 1, x + 3.6, 4, (152, 90, 40))
    c.rect(0, 7, 32, 9, (62, 64, 66)).rect(0, 7, 32, 7.5, (130, 134, 140))    # links
    c.save('belt')


def slide():
    c = blk(64, 32, 27)
    c.rect(0, 0, 64, 3, (104, 107, 113)).rect(0, 3, 64, 3.8, BLACK_LO)
    c.rect(0, 28.5, 64, 32, (30, 31, 35)).rect(0, 28, 64, 28.6, BLACK_HI, 0.7)
    for x in range(48, 62, 3):                                        # rear serrations
        c.rect(x, 5, x + 1.5, 27, BLACK_LO).rect(x + 1.5, 5, x + 2.1, 27, BLACK_HI, 0.7)
    c.recess(20, 6, 38, 20, (26, 27, 30), BLACK_LO, BLACK_HI)         # ejection port, barrel hood
    c.rect(22, 8.5, 36, 17.5, (120, 124, 130)).rect(22, 8.5, 36, 10, (180, 184, 190))
    c.rect(6, 22, 26, 22.8, WHITE, 0.7).rect(6, 25, 18, 25.7, WHITE, 0.5)
    c.pin(42, 22, 1.6, (84, 86, 92), BLACK_LO, BLACK_HI)
    c.wear(16, BLACK_HI, y=(0.2, 3), a=0.8).wear(8, (132, 136, 142), a=0.4)
    c.save('slide')


def frame():
    c = Cv(32, 16, 28).vgrad((62, 64, 66), (36, 37, 40)).noise(4, 3)
    c.recess(5, 3, 15, 11, (40, 41, 44), BLACK_LO, BLACK_HI, 0.6)
    c.pin(22, 7, 1.7, (108, 112, 118), BLACK_LO, BLACK_HI)
    c.rect(0, 13, 32, 16, (28, 29, 32))
    c.save('frame')


def tint(names, mul, suffix):
    """Another furniture colour: same paint, its palette scaled."""
    for n in names:
        im = np.asarray(Image.open(os.path.join(OUT, n + '.png')).convert('RGBA'), np.float64).copy()
        im[:, :, :3] = np.clip(im[:, :, :3] * np.array(mul), 0, 255)
        Image.fromarray(im.astype(np.uint8), 'RGBA').save(os.path.join(OUT, n + suffix + '.png'))


def main():
    for f in (upper_side, lower_side, rail, hg_side, hg_diag, mag, grip, stock, barrel, muzzle, dark, optic, lens,
              glove, finger, cuff, sleeve, pump, shell, scope, scope_end, jacket, box, belt, slide, frame):
        f()
    tint(('hg_side', 'hg_diag', 'grip', 'stock'), (0.52, 0.66, 0.62), '_od')
    print('ok', len(os.listdir(OUT)))


if __name__ == '__main__':
    sys.exit(main())
