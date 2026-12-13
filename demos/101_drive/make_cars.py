#!/usr/bin/env python3
"""make_cars.py <out.bin> [preview dir] — demo 101's own cars (generated, committed, no assets).

Each style is a lofted body: cross-sections along the car (x forward, y up, z right, metres,
origin on the ground between the axles) from a few profile curves (plan width, belt line, top
line), with wheel arches cut into the sides and wells behind them, ends capped. Colours are per
face, so glass, pillars, trim and paint keep sharp edges; details (lamps, grille, plates,
mirrors, spoiler) are thin boxes on the skin. The paint is pure magenta in the bake: emit()
marks it as car colour (shade), the game paints it and, in quality mode, adds the sky sphere
map on top (metallic). The wheel: tyre with rounded shoulders, dished rim with five spokes.

Blob format in car_bake.py ('K6CC', untextured models), so the game draws them the same way."""
import os, sys, math, struct
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import car_bake as cc   # noqa: E402  (weld / decimate / emit / preview)

PAINT = (220, 0, 220)
GLASS = (34, 42, 52)
BLACK = (26, 26, 30)
TRIM = (52, 54, 60)
CHROME = (190, 192, 198)
LAMP = (240, 238, 225)
TAIL = (190, 16, 18)
AMBER = (230, 130, 20)
PLATE = (225, 225, 210)
TYRE = (34, 34, 36)
RIM = (196, 198, 204)
RIMDK = (60, 62, 68)
GRILLE = (96, 98, 104)
INTAKE = (64, 66, 70)
WHEEL_W = (236, 236, 238)


def lerp_curve(pts, x):
    """Piecewise smoothstep through (x, v) points sorted by x."""
    xs = [p[0] for p in pts]
    if x <= xs[0]:
        return pts[0][1]
    if x >= xs[-1]:
        return pts[-1][1]
    for (x0, v0), (x1, v1) in zip(pts, pts[1:]):
        if x0 <= x <= x1:
            t = (x - x0) / (x1 - x0)
            t = t * t * (3 - 2 * t)
            return v0 + (v1 - v0) * t


# ---- styles: metres. top / belt: (x, y) points nose -> tail (sorted by x when used) ---------
STYLES = {
    'saloon': dict(
        L=(2.28, -2.24), W=0.89, hwb=1.33, hwt=0.76, wr=0.31, ybot=0.17, rock=0.30,
        top=[(2.28, 0.68), (2.05, 0.80), (0.95, 0.88), (0.15, 1.40), (-0.95, 1.40), (-1.55, 0.99),
             (-2.10, 0.97), (-2.24, 0.92)],
        belt=[(2.28, 0.60), (2.05, 0.74), (0.95, 0.84), (0.0, 0.90), (-1.55, 0.94), (-2.24, 0.90)],
        cabin=(0.95, -1.55), screen=(0.95, 0.15), rear=(-0.95, -1.55), side=(0.62, -1.12),
        bpill=(-0.18, -0.06), green_in=0.17, ends=(1.55, -1.65), end_pinch=0.26,
        spoiler=None),
    'hatch': dict(
        L=(1.98, -1.86), W=0.85, hwb=1.25, hwt=0.73, wr=0.29, ybot=0.15, rock=0.28,
        top=[(1.98, 0.66), (1.78, 0.79), (0.90, 0.86), (0.10, 1.42), (-1.40, 1.40), (-1.80, 1.10),
             (-1.86, 0.98)],
        belt=[(1.98, 0.58), (1.78, 0.72), (0.90, 0.83), (-1.40, 0.92), (-1.86, 0.90)],
        cabin=(0.90, -1.86), screen=(0.90, 0.10), rear=(-1.40, -1.80), side=(0.58, -1.25),
        bpill=(-0.30, -0.18), green_in=0.16, ends=(1.35, -1.40), end_pinch=0.24,
        spoiler=(-1.36, 1.41, 0.10)),
    'estate': dict(
        L=(2.30, -2.38), W=0.90, hwb=1.36, hwt=0.77, wr=0.31, ybot=0.17, rock=0.30,
        top=[(2.30, 0.68), (2.07, 0.80), (0.98, 0.88), (0.18, 1.42), (-2.05, 1.40), (-2.34, 1.02),
             (-2.38, 0.94)],
        belt=[(2.30, 0.60), (2.07, 0.74), (0.98, 0.84), (-2.00, 0.93), (-2.38, 0.90)],
        cabin=(0.98, -2.38), screen=(0.98, 0.18), rear=(-2.05, -2.34), side=(0.65, -1.95),
        bpill=(-0.16, -0.04), green_in=0.16, ends=(1.60, -1.90), end_pinch=0.24,
        spoiler=None),
    'coupe': dict(
        L=(2.30, -2.20), W=0.93, hwb=1.30, hwt=0.79, wr=0.33, ybot=0.13, rock=0.27,
        top=[(2.30, 0.60), (2.05, 0.72), (0.80, 0.82), (-0.05, 1.27), (-0.70, 1.26), (-1.90, 0.92),
             (-2.20, 0.86)],
        belt=[(2.30, 0.54), (2.05, 0.68), (0.80, 0.79), (-0.60, 0.86), (-2.20, 0.84)],
        cabin=(0.80, -1.90), screen=(0.80, -0.05), rear=(-0.70, -1.75), side=(0.48, -1.00),
        bpill=None, green_in=0.20, ends=(1.50, -1.55), end_pinch=0.22,
        spoiler=(-2.05, 0.98, 0.09)),
    'super': dict(
        L=(2.20, -2.20), W=0.97, hwb=1.33, hwt=0.82, wr=0.34, ybot=0.11, rock=0.25,
        top=[(2.20, 0.46), (1.95, 0.60), (0.75, 0.80), (-0.10, 1.13), (-0.55, 1.13), (-1.95, 0.96),
             (-2.20, 0.90)],
        belt=[(2.20, 0.42), (1.95, 0.56), (0.75, 0.76), (-0.40, 0.86), (-2.20, 0.88)],
        cabin=(0.75, -1.95), screen=(0.75, -0.10), rear=(-0.55, -1.20), side=(0.40, -0.70),
        bpill=None, green_in=0.24, ends=(1.40, -1.50), end_pinch=0.20,
        spoiler=(-2.02, 1.08, 0.12)),
    'formula': dict(formula=True, L=(2.82, -2.32), hwb=1.60, hwt=0.86, wr=0.34),   # formula() builds it
}
# Order = CC_OWN_* in main.c
ORDER = ['saloon', 'hatch', 'estate', 'coupe', 'super', 'formula']
NEAR, FAR, WHEEL_T = 900, 260, 110


