#!/usr/bin/env python3
"""hero_tex.py — textured pages for a hand-built low-poly car (cars/<style>/lowpoly.json from
blender/lowpoly_car.py): own livery and details painted procedurally in model space (x forward,
y up, z right, the right half; the left one is its mirror), rasterised into orthographic views
(side, top, front, rear: each face goes to the view its normal faces) and cut into CI4 pages.
A face's uv is its projection into its page, so the paint lines up across the seams.

Pages (CI4, 16 entries each: 6 paint greys tinted with the car colour at build time, the rest
a median cut): 4 side pages 64x64 (the length in quarters), 2 top pages 128x32 (rear, front
half), front 64x64, rear 64x64, then the shared wheel page. 1.6-3 cm per texel.
"""
import os, math, json, struct
import numpy as np
from PIL import Image

import car_bake as cc
import car_pages as cp

HERE = os.path.dirname(os.path.abspath(__file__))
PAINT, GLASS, TRIM, LAMPF, LAMPR, CHROME = range(6)
ZONE_RGB = {(220, 0, 220): PAINT, (34, 42, 52): GLASS, (20, 20, 23): TRIM, (250, 242, 204): LAMPF,
            (255, 36, 15): LAMPR, (189, 191, 199): CHROME}
PX = 420                     # raster pixels per metre (each page texel boxes several)
INF = 1e9
# (view, x from, x to, page size)
PAGES = [('side', -INF, -1.10, (64, 64)), ('side', -1.10, 0.0, (64, 64)), ('side', 0.0, 1.10, (64, 64)),
         ('side', 1.10, INF, (64, 64)), ('top', -INF, 0.0, (128, 32)), ('top', 0.0, INF, (128, 32)),
         ('front', -INF, INF, (64, 64)), ('rear', -INF, INF, (64, 64)),
         ('sidel', -INF, -1.10, (64, 64)), ('sidel', -1.10, 0.0, (64, 64)), ('sidel', 0.0, 1.10, (64, 64)),
         ('sidel', 1.10, INF, (64, 64))]      # the left side: own pages (lettering reads right)
P_UNDER = 4                  # underside faces: a background (black) texel of this page

WHITE = np.array((0.93, 0.93, 0.91))
BLACK = np.array((0.035, 0.035, 0.04))


def view_coords(view, P):
    """(..., 3) mirrored model points -> view (u, v, depth): u right, v down, depth towards the eye."""
    x, y, z = P[..., 0], P[..., 1], P[..., 2]
    if view == 'side':
        return np.stack((x, -y, z), -1)
    if view == 'top':
        return np.stack((x, z, y), -1)
    if view == 'sidel':                  # from -z: the nose to the left
        return np.stack((-x, -y, -z), -1)
    if view == 'front':
        return np.stack((z, -y, x), -1)
    return np.stack((z, -y, -x), -1)


