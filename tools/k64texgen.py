#!/usr/bin/env python3
# kestrel64-sdk — procedural textures (own, deterministic): building facades, bricks, roads,
# pavements, grass, roofs, bark, leaves, wheels. Writes small power-of-two PNGs (32x32 unless
# noted) meant for `k64bake.py tex --format rgba16 [--mips]`; tiles wrap seamlessly.
#
#   python tools/k64texgen.py OUTDIR [NAME ...]      (no names: all of them)
#
# Every texture comes from a fixed seed, so the output is identical on every run.
import os
import sys

import numpy as np
from PIL import Image

S = 32


def rng(seed):
    return np.random.default_rng(seed)


def noise(r, w, h, scale):
    """Tileable value noise: random lattice of w/scale x h/scale, bilinear, wrapping."""
    gw, gh = max(1, w // scale), max(1, h // scale)
    g = r.random((gh, gw))
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float32)
    fx, fy = xs * gw / w, ys * gh / h
    x0, y0 = fx.astype(int), fy.astype(int)
    tx, ty = fx - x0, fy - y0
    tx, ty = tx * tx * (3 - 2 * tx), ty * ty * (3 - 2 * ty)
    x1, y1 = (x0 + 1) % gw, (y0 + 1) % gh
    a = g[y0 % gh, x0 % gw] * (1 - tx) + g[y0 % gh, x1] * tx
    b = g[y1, x0 % gw] * (1 - tx) + g[y1, x1] * tx
    return a * (1 - ty) + b * ty


def fbm(r, w, h, octaves=3, base=8):
    out = np.zeros((h, w), np.float32)
    amp, tot, sc = 1.0, 0.0, base
    for _ in range(octaves):
        out += amp * noise(r, w, h, max(1, sc))
        tot += amp
        amp *= 0.5
        sc //= 2
    return out / tot


def rgb(img, col, k=None):
    """Fill colour `col` modulated by k (h x w, around 1.0)."""
    c = np.array(col, np.float32)
    if k is None:
        return np.broadcast_to(c, img.shape[:2] + (3,)).copy()
    return c[None, None, :] * k[:, :, None]


def to_img(a, alpha=None):
    a = np.clip(a, 0, 255).astype(np.uint8)
    if alpha is None:
        return Image.fromarray(a, 'RGB')
    return Image.fromarray(np.dstack([a, np.clip(alpha, 0, 255).astype(np.uint8)]), 'RGBA')


# ---- the textures ------------------------------------------------------------------------

def brick():
    """Running bond: 4 courses of 8-texel-tall bricks, 16 wide, 1-texel mortar."""
    r = rng(1)
    a = np.zeros((S, S, 3), np.float32)
    n = fbm(r, S, S, 2, 4)
    for y in range(S):
        row = y // 8
        for x in range(S):
            xo = (x + (8 if row & 1 else 0)) % S
            brick_id = row * 4 + xo // 16
            mortar = (y % 8 == 7) or (xo % 16 == 15)
            if mortar:
                a[y, x] = np.array((170, 165, 155)) * (0.9 + 0.2 * n[y, x])
            else:
                tint = 0.8 + 0.4 * ((brick_id * 7919) % 13) / 12.0
                a[y, x] = np.array((150, 70, 50)) * tint * (0.85 + 0.3 * n[y, x])
    return to_img(a)


def facade():
    """One window bay (about 4 m x 3 m): concrete wall, framed window with sky reflection."""
    r = rng(2)
    n = fbm(r, S, S, 3, 8)
    a = rgb(np.zeros((S, S)), (178, 172, 160), 0.85 + 0.25 * n)
    x0, x1, y0, y1 = 6, 26, 6, 25
    for y in range(y0, y1):
        for x in range(x0, x1):
            if x in (x0, x1 - 1) or y in (y0, y1 - 1) or x == 16:
                a[y, x] = (70, 70, 72)                     # frame and mullion
            else:
                t = (y - y0) / (y1 - y0)
                d = 0.15 * ((x - y) % 9 == 0)               # streak of reflection
                a[y, x] = np.array((60, 90, 130)) * (1.25 - 0.6 * t) + 120 * d
    a[y1:y1 + 2, x0 - 1:x1 + 1] = (205, 200, 190)           # sill
    return to_img(a)