# ---- atlas: 64 x 64 grey (I4 + mips), tinted by the vertex colour. Regions in texels -------
AT = 64
R_HEAD = (0, 0, 32, 8)       # headlamp: two projectors, reflector, light strip under them
R_TAIL = (32, 0, 64, 8)      # tail lamp: light bars in a dark housing
R_PLATE = (0, 8, 32, 16)     # plate half (centre at the left: the mirror completes it)
R_GRILLE = (32, 8, 64, 16)   # honeycomb mesh (grille, lower intake)
R_TREAD = (0, 16, 16, 32)    # tread blocks, one per wheel segment
R_GLASS = (16, 16, 32, 32)   # glass: brighter towards the top, a diagonal streak
R_FLAT = (32, 16, 40, 24)    # white: paint and plain parts
R_WFACE = (0, 32, 32, 64)    # wheel face, planar: tyre with sidewall letters, rim, 5 spokes
FLAT_UV = ((R_FLAT[0] + R_FLAT[2]) / 2 / AT, (R_FLAT[1] + R_FLAT[3]) / 2 / AT)


def reg_uv(r, u, v):
    """(u, v) in 0..1 across region r -> atlas uv, half a texel inside its edges."""
    x0, y0, x1, y1 = r
    return ((x0 + 0.5 + u * (x1 - x0 - 1)) / AT, (y0 + 0.5 + v * (y1 - y0 - 1)) / AT)


