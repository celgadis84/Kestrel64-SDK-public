#!/usr/bin/env python3
"""kestrel64-sdk — procedural parallax backdrop layers (numpy + PIL, no third-party art).

Four horizontally tileable layers (RGBA, 512 px period; alpha 0 above the silhouette): clouds,
far mountains, pine hills, foreground bushes. The sky itself is a gradient the raster drawer makes
(SKY below), so the layers carry only their own pixels.

  layers() -> {'clouds': img, 'mount': img, 'hills': img, 'bush': img}   (H x 512 x 4 uint8)
"""
import math
import numpy as np
from PIL import Image, ImageDraw
from sprgen import Canvas, ramp, sdf_ellipse, sdf_union, hexc, fbm_periodic

W = 512
SKY = [0x2a4a9cff, 0x4a78d0ff, 0x7aa8e8ff, 0xb4d0f0ff, 0xf0d8c0ff]    # top -> horizon (RGBA8888)


def ridge(w, base, amp, seed, octaves=4, cells=3, sharp=1.0):
    n = fbm_periodic(w, 1, cells, 1, octaves, seed)[0]
    n = (n - n.min()) / (n.max() - n.min())
    return base + amp * n ** sharp


def lerp(a, b, t):
    return a + (b - a) * t


def clouds(h=88, seed=3):
    ss = 2
    cv = Canvas(W, h, ss)
    X, Y = cv.X, cv.Y
    rng = np.random.RandomState(seed)
    R = ramp('#9aa4d8', '#d0d8f4', '#f4f6ff', '#ffffff')
    puffs = []
    for k in range(7):
        cx = (k + rng.rand() * 0.6) * W / 7
        cy = 20 + rng.rand() * (h - 52)
        sc = 0.7 + rng.rand() * 0.8
        for j in range(5):
            puffs.append((cx + (j - 2) * 14 * sc + rng.randn() * 3, cy + abs(j - 2) * 3 * sc - rng.rand() * 4, (9 + rng.rand() * 6) * sc * (1 - abs(j - 2) * 0.12)))
    for (px, py, pr) in puffs:
        for dx in (-W, 0, W):
            if px + dx < -40 or px + dx > W + 40:
                continue
            d = sdf_ellipse(X, Y, (px + dx, py), pr * 1.35, pr)
            cv.part(d, pr * 0.9, R, spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=1.0)
    # flat bottoms
    img = cv.finish((255, 255, 255), orad=0)
    img[..., 3] = np.where(img[..., 3] > 0, 255, 0)
    return img


def _range(img, al, top, body, snow_t, haze, lit_gain, ss, seed):
    """paint one mountain range (silhouette `top` per column) over img / al."""
    hh, n = al.shape
    ys = np.arange(hh)[:, None]
    mask = ys >= top[None, :]
    depth = np.clip((ys - top[None, :]) / (hh - top.min() + 1e-6), 0, 1)
    k = 5 * ss
    sm = np.convolve(np.pad(top, k, mode='wrap'), np.ones(2 * k + 1) / (2 * k + 1), 'same')[k:-k]
    slope = (np.roll(sm, 2 * ss) - np.roll(sm, -2 * ss)) / (4.0 * ss)
    lit = np.clip(0.5 + slope * lit_gain, 0, 1)
    # facets: break the lit side with a second, finer noise so the faces read as rock
    fac = fbm_periodic(n, hh, 8, 3, 3, seed + 7)
    t = np.clip(0.12 + lit[None, :] * 0.62 - depth * 0.28 + (fac - 0.5) * 0.28, 0, 1)
    col = body(t)
    if snow_t is not None:
        cut = top.min() + (top.max() - top.min()) * snow_t
        line = cut + (fbm_periodic(n, 1, 20, 1, 2, seed + 2)[0] - 0.5) * 26 * ss
        sn = ramp('#a6b4e8', '#dce6ff', '#ffffff', '#ffffff')
        snow = mask & (ys < np.minimum(line[None, :] + (fac - 0.5) * 18 * ss, top[None, :] + 60 * ss))
        col = np.where(snow[..., None], sn(np.clip(0.3 + lit[None, :] * 0.8 - depth * 0.3, 0, 1)), col)
    col = col + (np.array(hexc(haze)) - col) * (depth[..., None] ** 1.6 * 0.5)
    img[mask] = col[mask]
    al[mask] = 1.0


def mountains(h=150, seed=11):
    ss = 2
    n = W * ss
    hh = h * ss
    img = np.zeros((hh, n, 3))
    al = np.zeros((hh, n))
    nz = fbm_periodic(n, 1, 4, 1, 5, seed)[0]
    nz = (nz - nz.min()) / (nz.max() - nz.min())
    top_b = 22 * ss + (1 - np.abs(2 * nz - 1)) ** 1.15 * 70 * ss
    top_b = np.minimum(top_b, hh - 30 * ss)
    nz2 = fbm_periodic(n, 1, 6, 1, 4, seed + 5)[0]
    nz2 = (nz2 - nz2.min()) / (nz2.max() - nz2.min())
    top_f = 58 * ss + (1 - np.abs(2 * nz2 - 1)) ** 1.3 * 56 * ss
    _range(img, al, top_b, ramp('#5a70b8', '#7a92cc', '#a8bef0', '#eef4ff'), 0.45, '#aec4ee', 1.1, ss, seed)
    _range(img, al, top_f, ramp('#3a4e94', '#566eae', '#8aa4d8', '#d8e4fc'), 0.15, '#8ea8dc', 1.4, ss, seed + 3)
    out = np.zeros((h, W, 4), np.uint8)
    rp = (img * al[..., None]).reshape(h, ss, W, ss, 3).sum((1, 3))
    ap = al.reshape(h, ss, W, ss).sum((1, 3))
    out[..., :3] = np.clip(rp / np.maximum(ap[..., None], 1), 0, 255).astype(np.uint8)
    out[..., 3] = np.where(ap >= ss * ss / 2, 255, 0)
    return out


