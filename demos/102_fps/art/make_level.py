# Level of the FPS demo (own design): one description makes the visual mesh and the collision.
#   blender -b --python make_level.py
# Writes ../level.glb (textures from level_tex/, light computed here into COLOR_0, baked into a
# k64 world by the build) and ../level.h (collision boxes, floors, crates, containers).
#
# Coordinates in this file are the game's: x east, y up, z south, metres. Only the Blender mesh
# swaps them, so the glTF export comes back to the same axes.
#
# Light is per vertex, computed with own ray casts against the whole level (props too):
#   'e' exterior: sun with shadows + sky visibility. The game tints these materials by the hour.
#   'i' interior: the fixtures below, shadowed. Same at any hour: the lights are on.
#   'x' self-lit, 'w' self-lit and tinted by the hour (daylight seen through a window).
import json
import math
import os
import random
import struct
import sys
import traceback

import bpy
from mathutils import Vector
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

#       name          rep u, rep v, top y of tile, grid, group
MAT = {
    'asphalt':     (3.3, 3.3, 0, 5.0, 'e'),
    'paint_y':     (1.0, 1.0, 0, 5.0, 'e'),
    'paint_w':     (1.0, 1.0, 0, 5.0, 'e'),
    'conc_wall':   (4.0, 4.0, 4.0, 7.0, 'e'),
    'conc_floor':  (3.0, 3.0, 0, 3.4, 'i'),
    'corr_ext':    (1.6, 4.0, 8.0, 5.0, 'e'),
    'corr_int':    (1.6, 4.0, 8.0, 4.0, 'i'),
    'brick':       (2.0, 2.0, 0, 2.2, 'e'),
    'roof':        (4.0, 4.0, 0, 5.0, 'e'),
    'plaster':     (2.0, 3.0, 3.0, 2.0, 'i'),
    'tile':        (2.0, 2.0, 0, 2.0, 'i'),
    'ceil_tile':   (1.2, 1.2, 0, 2.0, 'i'),
    'light_panel': (0, 0, 0, 9.0, 'x'),
    'window':      (0, 0, 0, 9.0, 'e'),
    'window_int':  (0, 0, 0, 9.0, 'w'),
    'door':        (0, 0, 0, 9.0, 'i'),
    'door_x':      (0, 0, 0, 9.0, 'e'),
    'steel_dk':    (1.0, 1.0, 0, 7.0, 'i'),
    'steel_x':     (1.0, 1.0, 0, 10.0, 'e'),
    'steel_y':     (1.0, 1.0, 0, 8.0, 'i'),
    'truss':       (1.0, 1.0, 0, 10.0, 'i'),
    'grate':       (2.0, 2.0, 0, 3.0, 'i'),
    'deck':        (6.0, 6.0, 0, 3.4, 'i'),
    'rack_up':     (0.6, 0.6, 0, 3.0, 'i'),
    'rack_beam':   (1.0, 0.12, 0, 5.0, 'i'),
    'hazard':      (0.6, 0.6, 0, 3.0, 'i'),
    'wood':        (1.4, 0.8, 0, 3.0, 'i'),
    'cabinet':     (0, 0, 0, 9.0, 'i'),
    'locker':      (0, 0, 0, 9.0, 'i'),
    'monitor':     (0, 0, 0, 9.0, 'x'),
    'cardboard':   (0, 0, 0, 9.0, 'i'),
    'sandbag':     (1.6, 0.8, 0, 3.0, 'e'),
}
MAX_PIECE = 10.0                                  # the world baker sorts triangles into 10 m cells

verts, uvs, group, faces, fmat, normals = [], [], [], [], [], []
occl_v, occl_f = [], []                           # shadow-only geometry (the prop instances)
c_box, c_floor, c_crate, c_cont = [], [], [], []
PATCHES = []                                      # (org, U, V, nrm, material): every drawn surface
BOX_SURF = {}                                     # c_box index -> surface class, drawn by the demo
# What a bullet does to each material (SF_* in main.c).
S_CONCRETE, S_METAL, S_WOOD, S_DIRT, S_GLASS = range(5)
SURF = {'asphalt': S_DIRT, 'sandbag': S_DIRT, 'wood': S_WOOD, 'cardboard': S_WOOD,
        'window': S_GLASS, 'window_int': S_GLASS, 'light_panel': S_GLASS, 'monitor': S_GLASS}
for _m in ('corr_ext', 'corr_int', 'roof', 'door', 'door_x', 'steel_dk', 'steel_x', 'steel_y', 'truss', 'grate',
           'deck', 'rack_up', 'rack_beam', 'hazard', 'cabinet', 'locker'):
    SURF[_m] = S_METAL


def patch(org, U, V, nrm, m, fit=False):
    """Grid of quads from org along U and V; U x V = nrm points out of the surface."""
    ru, rv, top, grid, grp = MAT[m]
    lu, lv = U.length, V.length
    if lu < 1e-5 or lv < 1e-5:
        return
    PATCHES.append((org.copy(), U.copy(), V.copy(), nrm.copy(), m))
    nu, nv = max(1, round(lu / grid)), max(1, round(lv / grid))
    du, dv = U / lu, V / lv
    fit = fit or ru == 0
    base = len(verts)
    pts = []
    for j in range(nv + 1):
        for i in range(nu + 1):
            p = org + U * (i / nu) + V * (j / nv)
            if fit:
                t = (i / nu, 1.0 - j / nv)
            else:
                # horizontal surfaces map x / z, walls run along the wall and from the tile top down
                if abs(nrm.y) > 0.5:
                    t = (p.x / ru, p.z / rv)
                else:
                    t = (p.dot(du) / ru, (top - p.y) / rv)
            pts.append((p, t))
    if not fit:                                   # small texture coordinates, tiling unchanged
        su, sv = math.floor(min(t[0] for _, t in pts)), math.floor(min(t[1] for _, t in pts))
        pts = [(p, (t[0] - su, t[1] - sv)) for p, t in pts]
    for p, t in pts:
        verts.append(p)
        uvs.append(t)
        group.append(grp)
        normals.append(nrm)
    for j in range(nv):
        for i in range(nu):
            a = base + j * (nu + 1) + i
            faces.append((a, a + 1, a + nu + 2, a + nu + 1))
            fmat.append(m)