def classify(Pm):
    """Per mirrored triangle: the view it maps to ('under' = black)."""
    n = np.cross(Pm[:, 1] - Pm[:, 0], Pm[:, 2] - Pm[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    a = np.abs(n)
    out = np.empty(len(Pm), object)
    for i in range(len(Pm)):
        if a[i, 1] >= a[i, 0] and a[i, 1] >= a[i, 2]:
            out[i] = 'top' if n[i, 1] >= 0 else 'under'
        elif a[i, 0] > a[i, 2]:
            out[i] = 'front' if n[i, 0] > 0 else 'rear'
        else:
            out[i] = 'side' if n[i, 2] >= 0 else 'under'
    return out, n


def raster(view, Pm, zone, nrm, sel):
    """Rasterise triangles sel of the mirrored model into view: per pixel zone (-1 empty),
    model point and normal; plus the view origin (u0, v0) in metres."""
    V = view_coords(view, Pm[sel])
    lo = V[:, :, :2].reshape(-1, 2).min(0) - 0.05
    hi = V[:, :, :2].reshape(-1, 2).max(0) + 0.05
    W, H = (np.ceil((hi - lo) * PX)).astype(int) + 1
    Z = np.full((H, W), -INF)
    ZN = np.full((H, W), -1, np.int64)
    XYZ = np.zeros((H, W, 3))
    N = np.zeros((H, W, 3))
    idx = np.nonzero(sel)[0]
    for k, t in enumerate(V):
        p = (t[:, :2] - lo) * PX
        x0, y0 = np.floor(p.min(0)).astype(int)
        x1, y1 = np.ceil(p.max(0)).astype(int)
        x0, y0 = max(x0, 0), max(y0, 0)
        x1, y1 = min(x1, W - 1), min(y1, H - 1)
        if x1 < x0 or y1 < y0:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        a, b, c = p
        d = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if abs(d) < 1e-9:
            continue
        w1 = ((gx - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (gy - a[1])) / d
        w2 = ((b[0] - a[0]) * (gy - a[1]) - (gx - a[0]) * (b[1] - a[1])) / d
        w0 = 1 - w1 - w2
        e = -0.6 / max(np.abs(p.max(0) - p.min(0)).max(), 1)   # half a pixel of overlap
        inside = (w0 >= e) & (w1 >= e) & (w2 >= e)
        dep = w0 * t[0, 2] + w1 * t[1, 2] + w2 * t[2, 2]
        sub = Z[y0:y1 + 1, x0:x1 + 1]
        win = inside & (dep > sub)
        if not win.any():
            continue
        sub[win] = dep[win]
        ZN[y0:y1 + 1, x0:x1 + 1][win] = zone[idx[k]]
        q = Pm[idx[k]]
        pt = w0[..., None] * q[0] + w1[..., None] * q[1] + w2[..., None] * q[2]
        XYZ[y0:y1 + 1, x0:x1 + 1][win] = pt[win]
        N[y0:y1 + 1, x0:x1 + 1][win] = nrm[idx[k]]
    return ZN, XYZ, N, lo


# ---- the livery: colour, paint level and paint mask per pixel ---------------------------------
GLYPHS = {   # 5 x 7
    '6': ['01110', '10000', '10000', '11110', '10001', '10001', '01110'],
    '4': ['00010', '00110', '01010', '10010', '11111', '00010', '00010'],
    'K': ['10001', '10010', '10100', '11000', '10100', '10010', '10001'],
    '0': ['01110', '10001', '10011', '10101', '11001', '10001', '01110'],
    '1': ['00100', '01100', '00100', '00100', '00100', '00100', '01110'],
    '2': ['01110', '10001', '00001', '00110', '01000', '10000', '11111'],
    '3': ['11110', '00001', '00001', '01110', '00001', '00001', '11110'],
    '5': ['11111', '10000', '11110', '00001', '00001', '10001', '01110'],
    '7': ['11111', '00001', '00010', '00100', '01000', '01000', '01000'],
    '8': ['01110', '10001', '10001', '01110', '10001', '10001', '01110'],
}


def glyph_mask(text, u, v, u0, v0, h):
    """Pixels (u right, v down, metres) inside `text` drawn from (u0, v0), glyph height h."""
    m = np.zeros(u.shape, bool)
    cw = h / 7
    for i, ch in enumerate(text):
        g = GLYPHS[ch]
        gu = np.floor((u - u0 - i * 6 * cw) / cw).astype(int)
        gv = np.floor((v - v0) / cw).astype(int)
        ok = (gu >= 0) & (gu < 5) & (gv >= 0) & (gv < 7)
        bits = np.array([[c == '1' for c in row] for row in g])
        m |= ok & bits[np.clip(gv, 0, 6), np.clip(gu, 0, 4)]
    return m


# per style (cars/<style>/lowpoly.json 'style'): the generic livery's parameters, model metres.
# kind: touring (rising side swoosh), rally (roof panel, door number board, quarter stripes),
# pin (shoulder pinstripes, chrome window frames), gt (centre stripe, dark lower two-tone).
# seams / handles: door shut lines and handle x; bonnet / boot: top shut lines; sun: windscreen
# sun strip x range; num: (text, x, y, radius) of the door roundel; bpillar: blacked pillar x range;
# lamps: headlamp graphic ('rect' projector + indicator, 'round2' twin round); win: window base y.
LIV = {
    'saloon': dict(kind='touring', seams=[0.92, -0.15, -0.94], handles=[0.62, -0.42], bonnet=0.97,
                   boot=-1.60, sun=(0.18, 0.38), num=('12', 0.42, 0.60, 0.15), bpillar=(-0.22, -0.08),
                   lamps='rect', win=0.94),
    'hatch': dict(kind='rally', seams=[0.775, -0.845], handles=[-0.66], bonnet=0.80, boot=-1.60,
                  sun=(-0.15, 0.05), num=('7', 0.0, 0.58, 0.15), bpillar=None, lamps='round2', win=0.95),
    'estate': dict(kind='pin', seams=[0.95, -0.14, -0.96], handles=[0.65, -0.40], bonnet=0.97,
                   boot=None, sun=(0.18, 0.38), num=None, bpillar=(-0.22, -0.08), lamps='rect', win=0.94),
    'coupe': dict(kind='gt', seams=[0.86, -0.87], handles=[-0.66], bonnet=0.83, boot=-1.48,
                  sun=(0.02, 0.20), num=('5', -0.05, 0.60, 0.15), bpillar=None, lamps='rect', win=0.92),
    'formula': dict(kind='formula', seams=[], handles=[], bonnet=None, boot=None, sun=(0, 0),
                    num=('1', -0.45, 0.45, 0.10), bpillar=None, lamps='helmet', win=0.60, arches=False),
}
STY = dict(style='super', hwb=1.275, wr=0.32, liv=None)


def dilate(m, r):
    """Binary mask grown by r pixels (square)."""
    out = m.copy()
    H, W = m.shape
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            if dx == 0 and dy == 0:
                continue
            ys, yd = (slice(dy, H), slice(0, H - dy)) if dy >= 0 else (slice(0, H + dy), slice(-dy, H))
            xs, xd = (slice(dx, W), slice(0, W - dx)) if dx >= 0 else (slice(0, W + dx), slice(-dx, W))
            out[yd, xd] |= m[ys, xs]
    return out


def number(view, X, Y, text, cx, cy, h):
    half = (6 * len(text) - 1) * h / 14
    if view == 'sidel':
        return glyph_mask(text, -X, -Y, -cx - half, -(cy + h / 2), h)
    return glyph_mask(text, X, -Y, cx - half, -(cy + h / 2), h)


def livery(view, Z, P, N):
    if STY['liv'] is None:
        return livery_super(view, Z, P, N)
    return livery_gen(view, Z, P, N, STY['liv'])


def livery_gen(view, Z, P, N, L):
    """Generic livery for the face-fronted styles (lowpoly_car.py front='face')."""
    X, Y, A = P[..., 0], P[..., 1], np.abs(P[..., 2])
    hwb, wr = STY['hwb'], STY['wr']
    col = np.tile(BLACK * 0.6, Z.shape + (1,))
    lvl = np.ones(Z.shape)
    paint = Z == PAINT
    lvl = np.where(paint, 0.80 + 0.20 * np.clip((Y - 0.22) / 0.45, 0, 1), lvl)
    side = paint & (np.abs(N[..., 2]) > 0.55)
    top = np.abs(N[..., 1]) > 0.35
    front = N[..., 0] > 0.5
    rear = N[..., 0] < -0.5
    for ax in ((-hwb, hwb) if L.get('arches', True) else ()):    # arch shadow ring
        r = np.hypot(X - ax, Y - wr)
        lvl = np.where(side & (r < wr + 0.20), lvl * (0.72 + 0.28 * np.clip((r - wr - 0.09) / 0.11, 0, 1)), lvl)

    def put(m, rgb):
        nonlocal paint
        col[m] = rgb
        paint = paint & ~m

    gl = Z == GLASS
    lf = Z == LAMPF
    lr = Z == LAMPR
    trim = Z == TRIM
    kind = L['kind']
    seal = (0.62, 0.63, 0.66) if kind == 'pin' else (0.03, 0.03, 0.035)

    # trim: dark grey; grille mesh between the headlamps, bars in the lower intake
    col[trim] = (0.075, 0.075, 0.085)
    g = trim & front
    gx = (np.floor(A * 100 / 2.4) + np.floor(Y * 100 / 2.4)) % 2
    hi_ = g & (Y > 0.42)
    col[hi_] = np.where(gx[hi_][:, None] > 0, (0.02, 0.02, 0.025), (0.13, 0.13, 0.14))
    col[g & (Y <= 0.42) & ((Y * 100 % 4) < 1.4)] = (0.18, 0.18, 0.20)

    # rubbing strip low on the doors, dark sills, dark lower bumpers
    put(side & (Y < 0.29), (0.06, 0.06, 0.07))
    put((front | rear) & paint & (Y < 0.30), (0.05, 0.05, 0.06))

    # liveries
    if kind == 'touring':
        t = np.clip((X + 2.0) / 3.9, 0, 1)
        y0 = 0.40 + 0.20 * t
        th = 0.11 - 0.05 * t
        sw = side & (X > -2.0) & (X < 1.9) & (Y > y0) & (Y < y0 + th)
        put(sw, WHITE)
        put(side & (X > -2.0) & (X < 1.9) & (Y >= y0 + th + 0.015) & (Y < y0 + th + 0.03), WHITE)
        put(paint & (top | front) & (X > L['bonnet']) & (A < 0.05), WHITE)
    elif kind == 'rally':
        put(paint & top & (Y > 1.30), WHITE)                       # white roof
        q = side & (X > -1.95) & (X < -1.05) & (Y > 0.40) & (Y < 0.86) & (((X + Y) * 4 % 1.0) < 0.38)
        put(q, WHITE)
        put(paint & (top | front) & (X > L['bonnet']) & (A > 0.10) & (A < 0.16), WHITE)
    elif kind == 'pin':
        for yc in (0.835, 0.81):
            put(side & (np.abs(Y - yc) < 0.006) & (X > -2.2) & (X < 2.1), (0.90, 0.88, 0.80))
        put(side & (Y < 0.36), (0.30, 0.31, 0.33))                 # silver lower body
        put(side & (np.abs(Y - 0.365) < 0.006), (0.70, 0.71, 0.74))
    elif kind == 'gt':
        tops = paint & (top | (np.abs(N[..., 0]) > 0.5)) & (Y > 0.30)
        put(tops & (A < 0.15), WHITE)
        put(tops & (A >= 0.15) & (A < 0.165), BLACK)
        put(side & (Y < 0.40), (0.10, 0.10, 0.11))                 # dark lower two-tone
        put(side & (np.abs(Y - 0.405) < 0.006), (0.70, 0.71, 0.74))
    elif kind == 'formula':
        tops = paint & (top | (np.abs(N[..., 0]) > 0.5))
        put(tops & (A < 0.07) & (X > -2.0), WHITE)                  # centre stripe, nose to cover
        put(tops & (A >= 0.07) & (A < 0.08) & (X > -2.0), BLACK)
        put(paint & (X > 2.45) & (Y > 0.18) & (A < 0.12), WHITE)     # white nose tip
        put(side & (np.abs(X) > 2.10) & (A > 0.45), WHITE)          # wing end plates
        put(side & (np.abs(X) > 2.10) & (A > 0.45) & (np.abs(Y - 0.70) < 0.05) & (X < 0), BLACK)
        put(side & (X > -1.25) & (X < 0.30) & (np.abs(Y - 0.33) < 0.012), WHITE)   # sidepod pinstripe
    if L['num']:
        t, ncx, ncy, nr = L['num']
        rc = np.hypot(X - ncx, Y - ncy)
        put(side & (rc < nr), WHITE)
        put(side & (rc >= nr) & (rc < nr + 0.014), BLACK)
        put(side & (rc < nr) & number(view, X, Y, t, ncx, ncy, nr * 1.1), BLACK)

    # door seams, handles, bonnet / boot shut lines
    for xs in L['seams']:
        put(side & (Y > 0.27) & (Y < L['win'] - 0.02) & (np.abs(X - xs) < 0.008), (0.10, 0.02, 0.02))
    for xh in L['handles']:
        put(side & (X > xh - 0.07) & (X < xh + 0.07) & (np.abs(Y - (L['win'] - 0.12)) < 0.013), (0.55, 0.56, 0.58))
    tp = paint & top
    if L['bonnet'] is not None:
        put(tp & (np.abs(X - L['bonnet']) < 0.008) & (A < 0.76), (0.12, 0.02, 0.02))
    if L['boot'] is not None:
        put(tp & (np.abs(X - L['boot']) < 0.008) & (A < 0.76), (0.12, 0.02, 0.02))
    if L['bpillar']:
        b0, b1 = L['bpillar']
        put(side & (X > b0) & (X < b1) & (Y > L['win']), BLACK)

    # window and lamp seals: a dark (chrome on 'pin') frame round the glass, dark round the lamps
    put(paint & dilate(gl, 7), seal)
    put(paint & dilate(lf | lr, 4), (0.03, 0.03, 0.035))

    # headlamps (formula: the driver's helmet, yellow with a dark visor band)
    if L['lamps'] == 'helmet':
        col[lf] = (0.98, 0.80, 0.10)
        col[lf & (Y > 0.72) & (Y < 0.78) & (X > 0.20)] = (0.05, 0.06, 0.09)
        col[lf & (Y > 0.80) & (A < 0.03)] = (0.10, 0.25, 0.85)
    elif lf.any():
        a0, a1 = A[lf].min(), A[lf].max()
        y0, y1 = Y[lf].min(), Y[lf].max()
        w, h = a1 - a0, y1 - y0
        col[lf] = (0.22, 0.23, 0.26)
        if L['lamps'] == 'round2':
            for ac in (a0 + 0.30 * w, a0 + 0.72 * w):
                r = np.hypot(A - ac, Y - (y0 + y1) / 2)
                rr = min(0.21 * w, 0.45 * h)
                col[lf & (r < rr)] = (0.80, 0.83, 0.88)
                col[lf & (r < 0.55 * rr)] = (1.0, 1.0, 0.95)
        else:
            m = lf & (A > a0 + 0.32 * w) & (A < a1 - 0.03 * w) & (Y > y0 + 0.12 * h) & (Y < y1 - 0.12 * h)
            col[m] = (0.78, 0.81, 0.87)
            r = np.hypot(A - (a0 + 0.66 * w), Y - (y0 + y1) / 2)
            col[lf & (r < 0.30 * h)] = (0.35, 0.37, 0.42)
            col[lf & (r < 0.22 * h)] = (1.0, 1.0, 0.96)
            col[lf & (A > a0 + 0.04 * w) & (A < a0 + 0.27 * w) & (Y > y0 + 0.2 * h) & (Y < y1 - 0.2 * h)] = (1.0, 0.55, 0.10)

    # tail lamps: red bar, reverse / indicator section inboard, ribs
    if lr.any():
        a0, a1 = A[lr].min(), A[lr].max()
        y0, y1 = Y[lr].min(), Y[lr].max()
        w, h = a1 - a0, y1 - y0
        col[lr] = (0.30, 0.02, 0.02)
        m = lr & (A > a0 + 0.36 * w) & (A < a1 - 0.03 * w) & (Y > y0 + 0.10 * h) & (Y < y1 - 0.10 * h)
        col[m] = (0.93, 0.10, 0.06)
        col[m & ((Y * 100 % 3.2) < 0.8)] = (0.55, 0.04, 0.03)
        col[m & (Y > y1 - 0.35 * h)] = (1.0, 0.40, 0.30)
        inb = lr & (A > a0 + 0.04 * w) & (A < a0 + 0.32 * w)
        col[inb & (Y > (y0 + y1) / 2)] = (0.86, 0.86, 0.88)
        col[inb & (Y <= (y0 + y1) / 2) & (Y > y0 + 0.10 * h)] = (1.0, 0.50, 0.08)

    # garnish chrome line, number plate on the rear bumper
    col[rear & trim & (A < 0.28) & (Y > 0.64) & (Y < 0.655)] = (0.70, 0.71, 0.74)
    plate = rear & paint & (A < 0.20) & (Y > 0.40) & (Y < 0.51)
    put(plate, (0.92, 0.90, 0.80))
    put(plate & (A < 0.16) & (Y > 0.425) & (Y < 0.485) & ((A * 100 % 4.2) < 2.6), (0.08, 0.08, 0.10))

    # exhaust tips
    ch = Z == CHROME
    col[ch] = (0.74, 0.75, 0.78)
    col[ch & rear] = (0.62, 0.63, 0.66)

    # glass
    col[gl] = (0.07, 0.10, 0.16)
    col[gl & top & (X > L['sun'][0]) & (X < L['sun'][1])] = (0.03, 0.04, 0.07)
    k = (X * 0.9 + Y * 1.4 + A * 0.5) % 0.75
    col[gl & (k < 0.10)] = (0.30, 0.37, 0.47)
    col[gl & (k >= 0.10) & (k < 0.16)] = (0.16, 0.21, 0.29)

    col[Z < 0] = (0.02, 0.02, 0.02)
    return col, np.clip(lvl, 0.34, 1.0), paint


def livery_super(view, Z, P, N):
    X, Y, A = P[..., 0], P[..., 1], np.abs(P[..., 2])
    col = np.tile(BLACK * 0.6, Z.shape + (1,))
    lvl = np.ones(Z.shape)
    paint = Z == PAINT

    # paint: soft occlusion low down and in the arches (the vertex light does the rest)
    lvl = np.where(paint, 0.80 + 0.20 * np.clip((Y - 0.22) / 0.45, 0, 1), lvl)
    side = paint & (np.abs(N[..., 2]) > 0.55)
    top = np.abs(N[..., 1]) > 0.35
    for ax in (-1.275, 1.275):                                      # arch shadow ring
        r = np.hypot(X - ax, Y - 0.32)
        lvl = np.where(side & (r < 0.52), lvl * (0.72 + 0.28 * np.clip((r - 0.42) / 0.10, 0, 1)), lvl)

    def put(m, rgb):
        nonlocal paint
        col[m] = rgb
        paint = paint & ~m

    # trim: carbon-ish dark grey, lighter slats in the side intakes, diffuser fins
    trim = Z == TRIM
    col[trim] = (0.075, 0.075, 0.085)
    slat = trim & (np.abs(N[..., 2]) > 0.5) & (X > -0.9) & (X < -0.35) & (Y > 0.38) & (Y < 0.72)
    col[slat & ((Y * 100 % 5) < 1.6)] = (0.22, 0.22, 0.24)
    rear = N[..., 0] < -0.6
    fins = trim & rear & (Y < 0.40) & ((A * 100 % 11) < 2.2)
    col[fins] = (0.20, 0.20, 0.22)
    grille = trim & (N[..., 0] > 0.6)
    gx = (np.floor(A * 100 / 2.6) + np.floor(Y * 100 / 2.6)) % 2
    col[grille] = np.where(gx[grille][:, None] > 0, (0.02, 0.02, 0.025), (0.14, 0.14, 0.15))

    # side skirt and front splitter: black under the body line
    put(paint & (np.abs(N[..., 2]) > 0.55) & (Y < 0.285), (0.06, 0.06, 0.07))
    put(paint & (N[..., 0] > 0.5) & (Y < 0.31), (0.05, 0.05, 0.06))

    # twin racing stripes over the top, the nose and the tail (white, thin dark edges)
    tops = paint & (top | (np.abs(N[..., 0]) > 0.5))
    put(tops & (A > 0.055) & (A < 0.185), WHITE)
    put(tops & (((A > 0.045) & (A <= 0.055)) | ((A >= 0.185) & (A < 0.195))), BLACK)

    # side: speed band along the sill line, number roundel on the door, door seams, handle
    band_lo = 0.36 + 0.035 * np.clip((X + 0.85) / 1.7, 0, 1)
    band = side & (X > -0.86) & (X < 0.95) & (Y > band_lo) & (Y < band_lo + 0.065)
    band &= (Y - band_lo) * 1.5 < (0.95 - X)                      # forward end cut at an angle
    put(band, WHITE)
    put(side & (X > -0.86) & (X < 0.95) & (Y > band_lo + 0.065) & (Y < band_lo + 0.08), BLACK)
    rc = np.hypot(X + 0.05, Y - 0.635)
    put(side & (rc < 0.165), WHITE)
    put(side & (rc >= 0.165) & (rc < 0.18), BLACK)
    if view == 'sidel':                  # reading direction: towards the tail on the left side
        num = glyph_mask('64', -X, -Y, 0.05 - 0.141, -(0.635 + 0.09), 0.18)
    else:
        num = glyph_mask('64', X, -Y, -0.05 - 0.141, -(0.635 + 0.09), 0.18)
    put(side & (rc < 0.165) & num, BLACK)
    seam = side & (Y > 0.29) & (Y < 0.86) & ((np.abs(X - 0.72) < 0.009) | (np.abs(X + 0.66) < 0.009))
    put(seam, (0.10, 0.02, 0.02))
    put(side & (X > -0.55) & (X < -0.42) & (np.abs(Y - 0.80) < 0.014), (0.55, 0.56, 0.58))

    # top: bonnet shut line and vents, rear deck louvres, fuel filler
    tp = paint & top
    put(tp & (np.abs(X - 0.93) < 0.008) & (A < 0.78), (0.12, 0.02, 0.02))
    vent = tp & (X > 1.22) & (X < 1.55) & (A > 0.30) & (A < 0.52)
    put(vent & ((X * 100 % 6) < 2.6), (0.04, 0.04, 0.05))
    put(vent & ((X * 100 % 6) >= 2.6), (0.16, 0.16, 0.17))
    louv = tp & (X > -1.70) & (X < -1.32) & (A > 0.24) & (A < 0.62)
    put(louv & ((X * 100 % 5) < 2.4), (0.03, 0.03, 0.035))
    put(louv & ((X * 100 % 5) >= 2.4), (0.15, 0.15, 0.16))
    fr = np.hypot(X + 0.98, A - 0.76)
    put(tp & (fr < 0.05), (0.62, 0.63, 0.66))
    put(tp & (fr < 0.032), (0.30, 0.31, 0.33))
    put(tp & (X > 1.98) & (A < 0.035), (0.95, 0.78, 0.15))     # badge between the stripes

    # front: amber indicators at the nose corners
    put(paint & (N[..., 0] > 0.5) & (A > 0.50) & (A < 0.62) & (Y > 0.40) & (Y < 0.47), (1.0, 0.55, 0.10))

    # headlamps: silver housing, two round lamps each side, dark rims
    lf = Z == LAMPF
    col[lf] = (0.58, 0.62, 0.70)
    for cx, cy, cz in ((1.76, 0.69, 0.71), (1.91, 0.65, 0.70)):
        r = np.sqrt((X - cx) ** 2 + (Y - cy) ** 2 + (A - cz) ** 2)
        col[lf & (r < 0.072)] = (0.10, 0.10, 0.12)
        col[lf & (r < 0.058)] = (0.86, 0.88, 0.92)
        col[lf & (r < 0.034)] = (1.0, 1.0, 0.96)

    # tail lamps: two round lamps per cluster, bright ring, lighter centre
    lr = Z == LAMPR
    col[lr] = (0.40, 0.02, 0.02)
    for cz in (0.49, 0.68):
        r = np.hypot(A - cz, Y - 0.73)
        col[lr & (r < 0.085)] = (0.06, 0.01, 0.01)
        col[lr & (r < 0.072)] = (0.95, 0.10, 0.06)
        col[lr & (r < 0.040)] = (1.0, 0.45, 0.35)
    # garnish: a chrome strip and a number plate on the diffuser
    put(rear & trim & (A < 0.33) & (Y > 0.66) & (Y < 0.69), (0.70, 0.71, 0.74))
    plate = rear & trim & (A < 0.21) & (Y > 0.43) & (Y < 0.53)
    col[plate] = (0.92, 0.90, 0.80)
    chars = plate & glyph_mask('K64', A, -Y, -0.19, -0.515, 0.07) if False else plate & (A < 0.17) & (Y > 0.455) & (Y < 0.505) & ((A * 100 % 4.2) < 2.6)
    col[chars] = (0.08, 0.08, 0.10)

    # exhaust tips: chrome with a black bore
    ch = Z == CHROME
    col[ch] = (0.74, 0.75, 0.78)
    col[ch & rear & (np.hypot(A - 0.50, Y - 0.30) < 0.032)] = (0.02, 0.02, 0.02)

    # glass: blue-black, darker sun strip at the top of the windscreen, diagonal sky streaks
    gl = Z == GLASS
    col[gl] = (0.07, 0.10, 0.16)
    col[gl & top & (X > 0.10) & (X < 0.30)] = (0.03, 0.04, 0.07)
    streak = ((X * 0.9 + Y * 1.4 + A * 0.5) % 0.75) < 0.10
    col[gl & streak] = (0.30, 0.37, 0.47)
    col[gl & ~streak & (((X * 0.9 + Y * 1.4 + A * 0.5) % 0.75) < 0.16)] = (0.16, 0.21, 0.29)

    col[Z < 0] = (0.02, 0.02, 0.02)
    return col, np.clip(lvl, 0.34, 1.0), paint


def page_image(ZN, XYZ, N, lo, box, size, view):
    """Crop the raster to box (u0, v0, u1, v1 in metres), paint, box-filter to size."""
    x0, y0 = np.floor((np.array(box[:2]) - lo) * PX).astype(int)
    x1, y1 = np.ceil((np.array(box[2:]) - lo) * PX).astype(int)
    H, W = ZN.shape
    pad = lambda a, v: np.pad(a, [(max(0, -y0), max(0, y1 - H)), (max(0, -x0), max(0, x1 - W))] + [(0, 0)] * (a.ndim - 2),
                              constant_values=v)
    ZN, XYZ, N = pad(ZN, -1), pad(XYZ, 0), pad(N, 0)
    ox, oy = max(0, -x0), max(0, -y0)
    sl = (slice(y0 + oy, y1 + oy), slice(x0 + ox, x1 + ox))
    col, lvl, mask = livery(view, ZN[sl], XYZ[sl], N[sl])
    w, h = size
    # resample: x1 - x0 by y1 - y0 pixels -> w x h texels (area weights)
    def down(a):
        im = Image.fromarray(a.astype(np.float32), 'F')
        return np.asarray(im.resize((w, h), Image.BOX), np.float64)
    m = down(mask.astype(np.float64))
    nm = 1 - mask.astype(np.float64)
    c = np.stack([down(col[..., k] * nm) for k in range(3)], -1) / np.maximum(down(nm), 1e-6)[..., None]
    lv = down(np.where(mask, lvl, 0)) / np.maximum(m, 1e-6)
    return c, np.where(m > 0.5, lv, 1.0), m > 0.5


def smooth_normals(P, cos_hard):
    """Per corner: area-weighted average of the face normals at that position within cos_hard."""
    fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
    area = np.linalg.norm(fn, axis=1, keepdims=True)
    un = fn / np.maximum(area, 1e-12)
    key = np.round(P.reshape(-1, 3) * 2000).astype(np.int64)
    _, gid = np.unique(key, axis=0, return_inverse=True)
    gid = gid.reshape(-1)
    corner_f = np.repeat(np.arange(len(P)), 3)
    groups = {}
    for c, g in enumerate(gid):
        groups.setdefault(g, []).append(c)
    out = np.zeros((len(gid), 3))
    for g, cs in groups.items():
        fs = corner_f[cs]
        for c, f in zip(cs, fs):
            s = np.zeros(3)
            for f2 in fs:
                if un[f].dot(un[f2]) >= cos_hard:
                    s += fn[f2]
            out[c] = s / max(np.linalg.norm(s), 1e-12)
    return out


def bake(name, wheel_mesh, wheel_atlas, pdir=None, cos_smooth=math.cos(math.radians(40)), far_target=300):
    meta = json.load(open(os.path.join(HERE, 'cars', name, 'lowpoly.json')))
    hwb, wr, hwt = meta['hwb'], meta['wr'], meta['hwt']
    st = meta.get('style', name)
    STY.update(style=st, hwb=hwb, wr=wr, liv=LIV.get(st))
    P = np.array([t[:3] for t in meta['tris']], np.float64)
    zone = np.array([ZONE_RGB[tuple(t[3])] for t in meta['tris']])
    Pm = P.copy()
    Pm[:, :, 2] = np.abs(Pm[:, :, 2])
    flip = P[:, :, 2].mean(1) < 0                       # mirrored faces: winding reversed
    Pm[flip] = Pm[flip][:, ::-1]
    view, nrm = classify(Pm)
    left = (view == 'side') & flip                      # left side faces: unmirrored points
    view[left] = 'sidel'
    Pm[left] = P[left][:, ::-1]
    rasters = {v: raster(v, Pm, zone, nrm, view == v) for v in ('side', 'top', 'front', 'rear', 'sidel')}

    # faces -> pages, page boxes from their corners
    cx = P.mean(1)[:, 0]
    page = np.full(len(P), -1)
    for k, (vn, a, b, _) in enumerate(PAGES):
        page[(view == vn) & (cx >= a) & (cx < b)] = k
    uv = np.zeros((len(P), 3, 2))
    blobs, show = [], []
    for k, (vn, a, b, size) in enumerate(PAGES):
        sel = page == k
        V = view_coords(vn, Pm[sel])[:, :, :2].reshape(-1, 2)
        lo, hi = V.min(0), V.max(0)
        t = (hi - lo) / np.array(size) * 0.5               # half a texel of margin
        lo, hi = lo - t, hi + t
        Vf = view_coords(vn, Pm[sel])[:, :, :2]
        uv[sel] = (Vf - lo) / (hi - lo)
        ZN, XYZ, N, rlo = rasters[vn]
        col, lvl, mask = page_image(ZN, XYZ, N, rlo, (*lo, *hi), size, vn)
        if k == P_UNDER:
            col[-1, 0] = col[-1, 1] = col[-2, 0] = col[-2, 1] = BLACK * 0.5
            mask[-2:, :2] = False
        idx, tl = cp.quantise(col, lvl, mask)
        blobs.append(cp.ci4_blob(idx, tl, 'page%d' % k))
        pal = np.array([[((c >> 11) & 31) / 31, ((c >> 6) & 31) / 31, ((c >> 1) & 31) / 31] for c in tl])
        pal[:cp.NPAINT] *= np.array((200, 30, 30)) / 255.0
        show.append(pal[idx])
    w, h = PAGES[P_UNDER][3]
    under = view == 'under'
    page[under] = P_UNDER
    uv[under] = (0.5 / w, 1 - 0.5 / h)
    uv = np.clip(uv, 0.001, 0.999)
    # unmirror: the flipped faces' corners were reversed
    uv[flip] = uv[flip][:, ::-1]

    wa = np.repeat(wheel_atlas[:, :, None], 3, axis=2)
    idx, tl = cp.quantise(wa, wheel_atlas, np.zeros(wheel_atlas.shape, bool))
    blobs.append(cp.ci4_blob(idx, tl, 'wheel'))
    show.append(wa)
    if pdir:
        cp.preview_pages(show, os.path.join(pdir, name + '_hero_pages.png'))

    # mesh: smooth normals by position (across page seams), then welded by uv / page
    S = np.array([1 / hwb, 1 / wr, 1 / hwt])
    Ps = P * S
    Nc = smooth_normals(P, cos_smooth) / S
    Nc /= np.maximum(np.linalg.norm(Nc, axis=1, keepdims=True), 1e-12)
    cls = np.where(zone == GLASS, 0, np.where(zone == PAINT, 2, 1))
    C = np.repeat(np.stack((page * 40, cls * 40, np.zeros(len(P))), -1), 3, axis=0).astype(np.float64)
    T = np.arange(len(P) * 3).reshape(-1, 3)
    near = cc.mkmesh(*cc.weld(Ps.reshape(-1, 3), Nc, uv.reshape(-1, 2), C, T, cos_smooth, key_uv=True))
    far = cc.lod(Ps.reshape(-1, 3), Nc, uv.reshape(-1, 2), C, T, math.cos(math.radians(50)), far_target, key_uv=True)
    ncls = np.round(near.col[near.tris[:, 0], 1] / 40).astype(int)
    pw = len(PAGES)
    out = cp.emit_paged(cc.submesh(near, ncls == 1)) + cp.emit_paged(far) + cp.emit_paged(wheel_mesh, pw)
    out += cp.emit_paged(cc.submesh(near, ncls == 2)) + cp.emit_paged(cc.submesh(near, ncls == 0))
    head = struct.pack('>BBBBHH', 7, len(blobs), cp.NPAINT, 0, round(wr / hwb * 4096), round(hwt / hwb * 4096))
    head += b'\0' * (4 * len(blobs))
    head += b'\0' * (-len(head) % 16)
    print('hero_tex: %-7s near %d (paint %d, glass %d), far %d, wheel %d; %d pages %d bytes' %
          (name, len(near.tris), (ncls == 2).sum(), (ncls == 0).sum(), len(far.tris), len(wheel_mesh.tris),
           len(blobs), sum(len(b) for b in blobs)))
    return head + out, blobs
