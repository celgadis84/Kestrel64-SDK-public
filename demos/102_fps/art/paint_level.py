#!/usr/bin/env python3
"""Paints the level textures of the FPS demo (own work), 16 colours each, tileable where they tile.

Same idea as paint_tex.py: every surface is one small CI4 texture with its detail painted in.
Light is not painted: it comes from the vertex colours make_level.py computes.
Run with the host Python (Pillow + numpy); writes art/level_tex/*.png.
"""
import os

import numpy as np

import paint_tex as pt

pt.OUT = os.path.join(pt.HERE, 'level_tex')
S = pt.S


class T(pt.Cv):
    def pn(self, amp, cell):
        """Periodic noise: filtered in the frequency domain, so the texture tiles."""
        h, w = self.a.shape[:2]
        f = np.fft.fft2(self.r.normal(size=(h, w)))
        fy, fx = np.fft.fftfreq(h)[:, None] * h / self.h, np.fft.fftfreq(w)[None, :] * w / self.w
        sig = 1.0 / max(cell, 0.5)
        n = np.real(np.fft.ifft2(f * np.exp(-(fx * fx + fy * fy) / (2 * sig * sig * 0.25))))
        n /= max(n.std(), 1e-9)
        self.a += n[:, :, None] * amp
        return self

    def px(self, x0, y0, x1, y1, c, a=1.0):
        """Rectangle in texels, wrapping around the texture edges."""
        h, w = self.a.shape[:2]
        c = np.array(c, np.float64)
        for iy in range(int(y0 * S), int(y1 * S)):
            for ix in range(int(x0 * S), int(x1 * S)):
                p = self.a[iy % h, ix % w]
                self.a[iy % h, ix % w] = p + (c - p) * a
        return self

    def speck(self, n, c, a=0.6, r=1.0):
        for _ in range(n):
            x, y = self.r.uniform(0, self.w), self.r.uniform(0, self.h)
            s = self.r.uniform(0.5, 1.0) * r
            self.px(x, y, x + s, y + s, c, a)
        return self

    def blotch(self, n, c, rmin, rmax, a=0.25):
        h, w = self.a.shape[:2]
        yy, xx = np.mgrid[0:h, 0:w]
        c = np.array(c, np.float64)
        for _ in range(n):
            cx, cy, r = self.r.uniform(0, w), self.r.uniform(0, h), self.r.uniform(rmin, rmax) * S
            dx = np.minimum(np.abs(xx - cx), w - np.abs(xx - cx))
            dy = np.minimum(np.abs(yy - cy), h - np.abs(yy - cy))
            k = np.clip(1.0 - (dx * dx + dy * dy) / (r * r), 0, 1)[:, :, None] * a
            self.a += (c - self.a) * k
        return self

    def streak(self, n, c, a=0.3, y0=0.0, ylen=(8, 40), wid=(0.5, 2.0)):
        for _ in range(n):
            x, w_ = self.r.uniform(0, self.w), self.r.uniform(*wid)
            l = self.r.uniform(*ylen)
            for i in range(int(l)):
                self.px(x, y0 + i, x + w_, y0 + i + 1, c, a * (1.0 - i / l))
        return self


def asphalt():
    t = T(64, 64, 11).fill((84, 84, 88)).pn(9, 3).pn(7, 1)
    t.blotch(5, (66, 66, 70), 8, 18, 0.5).speck(90, (126, 124, 120), 0.6).speck(60, (52, 52, 56), 0.7)
    t.save('asphalt')


def paint_y():
    t = T(32, 32, 12).fill((208, 172, 58)).pn(14, 2).speck(40, (88, 86, 84), 0.8, 2.0).blotch(3, (120, 108, 74), 4, 8, 0.6)
    t.save('paint_y')


def paint_w():
    t = T(32, 32, 13).fill((206, 206, 198)).pn(12, 2).speck(40, (90, 90, 92), 0.8, 2.0).blotch(3, (130, 130, 126), 4, 8, 0.6)
    t.save('paint_w')


def conc_wall():
    t = T(64, 64, 14).fill((152, 150, 142)).pn(7, 4).pn(4, 1)
    t.streak(10, (92, 90, 84), 0.35, y0=2, ylen=(14, 50)).blotch(5, (122, 120, 112), 6, 16, 0.4)
    t.px(0, 0, 64, 1.5, (84, 82, 78)).px(0, 0, 1.5, 64, (84, 82, 78))
    t.px(0, 1.5, 64, 2.5, (182, 180, 172), 0.7).px(1.5, 0, 2.5, 64, (182, 180, 172), 0.7)
    for (x, y) in ((12, 12), (52, 12), (12, 52), (52, 52)):
        t.px(x, y, x + 3, y + 3, (78, 76, 72)).px(x, y, x + 3, y + 1, (60, 58, 56))
    t.save('conc_wall')