AXES = {
    'px': (Vector((1, 0, 0)), lambda l, h: (Vector((h.x, l.y, h.z)), Vector((0, 0, l.z - h.z)), Vector((0, h.y - l.y, 0)))),
    'nx': (Vector((-1, 0, 0)), lambda l, h: (Vector((l.x, l.y, l.z)), Vector((0, 0, h.z - l.z)), Vector((0, h.y - l.y, 0)))),
    'pz': (Vector((0, 0, 1)), lambda l, h: (Vector((l.x, l.y, h.z)), Vector((h.x - l.x, 0, 0)), Vector((0, h.y - l.y, 0)))),
    'nz': (Vector((0, 0, -1)), lambda l, h: (Vector((h.x, l.y, l.z)), Vector((l.x - h.x, 0, 0)), Vector((0, h.y - l.y, 0)))),
    'py': (Vector((0, 1, 0)), lambda l, h: (Vector((l.x, h.y, h.z)), Vector((h.x - l.x, 0, 0)), Vector((0, 0, l.z - h.z)))),
    'ny': (Vector((0, -1, 0)), lambda l, h: (Vector((l.x, l.y, l.z)), Vector((h.x - l.x, 0, 0)), Vector((0, 0, h.z - l.z)))),
}
SIDES = ('px', 'nx', 'pz', 'nz')


def faces_of(mats):
    if isinstance(mats, str):
        return {f: mats for f in SIDES + ('py',)}
    out = {}
    for k, v in mats.items():
        for f in (SIDES + ('py', 'ny') if k == 'all' else SIDES if k == 'sides' else (k,)):
            out[f] = v
    return out


FACES_SIDES_TOP = 0x37                  # K64_GEO_SIDES | K64_GEO_PY


def box(lo, hi, mats, solid=False, clip=None, fit=False, flags=FACES_SIDES_TOP):
    """Box, split in pieces of MAX_PIECE at most. clip: {face: top y it is drawn up to}."""
    lo, hi = Vector(lo), Vector(hi)
    m = faces_of(mats)
    n = max(1, math.ceil(max(hi.x - lo.x, hi.z - lo.z) / MAX_PIECE - 1e-6))
    along_x = hi.x - lo.x >= hi.z - lo.z
    for i in range(n):
        a, b = lo.copy(), hi.copy()
        if along_x:
            a.x, b.x = lo.x + (hi.x - lo.x) * i / n, lo.x + (hi.x - lo.x) * (i + 1) / n
        else:
            a.z, b.z = lo.z + (hi.z - lo.z) * i / n, lo.z + (hi.z - lo.z) * (i + 1) / n
        for f, name in m.items():
            if not name:
                continue
            if along_x and ((f == 'nx' and i) or (f == 'px' and i < n - 1)):
                continue                              # inner joints between pieces
            if not along_x and ((f == 'nz' and i) or (f == 'pz' and i < n - 1)):
                continue
            aa, bb = a, b
            if clip and f in clip:
                if a.y >= clip[f]:
                    continue
                bb = b.copy()
                bb.y = min(b.y, clip[f])
            nrm, g = AXES[f]
            org, U, V = g(aa, bb)
            patch(org, U, V, nrm, name, fit)
        if solid:
            c_box.append((*a, *b, flags))


FLATS, DECALS = [], []                            # ground surfaces and the markings cut into them


def floor(x0, z0, x1, z1, y, m, solid=True):
    FLATS.append((x0, z0, x1, z1, y, m))
    if solid:
        n = max(1, math.ceil(max(x1 - x0, z1 - z0) / 20.0 - 1e-6))
        for i in range(n):
            if x1 - x0 >= z1 - z0:
                c_floor.append((x0 + (x1 - x0) * i / n, z0, x0 + (x1 - x0) * (i + 1) / n, z1, y, SURF.get(m, S_CONCRETE)))
            else:
                c_floor.append((x0, z0 + (z1 - z0) * i / n, x1, z0 + (z1 - z0) * (i + 1) / n, y, SURF.get(m, S_CONCRETE)))


def decal(x0, z0, x1, z1, y, m):
    """Marking on a floor. The floor is cut around it: coplanar, so no depth fighting at range."""
    DECALS.append((x0, z0, x1, z1, y, m))


def subtract(r, cuts):
    for i, c in enumerate(cuts):
        if c[0] >= r[2] or c[2] <= r[0] or c[1] >= r[3] or c[3] <= r[1]:
            continue
        x0, z0, x1, z1 = r
        out = []
        if c[0] > x0:
            out.append((x0, z0, c[0], z1))
            x0 = c[0]
        if c[2] < x1:
            out.append((c[2], z0, x1, z1))
            x1 = c[2]
        if c[1] > z0:
            out.append((x0, z0, x1, c[1]))
        if c[3] < z1:
            out.append((x0, c[3], x1, z1))
        return [q for o in out for q in subtract(o, cuts[i + 1:])]
    return [r]


def flush_flats():
    for i, d in enumerate(DECALS):
        for x0, z0, x1, z1 in subtract(d[:4], [c for c in DECALS[:i] if abs(c[4] - d[4]) < 1e-4]):
            box((x0, d[4] - 0.01, z0), (x1, d[4], z1), {'py': d[5]})
    for f in FLATS:
        for x0, z0, x1, z1 in subtract(f[:4], [c for c in DECALS if abs(c[4] - f[4]) < 1e-4]):
            box((x0, f[4] - 0.01, z0), (x1, f[4], z1), {'py': f[5]})


