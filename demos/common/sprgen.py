#!/usr/bin/env python3
"""kestrel64-sdk — procedural sprite renderer (numpy only, no third-party art).

A tiny software renderer for characters, props and tiles: every part is a signed distance field
(capsule, ellipse, rounded box ...) with a bevel radius; the bevel gives it a height field, the
height field a normal, and the normal a lit colour (lambert through a colour ramp with warm lights
and cool shadows, specular, rim light, contact shadow on the parts underneath). The canvas is
rendered at SS times the final size, outlined, and box-filtered down (anti-aliased colours; the
alpha is cut at 50 % because the baker makes index 0 the transparent one).

  cv = Canvas(64, 64, ss=4)
  cv.part(sdf_ellipse(cv.X, cv.Y, (32, 20), 12, 11), 11, RAMP_SKIN)
  img = cv.finish(outline=(24, 16, 40))          # H x W x 4 uint8

Used by the demos' art generators (demos/108_bigsprites/art/gen.py) and the engine templates.
"""
import numpy as np

LIGHT = np.array([-0.45, -0.65, 0.62])
LIGHT = LIGHT / np.linalg.norm(LIGHT)
RIMDIR = np.array([0.8, 0.1, 0.55])
RIMDIR = RIMDIR / np.linalg.norm(RIMDIR)


def hexc(s):
    s = s.lstrip('#')
    return np.array([int(s[i:i + 2], 16) for i in (0, 2, 4)], np.float64)


def ramp(*stops):
    """colour ramp from hex strings, shadow -> highlight; returns f(t in 0..1) -> (...,3)."""
    cols = np.stack([hexc(c) for c in stops])
    n = len(cols) - 1

    def f(t):
        t = np.clip(t, 0, 1) * n
        i = np.minimum(t.astype(np.int32), n - 1)
        fr = (t - i)[..., None]
        return cols[i] * (1 - fr) + cols[i + 1] * fr
    return f


# ---- distance fields (negative inside) -----------------------------------------------------------

def sdf_capsule(X, Y, p0, p1, r0, r1=None):
    r1 = r0 if r1 is None else r1
    bx, by = p1[0] - p0[0], p1[1] - p0[1]
    px, py = X - p0[0], Y - p0[1]
    bb = bx * bx + by * by
    h = np.clip((px * bx + py * by) / bb, 0, 1) if bb > 1e-9 else np.zeros_like(X)
    r = r0 + (r1 - r0) * h
    return np.hypot(px - bx * h, py - by * h) - r


def _rot(X, Y, c, ang):
    ca, sa = np.cos(ang), np.sin(ang)
    x, y = X - c[0], Y - c[1]
    return x * ca + y * sa, -x * sa + y * ca


def sdf_ellipse(X, Y, c, rx, ry, ang=0.0):
    x, y = _rot(X, Y, c, ang)
    k = np.hypot(x / rx, y / ry)
    return (k - 1.0) * min(rx, ry)


def sdf_rbox(X, Y, c, hw, hh, rr, ang=0.0):
    x, y = _rot(X, Y, c, ang)
    qx, qy = np.abs(x) - (hw - rr), np.abs(y) - (hh - rr)
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - rr


def sdf_union(*ds):
    return np.minimum.reduce(ds)


def sdf_sub(a, b):
    return np.maximum(a, -b)


def boxblur(a, r):
    """separable box blur (3 passes ~ gaussian), r in pixels of the array."""
    r = int(max(1, r))
    for _ in range(3):
        for ax in (0, 1):
            c = np.cumsum(np.pad(a, [(r + 1, r) if k == ax else (0, 0) for k in range(a.ndim)], mode='edge'), axis=ax)
            sl = [slice(None)] * a.ndim
            hi = list(sl)
            lo = list(sl)
            hi[ax] = slice(2 * r + 1, None)
            lo[ax] = slice(0, -2 * r - 1)
            a = (c[tuple(hi)] - c[tuple(lo)]) / (2 * r + 1)
    return a


