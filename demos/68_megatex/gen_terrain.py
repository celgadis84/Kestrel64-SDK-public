#!/usr/bin/env python3
"""Demo 68 — procedural terrain for the megatexture demo (own work, no third-party data).

  gen_terrain.py out.png height.bin [--size 2048] [--seed 68]

Writes a size x size RGB ground texture (fBm height field coloured by height / slope / moisture,
hill shading baked in, a few dirt roads, field patchwork, a 256-texel survey grid of crosses and a
magenta marker square at the centre used by the demo's self-test) and the matching height map
for the geometry: (size / 8 + 1)^2 big-endian s16 samples, one every 8 texels, in world units
(the demo maps one texel to 12 units).
"""
import argparse, struct
import numpy as np
from PIL import Image

AMP = 2400.0            # world units between the lowest and the highest point
WATER = 0.30            # sea level in normalised height
MARK = (255, 0, 255)    # self-test marker colour
MARK_HALF = 24          # marker square: 48 x 48 texels around the centre


def value_noise(rng, n, cells):
    """n x n smooth value noise with `cells` random lattice cells per side (smoothstep lerp)."""
    g = rng.random_sample((cells + 1, cells + 1))
    t = np.arange(n) * (cells / n)
    i = t.astype(np.int32)
    f = t - i
    f = f * f * (3 - 2 * f)
    a = g[i][:, i] * (1 - f)[None, :] + g[i][:, i + 1] * f[None, :]
    b = g[i + 1][:, i] * (1 - f)[None, :] + g[i + 1][:, i + 1] * f[None, :]
    return a * (1 - f)[:, None] + b * f[:, None]


def fbm(rng, n, base, octaves, gain=0.5):
    out = np.zeros((n, n))
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        cells = base << o
        if cells > n:
            break
        out += amp * value_noise(rng, n, cells)
        tot += amp
        amp *= gain
    return out / tot


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('height')
    ap.add_argument('--size', type=int, default=2048)
    ap.add_argument('--seed', type=int, default=68)
    a = ap.parse_args()
    n = a.size
    rng = np.random.RandomState(a.seed)

    # height: large hills plus ridges, normalised to 0..1, a central plateau for the marker
    h = fbm(rng, n, 3, 8, 0.5)
    ridge = 1.0 - np.abs(fbm(rng, n, 6, 6, 0.5) * 2 - 1)
    h = 0.75 * h + 0.25 * ridge ** 2
    h = (h - h.min()) / (h.max() - h.min())
    yy, xx = np.mgrid[0:n, 0:n] / n
    r = np.hypot(xx - 0.5, yy - 0.5)
    plateau = np.clip((0.06 - r) / 0.03, 0, 1)
    h = h * (1 - plateau) + 0.45 * plateau
    moist = fbm(rng, n, 4, 6, 0.55)
    detail = fbm(rng, n, 64, 5, 0.6) - 0.5          # texel-scale variation

    # slope and hill shading (light from the north-west, high)
    texel = 12.0
    gy, gx = np.gradient(h * AMP, texel)
    nx, ny, nz = -gx, np.ones_like(gx), -gy
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    light = np.array([-0.5, 0.75, -0.43])
    light /= np.linalg.norm(light)
    lam = np.clip((nx * light[0] + ny * light[1] + nz * light[2]) / ln, 0, 1)
    shade = 0.45 + 0.65 * lam
    slope = 1.0 - ny / ln                          # 0 flat .. 1 vertical

    def mix(c0, c1, t):
        t = np.clip(t, 0, 1)[..., None]
        return np.asarray(c0, float) * (1 - t) + np.asarray(c1, float) * t

    grass = mix((70, 120, 40), (110, 150, 55), moist * 1.6 - 0.3)
    forest = np.asarray((40, 80, 30), float)
    col = mix(grass, forest, (moist - 0.55) * 6)
    col = mix(col, (200, 190, 140), (WATER + 0.035 - h) * 40)          # beach
    col = mix(col, (120, 110, 100), (slope - 0.35) * 5)                # rock on steep slopes
    col = mix(col, (130, 120, 110), (h - 0.68) * 12)                   # bare high ground
    col = mix(col, (240, 242, 250), (h - 0.82) * 14)                   # snow
    # field patchwork on flat lowland: per-cell tint from a hash of a 64-texel grid
    cx, cy = (np.arange(n) // 64), (np.arange(n) // 48)
    cell = (cx[None, :] * 7919 + cy[:, None] * 104729) % 9
    tints = np.array([(150, 140, 60), (90, 140, 50), (170, 150, 90), (120, 160, 70), (100, 120, 45),
                      (160, 130, 70), (80, 130, 60), (140, 150, 80), (110, 140, 40)], float)
    farm = ((h > WATER + 0.05) & (h < 0.5) & (slope < 0.12) & (moist < 0.55)).astype(float)
    edge = ((np.arange(n) % 64 < 2)[None, :] | (np.arange(n) % 48 < 2)[:, None]).astype(float)
    ftint = tints[cell] * (1 - 0.35 * edge[..., None])
    col = col * (1 - 0.7 * farm[..., None]) + ftint * (0.7 * farm[..., None])
    col *= (1 + detail * 0.5)[..., None]
    # dirt roads: sine curves across the map
    for k, (ph, fq, amp, horiz) in enumerate([(0.3, 2.0, 0.12, True), (1.7, 3.0, 0.08, False), (2.9, 1.5, 0.15, True)]):
        if horiz:
            yc = (0.25 + 0.25 * k + amp * np.sin(xx[0] * fq * 2 * np.pi + ph)) * n
            d = np.abs(np.arange(n)[:, None] - yc[None, :])
        else:
            xc = (0.3 + amp * np.sin(yy[:, 0] * fq * 2 * np.pi + ph) + 0.4) * n
            d = np.abs(np.arange(n)[None, :] - xc[:, None])
        road = np.clip(3.5 - d, 0, 1) * (h > WATER).astype(float)
        col = mix(col, (150, 120, 85), road)
    col *= shade[..., None]
    # water on top: depth tint, no shading
    deep = np.clip((WATER - h) * 8, 0, 1)[..., None]
    water = np.asarray((40, 110, 150), float) * (1 - deep) + np.asarray((15, 45, 90), float) * deep
    water *= (1 + detail * 0.25)[..., None]
    col = np.where((h < WATER)[..., None], water, col)
    # survey crosses every 256 texels (unique landmarks for the eye), marker at the centre
    g = np.arange(n) % 256
    cross = (((g < 10) | (g > 246))[None, :] & (np.abs((np.arange(n) % 256) - 0)[:, None] < 2)) | \
            (((g < 10) | (g > 246))[:, None] & (np.abs((np.arange(n) % 256) - 0)[None, :] < 2))
    col[cross] = (235, 235, 220)
    c = n // 2
    col[c - MARK_HALF:c + MARK_HALF, c - MARK_HALF:c + MARK_HALF] = MARK
    img = np.clip(col, 0, 255).astype(np.uint8)
    Image.fromarray(img, 'RGB').save(a.out)

    # height map for the geometry: every 8 texels, water flat at sea level
    hs = np.maximum(h, WATER)
    idx = np.minimum(np.arange(0, n + 1, 8), n - 1)
    hm = ((hs[idx][:, idx] - WATER) * AMP).round().astype(np.int16)
    with open(a.height, 'wb') as f:
        f.write(hm.astype('>i2').tobytes())


if __name__ == '__main__':
    main()