def conc_floor():
    t = T(64, 64, 15).fill((132, 132, 126)).pn(7, 5).pn(5, 1)
    t.blotch(4, (98, 98, 94), 6, 14, 0.6).blotch(2, (70, 68, 66), 4, 9, 0.7).speck(50, (160, 158, 150), 0.5)
    t.px(0, 0, 64, 1, (72, 72, 70)).px(0, 0, 1, 64, (72, 72, 70))
    t.save('conc_floor')


def corrugated(name, col, seed, rust):
    t = T(64, 64, seed).fill(col)
    h, w = t.a.shape[:2]
    x = np.arange(w)[None, :, None] / S
    t.a *= 0.93 + 0.10 * (0.5 + 0.5 * np.sin(x * 2 * np.pi / 8.0))
    t.a[:, ::8 * S] *= 0.84
    t.pn(4, 3)
    if rust:
        t.streak(12, (106, 70, 44), 0.5, y0=30, ylen=(12, 34), wid=(0.5, 3))
        t.streak(5, (66, 58, 52), 0.5, y0=0, ylen=(10, 26), wid=(1, 3))
    t.px(0, 31, 64, 33, tuple(c * 0.5 for c in col)).px(0, 33, 64, 34, tuple(min(c * 1.25, 255) for c in col))
    for x_ in range(4, 64, 16):
        t.px(x_, 30, x_ + 2, 32, (46, 46, 50))
    t.save(name)


def brick():
    t = T(64, 64, 18).fill((116, 112, 104))
    rows, bh, bw = 8, 8, 16
    for r in range(rows):
        off = 0 if r % 2 else bw // 2
        for i in range(-1, 5):
            base = np.array((142, 82, 62), np.float64) + t.r.normal(0, 4, 3) + (t.r.uniform(-16, 16),) * 3
            t.px(i * bw + off + 0.75, r * bh + 0.75, (i + 1) * bw + off - 0.25, (r + 1) * bh - 0.25, tuple(base))
    t.pn(5, 1).speck(50, (88, 56, 46), 0.6).blotch(4, (98, 82, 74), 5, 14, 0.4)
    t.save('brick')


def roof():
    t = T(64, 64, 19).fill((76, 74, 72)).pn(9, 1).pn(5, 4).speck(120, (112, 108, 100), 0.7).speck(80, (46, 44, 44), 0.7)
    t.save('roof')


def plaster():
    t = T(64, 64, 20).fill((194, 190, 172)).pn(3, 4).pn(2, 1)
    t.rect(0, 40, 64, 64, (100, 118, 106)).rect(0, 40, 64, 41, (64, 76, 70)).rect(0, 41, 64, 42, (150, 158, 146))
    t.px(0, 42, 64, 62, (108, 124, 112), 0.25).pn(2, 3)
    t.px(0, 60, 64, 64, (46, 46, 48)).px(0, 59.5, 64, 60, (120, 122, 118))
    t.streak(6, (138, 134, 120), 0.3, y0=0, ylen=(6, 22)).speck(20, (78, 80, 74), 0.5)
    t.save('plaster')


def tile():
    t = T(64, 64, 21).fill((120, 118, 108))
    for y in range(4):
        for x in range(4):
            c = (156, 152, 134) if (x + y) & 1 else (104, 112, 106)
            b = t.r.uniform(-7, 7)
            t.px(x * 16 + 0.5, y * 16 + 0.5, (x + 1) * 16 - 0.5, (y + 1) * 16 - 0.5, tuple(v + b for v in c))
    t.pn(3, 2).speck(50, (76, 74, 68), 0.5).blotch(3, (92, 88, 78), 6, 14, 0.35)
    t.save('tile')


def ceil_tile():
    t = T(64, 64, 22).fill((206, 204, 194)).pn(3, 1)
    for y in range(0, 64, 4):
        for x in range(0, 64, 4):
            t.px(x + (y % 8) * 0.25 + 1, y + 1, x + (y % 8) * 0.25 + 2, y + 2, (154, 152, 142), 0.7)
    t.px(0, 0, 64, 1.5, (116, 114, 106)).px(0, 0, 1.5, 64, (116, 114, 106))
    t.blotch(2, (176, 160, 124), 5, 11, 0.45)
    t.save('ceil_tile')


def light_panel():
    t = T(32, 32, 23).fill((250, 250, 240))
    for x in range(2, 30, 4):
        t.px(x, 2, x + 1, 30, (214, 214, 204))
    t.px(0, 0, 32, 2, (140, 140, 134)).px(0, 30, 32, 32, (140, 140, 134)).px(0, 0, 2, 32, (140, 140, 134)).px(30, 0, 32, 32, (140, 140, 134))
    t.save('light_panel')