class Mesh:
    """Unwelded triangles with a colour each (corners get the face colour) and corner uvs."""

    def __init__(self):
        self.P, self.C, self.U = [], [], []

    def tri(self, a, b, c, col, uv=None):
        a, b, c = np.asarray(a, float), np.asarray(b, float), np.asarray(c, float)
        if np.linalg.norm(np.cross(b - a, c - a)) < 1e-9:
            return
        self.P += [a, b, c]
        self.C += [col] * 3
        self.U += list(uv) if uv is not None else [FLAT_UV] * 3

    def quad(self, a, b, c, d, col, uv=None):
        self.tri(a, b, c, col, None if uv is None else (uv[0], uv[1], uv[2]))
        self.tri(a, c, d, col, None if uv is None else (uv[0], uv[2], uv[3]))

    def box(self, lo, hi, col, skip=(), face=None, reg=None):
        """Axis box; faces in skip (e.g. '-z') left out; face gets atlas region reg (u along
        z for x faces, along x otherwise, from the low end; v down from the top)."""
        x0, y0, z0 = lo
        x1, y1, z1 = hi
        f = {'+x': [(x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)],
             '-x': [(x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (x0, y0, z0)],
             '+y': [(x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0)],
             '-y': [(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)],
             '+z': [(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)],
             '-z': [(x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0)]}
        for k, q in f.items():
            if k in skip:
                continue
            uv = None
            if k == face:
                ax = 2 if k[1] == 'x' else 0
                lo_, hi_ = (z0, z1) if ax == 2 else (x0, x1)
                uv = [reg_uv(reg, (p[ax] - lo_) / (hi_ - lo_), (y1 - p[1]) / (y1 - y0)) for p in q]
            self.quad(*q, col, uv)

    def mirrored(self):
        """Adds the z mirror of every triangle (winding flipped)."""
        P = np.array(self.P).reshape(-1, 3, 3)
        M = P[:, ::-1] * np.array([1, 1, -1])
        U = np.array(self.U).reshape(-1, 3, 2)
        self.P = list(P.reshape(-1, 3)) + list(M.reshape(-1, 3))
        self.U = list(U.reshape(-1, 2)) + list(U[:, ::-1].reshape(-1, 2))
        self.C = self.C + self.C


# ---- body ----------------------------------------------------------------------------------

def section(s, x):
    """Right half outline (z, y) from the bottom centre to the top centre, and the kind of
    each edge: under, well, lip, rocker, side, shoulder, green (side glass), edge, roof."""
    xf, xr = s['L']
    top = lerp_curve(sorted(s['top']), x)
    belt = min(lerp_curve(sorted(s['belt']), x), top - 0.02)
    # plan: full width between the ends, rounded towards nose and tail
    ef, er = s['ends']
    f = max((x - ef) / (xf - ef), (er - x) / (er - xr), 0.0)
    w = s['W'] * (1 - s['end_pinch'] * min(f, 1.0) ** 2.0)
    # arches: the side wall starts above the wheel
    ylow, win = s['rock'], w - 0.04
    ra = s['wr'] + 0.07
    for xw in (s['hwb'], -s['hwb']):
        d = abs(x - xw)
        if d < ra:
            ylow = max(ylow, s['wr'] + math.sqrt(ra * ra - d * d) * 1.0)
            win = min(win, s['hwt'] - 0.17)
    ylow = min(ylow, belt - 0.08)
    tall = top - belt > 0.2                          # greenhouse here
    gi = s['green_in'] if tall else 0.05
    wt = w - gi
    pts = [(0.0, s['ybot']), (win, s['ybot']), (win, ylow), (w - 0.02, ylow),
           (w, ylow + (belt - ylow) * 0.25), (w + 0.005, ylow + (belt - ylow) * 0.6),
           (w - 0.02, belt), (wt, top - 0.04), (wt - 0.09, top - 0.012), (0.0, top)]
    kinds = ['under', 'well', 'lip', 'rocker', 'side', 'shoulder', 'green', 'edge', 'roof']
    return pts, kinds[:len(pts) - 1], tall


def face_colour(s, kind, x, tall):
    if kind in ('under', 'well', 'lip'):
        return BLACK
    if kind == 'rocker':
        return TRIM if s.get('skirt', True) else PAINT
    if kind == 'green' and tall:
        a, b = s['side']
        if b <= x <= a:
            if s['bpill'] and s['bpill'][1] <= x <= s['bpill'][0]:
                return BLACK
            return GLASS
        c0, c1 = s['cabin']
        return BLACK if (b - 0.06 <= x <= b or a <= x <= a + 0.06) else PAINT
    if kind in ('edge', 'roof'):
        a, b = s['screen']
        if b <= x <= a and kind == 'roof':
            return GLASS
        a, b = s['rear']
        if b <= x <= a and kind == 'roof':
            return GLASS
        a, b = s['screen']
        if b <= x <= a or (s['rear'][1] <= x <= s['rear'][0]):
            return BLACK if kind == 'edge' else GLASS
    return PAINT


def body(s, coarse=False):
    """coarse: the far body, sections every 0.45 m, arches in 5 steps, no door handles."""
    m = Mesh()
    xf, xr = s['L']
    feats = [xf, xr, *s['cabin'], *s['screen'], *s['rear'], *s['side'], s['side'][0] + 0.06, s['side'][1] - 0.06,
             *s['ends']]
    if s['bpill']:
        feats += list(s['bpill'])
    ra = s['wr'] + 0.07
    for xw in (s['hwb'], -s['hwb']):
        feats += list(xw + ra * np.cos(np.linspace(0, math.pi, 5 if coarse else 11)))
    xs = sorted(set(np.round(list(np.arange(xr, xf, 0.45 if coarse else 0.14)) + feats, 3)), reverse=True)
    gap = 0.06 if coarse else 0.015
    xs = [x for i, x in enumerate(xs) if i == 0 or xs[i - 1] - x > gap or i == len(xs) - 1]
    secs = [(x, *section(s, x)) for x in xs]
    for (x0, p0, k0, t0), (x1, p1, k1, t1) in zip(secs, secs[1:]):
        xm = (x0 + x1) / 2
        _, km, tm = section(s, xm)
        for e in range(len(p0) - 1):
            a, b = (x0, p0[e][1], p0[e][0]), (x0, p0[e + 1][1], p0[e + 1][0])
            c, d = (x1, p1[e + 1][1], p1[e + 1][0]), (x1, p1[e][1], p1[e][0])
            # outward (+z side): a, b on the front section
            col = face_colour(s, km[e], xm, tm)
            uv = None
            if col == GLASS:   # the glass gradient: u along the car, v down from the roof
                uv = [reg_uv(R_GLASS, (xf - p[0]) / (xf - xr), min(max((1.45 - p[1]) / 0.65, 0.0), 1.0))
                      for p in (a, b, c, d)]
            m.quad(a, b, c, d, col, uv)
    # end caps: fan from the section's mid point, coloured by height (bumper band, lamps on top)
    for x, p, _, _, front in ((secs[0][0], secs[0][1], 0, 0, True), (secs[-1][0], secs[-1][1], 0, 0, False)):
        ys = [q[1] for q in p]
        cy = (min(ys) + max(ys)) / 2
        cen = (x, cy, 0.0)
        for e in range(len(p) - 1):
            a, b = (x, p[e][1], p[e][0]), (x, p[e + 1][1], p[e + 1][0])
            ym = (a[1] + b[1] + cy) / 3
            col = TRIM if ym < s['ybot'] + 0.22 else PAINT
            if front:
                m.tri(cen, b, a, col)
            else:
                m.tri(cen, a, b, col)
    details(m, s, secs, coarse)
    m.mirrored()
    return m


def details(m, s, secs, coarse=False):
    """Right half only (mirrored after): lamps, grille, plates, mirrors, spoiler, handles."""
    xf, xr = s['L']
    pf, pr = secs[0][1], secs[-1][1]
    wf = max(q[0] for q in pf)
    wr_ = max(q[0] for q in pr)
    bf = lerp_curve(sorted(s['belt']), xf)
    br = lerp_curve(sorted(s['belt']), xr)
    e = 0.012
    # front: lamps under the belt, grille between, plate, lower intake
    yl = bf - 0.13
    m.box((xf - 0.02, yl, wf * 0.48), (xf + e, yl + 0.10, wf * 0.92), LAMP, skip=('-x',), face='+x', reg=R_HEAD)
    m.box((xf - 0.02, yl + 0.012, wf * 0.92 - 0.06), (xf + e + 0.002, yl + 0.04, wf * 0.92 + 0.004), AMBER, skip=('-x',))
    m.box((xf - 0.02, yl - 0.01, 0.0), (xf + e, yl + 0.09, wf * 0.42), GRILLE, skip=('-x', '-z'), face='+x', reg=R_GRILLE)
    m.box((xf - 0.02, yl - 0.012, wf * 0.42), (xf + e + 0.004, yl + 0.092, wf * 0.44), CHROME, skip=('-x',))
    yp = s['ybot'] + 0.10
    m.box((xf - 0.02, yp, 0.0), (xf + e + 0.004, yp + 0.11, 0.26), PLATE, skip=('-x', '-z'), face='+x', reg=R_PLATE)
    m.box((xf - 0.02, s['ybot'] + 0.03, 0.30), (xf + e, s['ybot'] + 0.13, wf * 0.8), INTAKE, skip=('-x',), face='+x', reg=R_GRILLE)
    # rear: lamps across the corners, plate, exhaust
    yt = br - 0.17
    m.box((xr - e, yt, wr_ * 0.55), (xr + 0.02, yt + 0.13, wr_ * 0.96), TAIL, skip=('+x',), face='-x', reg=R_TAIL)
    m.box((xr - e - 0.002, yt + 0.02, wr_ * 0.55), (xr + 0.02, yt + 0.05, wr_ * 0.66), (230, 230, 230), skip=('+x',))
    m.box((xr - e - 0.004, s['ybot'] + 0.16, 0.0), (xr + 0.02, s['ybot'] + 0.27, 0.26), PLATE, skip=('+x', '-z'), face='-x', reg=R_PLATE)
    m.box((xr - 0.08, s['ybot'] - 0.02, 0.40), (xr + 0.02, s['ybot'] + 0.04, 0.50), CHROME)
    # mirrors on the doors at the A pillar
    a = s['side'][0]
    yb = lerp_curve(sorted(s['belt']), a)
    w = max(q[0] for q in section(s, a)[0])
    m.box((a - 0.16, yb + 0.03, w - 0.03), (a - 0.03, yb + 0.12, w + 0.13), PAINT)
    m.box((a - 0.165, yb + 0.035, w + 0.04), (a - 0.155, yb + 0.115, w + 0.12), (120, 130, 140), skip=('+x',))
    # door handles
    for x in [] if coarse else ([a - 0.75] + ([s['bpill'][1] - 0.45] if s['bpill'] else [])):
        yb = lerp_curve(sorted(s['belt']), x)
        w = max(q[0] for q in section(s, x)[0])
        m.box((x - 0.12, yb - 0.08, w - 0.02), (x, yb - 0.05, w + 0.012), CHROME, skip=('-z',))
    # spoiler: a wing on two posts over the tail
    if s['spoiler']:
        x, y, h = s['spoiler']
        ww = s['W'] * 0.88
        m.box((x - 0.20, y + h, 0.0), (x + 0.02, y + h + 0.03, ww), PAINT, skip=('-z',))
        m.box((x - 0.12, y - 0.02, ww * 0.55), (x - 0.06, y + h, ww * 0.6), BLACK)


# ---- formula car: open wheels, so not the closed loft above. Lofts of superellipse sections
# (monocoque + nose, engine cover with the airbox, sidepods), wings, floor, suspension arms,
# halo and the driver's helmet. Right half, mirrored. --------------------------------------

HELMET = (236, 196, 36)
CARBON = (54, 56, 60)


def oquad(m, q, col, out, uv=None):
    """Quad q (4 points) facing direction out (flipped if its winding faces the other way)."""
    q = [np.asarray(p, float) for p in q]
    n = np.cross(q[1] - q[0], q[2] - q[0]) + np.cross(q[2] - q[0], q[3] - q[0])
    if n.dot(out) < 0:
        q = q[::-1]
        uv = None if uv is None else uv[::-1]
    m.quad(*q, col, uv)


def otri(m, t, col, out):
    t = [np.asarray(p, float) for p in t]
    if np.cross(t[1] - t[0], t[2] - t[0]).dot(out) < 0:
        t = t[::-1]
    m.tri(*t, col)


def loft(m, keys, n, half, col_fn, caps, step=0.1):
    """Sections (x, cz, hw, yb, yt, e) linear between keys, sampled every `step` m; each a
    superellipse of exponent e round (cz, (yb + yt) / 2). half: only the +z half from the
    bottom to the top (the mirror closes it), else the full ring. col_fn(x, z, y) -> colour.
    caps: (front colour, rear colour), None = open."""
    keys = sorted(keys, reverse=True)
    kx = [k[0] for k in keys][::-1]
    xs = sorted(set(np.round(list(np.arange(keys[-1][0], keys[0][0], step)) + kx, 3)), reverse=True)
    xs = [x for i, x in enumerate(xs) if i == 0 or xs[i - 1] - x > 0.02]

    def ring(x):
        cz, hw, yb, yt, e = (float(np.interp(x, kx, [k[j] for k in keys][::-1])) for j in range(1, 6))
        cy, hh = (yb + yt) / 2, (yt - yb) / 2
        a = np.linspace(-math.pi / 2, math.pi / 2, n + 1) if half else np.linspace(0, 2 * math.pi, n + 1)
        c, s = np.cos(a), np.sin(a)
        z = cz + hw * np.sign(c) * np.abs(c) ** (2 / e)
        y = cy + hh * np.sign(s) * np.abs(s) ** (2 / e)
        return [np.array((x, yy, zz)) for zz, yy in zip(z, y)], (cz, cy)
    rings = [ring(x) for x in xs]
    for (r0, c0), (r1, _) in zip(rings, rings[1:]):
        for e in range(n):
            q = (r0[e], r0[e + 1], r1[e + 1], r1[e])
            cen = sum(q) / 4
            out = np.array((0, cen[1] - c0[1], cen[2] - c0[0]))
            oquad(m, q, col_fn(cen[0], cen[2], cen[1]), out)
    for (r, c), col, sx in ((rings[0], caps[0], 1), (rings[-1], caps[1], -1)):
        if col is None:
            continue
        cen = np.array((r[0][0], c[1], 0.0 if half else c[0]))
        for e in range(n):
            otri(m, (cen, r[e], r[e + 1]), col, np.array((sx, 0, 0)))


def rod(m, a, b, w, h, col):
    """Arm from a to b: a flat prism w wide, h thick (side faces only)."""
    a, b = np.asarray(a, float), np.asarray(b, float)
    d = (b - a) / np.linalg.norm(b - a)
    up = np.array((0, 1.0, 0)) if abs(d[1]) < 0.9 else np.array((1.0, 0, 0))
    sd = np.cross(d, up)
    sd /= np.linalg.norm(sd)
    uv = np.cross(sd, d)
    cs = [sd * w + uv * h, -sd * w + uv * h, -sd * w - uv * h, sd * w - uv * h]
    for i in range(4):
        p, q = cs[i], cs[(i + 1) % 4]
        oquad(m, (a + p, a + q, b + q, b + p), col, p + q)


def formula(s, coarse=False):
    """coarse: the far body, lofts every 0.3 m with 5 sides, no mirrors / push rods / small parts."""
    m = Mesh()
    st, nh, nf = (0.3, 4, 6) if coarse else (0.1, 9, 10)   # loft step, half / full ring sides
    cock = (0.32, -0.52)

    def tub_col(x, z, y):
        if y < 0.13:
            return CARBON
        if cock[1] < x < cock[0] and z < 0.21 and y > 0.56:
            return BLACK                     # the cockpit opening
        return PAINT
    # monocoque and nose: x, cz, hw, yb, yt, e
    loft(m, [(2.80, 0, 0.05, 0.17, 0.25, 2.5), (2.50, 0, 0.09, 0.15, 0.32, 3), (1.90, 0, 0.15, 0.13, 0.43, 3.5),
             (1.20, 0, 0.21, 0.11, 0.53, 4), (0.50, 0, 0.27, 0.09, 0.62, 4.5), (-0.55, 0, 0.29, 0.09, 0.64, 4.5),
             (-1.00, 0, 0.22, 0.10, 0.50, 4)], nh, True, tub_col, (PAINT, None), st)
    # engine cover, the airbox intake (front cap) over the driver's head
    loft(m, [(-0.46, 0, 0.10, 0.70, 0.98, 2.4), (-0.70, 0, 0.17, 0.40, 1.00, 3), (-1.15, 0, 0.21, 0.16, 0.86, 3.5),
             (-1.65, 0, 0.15, 0.15, 0.56, 3), (-2.06, 0, 0.08, 0.20, 0.38, 2.5)], nh, True,
         lambda x, z, y: CARBON if y < 0.2 else PAINT, (BLACK, CARBON), st)
    # sidepods: intake front cap, tapering to the coke bottle
    loft(m, [(0.80, 0.46, 0.15, 0.15, 0.47, 3), (0.55, 0.465, 0.18, 0.10, 0.52, 4), (-0.30, 0.445, 0.18, 0.10, 0.49, 4),
             (-1.00, 0.34, 0.12, 0.12, 0.35, 3), (-1.42, 0.26, 0.05, 0.14, 0.24, 2.5)], nf, False,
         lambda x, z, y: CARBON if y < 0.15 else PAINT, (BLACK, CARBON), st)
    # floor, plank edges and the diffuser
    m.box((-1.66, 0.04, 0.0), (1.00, 0.07, 0.66), CARBON, skip=('-z',))
    m.box((-2.02, 0.06, 0.0), (-1.66, 0.21, 0.46), CARBON, skip=('-z',))
    # front wing: main plane, two flaps, endplates, the pylons to the nose
    m.box((2.30, 0.055, 0.0), (2.80, 0.085, 0.86), CARBON, skip=('-z',))
    m.box((2.30, 0.095, 0.16), (2.52, 0.125, 0.86), PAINT, skip=('-z',))
    if not coarse:
        m.box((2.24, 0.135, 0.30), (2.40, 0.160, 0.86), PAINT, skip=('-z',))
    m.box((2.22, 0.045, 0.86), (2.82, 0.29, 0.885), PAINT)
    if not coarse:
        m.box((2.40, 0.08, 0.025), (2.62, 0.17, 0.045), CARBON)
    # rear wing: endplates, main plane, flap, the beam wing and the centre pillar
    m.box((-2.32, 0.40, 0.50), (-1.80, 0.98, 0.525), PAINT)
    m.box((-2.26, 0.78, 0.0), (-1.88, 0.83, 0.50), CARBON, skip=('-z',))
    m.box((-2.30, 0.87, 0.0), (-2.06, 0.93, 0.50), PAINT, skip=('-z',))
    if not coarse:
        m.box((-2.16, 0.38, 0.0), (-1.96, 0.41, 0.50), CARBON, skip=('-z',))
        m.box((-2.06, 0.36, 0.0), (-1.96, 0.78, 0.02), CARBON, skip=('-z',))
        # rain light, exhaust
        m.box((-2.10, 0.27, 0.0), (-2.04, 0.35, 0.05), TAIL, skip=('+x', '-z'), face='-x', reg=R_TAIL)
        m.box((-2.12, 0.43, 0.0), (-2.00, 0.50, 0.04), CHROME, skip=('+x', '-z'))
    # suspension: wishbones and the push rod to each upright (wheel inner faces z 0.70 / 0.65)
    zf, zr = s['hwt'] - 0.15, s['hwt'] - 0.20
    xf, xr = s['hwb'], -s['hwb']
    arms = (((1.78, 0.42, 0.10), (xf, 0.44, zf)), ((1.40, 0.40, 0.14), (xf, 0.44, zf)),
            ((1.80, 0.18, 0.12), (xf, 0.22, zf)), ((1.38, 0.17, 0.18), (xf, 0.22, zf)),
            ((1.55, 0.46, 0.10), (xf + 0.02, 0.20, zf - 0.02)),
            ((-1.28, 0.42, 0.20), (xr, 0.46, zr)), ((-1.95, 0.40, 0.08), (xr, 0.46, zr)),
            ((-1.28, 0.16, 0.30), (xr, 0.20, zr)), ((-1.95, 0.15, 0.10), (xr, 0.20, zr)))
    for a, b in (arms[1], arms[3], arms[5], arms[7]) if coarse else arms:   # far: one leg per wishbone
        rod(m, a, b, 0.022, 0.009, CARBON)
    if not coarse:
        # mirrors on stalks off the sidepods
        rod(m, (0.50, 0.50, 0.32), (0.46, 0.66, 0.46), 0.012, 0.012, CARBON)
        m.box((0.40, 0.62, 0.40), (0.48, 0.71, 0.56), PAINT)
        m.box((0.395, 0.63, 0.41), (0.40, 0.70, 0.55), (120, 130, 140), skip=('+x',))
    # halo: the centre pillar, then a loop round the cockpit down to the tub
    m.box((0.33, 0.60, 0.0), (0.38, 0.86, 0.025), CARBON, skip=('-z',))
    pts = [(-0.05 + 0.40 * math.cos(f), 0.86, 0.22 * math.sin(f)) for f in np.linspace(0, 0.62 * math.pi, 4 if coarse else 7)]
    pts.append((-0.26, 0.64, 0.22))
    for a, b in zip(pts, pts[1:]):
        rod(m, a, b, 0.024, 0.022, CARBON)
    # helmet: half sphere (the mirror closes it), visor band in front
    hc, hr = np.array((-0.26, 0.74, 0.0)), 0.125
    nlat, nlon = (3, 3) if coarse else (6, 6)

    def sp(i, j):
        f = -math.pi / 2 + math.pi * i / nlat
        g = math.pi * j / nlon
        return hc + hr * np.array((math.cos(f) * math.cos(g), math.sin(f), math.cos(f) * math.sin(g)))
    for i in range(nlat):
        for j in range(nlon):
            q = (sp(i, j), sp(i, j + 1), sp(i + 1, j + 1), sp(i + 1, j))
            cen = sum(q) / 4
            d = cen - hc
            visor = d[0] > 0.05 and -0.01 < d[1] < 0.07
            uv = [reg_uv(R_GLASS, 0.5, 0.2 + (0.07 - (p[1] - hc[1])) * 5) for p in q] if visor else None
            oquad(m, q, GLASS if visor else HELMET, d, uv)
    m.mirrored()
    return m


def build(s, coarse=False):
    return formula(s, coarse) if s.get('formula') else body(s, coarse)


# ---- wheel: unit space, radius 0.33, half width 0.12, axle y (outer face +y), x forward -----

def wheel():
    m = Mesh()
    n = 20
    R = 0.33

    def ring(r, y, k):
        a = 2 * math.pi * k / n
        return (r * math.cos(a), y, r * math.sin(a))
    # tyre: inner sidewall edge, shoulder, tread, shoulder, outer sidewall
    prof = [(0.25, -0.12), (0.315, -0.115), (R, -0.09), (R, 0.09), (0.315, 0.115), (0.25, 0.12)]
    for k in range(n):
        for (r0, y0), (r1, y1) in zip(prof, prof[1:]):
            m.quad(ring(r0, y0, k), ring(r0, y0, k + 1), ring(r1, y1, k + 1), ring(r1, y1, k), TYRE)
    # rim: lip, dish down to the spokes plane; spokes (5) vs dark gaps; hub
    for k in range(n):
        m.quad(ring(0.25, 0.12, k), ring(0.25, 0.12, k + 1), ring(0.235, 0.105, k + 1), ring(0.235, 0.105, k), RIM)
        m.quad(ring(0.235, 0.105, k), ring(0.235, 0.105, k + 1), ring(0.215, 0.07, k + 1), ring(0.215, 0.07, k), RIM)
        spoke = k % 4 < 2
        col = RIM if spoke else RIMDK
        y = 0.085 if spoke else 0.04
        m.quad(ring(0.215, 0.07 if not spoke else 0.075, k), ring(0.215, 0.07 if not spoke else 0.075, k + 1),
               ring(0.075, y + 0.01, k + 1), ring(0.075, y + 0.01, k), col)
        m.tri(ring(0.075, y + 0.01, k), ring(0.075, y + 0.01, k + 1), (0, 0.10, 0), RIM if spoke else CHROME)
    # windings above are mixed: turn every face outward (tyre: radial on the tread, the sides
    # along y; rim and hub: +y)
    P = np.array(m.P).reshape(-1, 3, 3)
    cen = P.mean(1)
    nrm = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
    r = np.hypot(cen[:, 0], cen[:, 2])
    rad = cen * np.array([1, 0, 1]) / np.maximum(r, 1e-9)[:, None]
    ys = np.c_[np.zeros(len(cen)), np.sign(cen[:, 1]), np.zeros(len(cen))]
    out = np.where(((r > 0.3) & (np.abs(cen[:, 1]) < 0.1))[:, None], rad, ys)
    flip = (nrm * out).sum(1) < 0
    P[flip] = P[flip][:, ::-1]
    m.P = list(P.reshape(-1, 3))
    # atlas: the tread one block per segment; everything else planar onto the wheel face
    # (letters, rim, the spokes where the geometry has them); the texture carries the colours
    step = 2 * math.pi / n
    U = np.zeros((len(P), 3, 2))
    tread = (r > 0.329) & (np.abs(cen[:, 1]) < 0.095)
    for i, t in enumerate(P):
        if tread[i]:
            seg = math.floor(math.atan2(cen[i, 2], cen[i, 0]) / step)
            for j, p in enumerate(t):
                a = (math.atan2(p[2], p[0]) - seg * step) % (2 * math.pi)
                a = a if a < math.pi else a - 2 * math.pi
                U[i, j] = reg_uv(R_TREAD, (p[1] + 0.09) / 0.18, min(max(a / step, 0.0), 1.0))
        else:
            for j, p in enumerate(t):
                U[i, j] = reg_uv(R_WFACE, 0.5 + p[0] / (2 * R), 0.5 + p[2] / (2 * R))
    m.U = list(U.reshape(-1, 2))
    m.C = [WHEEL_W] * len(m.P)
    return m


def atlas():
    """The grey atlas, drawn 4x oversampled and box-filtered (smooth edges at 64 x 64)."""
    K = 4
    A = np.ones((AT * K, AT * K))         # spare space white: the paint region's mips stay white

    def region(r):
        x0, y0, x1, y1 = r
        w, h = (x1 - x0) * K, (y1 - y0) * K
        # texel-centre coordinates in region units 0..1
        u = (np.arange(w) + 0.5) / w
        v = (np.arange(h) + 0.5) / h
        return np.meshgrid(u, v), (slice(y0 * K, y1 * K), slice(x0 * K, x1 * K)), (x1 - x0) / (y1 - y0)
    # headlamp: chrome reflector, two projectors (dark ring, bright lens), a light strip below
    (u, v), sl, asp = region(R_HEAD)
    t = 0.62 + 0.18 * (1 - v)
    for cx in (0.30, 0.68):
        d = np.hypot((u - cx) * asp, v - 0.42)
        t = np.where(d < 0.36, 0.22, t)
        t = np.where(d < 0.27, 0.80 + 0.2 * (0.27 - d) / 0.27, t)
        t = np.where(d < 0.09, 1.0, t)
    t = np.where((v > 0.84) & (u > 0.08) & (u < 0.94), 1.0, t)
    t = np.where((u < 0.03) | (u > 0.97) | (v < 0.06) | (v > 0.96), 0.30, t)
    A[sl] = t
    # tail lamp: three light bars, dark lenses between, a housing rim
    (u, v), sl, asp = region(R_TAIL)
    t = np.full(u.shape, 0.38)
    for v0 in (0.16, 0.44, 0.72):
        t = np.where((v > v0) & (v < v0 + 0.16) & (u > 0.05), 1.0, t)
    t = np.where((u > 0.62) & (u < 0.66), 0.25, t)
    t = np.where((u < 0.03) | (u > 0.97) | (v < 0.06) | (v > 0.94), 0.22, t)
    A[sl] = t
    # plate half: white, black border, character blocks (unreadable at this size, plate-like)
    (u, v), sl, asp = region(R_PLATE)
    t = np.full(u.shape, 0.95)
    for c0 in (0.04, 0.17, 0.30, 0.47, 0.60):
        t = np.where((u > c0) & (u < c0 + 0.09) & (v > 0.24) & (v < 0.78), 0.12, t)
    t = np.where((u > 0.84) & (u < 0.94) & (v > 0.12) & (v < 0.88), 0.40, t)    # the country band
    t = np.where((u > 0.96) | (v < 0.08) | (v > 0.92), 0.10, t)
    A[sl] = t
    # grille: honeycomb mesh
    (u, v), sl, asp = region(R_GRILLE)
    hx, hy = u * 8, v * 2
    hy2 = hy + 0.5 * (np.floor(hx) % 2)
    fx, fy = hx % 1 - 0.5, hy2 % 1 - 0.5
    t = np.where(np.maximum(np.abs(fx) * 1.1, np.abs(fy)) < 0.33, 0.10, 0.85)
    t = np.where((v < 0.07) | (v > 0.93), 0.9, t)
    A[sl] = t
    # tread: two blocks across the segment, a centre groove, siping
    (u, v), sl, asp = region(R_TREAD)
    t = np.full(u.shape, 0.24)
    t = np.where((np.abs(u - 0.5) < 0.06) | (np.abs(u - 0.22) < 0.03) | (np.abs(u - 0.78) < 0.03), 0.06, t)
    t = np.where(np.abs(((v + 0.35 * u) % 0.5) - 0.25) < 0.035, 0.10, t)
    A[sl] = t
    # glass: brighter to the top, a soft diagonal sky streak
    (u, v), sl, asp = region(R_GLASS)
    t = 0.66 + 0.30 * (1 - v)
    t += 0.30 * np.exp(-((u * 2.2 + v - 0.9) / 0.10) ** 2)
    A[sl] = np.minimum(t, 1.0)
    A[slice(R_FLAT[1] * K, R_FLAT[3] * K), slice(R_FLAT[0] * K, R_FLAT[2] * K)] = 1.0
    # wheel face (planar, centre 0.5, 0.5, radius 0.5 = 0.33 m): tyre sidewall with raised
    # letters, rim lip, machined dish, five spokes (centres at 18 + 72 k degrees, as the mesh),
    # dark gaps, centre cap
    (u, v), sl, asp = region(R_WFACE)
    x, z = (u - 0.5) * 2 * 0.33, (v - 0.5) * 2 * 0.33
    r = np.hypot(x, z)
    a = np.degrees(np.arctan2(z, x)) % 360
    t = np.full(u.shape, 0.16)                                   # sidewall rubber
    band = (r > 0.272) & (r < 0.305)
    letters = ((a % 120) < 52) & ((a * 2.6) % 3.5 < 2.3)          # two words, blocky glyphs
    t = np.where(band & letters & (np.abs(r - 0.288) < 0.011), 0.58, t)
    t = np.where((r > 0.246) & (r < 0.258), 0.10, t)              # bead seat shadow
    t = np.where(r < 0.246, 0.86, t)                              # rim lip
    t = np.where(r < 0.228, 0.68 + 0.14 * np.cos(np.radians(a * 7)) ** 2 * (r > 0.2), t)   # machined
    da = np.abs(((a - 18 + 36) % 72) - 36)                        # angle from the nearest spoke
    spoke = da < 15 * (0.6 + 0.4 * (0.215 - np.minimum(r, 0.215)) / 0.215 + 0.0)
    gap = (r < 0.212) & (r > 0.07) & ~spoke
    t = np.where(gap, 0.12, t)
    t = np.where((r < 0.212) & (r > 0.07) & spoke, 0.92 - 0.25 * (da / 15), t)
    t = np.where(r < 0.07, 0.75, t)
    t = np.where(r < 0.04, 0.95, t)                               # centre cap
    for k in range(5):                                            # wheel nuts
        b = math.radians(18 + 72 * k + 36)
        t = np.where(np.hypot(x - 0.055 * math.cos(b), z - 0.055 * math.sin(b)) < 0.009, 0.4, t)
    t = np.where(r > 0.33, 0.10, t)
    A[sl] = t
    A = A.reshape(AT, K, AT, K).mean((1, 3))
    return np.clip(A, 0, 1)


def surface_class(col):
    """Per vertex colour: 0 glass, 1 the black / trim panels, 2 paint and the small details."""
    glass = np.all(np.abs(col - np.array(GLASS)) < 12, axis=1)
    dark = col.max(1) < 70
    return np.where(glass, 0, np.where(dark, 1, 2))


def bake_mesh(m, target, cos_hard, seams=False):
    """seams: the glass / paint / rest borders keep their outline (deep cuts, the far body)."""
    P = np.array(m.P)
    C = np.array(m.C, np.float64)
    T = np.arange(len(P)).reshape(-1, 3)
    fn = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
    fn /= np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-12)
    N = np.repeat(fn, 3, axis=0)
    U = np.array(m.U, np.float64)
    return cc.lod(P, N, U, C, T, cos_hard, target, key_uv=True, seam_fn=surface_class if seams else None)