def facade_glass():
    """Office tower: blue glass curtain wall, thin mullions, one floor per tile."""
    r = rng(3)
    n = fbm(r, S, S, 2, 16)
    a = np.zeros((S, S, 3), np.float32)
    for y in range(S):
        for x in range(S):
            if y in (0, 1) or x in (0, 16):
                a[y, x] = (95, 100, 105)
            else:
                t = y / S
                a[y, x] = np.array((70, 110, 150)) * (1.15 - 0.45 * t + 0.25 * n[y, x])
    return to_img(a)


def asphalt():
    r = rng(4)
    n = fbm(r, S, S, 3, 8)
    g = r.random((S, S))
    k = 0.8 + 0.3 * n + 0.15 * (g > 0.92)
    return to_img(rgb(np.zeros((S, S)), (72, 72, 76), k))


def road():
    """Asphalt with a dashed centre line along v (the road's length), half a dash per tile."""
    a = np.asarray(asphalt(), np.float32)
    a[0:16, 15:17] = (225, 220, 200)
    return to_img(a)


def paving():
    """Pavement slabs, 16x16 texels each, with joints."""
    r = rng(5)
    n = fbm(r, S, S, 2, 4)
    a = np.zeros((S, S, 3), np.float32)
    for y in range(S):
        for x in range(S):
            slab = (y // 16) * 2 + x // 16
            if x % 16 == 0 or y % 16 == 0:
                a[y, x] = (120, 118, 112)
            else:
                a[y, x] = np.array((175, 172, 165)) * (0.9 + 0.08 * (slab % 3) + 0.15 * n[y, x])
    return to_img(a)


def grass():
    r = rng(6)
    n = fbm(r, S, S, 3, 8)
    g = r.random((S, S))
    a = np.dstack([60 + 30 * n, 110 + 50 * n + 30 * (g > 0.8), 40 + 20 * n])
    return to_img(a)


def roof_tiles():
    """Clay roof tiles: rows of rounded tiles, 8 texels per row (v runs down the slope)."""
    r = rng(7)
    n = fbm(r, S, S, 2, 8)
    a = np.zeros((S, S, 3), np.float32)
    for y in range(S):
        for x in range(S):
            xo = (x + (4 if (y // 8) & 1 else 0)) % 8
            shade = 0.65 + 0.45 * np.sin(np.pi * (xo + 0.5) / 8) * (0.6 + 0.4 * (y % 8) / 7)
            a[y, x] = np.array((175, 75, 45)) * shade * (0.9 + 0.2 * n[y, x])
    return to_img(a)


def roof_flat():
    r = rng(8)
    g = r.random((S, S))
    n = fbm(r, S, S, 2, 8)
    return to_img(rgb(np.zeros((S, S)), (120, 118, 112), 0.8 + 0.25 * n + 0.15 * (g - 0.5)))


def concrete():
    r = rng(9)
    n = fbm(r, S, S, 3, 16)
    a = rgb(np.zeros((S, S)), (150, 150, 148), 0.85 + 0.25 * n)
    a[S - 1, :] *= 0.75                                      # panel joint
    return to_img(a)


def bark():
    r = rng(10)
    n = noise(r, S, S, 4)
    a = np.zeros((S, S, 3), np.float32)
    for x in range(S):
        stripe = 0.7 + 0.3 * np.sin(x * 2 * np.pi / 8 + 2 * n[:, x])
        a[:, x] = np.array((95, 70, 50))[None, :] * stripe[:, None]
    return to_img(a)


def leaves():
    """Tree canopy for crossed billboards: blobs of leaves, alpha cut-out around them."""
    r = rng(11)
    n = fbm(r, S, S, 3, 8)
    ys, xs = np.mgrid[0:S, 0:S].astype(np.float32)
    cx, cy = (S - 1) / 2, S * 0.42
    d = np.sqrt(((xs - cx) / (S * 0.48)) ** 2 + ((ys - cy) / (S * 0.44)) ** 2)
    alpha = np.where(d + 0.35 * (n - 0.5) < 0.95, 255, 0)
    trunk = (np.abs(xs - cx) < 1.6) & (ys > S * 0.75)        # a bit of trunk under the canopy
    alpha = np.where(trunk, 255, alpha)
    k = 0.65 + 0.6 * n - 0.25 * (ys / S)
    a = np.dstack([45 * k + 10, 105 * k + 15, 35 * k + 5])
    a[trunk] = (90, 65, 45)
    return to_img(a, alpha)


def wheel():
    """Tyre side: dark rubber ring, grey rim with five spoke holes (for cylinder caps)."""
    ys, xs = np.mgrid[0:S, 0:S].astype(np.float32)
    dx, dy = xs - (S - 1) / 2, ys - (S - 1) / 2
    rr = np.sqrt(dx * dx + dy * dy) / (S / 2)
    ang = np.arctan2(dy, dx)
    a = np.zeros((S, S, 3), np.float32)
    a[:] = (28, 28, 30)
    rim = rr < 0.62
    a[rim] = (175, 178, 182)
    hole = rim & (rr > 0.25) & (rr < 0.5) & (np.cos(5 * ang) > 0.55)
    a[hole] = (40, 40, 44)
    a[rr < 0.14] = (120, 120, 125)
    return to_img(a)


def tyre():
    """Tread around a wheel: dark rubber with grooves along u."""
    a = np.zeros((S, S, 3), np.float32)
    a[:] = (32, 32, 34)
    a[:, ::4] = (18, 18, 20)
    return to_img(a)


def track():
    """Race track: u spans the full width (one tile edge to edge), white edge lines, darker
    racing groove in the middle, v along the length."""
    r = rng(11)
    n = fbm(r, S, S, 3, 8)
    u = np.abs(np.arange(S, dtype=np.float32) - 15.5) / 15.5
    groove = 1.0 - 0.12 * np.clip(1.0 - u * 2.2, 0, 1)
    k = (0.82 + 0.28 * n) * groove[None, :]
    a = rgb(np.zeros((S, S)), (80, 80, 84), k)
    a[:, 1:3] = (230, 230, 225)
    a[:, S - 3:S - 1] = (230, 230, 225)
    return to_img(a)


def kerb():
    """Rumble strip: red / white blocks along v, half a tile each, a shaded ridge across u."""
    a = np.zeros((S, S, 3), np.float32)
    a[:16] = (205, 40, 36)
    a[16:] = (235, 232, 226)
    sh = 0.78 + 0.22 * np.sin(np.arange(S) * np.pi / (S - 1))
    return to_img(a * sh[None, :, None])


def armco():
    """Guard rail seen from the track: two pressed steel ribs over a dark gap, posts every
    half tile."""
    r = rng(12)
    n = fbm(r, S, S, 2, 8)
    a = rgb(np.zeros((S, S)), (150, 156, 162), 0.85 + 0.25 * n)
    a[0:3] = (70, 72, 76)
    a[12:15] = (96, 100, 104)
    a[27:] = (70, 72, 76)
    for v in (5, 6, 20, 21):
        a[v] *= 1.18
    a[:, 0:2] *= 0.55
    a[:, 16:18] *= 0.55
    return to_img(a)


def chequer():
    """Chequered flag: 4 x 4 squares."""
    a = np.zeros((S, S, 3), np.float32)
    ys, xs = np.mgrid[0:S, 0:S]
    a[((xs // 8) + (ys // 8)) % 2 == 0] = (240, 240, 236)
    a[((xs // 8) + (ys // 8)) % 2 == 1] = (20, 20, 22)
    return to_img(a)


TEXTURES = {
    'brick': brick, 'facade': facade, 'facade_glass': facade_glass, 'asphalt': asphalt, 'road': road,
    'paving': paving, 'grass': grass, 'roof_tiles': roof_tiles, 'roof_flat': roof_flat,
    'concrete': concrete, 'bark': bark, 'leaves': leaves, 'wheel': wheel, 'tyre': tyre,
    'track': track, 'kerb': kerb, 'armco': armco, 'chequer': chequer,
}


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__ or 'usage: k64texgen.py OUTDIR [NAME ...]')
    out = sys.argv[1]
    names = sys.argv[2:] or list(TEXTURES)
    os.makedirs(out, exist_ok=True)
    for n in names:
        TEXTURES[n]().save(os.path.join(out, n + '.png'))
    print('k64texgen: %d textures -> %s' % (len(names), out))


if __name__ == '__main__':
    main()