def tree(draw, x, base, hgt, col_lo, col_hi, ss):
    """a pine: stacked triangles, light on the left (col_hi) and dark on the right (col_lo)."""
    tiers = 4
    tw = hgt * 0.34
    draw.rectangle([x - tw * 0.08, base - hgt * 0.12, x + tw * 0.08, base], fill=(40, 28, 40))
    for k in range(tiers):
        y1 = base - hgt * 0.1 - k * hgt * 0.22
        y0 = y1 - hgt * 0.42
        wd = tw * (1 - k * 0.2)
        draw.polygon([(x, y0), (x - wd, y1), (x, y1)], fill=col_hi)
        draw.polygon([(x, y0), (x + wd, y1), (x, y1)], fill=col_lo)


def hills(h=120, seed=21):
    ss = 2
    n = W * ss
    top = ridge(n, h * ss * 0.25, h * ss * 0.35, seed, 3, 5, 1.0)
    ys = np.arange(h * ss)[:, None]
    depth = np.clip((ys - top[None, :]) / (h * ss * 0.6), 0, 1)
    slope = (np.roll(top, 4) - np.roll(top, -4)) / 8.0
    lit = np.clip(0.55 + slope * 0.8, 0, 1)
    body = ramp('#1a5a62', '#2a8a74', '#58b27c', '#b4e49c')
    img = body(np.clip(0.3 + lit[None, :] * 0.45 - depth * 0.25, 0, 1))
    mask = ys >= top[None, :]
    im = Image.fromarray(np.where(mask[..., None], img, 0).astype(np.uint8), 'RGB').convert('RGBA')
    a = Image.fromarray((mask * 255).astype(np.uint8), 'L')
    im.putalpha(a)
    d = ImageDraw.Draw(im)
    rng = np.random.RandomState(seed)
    for k in range(70):
        x = rng.rand() * n
        for dx in (-n, 0, n):
            xx = x + dx
            if -30 < xx < n + 30:
                yb = top[int(np.clip(xx, 0, n - 1))] + rng.rand() * 20 * ss * 0.5 + 4
                hgt = (22 + rng.rand() * 22) * ss
                lo = (14, 66, 70, 255) if rng.rand() < 0.5 else (18, 78, 74, 255)
                tree(d, xx, yb, hgt, lo, (44, 128, 100, 255), ss)
    im = im.resize((W, h), Image.BOX)
    out = np.array(im)
    out[..., 3] = np.where(out[..., 3] >= 128, 255, 0)
    return out


def bushes(h=96, seed=31):
    ss = 3
    cv = Canvas(W, h, ss)
    X, Y = cv.X, cv.Y
    rng = np.random.RandomState(seed)
    R = ramp('#0e3a2a', '#1f7a3a', '#56b848', '#d0f080')
    base = h - 6
    for k in range(40):
        cx = rng.rand() * W
        pr = 8 + rng.rand() * 12
        cy = base - pr * 0.55 - rng.rand() * 6
        for dx in (-W, 0, W):
            if -40 < cx + dx < W + 40:
                cv.part(sdf_ellipse(X, Y, (cx + dx, cy), pr * 1.3, pr), pr * 0.9, R, spec=0.0, rim=0.25, shadow=0.35, edge=0.1)
    # grass blades and flowers
    for k in range(120):
        gx = rng.rand() * W
        gy = base - rng.rand() * 10
        hh = 4 + rng.rand() * 7
        col = hexc('#7ad050') if rng.rand() < 0.7 else hexc('#3a9a3a')
        for dx in (-W, 0, W):
            if -10 < gx + dx < W + 10:
                from sprgen import sdf_capsule
                m = sdf_capsule(X, Y, (gx + dx, gy), (gx + dx + rng.randn() * 1.5, gy - hh), 0.7, 0.2) < 0
                cv.paint(m, col) if False else None
    for k in range(26):
        fx, fy = rng.rand() * W, base - 3 - rng.rand() * 22
        pc = hexc(('#ffe060', '#ff7a9a', '#ffffff')[k % 3])
        for dx in (-W, 0, W):
            if -6 < fx + dx < W + 6:
                m = sdf_ellipse(X, Y, (fx + dx, fy), 1.5, 1.5) < 0
                cv.paint(m, pc)
    img = cv.finish((10, 40, 28), orad=0.7)
    return img


def layers():
    return {'clouds': clouds(), 'mount': mountains(), 'hills': hills(), 'bush': bushes()}


if __name__ == '__main__':
    import sys
    from sprgen import save_png
    L = layers()
    for k, v in L.items():
        save_png(sys.argv[1] + '/%s.png' % k, v)