submesh = cc.submesh


def bake(name, pdir):
    s = STYLES[name]
    hwb, wr, hwt = s['hwb'], s['wr'], s['hwt']
    S = np.array([1 / hwb, 1 / wr, 1 / hwt])
    b = build(s)
    ntri = len(b.P) // 3
    T3 = np.array(b.P).reshape(-1, 3, 3)
    fn = np.cross(T3[:, 1] - T3[:, 0], T3[:, 2] - T3[:, 0])
    away = (T3.mean(1) - np.array([0, 0.7, 0])) * np.array([0.5, 1, 1])
    inward = int(((fn * away).sum(1) < 0).sum())
    if inward > ntri // 20 and not s.get('formula'):   # open wheel: wings / floor fool the test
        print('make_cars: %s: %d of %d faces point inwards' % (name, inward, ntri))
    b.P = list(np.array(b.P) * S)
    near = bake_mesh(b, NEAR, math.cos(math.radians(32)))
    bf = build(s, coarse=True)
    bf.P = list(np.array(bf.P) * S)
    far = bake_mesh(bf, FAR, math.cos(math.radians(50)), seams=True)
    wm = bake_mesh(wheel(), WHEEL_T, math.cos(math.radians(40)))
    # near split by surface: paint and glass get the sky reflection in quality mode
    tc = near.col[near.tris[:, 0]]
    paint = np.all(np.abs(tc - np.array(PAINT)) < 30, axis=1)
    glass = np.all(np.abs(tc - np.array(GLASS)) < 12, axis=1)
    rest = ~paint & ~glass
    out = cc.emit(submesh(near, rest), False) + cc.emit(far, True) + cc.emit(wm, False)
    out += cc.emit(submesh(near, paint), True) + cc.emit(submesh(near, glass), False)
    # flags: 1 textured (the shared atlas), 2 near split (rest, far, wheel, near paint, near glass)
    head = struct.pack('>BBHHHI', 3, 1, 0, round(wr / hwb * 4096), round(hwt / hwb * 4096), 0)
    head += b'\0' * (-len(head) % 16)
    if pdir:
        cc.preview(near, None, os.path.join(pdir, name + '.png'))
        cc.preview(wm, None, os.path.join(pdir, name + '_wheel.png'))
    print('make_cars: %-7s %4d tris -> near %d (paint %d, glass %d), far %d, wheel %d' %
          (name, ntri, len(near.tris), paint.sum(), glass.sum(), len(far.tris), len(wm.tris)))
    return head + out