def weld_t():
    """Removes T-junctions between coplanar patches: an edge that has another patch's corner along
    it gets that corner as a vertex of its own, otherwise rounding opens a crack onto the sky."""
    global faces, fmat
    rnd = lambda v: round(v * 1000)

    def plane(f):
        n = normals[f[0]]
        return (rnd(n.x), rnd(n.y), rnd(n.z), rnd(n.dot(verts[f[0]])))

    lines = {}
    for f in faces:
        pl = plane(f)
        for vi in f:
            p = verts[vi]
            for ax in range(3):
                o = [rnd(p[k]) for k in range(3) if k != ax]
                lines.setdefault((pl, ax, o[0], o[1]), {})[rnd(p[ax])] = p[ax]
    nf, nm, added = [], [], 0
    for f, m in zip(faces, fmat):
        pl = plane(f)
        ins = []
        for i in range(4):
            a, b = verts[f[i]], verts[f[(i + 1) % 4]]
            ax = [k for k in range(3) if rnd(a[k]) != rnd(b[k])]
            if len(ax) != 1:
                ins.append([])
                continue
            ax = ax[0]
            o = [rnd(a[k]) for k in range(3) if k != ax]
            lo, hi = sorted((rnd(a[ax]), rnd(b[ax])))
            pts = [v for r, v in lines[(pl, ax, o[0], o[1])].items() if lo < r < hi]
            pts.sort(key=lambda v: (v - a[ax]) / (b[ax] - a[ax]))
            ins.append([(i, ax, v) for v in pts])
        if not any(ins):
            nf.append(f)
            nm.append(m)
            continue
        poly, corner = [], []
        for i in range(4):
            corner.append(len(poly))
            poly.append(f[i])
            for e, ax, v in ins[i]:
                ia, ib = f[e], f[(e + 1) % 4]
                a, b = verts[ia], verts[ib]
                s = (v - a[ax]) / (b[ax] - a[ax])
                p = a.copy()
                p[ax] = v
                poly.append(len(verts))
                verts.append(p)
                uvs.append((uvs[ia][0] + (uvs[ib][0] - uvs[ia][0]) * s, uvs[ia][1] + (uvs[ib][1] - uvs[ia][1]) * s))
                group.append(group[ia])
                normals.append(normals[ia])
                added += 1
        clean = [c for c in range(4) if not ins[c] and not ins[(c - 1) % 4]]
        if clean:
            start = corner[clean[0]]
            ring = poly[start:] + poly[:start]
            for i in range(1, len(ring) - 1):
                nf.append((ring[0], ring[i], ring[i + 1]))
                nm.append(m)
        else:
            c = len(verts)
            verts.append(sum((verts[v] for v in f), Vector((0, 0, 0))) / 4)
            uvs.append((sum(uvs[v][0] for v in f) / 4, sum(uvs[v][1] for v in f) / 4))
            group.append(group[f[0]])
            normals.append(normals[f[0]])
            for i in range(len(poly)):
                nf.append((c, poly[i], poly[(i + 1) % len(poly)]))
                nm.append(m)
    faces[:] = nf
    fmat[:] = nm
    return added


def wall(axis, a0, a1, c0, c1, h, holes, low, high, cap=None, inner=None):
    """Wall along `axis` from a0 to a1, across c0..c1. `low` / `high` paint its two faces.
    holes: (s0, s1, y0, y1, kind), kind 'door' or 'window'. inner: {'low': ymax} clips a face."""
    xa = axis == 'x'
    fl, fh, fe0, fe1 = ('nz', 'pz', 'nx', 'px') if xa else ('nx', 'px', 'nz', 'pz')

    def seg(s0, s1, y0, y1, e0, e1, top, solid=True):
        lo = (s0, y0, c0) if xa else (c0, y0, s0)
        hi = (s1, y1, c1) if xa else (c1, y1, s1)
        cl = {}
        if inner:
            for k, f in (('low', fl), ('high', fh)):
                if k in inner:
                    cl[f] = inner[k]
        box(lo, hi, {fl: low, fh: high, fe0: e0, fe1: e1, 'py': top}, solid=solid, clip=cl)

    pos = a0
    holes = sorted(holes)
    for s0, s1, y0, y1, kind in holes:
        if s0 > pos:
            seg(pos, s0, 0, h, cap if pos == a0 else 'steel_dk', 'steel_dk', cap)
        if y1 < h:
            seg(s0, s1, y1, h, None, None, cap)               # lintel
            lo = (s0, y1 - 0.001, c0) if xa else (c0, y1 - 0.001, s0)
            hi = (s1, y1, c1) if xa else (c1, y1, s1)
            box(lo, hi, {'ny': 'steel_dk'})
        if y0 > 0:
            seg(s0, s1, 0, y0, None, None, 'steel_dk')        # under the sill
        if kind == 'window':
            lo = (s0, y0, (c0 + c1) * 0.5) if xa else ((c0 + c1) * 0.5, y0, s0)
            hi = (s1, y1, (c0 + c1) * 0.5) if xa else ((c0 + c1) * 0.5, y1, s1)
            # outer face: the one on the outside of the block (the low / high that is brick)
            glass_low = 'window' if low == 'brick' else 'window_int'
            glass_high = 'window' if high == 'brick' else 'window_int'
            box(lo, hi, {fl: glass_low, fh: glass_high})
            c_box.append((*(Vector(lo) + Vector((0, 0, -0.12) if xa else (-0.12, 0, 0))),
                          *(Vector(hi) + Vector((0, 0, 0.12) if xa else (0.12, 0, 0))), FACES_SIDES_TOP))
        pos = s1
    if pos < a1:
        seg(pos, a1, 0, h, 'steel_dk' if holes else cap, cap, cap)


def crate(x, z, y):
    c_crate.append((x, z, y))
    BOX_SURF[len(c_box)] = S_WOOD
    c_box.append((x - 0.6, y, z - 0.6, x + 0.6, y + 1.2, z + 0.6, FACES_SIDES_TOP))
    occluder((x - 0.6, y, z - 0.6), (x + 0.6, y + 1.2, z + 0.6))


def container(x, z, y, along_x, col):
    h = (3.0, 2.6, 1.2) if along_x else (1.2, 2.6, 3.0)
    c_cont.append((x, z, y, 1 if along_x else 0, col))
    BOX_SURF[len(c_box)] = S_METAL
    c_box.append((x - h[0], y, z - h[2], x + h[0], y + h[1], z + h[2], FACES_SIDES_TOP))
    occluder((x - h[0], y, z - h[2]), (x + h[0], y + h[1], z + h[2]))