def window():
    t = T(64, 64, 24).vgrad((78, 104, 130), (34, 46, 62)).pn(2, 3)
    for k in range(-20, 60, 22):
        for i in range(70):
            t.px(k + i * 0.55, i, k + i * 0.55 + 7, i + 1, (150, 176, 196), 0.28)
    t.px(0, 0, 64, 4, (190, 190, 182)).px(0, 60, 64, 64, (170, 170, 160)).px(0, 0, 4, 64, (190, 190, 182)).px(60, 0, 64, 64, (190, 190, 182))
    t.px(30, 0, 34, 64, (176, 176, 168)).px(0, 30, 64, 33, (176, 176, 168))
    t.px(4, 4, 60, 5, (70, 70, 70)).px(4, 4, 5, 60, (70, 70, 70))
    t.save('window')


def window_int():
    t = T(64, 64, 25).vgrad((206, 226, 244), (162, 188, 208)).pn(2, 4)
    t.px(0, 0, 64, 4, (150, 150, 144)).px(0, 60, 64, 64, (136, 136, 130)).px(0, 0, 4, 64, (150, 150, 144)).px(60, 0, 64, 64, (150, 150, 144))
    t.px(30, 0, 34, 64, (140, 140, 134)).px(0, 30, 64, 33, (140, 140, 134))
    t.save('window_int')


def door(name, col, seed):
    t = T(32, 64, seed).fill(col).pn(3, 3)
    hi = tuple(min(c * 1.25, 255) for c in col)
    lo = tuple(c * 0.55 for c in col)
    t.px(0, 0, 32, 1.5, lo).px(0, 62.5, 32, 64, lo).px(0, 0, 1.5, 64, lo).px(30.5, 0, 32, 64, lo)
    t.px(8, 7, 24, 22, (58, 78, 96)).px(8, 7, 24, 8, lo).px(8, 7, 9, 22, lo).px(8, 22, 24, 23, hi).px(9, 8, 23, 12, (130, 156, 176), 0.5)
    t.px(4, 50, 28, 62, (130, 132, 134)).px(4, 50, 28, 51, (176, 178, 180))
    t.px(25, 31, 29, 34, (196, 190, 160)).px(25, 34, 29, 35, (70, 66, 56))
    t.streak(5, (86, 84, 76), 0.25, y0=24, ylen=(8, 26))
    t.save(name)


def steel(name, col, seed, wear):
    t = T(32, 32, seed).fill(col).pn(5, 3).pn(3, 1)
    t.speck(wear, (60, 60, 62), 0.6, 2.0).speck(wear // 2, tuple(min(c * 1.4, 255) for c in col), 0.5)
    t.save(name)


def grate():
    t = T(32, 32, 26).fill((54, 54, 56))
    for y in range(0, 32, 8):
        t.px(0, y, 32, y + 2, (98, 98, 94)).px(0, y + 2, 32, y + 3, (70, 70, 70))
    for x in range(0, 32, 8):
        t.px(x, 0, x + 2, 32, (108, 108, 104)).px(x + 2, 0, x + 3, 32, (70, 70, 70))
    t.pn(4, 3)
    t.save('grate')


def deck():
    # underside of the roof: wide sheets, low contrast, so it stays calm without mipmaps
    t = T(64, 64, 41).fill((128, 130, 126)).pn(6, 4).pn(3, 2)
    for x in range(0, 64, 32):
        t.px(x, 0, x + 1.5, 64, (104, 106, 104)).px(x + 1.5, 0, x + 2.5, 64, (146, 148, 144))
    t.px(0, 0, 64, 1.5, (104, 106, 104))
    t.blotch(3, (114, 110, 102), 7, 14, 0.35)
    t.save('deck')


def facade():
    # distant office block: bands of windows, a few of them lit
    t = T(32, 32, 42).fill((150, 150, 150)).pn(6, 3)
    for y in range(2, 32, 8):
        t.px(0, y + 5, 32, y + 6, (112, 112, 112))
        for x in range(2, 32, 8):
            lit = t.r.random() < 0.18
            c = (232, 214, 150) if lit else (54, 66, 82)
            t.px(x, y, x + 5, y + 4, c).px(x, y, x + 5, y + 1, (36, 42, 52))
    t.save('facade')


def uprights():
    t = T(32, 32, 27).fill((48, 86, 150)).pn(4, 3)
    for y in range(2, 32, 8):
        t.px(10, y, 14, y + 4, (16, 22, 36)).px(18, y, 22, y + 4, (16, 22, 36))
    t.px(0, 0, 3, 32, (82, 122, 186)).px(29, 0, 32, 32, (26, 48, 90))
    t.speck(30, (120, 126, 130), 0.5, 1.5)
    t.save('rack_up')


def beam():
    t = T(32, 32, 28).fill((214, 118, 34)).pn(5, 3).px(0, 0, 32, 3, (240, 158, 74)).px(0, 28, 32, 32, (132, 66, 20))
    t.speck(30, (92, 62, 40), 0.6, 2).px(4, 13, 7, 18, (44, 30, 20)).px(25, 13, 28, 18, (44, 30, 20))
    t.save('rack_beam')


def hazard():
    t = T(32, 32, 29).fill((222, 182, 44))
    h, w = t.a.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w]
    t.a[((xx + yy) / S / 16.0).astype(int) % 2 == 1] = (34, 34, 36)
    t.pn(8, 2).speck(30, (110, 106, 96), 0.7, 2.0)
    t.save('hazard')