LOWPOLY_SMOOTH = 40   # degrees: normals averaged below this crease angle (Gouraud body, hard panel edges)


def bake_lowpoly(name, pdir):
    """cars/<name>/lowpoly.json (blender/lowpoly_car.py): a hand-built low-poly body, flat
    faces with a colour each. Near = the model as is (no decimation), far = it decimated with
    the paint / glass outlines kept; same blob as bake() (paint and glass reflect)."""
    import json
    meta = json.load(open(os.path.join(HERE, 'cars', name, 'lowpoly.json')))
    hwb, wr, hwt = meta['hwb'], meta['wr'], meta['hwt']
    m = Mesh()
    for a, b, c, col in meta['tris']:
        m.tri(a, b, c, tuple(col))
    m.P = list(np.array(m.P) * np.array([1 / hwb, 1 / wr, 1 / hwt]))
    near = bake_mesh(m, NEAR, math.cos(math.radians(LOWPOLY_SMOOTH)))
    far = bake_mesh(m, FAR, math.cos(math.radians(50)), seams=True)
    wm = bake_mesh(wheel(), WHEEL_T, math.cos(math.radians(40)))
    tc = near.col[near.tris[:, 0]]
    paint = np.all(np.abs(tc - np.array(PAINT)) < 30, axis=1)
    glass = np.all(np.abs(tc - np.array(GLASS)) < 12, axis=1)
    rest = ~paint & ~glass
    out = cc.emit(submesh(near, rest), False) + cc.emit(far, True) + cc.emit(wm, False)
    out += cc.emit(submesh(near, paint), True) + cc.emit(submesh(near, glass), False)
    head = struct.pack('>BBHHHI', 3, 1, 0, round(wr / hwb * 4096), round(hwt / hwb * 4096), 0)
    head += b'\0' * (-len(head) % 16)
    if pdir:
        cc.preview(near, None, os.path.join(pdir, name + '.png'))
    print('make_cars: %-7s lowpoly %4d tris -> near %d (paint %d, glass %d), far %d, wheel %d' %
          (name, len(meta['tris']), len(near.tris), paint.sum(), glass.sum(), len(far.tris), len(wm.tris)))
    return head + out