class Canvas:
    def __init__(self, w, h, ss=4):
        self.w, self.h, self.ss = w, h, ss
        self.W, self.H = w * ss, h * ss
        xs = (np.arange(self.W) + 0.5) / ss
        ys = (np.arange(self.H) + 0.5) / ss
        self.X, self.Y = np.meshgrid(xs, ys)
        self.rgb = np.zeros((self.H, self.W, 3))
        self.a = np.zeros((self.H, self.W))
        self.ao = 0.0

    def part(self, d, R, rmp, tex=None, spec=0.35, rim=0.45, shadow=0.35, edge=0.25, light=1.0,
             rimcol=(255, 235, 200), tint=None):
        """Draw one distance field d (px units, negative inside) with bevel radius R (px)."""
        ss = self.ss
        mask = d < 0
        if not mask.any():
            return
        depth = np.clip(-d / max(R, 0.5), 0, 1)
        hgt = np.sqrt(1 - (1 - depth) ** 2) * R
        gy, gx = np.gradient(hgt, 1.0 / ss)
        nz = 1.0 / np.sqrt(gx * gx + gy * gy + 1.0)
        nx, ny = -gx * nz, -gy * nz
        lam = nx * LIGHT[0] + ny * LIGHT[1] + nz * LIGHT[2]
        t = np.clip(0.18 + 0.82 * lam, 0, 1) * light
        if tex is not None:
            t = np.clip(t + tex(self.X, self.Y), 0, 1)
        col = rmp(t)
        if tint is not None:
            col = col * tint
        hv = LIGHT + np.array([0, 0, 1.0])
        hv = hv / np.linalg.norm(hv)
        sp = np.clip(nx * hv[0] + ny * hv[1] + nz * hv[2], 0, 1) ** 28 * spec
        rm = np.clip(nx * RIMDIR[0] + ny * RIMDIR[1] + nz * RIMDIR[2], 0, 1) ** 2 * (1 - nz) ** 1.5 * rim
        col = col + sp[..., None] * 255 + rm[..., None] * np.array(rimcol)
        # cel-ish dark edge inside the part (where the surface turns away)
        if edge:
            e = np.clip((0.28 - nz) / 0.28, 0, 1) * edge
            col = col * (1 - e[..., None])
        # contact shadow on what is already underneath
        if shadow and self.a.any():
            sh = boxblur(mask.astype(np.float64), int(1.6 * ss)) * shadow
            under = (~mask) & (self.a > 0)
            self.rgb[under] *= (1 - sh[under])[:, None]
        self.rgb[mask] = np.clip(col[mask], 0, 255)
        self.a[mask] = 1.0

    def paint(self, mask, color, soft=0.0):
        """flat colour on the existing pixels under `mask` (eyes, stripes, decals)."""
        m = mask & (self.a > 0)
        self.rgb[m] = color

    def shade_mask(self, mask, mul):
        m = mask & (self.a > 0)
        self.rgb[m] *= mul

    def finish(self, outline=(24, 16, 40), orad=1.0, glow=None):
        ss = self.ss
        rgb, a = self.rgb, self.a
        if orad > 0:
            r = int(round(orad * ss))
            dil = a.copy()
            for dy in range(-r, r + 1):
                for dx in range(-r, r + 1):
                    if dx * dx + dy * dy <= r * r + 1:
                        dil = np.maximum(dil, _shift(a, dy, dx))
            ring = (dil > 0) & (a == 0)
            rgb = rgb.copy()
            rgb[ring] = np.array(outline, np.float64)
            a = dil
        # box-filter down: colours weighted by alpha, alpha thresholded
        h, w = self.h, self.w
        rp = (rgb * a[..., None]).reshape(h, ss, w, ss, 3).sum((1, 3))
        ap = a.reshape(h, ss, w, ss).sum((1, 3))
        out = np.zeros((h, w, 4), np.uint8)
        op = ap >= ss * ss * 0.5
        c = np.where(ap[..., None] > 0, rp / np.maximum(ap[..., None], 1e-9), 0)
        out[..., :3] = np.clip(c, 0, 255).astype(np.uint8)
        out[..., 3] = np.where(op, 255, 0)
        return out


def _shift(a, dy, dx):
    """a shifted by (dy, dx) with zero fill (np.roll would wrap the outline round the canvas)."""
    out = np.zeros_like(a)
    h, w = a.shape
    out[max(dy, 0):h + min(dy, 0), max(dx, 0):w + min(dx, 0)] = a[max(-dy, 0):h + min(-dy, 0), max(-dx, 0):w + min(-dx, 0)]
    return out


def save_png(path, img):
    from PIL import Image
    Image.fromarray(img, 'RGBA').save(path)


# ---- value noise / tileable helpers (backdrops, tiles) --------------------------------------------

def fbm_periodic(w, h, period_x, period_y, octaves=4, seed=1, persistence=0.5):
    """tileable value noise in 0..1 (periodic in x and y with the given base cell counts)."""
    rng = np.random.RandomState(seed)
    out = np.zeros((h, w))
    amp, tot = 1.0, 0.0
    px, py = period_x, period_y
    for _ in range(octaves):
        g = rng.rand(py, px)
        xs = np.arange(w) * px / w
        ys = np.arange(h) * py / h
        x0 = xs.astype(int)
        y0 = ys.astype(int)
        fx = xs - x0
        fy = ys - y0
        fx = fx * fx * (3 - 2 * fx)
        fy = fy * fy * (3 - 2 * fy)
        x1 = (x0 + 1) % px
        y1 = (y0 + 1) % py
        a = g[np.ix_(y0, x0)] * (1 - fx) + g[np.ix_(y0, x1)] * fx
        b = g[np.ix_(y1, x0)] * (1 - fx) + g[np.ix_(y1, x1)] * fx
        out += (a * (1 - fy[:, None]) + b * fy[:, None]) * amp
        tot += amp
        amp *= persistence
        px *= 2
        py *= 2
    return out / tot