def wood():
    t = T(64, 32, 30).fill((150, 104, 64))
    h, w = t.a.shape[:2]
    y = np.arange(h)[:, None, None] / S
    t.a *= 0.9 + 0.12 * np.sin(y * 1.7 + 2.0 * np.sin(y * 0.31))
    t.pn(4, 3).speck(14, (92, 60, 38), 0.6, 2.0)
    t.save('wood')


def cabinet():
    t = T(32, 64, 31).fill((122, 130, 126)).pn(3, 3)
    for y in (2, 22, 42):
        t.px(2, y, 30, y + 18, (138, 146, 142)).px(2, y, 30, y + 1, (182, 188, 184)).px(2, y + 17, 30, y + 18, (72, 78, 76))
        t.px(12, y + 7, 20, y + 10, (56, 58, 58)).px(13, y + 3, 19, y + 6, (216, 212, 190))
    t.save('cabinet')


def locker():
    t = T(32, 64, 32).fill((70, 92, 110)).pn(3, 3)
    t.px(15, 0, 17, 64, (30, 40, 50))
    for x in (0, 17):
        for y in range(6, 18, 3):
            t.px(x + 4, y, x + 12, y + 1.5, (34, 44, 54))
        t.px(x + 11, 30, x + 13, 38, (190, 190, 180))
    t.px(0, 0, 32, 1.5, (112, 132, 148)).px(0, 62, 32, 64, (40, 52, 62))
    t.speck(18, (130, 130, 124), 0.5, 1.5)
    t.save('locker')


def monitor():
    t = T(32, 32, 33).fill((52, 54, 56))
    t.px(3, 3, 29, 26, (12, 26, 18))
    for y in range(6, 24, 3):
        n = t.r.uniform(8, 22)
        t.px(5, y, 5 + n, y + 1.5, (92, 224, 132))
    t.px(13, 27, 19, 29, (118, 120, 122))
    t.save('monitor')


def cardboard():
    t = T(32, 32, 34).fill((172, 134, 88)).pn(5, 3)
    t.px(14, 0, 18, 32, (204, 184, 140)).px(0, 15, 32, 16, (116, 86, 54)).speck(24, (130, 96, 62), 0.5)
    t.px(4, 4, 11, 9, (54, 44, 36), 0.8).px(22, 22, 28, 28, (54, 44, 36), 0.8)
    t.save('cardboard')


def sandbag():
    t = T(64, 32, 35).fill((60, 62, 42))
    for r in range(3):
        off = 0 if r & 1 else 16
        h_ = 32 / 3.0
        for i in range(-1, 3):
            x0, y0 = i * 32 + off, r * h_
            for k in range(11):                       # bulging bag: brighter across the middle
                u = k / 10.0
                c = 92 + 54 * (1.0 - abs(u - 0.5) * 2.0)
                t.px(x0 + 1, y0 + k * h_ / 11.0, x0 + 31, y0 + (k + 1) * h_ / 11.0, (c * 0.98, c, c * 0.72))
    t.pn(5, 1).speck(30, (40, 42, 28), 0.6, 1.5)
    t.save('sandbag')


def main():
    asphalt(); paint_y(); paint_w(); conc_wall(); conc_floor()
    corrugated('corr_ext', (94, 110, 124), 16, True)
    corrugated('corr_int', (146, 148, 144), 17, False)
    deck()
    facade()
    brick(); roof(); plaster(); tile(); ceil_tile(); light_panel(); window(); window_int()
    door('door', (92, 112, 100), 36)
    door('door_x', (84, 96, 106), 37)
    steel('steel_dk', (70, 72, 76), 40, 26)
    steel('steel_x', (74, 76, 82), 41, 26)
    steel('steel_y', (212, 172, 44), 42, 40)
    steel('truss', (92, 98, 104), 43, 20)
    grate(); uprights(); beam(); hazard(); wood(); cabinet(); locker(); monitor(); cardboard(); sandbag()


if __name__ == '__main__':
    main()