def occluder(lo, hi):
    b = len(occl_v)
    for z in (lo[2], hi[2]):
        for y in (lo[1], hi[1]):
            for x in (lo[0], hi[0]):
                occl_v.append(Vector((x, y, z)))
    for q in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
        occl_f.append(tuple(b + i for i in q))


# ---- interior fixtures: position, colour, radius
LAMPS = []


def fixture(x, y, z, sx, sz, rgb, radius):
    """Ceiling panel seen from below and the point light under it."""
    box((x - sx, y, z - sz), (x + sx, y + 0.02, z + sz), {'ny': 'light_panel', 'sides': 'steel_dk'})
    LAMPS.append((Vector((x, y - 0.25, z)), rgb, radius))


# ---- the level -------------------------------------------------------------------------------
def yard():
    wh = (-30, -36, 0, -14)                       # footprint: the tiles are cut around it
    of = lambda x, z: 12 <= x and x + 10 <= 34 and 14 <= z and z + 10 <= 32
    for iz in range(8):
        for ix in range(8):
            x0, z0 = -40 + 10 * ix, -40 + 10 * iz
            if not of(x0, z0):
                for a, b, c, d in subtract((x0, z0, x0 + 10, z0 + 10), [wh]):
                    FLATS.append((a, b, c, d, 0.0, 'asphalt'))
    for iz in range(4):
        for ix in range(4):
            c_floor.append((-40 + 20 * ix, -40 + 20 * iz, -20 + 20 * ix, -20 + 20 * iz, 0.0, S_DIRT))
    # markings: the lane to the warehouse door, a loading bay, parking in front of the offices
    for i in range(7):
        z = -12 + i * 3.6
        decal(-15.1, z, -14.9, z + 2.0, 0.0, 'paint_w')
    decal(-22, -13.2, -8, -12.95, 0.0, 'paint_y')
    decal(-22, -8.2, -8, -7.95, 0.0, 'paint_y')
    decal(-22, -12.95, -21.75, -8.2, 0.0, 'paint_y')
    decal(-8.25, -12.95, -8, -8.2, 0.0, 'paint_y')
    for i in range(6):
        x = 13 + i * 3.2
        decal(x, 9.6, x + 0.14, 13.6, 0.0, 'paint_w')
    # perimeter: concrete panels between pilasters, a cap along the top
    # (only the faces the yard can see: the player never gets outside)
    for lo, hi, inner in (((-40.4, 0, -40.4), (40, 4, -40), 'pz'), ((-40.4, 0, 40), (40, 4, 40.4), 'nz'), ((-40.4, 0, -40), (-40, 4, 40), 'px')):
        box(lo, hi, {inner: 'conc_wall', 'py': 'conc_wall'}, solid=True)
        box((lo[0] - 0.1, 4, lo[2] - 0.1), (hi[0] + 0.1, 4.15, hi[2] + 0.1), {inner: 'steel_x', 'py': 'steel_x'})
    for i in range(1, 8):
        p = -40 + i * 10
        box((p - 0.3, 0, -40), (p + 0.3, 4.3, -39.7), {'sides': 'conc_wall', 'py': 'steel_x'})
        box((p - 0.3, 0, 39.7), (p + 0.3, 4.3, 40), {'sides': 'conc_wall', 'py': 'steel_x'})
        box((-40, 0, p - 0.3), (-39.7, 4.3, p + 0.3), {'sides': 'conc_wall', 'py': 'steel_x'})