def main():
    out = sys.argv[1]
    pdir = sys.argv[2] if len(sys.argv) > 2 else None
    a = atlas()
    import car_pages
    blobs, pages = [], []
    for n in ORDER:
        if os.path.exists(os.path.join(HERE, 'cars', n, 'lowpoly.json')):  # hand-built low poly
            import hero_tex                                                  # + painted livery pages
            wm = bake_mesh(wheel(), WHEEL_T, math.cos(math.radians(40)))
            b, t = hero_tex.bake(n, wm, a, pdir)
        elif os.path.exists(os.path.join(HERE, 'cars', n, 'car.json')):   # modelled in Blender
            wm = bake_mesh(wheel(), WHEEL_T, math.cos(math.radians(40)))
            b, t = car_pages.bake(n, wm, a, pdir)
        else:
            b, t = bake(n, pdir), None
        blobs.append(b)
        pages.append(t)
    from PIL import Image
    im = Image.fromarray((a * 255 + 0.5).astype(np.uint8), 'L').convert('RGB')
    if pdir:
        im.resize((AT * 8, AT * 8), Image.NEAREST).save(os.path.join(pdir, 'atlas.png'))
    tex = cc.k64bake.tex_blob(im, 'i4', 'cars_atlas', mips=True)
    tex += b'\0' * (-len(tex) % 16)
    head = b'K6CC' + struct.pack('>HH', len(blobs), 0)
    off = len(head) + 4 * len(blobs)
    off += -off % 16
    tab = b''
    for b in blobs:
        tab += struct.pack('>I', off)
        off += len(b)
    head += tab
    head += b'\0' * (-len(head) % 16)
    atlas_off = off
    off += len(tex)
    extra = b''
    for i, (b, t) in enumerate(zip(blobs, pages)):
        if t is None:
            blobs[i] = b[:8] + struct.pack('>I', atlas_off) + b[12:]          # -> the shared atlas
            continue
        offs = b''
        for tb in t:                                                         # own pages
            tb += b'\0' * (-len(tb) % 16)
            offs += struct.pack('>I', off)
            off += len(tb)
            extra += tb
        blobs[i] = b[:8] + offs + b[8 + len(offs):]
    data = head + b''.join(blobs) + tex + extra
    open(out, 'wb').write(data)
    print('make_cars: %s %d bytes (atlas %d)' % (out, len(data), len(tex)))


if __name__ == '__main__':
    main()
