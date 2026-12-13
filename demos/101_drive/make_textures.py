#!/usr/bin/env python3
"""Generated textures of 101_drive (own art, run by hand, the PNGs are committed).

assets/track.png: 64x64 asphalt, grey (baked as I4 + mips), tiling in both directions: a
few octaves of wrapped value noise for the binder, then aggregate speckles (light stones,
dark pits) and a faint tar seam. Road markings are not in it: the game draws them as quads,
so the texture can repeat across the road (4 times over 15 m: ~6 cm per texel)."""
import os
import random
import numpy as np
from PIL import Image

N = 64


def wrapped_noise(rng, cells):
    """Value noise of cells x cells random values, wrapped, smoothstep-interpolated to N x N."""
    g = rng.random((cells, cells))
    x = np.arange(N) * cells / N
    i0 = x.astype(int)
    f = x - i0
    f = f * f * (3 - 2 * f)
    i1 = (i0 + 1) % cells
    a = g[i0][:, i0] * (1 - f)[None, :] + g[i0][:, i1] * f[None, :]
    b = g[i1][:, i0] * (1 - f)[None, :] + g[i1][:, i1] * f[None, :]
    return a * (1 - f)[:, None] + b * f[:, None]


def asphalt(seed=101):
    rng = np.random.default_rng(seed)
    r = random.Random(seed)
    v = 0.5 * wrapped_noise(rng, 4) + 0.3 * wrapped_noise(rng, 8) + 0.2 * wrapped_noise(rng, 16)
    v = 0.34 + (v - v.mean()) * 0.18                     # binder: mid grey, soft variation
    v += (rng.random((N, N)) - 0.5) * 0.10               # grain
    for _ in range(260):                                 # aggregate: light stones, dark pits
        x, y = r.randrange(N), r.randrange(N)
        light = r.random() < 0.6
        k = r.uniform(0.10, 0.22) * (1 if light else -0.8)
        v[y, x] += k
        if r.random() < 0.3:                             # some stones two texels wide
            v[y, (x + 1) % N] += k * 0.6
    for _ in range(3):                                   # short dark tar lines (crack sealing)
        x, y = r.uniform(0, N), r.uniform(0, N)
        dx, dy = r.uniform(-1, 1), r.uniform(-1, 1)
        n = (dx * dx + dy * dy) ** 0.5
        for t in range(r.randrange(8, 18)):
            v[int(y + dy / n * t) % N, int(x + dx / n * t) % N] -= 0.07
    return np.clip(v, 0, 1)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    a = (asphalt() * 255 + 0.5).astype(np.uint8)
    Image.fromarray(np.stack([a] * 3, -1), 'RGB').save(os.path.join(here, 'assets', 'track.png'))
    print('make_textures: assets/track.png 64x64, mean %.2f' % (a.mean() / 255))


if __name__ == '__main__':
    main()