def warehouse():
    Y = 0.05
    wa = dict(low='corr_ext', high='corr_int', cap='steel_x')
    wb = dict(low='corr_int', high='corr_ext', cap='steel_x')
    wall('x', -30, 0, -36, -35.7, 8, [], **wa)                                    # north
    wall('z', -35.7, -14, -30, -29.7, 8, [], **wa)                                # west
    wall('z', -35.7, -14.3, -0.3, 0, 8, [(-26, -23.5, 0, 2.6, 'door')], **wb)      # east, side door
    wall('x', -30, 0, -14.3, -14, 8, [(-18, -12, 0, 5, 'door')], **wb)             # south, truck door
    # base course outside, frames on the doors
    box((-30.1, 0, -36.1), (0.1, 0.5, -36), {'sides': 'conc_wall', 'py': 'steel_x'})
    box((-30.1, 0, -36), (-30, 0.5, -13.9), {'sides': 'conc_wall', 'py': 'steel_x'})
    box((-30.1, 0, -14), (-18, 0.5, -13.9), {'sides': 'conc_wall', 'py': 'steel_x'})
    box((-12, 0, -14), (0.1, 0.5, -13.9), {'sides': 'conc_wall', 'py': 'steel_x'})
    box((-18.2, 0, -14.42), (-18, 5.2, -13.88), {'all': 'hazard'})
    box((-12, 0, -14.42), (-11.8, 5.2, -13.88), {'all': 'hazard'})
    box((-18.2, 5, -14.42), (-11.8, 5.2, -13.88), {'all': 'hazard'})
    # roof deck and its underside
    box((-30.2, 8, -36.2), (0.2, 8.3, -13.8), {'py': 'corr_ext', 'sides': 'steel_x'})
    for i in range(3):
        x0 = -30.2 + 10.13 * i
        c_box.append((x0, 8, -36.2, x0 + 10.13, 8.3, -13.8, 0x0C))
    box((-29.7, 7.98, -35.7), (-0.3, 8, -14.3), {'ny': 'deck'})
    # floor, painted walkway and loading zone
    floor(-29.7, -35.7, -0.3, -14.3, Y, 'conc_floor')
    decal(-15.12, -32, -14.88, -14.3, Y, 'paint_y')
    decal(-20, -18, -10, -17.8, Y, 'hazard')
    # columns with a hazard band, trusses overhead
    for x in (-20, -10):
        box((x - 0.25, 0, -25.25), (x + 0.25, 8, -24.75), {'sides': 'truss'}, solid=True)
        box((x - 0.27, 0.6, -25.27), (x + 0.27, 1.2, -24.73), {'sides': 'hazard'})
        box((x - 0.4, Y, -25.4), (x + 0.4, 0.2, -24.6), {'sides': 'steel_dk', 'py': 'steel_dk'})
    for i in range(3):
        x = -24 + 9 * i
        box((x - 0.15, 7.2, -35.7), (x + 0.15, 7.6, -14.3), {'all': 'truss'})
        box((x - 0.06, 6.4, -35.7), (x + 0.06, 7.2, -35.5), {'all': 'truss'})
        box((x - 0.06, 6.4, -14.5), (x + 0.06, 7.2, -14.3), {'all': 'truss'})
    for z in (-30, -25, -19):
        box((-29.7, 7.3, z - 0.08), (-0.3, 7.5, z + 0.08), {'all': 'truss'})
    # pipes along the north wall, fixtures
    box((-29.7, 6.1, -35.68), (-0.3, 6.25, -35.53), {'py': 'steel_dk', 'pz': 'steel_dk', 'ny': 'steel_dk'})
    box((-29.7, 5.6, -35.68), (-0.3, 5.72, -35.56), {'py': 'steel_dk', 'pz': 'steel_dk', 'ny': 'steel_dk'})
    for x, z in ((-24, -30), (-15, -30), (-6, -30), (-24, -20), (-15, -20), (-6, -20)):
        fixture(x, 7.1, z, 0.7, 0.25, (1.0, 0.94, 0.8), 15.0)
    # catwalk along the north wall, rail, steps down to the east
    Y2 = 4.2
    box((-29.7, 4.0, -35.7), (-8.0, Y2, -32.5), {'py': 'grate', 'ny': 'steel_dk', 'pz': 'steel_dk'})
    for i in range(3):
        x0 = -29.7 + 7.23 * i
        c_box.append((x0, 4.0, -35.7, x0 + 7.23, Y2, -32.5, 0x3F))
        c_box.append((x0, Y2, -32.5, x0 + 7.23, 5.2, -32.5, 0x30))
    box((-29.7, 5.0, -32.56), (-8.0, 5.08, -32.5), {'all': 'steel_y'})
    box((-29.7, 4.55, -32.54), (-8.0, 4.6, -32.5), {'all': 'steel_y'})
    for i in range(8):
        x = -29.6 + 3.0 * i
        box((x, Y2, -32.56), (x + 0.06, 5.0, -32.5), {'sides': 'steel_y'})
    for x in (-27, -19.5, -12):
        box((x - 0.08, Y, -32.7), (x + 0.08, 4.0, -32.5), {'sides': 'truss'})
    for i in range(21):
        x0, top = -8.0 + 0.3 * i, Y2 - (i + 1) * 0.2
        box((x0, 0, -35.7), (x0 + 0.3, top, -33.7), {'py': 'grate', 'pz': 'steel_dk', 'px': 'steel_y'})
    # pallet racks in two runs, the gap keeps the aisle at x -15 open
    for x0, x1 in ((-25.0, -17.0), (-13.0, -5.0)):
        c_box.append((x0, 0, -22.4, x1, 4.2, -21.2, FACES_SIDES_TOP))
        n = 2
        step = (x1 - x0) / n
        for i in range(n + 1):
            x = x0 + step * i
            for z in (-22.4, -21.32):
                box((x - 0.05, Y, z), (x + 0.05, 4.2, z + 0.08), {'sides': 'rack_up'})
        for y in (1.5, 2.9, 4.1):
            for z in (-22.4, -21.32):
                box((x0, y, z), (x1, y + 0.12, z + 0.08), {'all': 'rack_beam'})
            box((x0, y + 0.08, -22.34), (x1, y + 0.1, -21.3), {'py': 'wood'})
        rng = random.Random(int(x0) * 7)
        for shelf, y in enumerate((Y, 1.6, 3.0)):
            for i in range(n * 2):
                if rng.random() < 0.2:
                    continue
                sx = x0 + step * (i + 0.5) / 2.0 + rng.uniform(-0.2, 0.2)
                w_, h_ = rng.uniform(0.75, 1.0), rng.uniform(0.7, 1.05)
                z0 = -22.25 + rng.uniform(0, 0.08)
                box((sx - w_, y, z0), (sx + w_ * 0.5 + 0.6, y + h_, -21.4), {'sides': 'cardboard', 'py': 'cardboard'})
    # stacks of crates
    crate(-28, -22, Y); crate(-28, -20.6, Y); crate(-28, -20.6, Y + 1.2)
    crate(-7, -18.6, Y); crate(-7, -19.9, Y)


OX0, OX1, OZ0, OZ1 = 12.0, 34.0, 14.0, 32.0
T = 0.25


def desk(x, z, along_x):
    a, b = (0.8, 0.4) if along_x else (0.4, 0.8)
    box((x - a, 0.72, z - b), (x + a, 0.77, z + b), {'py': 'wood', 'sides': 'wood'}, solid=False)
    box((x - a + 0.02, 0.05, z - b + 0.04), (x - a + 0.42, 0.72, z + b - 0.04), {'sides': 'cabinet'}, fit=True)
    box((x + a - 0.42, 0.05, z - b + 0.04), (x + a - 0.02, 0.72, z + b - 0.04), {'sides': 'cabinet'}, fit=True)
    c_box.append((x - a, 0.05, z - b, x + a, 0.77, z + b, FACES_SIDES_TOP))
    box((x - 0.18, 0.77, z - 0.15), (x + 0.18, 1.08, z + 0.15), {'pz': 'monitor', 'nz': 'steel_dk', 'px': 'steel_dk', 'nx': 'steel_dk', 'py': 'steel_dk'})


def cabinets(x, z, n, along_x):
    for i in range(n):
        cx, cz = (x + i * 0.62, z) if along_x else (x, z + i * 0.62)
        box((cx - 0.3, 0.05, cz - 0.25), (cx + 0.3, 1.5, cz + 0.25), {'nz': 'cabinet', 'pz': 'cabinet', 'nx': 'cabinet', 'px': 'cabinet', 'py': 'steel_dk'},
            fit=True, solid=True)


def lockers(x, z, n, along_x):
    for i in range(n):
        cx, cz = (x + i * 0.8, z) if along_x else (x, z + i * 0.8)
        box((cx - 0.38, 0.05, cz - 0.25), (cx + 0.38, 2.0, cz + 0.25),
            {'pz': 'locker', 'nz': 'steel_dk', 'px': 'locker', 'nx': 'locker', 'py': 'steel_dk'}, fit=True, solid=True)


def offices():
    Y, H, C = 0.05, 4.0, 3.0
    # outer walls: brick outside, plaster inside up to the ceiling
    bw = dict(h=H, cap='steel_x')
    wall('x', OX0, OX1, OZ1 - T, OZ1, holes=[(15, 17, 1.0, 2.2, 'window'), (20, 22, 1.0, 2.2, 'window'), (26, 28, 1.0, 2.2, 'window'), (30.5, 32.5, 1.0, 2.2, 'window')],
         low='plaster', high='brick', inner={'low': C}, **bw)
    wall('x', OX0, OX1, OZ0, OZ0 + T, holes=[(15, 17, 1.0, 2.2, 'window'), (20, 22, 1.0, 2.2, 'window'), (28, 29.6, 0, 2.2, 'door')],
         low='brick', high='plaster', inner={'high': C}, **bw)
    wall('z', OZ0 + T, OZ1 - T, OX0, OX0 + T, holes=[(17, 19, 1.0, 2.2, 'window'), (22.4, 24, 0, 2.2, 'door'), (27, 29, 1.0, 2.2, 'window')],
         low='brick', high='plaster', inner={'high': C}, **bw)
    wall('z', OZ0 + T, OZ1 - T, OX1 - T, OX1, holes=[(17, 19, 1.0, 2.2, 'window'), (22.4, 24, 0, 2.2, 'door'), (27, 29, 1.0, 2.2, 'window')],
         low='plaster', high='brick', inner={'low': C}, **bw)
    # plinth and a concrete band over the windows, lamp over the doors
    for lo, hi in (((OX0 - 0.08, 0, OZ1), (OX1 + 0.08, 0.45, OZ1 + 0.08)), ((OX0 - 0.08, 0, OZ0 - 0.08), (28, 0.45, OZ0)), ((29.6, 0, OZ0 - 0.08), (OX1 + 0.08, 0.45, OZ0)),
                   ((OX0 - 0.08, 0, OZ0), (OX0, 0.45, 22.4)), ((OX0 - 0.08, 0, 24), (OX0, 0.45, OZ1)), ((OX1, 0, OZ0), (OX1 + 0.08, 0.45, 22.4)), ((OX1, 0, 24), (OX1 + 0.08, 0.45, OZ1))):
        box(lo, hi, {'sides': 'conc_wall', 'py': 'steel_x'})
    for lo, hi in (((OX0 - 0.05, 2.75, OZ1), (OX1 + 0.05, 3.0, OZ1 + 0.05)), ((OX0 - 0.05, 2.75, OZ0 - 0.05), (OX1 + 0.05, 3.0, OZ0)),
                   ((OX0 - 0.05, 2.75, OZ0), (OX0, 3.0, OZ1)), ((OX1, 2.75, OZ0), (OX1 + 0.05, 3.0, OZ1))):
        box(lo, hi, {'sides': 'conc_wall', 'py': 'steel_x', 'ny': 'steel_x'})
    # flat roof inside the parapet, air handlers on it
    box((OX0, 3.6, OZ0), (OX1, 3.62, OZ1), {'py': 'roof'})
    c_box.append((OX0, 3.6, OZ0, OX1, 3.8, OZ1, 0x0C))
    for x, z in ((18, 20), (27, 26)):
        box((x - 1.0, 3.62, z - 0.7), (x + 1.0, 4.5, z + 0.7), {'sides': 'corr_ext', 'py': 'steel_x'})
    # ceiling, floor
    box((OX0 + T, C, OZ0 + T), (OX1 - T, C + 0.02, OZ1 - T), {'ny': 'ceil_tile'})
    floor(OX0 + T, OZ0 + T, OX1 - T, 21.9, Y, 'tile')
    floor(OX0 + T, 21.9, OX1 - T, 24.5, Y, 'conc_floor')
    floor(OX0 + T, 24.5, OX1 - T, OZ1 - T, Y, 'tile')
    # corridor walls with the room doors, walls between the rooms
    inner = dict(h=C, cap='steel_dk')
    wall('x', OX0 + T, OX1 - T, 21.9, 22.05, holes=[(16, 17.4, 0, 2.2, 'door'), (27, 28.4, 0, 2.2, 'door')], low='plaster', high='plaster', **inner)
    wall('x', OX0 + T, OX1 - T, 24.35, 24.5, holes=[(18, 19.4, 0, 2.2, 'door'), (28, 29.4, 0, 2.2, 'door')], low='plaster', high='plaster', **inner)
    wall('z', OZ0 + T, 21.9, 22.9, 23.05, holes=[], low='plaster', high='plaster', **inner)
    wall('z', 24.5, OZ1 - T, 22.9, 23.05, holes=[], low='plaster', high='plaster', **inner)
    # door leaves standing open against the walls, frames around the openings
    def leaf(lo, hi):
        box(lo, hi, {'sides': 'door'}, fit=True, solid=True)
    leaf((16.0, 0.05, 20.5), (16.05, 2.15, 21.9))
    leaf((27.0, 0.05, 20.5), (27.05, 2.15, 21.9))
    leaf((18.0, 0.05, 24.5), (18.05, 2.15, 25.9))
    leaf((28.0, 0.05, 24.5), (28.05, 2.15, 25.9))
    for lo, hi in (((OX0 + T, 0.05, 22.4), (OX0 + T + 0.04, 2.25, 22.46)), ((OX0 + T, 0.05, 23.94), (OX0 + T + 0.04, 2.25, 24.0))):
        box(lo, hi, {'all': 'steel_dk'})
    # exterior doors: canopy with a lamp over the west one
    box((11.2, 2.45, 22.0), (12.0, 2.55, 24.4), {'all': 'steel_x'})
    box((34.0, 2.45, 22.0), (34.8, 2.55, 24.4), {'all': 'steel_x'})
    for x, z in ((14.5, 18), (19.8, 18), (26, 18), (31, 18), (14.5, 28), (19.8, 28), (26, 28), (31, 28)):
        fixture(x, C - 0.02, z, 0.55, 0.28, (1.0, 0.97, 0.88), 8.0)
    for x in (16, 22, 28):
        fixture(x, C - 0.02, 23.2, 0.28, 0.5, (1.0, 0.92, 0.72), 5.5)
    desk(16, 19, True); desk(19.5, 16.5, True); desk(26, 18.5, False); desk(31, 16.2, True)
    desk(14.5, 29.2, True); desk(20.5, 26.5, False); desk(26.5, 30, True); desk(32, 26.5, False)
    cabinets(13, 14.6, 4, True)
    cabinets(29, 31.3, 4, True)
    lockers(23.6, 21.4, 3, True)


def military():
    # sandbag nests at the crossings: waist high cover
    for lo, hi in (((-7, 0, 12), (-1.5, 1.05, 12.7)), ((-7.7, 0, 12), (-7, 1.05, 16)), ((8, 0, -13), (14, 1.05, -12.3)), ((-37, 0, 12), (-31, 1.05, 12.7)),
                   ((16, 0, -16), (19, 1.05, -15.3)), ((-36, 0, -30), (-35.3, 1.05, -24))):
        box(lo, hi, {'sides': 'sandbag', 'py': 'sandbag'}, solid=True)
    # watch tower in the north east corner: legs, deck, roof
    x, z = 33.5, -34
    for dx, dz in ((-1.5, -1.5), (1.5, -1.5), (-1.5, 1.5), (1.5, 1.5)):
        box((x + dx - 0.12, 0, z + dz - 0.12), (x + dx + 0.12, 6.0, z + dz + 0.12), {'sides': 'steel_x'}, solid=True)
    box((x - 2.1, 6.0, z - 2.1), (x + 2.1, 6.2, z + 2.1), {'all': 'steel_x'})
    for lo, hi in (((x - 2.1, 6.2, z - 2.1), (x + 2.1, 7.2, z - 2.0)), ((x - 2.1, 6.2, z + 2.0), (x + 2.1, 7.2, z + 2.1)),
                   ((x - 2.1, 6.2, z - 2.0), (x - 2.0, 7.2, z + 2.0)), ((x + 2.0, 6.2, z - 2.0), (x + 2.1, 7.2, z + 2.0))):
        box(lo, hi, {'all': 'corr_ext'})
    box((x - 2.4, 8.4, z - 2.4), (x + 2.4, 8.55, z + 2.4), {'all': 'corr_ext'})
    for dx, dz in ((-2.0, -2.0), (2.0, -2.0), (-2.0, 2.0), (2.0, 2.0)):
        box((x + dx - 0.05, 7.2, z + dz - 0.05), (x + dx + 0.05, 8.4, z + dz + 0.05), {'sides': 'steel_x'})
    # crates and containers (prop instances; here their collision and their shadow)
    crate(3, -6, 0); crate(4.3, -6, 0); crate(3.6, -6, 1.2); crate(-6, 24, 0); crate(26, -2, 0); crate(27.3, -2, 0); crate(-12, -11, 0)
    container(10, -30, 0, True, 0); container(10, -30, 2.6, True, 1); container(22, -30, 0, True, 2); container(33, -12, 0, False, 1)
    container(-20, 8, 0, True, 3); container(-26, 20, 0, False, 0); container(-26, 20, 2.6, False, 2)
    container(4, 22, 0, False, 2); container(24, 7, 0, True, 1)
    # shadows of the lamp posts are too thin to see: they stay out of the bake


# ---- light ------------------------------------------------------------------------------------
SUN = Vector((0.42, 0.80, 0.42)).normalized()
SUN_RGB = (0.60, 0.56, 0.47)
SKY_RGB = (0.46, 0.50, 0.58)
AMB_INT = (0.11, 0.11, 0.12)


def bake_light():
    bvh = BVHTree.FromPolygons([tuple(v) for v in verts] + [tuple(v) for v in occl_v],
                               list(faces) + [tuple(i + len(verts) for i in f) for f in occl_f], all_triangles=False, epsilon=0.0)
    rng = random.Random(102)
    hemi = []
    for i in range(32):                               # cosine weighted, fixed set
        u, v = (i + 0.5) / 32.0, rng.random()
        r, a = math.sqrt(u), 2 * math.pi * v
        hemi.append(Vector((r * math.cos(a), r * math.sin(a), math.sqrt(1 - u))))
    out = []
    for p, n, g in zip(verts, normals, group):
        if g == 'x':
            out.append((1.0, 1.0, 1.0))
            continue
        if g == 'w':
            out.append((0.92, 0.92, 0.92))
            continue
        o = p + n * 0.04
        if g == 'e':
            t = Vector((1, 0, 0)) if abs(n.x) < 0.9 else Vector((0, 1, 0))
            tx = n.cross(t).normalized()
            ty = n.cross(tx)
            vis = 0
            for h in hemi:
                d = tx * h.x + ty * h.y + n * h.z
                if bvh.ray_cast(o, d, 18.0)[0] is None:
                    vis += 1
            ao = vis / len(hemi)
            ndl = max(n.dot(SUN), 0.0)
            sun = 0.0
            if ndl > 0.0 and bvh.ray_cast(o, SUN, 60.0)[0] is None:
                sun = ndl
            out.append(tuple(SKY_RGB[c] * (0.25 + 0.75 * ao) + SUN_RGB[c] * sun for c in range(3)))
        else:
            rgb = [AMB_INT[c] for c in range(3)]
            for lp, lc, rad in LAMPS:
                d = lp - p
                dist = d.length
                if dist > rad or dist < 1e-3:
                    continue
                d /= dist
                ndl = max(n.dot(d), 0.0) * 0.72 + 0.28                 # soft: a panel light wraps
                if bvh.ray_cast(o, d, dist - 0.1)[0] is not None:
                    continue
                k = (1.0 - dist / rad) ** 1.4 * ndl * 1.15
                for c in range(3):
                    rgb[c] += lc[c] * k
            # the open ends of a dark room still get some of the day
            out.append(tuple(rgb))
    return [(min(c[0], 1.0), min(c[1], 1.0), min(c[2], 1.0)) for c in out]


# ---- output -----------------------------------------------------------------------------------
def material(tex):
    m = bpy.data.materials.get(tex)
    if m:
        return m
    m = bpy.data.materials.new(tex)
    m.use_nodes = True
    nt = m.node_tree
    b = nt.nodes['Principled BSDF']
    b.inputs['Roughness'].default_value = 0.8
    im = nt.nodes.new('ShaderNodeTexImage')
    im.image = bpy.data.images.load(os.path.join(HERE, 'level_tex', tex + '.png'))
    nt.links.new(im.outputs['Color'], b.inputs['Base Color'])
    return m


def export(colors):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    me = bpy.data.meshes.new('level')
    me.from_pydata([(v.x, -v.z, v.y) for v in verts], [], faces)
    names = sorted(set(fmat))
    for n in names:
        me.materials.append(material(n))
    idx = {n: i for i, n in enumerate(names)}
    me.polygons.foreach_set('material_index', [idx[m] for m in fmat])
    uv = me.uv_layers.new(name='UVMap')
    col = me.color_attributes.new(name='Col', type='FLOAT_COLOR', domain='CORNER')
    for lo in me.loops:
        vi = lo.vertex_index
        uv.data[lo.index].uv = (uvs[vi][0], 1.0 - uvs[vi][1])
        col.data[lo.index].color = (*colors[vi], 1.0)
    me.color_attributes.active_color = col
    me.update()
    ob = bpy.data.objects.new('level', me)
    bpy.context.scene.collection.objects.link(ob)
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    path = os.path.join(ROOT, 'level.glb')
    bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', use_selection=True, export_yup=True,
                              export_materials='EXPORT', export_image_format='AUTO', export_vertex_color='ACTIVE')
    return path


def batches_exterior(path):
    """Materials of the baked world, in its order (image index), and which ones the hour tints."""
    with open(path, 'rb') as f:
        data = f.read()
    n = struct.unpack('<I', data[12:16])[0]
    j = json.loads(data[20:20 + n])
    by_img = {}
    for m in j['materials']:
        img = j['textures'][m['pbrMetallicRoughness']['baseColorTexture']['index']]['source']
        by_img[img] = m['name']
    if not all('COLOR_0' in p['attributes'] for me in j['meshes'] for p in me['primitives']):
        raise SystemExit('level.glb has no vertex colours')
    return [by_img[k] for k in sorted(by_img)]


FACE_AXES = (('px', 0, 1), ('nx', 0, -1), ('py', 1, 1), ('ny', 1, -1), ('pz', 2, 1), ('nz', 2, -1))


def box_surfaces():
    """Surface class of each face of each collision box: the drawn patch that best covers it."""
    by_face = {f: [] for f, _, _ in FACE_AXES}
    for org, U, V, nrm, m in PATCHES:
        for f, ax, sg in FACE_AXES:
            if nrm[ax] * sg > 0.9:
                by_face[f].append((org, U, V, m))
    out = []
    for i, b in enumerate(c_box):
        if i in BOX_SURF:
            out.append([BOX_SURF[i]] * 6)
            continue
        row = []
        for f, ax, sg in FACE_AXES:
            plane = b[ax + 3] if sg > 0 else b[ax]
            ua, va = [a for a in range(3) if a != ax]
            best, score = None, 0.0
            for org, U, V, m in by_face[f]:
                d = abs(org[ax] - plane)
                if d > 0.25:
                    continue
                pu = sorted((org[ua], org[ua] + U[ua] + V[ua]))
                pv = sorted((org[va], org[va] + U[va] + V[va]))
                ou = min(pu[1], b[ua + 3]) - max(pu[0], b[ua])
                ov = min(pv[1], b[va + 3]) - max(pv[0], b[va])
                if ou <= 0 or ov <= 0:
                    continue
                sc = ou * ov / (1.0 + 10.0 * d)
                if sc > score:
                    best, score = m, sc
            row.append(SURF.get(best, S_CONCRETE))
        out.append(row)
    return out


def header(order):
    o = ['// Generated by art/make_level.py. Do not edit.', '// { lo xyz, hi xyz, faces }']
    o.append('static const float level_box[][7] = {')
    for b in c_box:
        o.append('  { %s, 0x%X },' % (', '.join('%.3ff' % v for v in b[:6]), b[6]))
    o.append('};')
    o.append('// surface class per box face: +x -x +y -y +z -z')
    o.append('static const u8 level_box_surf[][6] = {')
    for r in box_surfaces():
        o.append('  { %s },' % ', '.join(str(v) for v in r))
    o.append('};')
    o.append('// { x0, z0, x1, z1, y, surface class }\nstatic const float level_floor[][6] = {')
    for b in c_floor:
        o.append('  { %s },' % ', '.join('%.3ff' % v for v in b))
    o.append('};')
    o.append('// { x, z, y }\nstatic const float level_crate[][3] = {')
    for b in c_crate:
        o.append('  { %s },' % ', '.join('%.3ff' % v for v in b))
    o.append('};')
    o.append('// { x, z, y, along x, colour }\nstatic const float level_cont[][5] = {')
    for b in c_cont:
        o.append('  { %s },' % ', '.join('%.3ff' % v for v in b))
    o.append('};')
    o.append('// one per world material: the hour tints its palette')
    o.append('static const u8 level_outdoor[] = { %s };' % ', '.join('1' if MAT[n][4] in 'ew' else '0' for n in order))
    o.append('// the flat ground materials, lowest first: drawn first with Z written but not compared')
    o.append('static const u16 level_ground[] = { %d, %d };' % (order.index('asphalt'), order.index('conc_floor')))
    with open(os.path.join(ROOT, 'level.h'), 'w', newline='\n') as f:
        f.write('\n'.join(o) + '\n')


def main():
    yard(); warehouse(); offices(); military()
    flush_flats()
    print('LEVEL T-junction vertices added: %d' % weld_t())
    colors = bake_light()
    path = export(colors)
    order = batches_exterior(path)
    header(order)
    print('LEVEL tris %d verts %d materials %d boxes %d floors %d' % (sum(len(f) - 2 for f in faces), len(verts), len(order), len(c_box), len(c_floor)))


try:
    main()
except BaseException:
    traceback.print_exc()
    print('LEVEL FAILED')
    sys.exit(1)
sys.exit(0)
