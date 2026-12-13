# carbl.py: the showcase's own cars modelled in Blender (run headless):
#   blender -b -P carbl.py -- <style> <out_dir> [render]
# Builds the high-detail car (body loft with creased beltline, wheel wells, glass, lamps,
# grille, plates, mirrors, handles, panel gaps) in our model axes (x forward, y up, z right;
# Blender gets x, -z, y) and renders review images. Own shapes, no imported assets.
import sys, math, os
import bpy, bmesh
from mathutils import Vector, Matrix
from mathutils.bvhtree import BVHTree

ARGV = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []


def B(x, y, z):
    """Our model axes -> Blender's (a rotation about x)."""
    return Vector((x, -z, y))


# ---- styles (metres) -----------------------------------------------------------------------
# keys: (x, value) along the car, rear (-) to front (+), smoothed between keys.
STYLES = {
    'saloon': dict(
        len=4.70, wr=0.33, axle=(1.38, -1.37), track=0.78,
        top=[(-2.35, 0.78), (-2.25, 0.93), (-2.0, 0.99), (-1.40, 1.00), (-0.80, 1.40), (-0.55, 1.45),
             (0.25, 1.45), (0.45, 1.41), (1.10, 0.99), (1.40, 0.95), (2.05, 0.86), (2.30, 0.74), (2.35, 0.64)],
        belt=[(-2.35, 0.78), (-2.25, 0.92), (-2.0, 0.97), (-1.0, 0.99), (0.6, 0.97), (1.10, 0.96),
              (1.40, 0.93), (2.05, 0.85), (2.30, 0.73), (2.35, 0.64)],
        bot=[(-2.35, 0.40), (-2.25, 0.27), (-1.95, 0.22), (1.95, 0.21), (2.25, 0.26), (2.35, 0.33)],
        wmax=[(-2.35, 0.80), (-2.20, 0.87), (-1.85, 0.905), (1.75, 0.905), (2.15, 0.86), (2.35, 0.76)],
        tuck=0.20,            # greenhouse narrower than the shoulder at the roof
        glass=(-1.38, -0.78, 0.42, 1.08),   # rear window base, roof rear, roof front, windscreen base
        bpillar=0.0,
    ),
    'hatch': dict(
        len=4.00, wr=0.31, axle=(1.25, -1.25), track=0.76,
        top=[(-2.0, 0.80), (-1.97, 1.00), (-1.90, 1.12), (-1.72, 1.38), (-1.45, 1.46), (0.20, 1.47),
             (0.45, 1.42), (1.05, 1.00), (1.30, 0.95), (1.80, 0.86), (1.97, 0.74), (2.0, 0.64)],
        belt=[(-2.0, 0.80), (-1.95, 0.95), (-1.80, 0.99), (-1.0, 1.00), (0.6, 0.97), (1.05, 0.96),
              (1.30, 0.93), (1.80, 0.85), (1.97, 0.73), (2.0, 0.64)],
        bot=[(-2.0, 0.40), (-1.92, 0.27), (-1.65, 0.22), (1.65, 0.21), (1.92, 0.26), (2.0, 0.33)],
        wmax=[(-2.0, 0.80), (-1.88, 0.86), (-1.6, 0.885), (1.5, 0.885), (1.85, 0.84), (2.0, 0.75)],
        tuck=0.20, glass=(-1.88, -1.55, 0.40, 1.03), bpillar=-0.05,
        handles=(0.25, -0.70), gaps=(None, -0.04, -0.92), tail_y=0.92,
    ),
    'estate': dict(
        len=4.80, wr=0.33, axle=(1.42, -1.45), track=0.79,
        top=[(-2.40, 0.80), (-2.37, 1.00), (-2.31, 1.20), (-2.20, 1.40), (-2.02, 1.46), (0.25, 1.47),
             (0.45, 1.42), (1.12, 0.99), (1.42, 0.95), (2.10, 0.86), (2.35, 0.74), (2.40, 0.64)],
        belt=[(-2.40, 0.80), (-2.33, 0.95), (-2.1, 0.99), (-1.0, 1.00), (0.6, 0.97), (1.12, 0.96),
              (1.42, 0.93), (2.10, 0.85), (2.35, 0.73), (2.40, 0.64)],
        bot=[(-2.40, 0.40), (-2.30, 0.27), (-2.0, 0.22), (2.0, 0.21), (2.30, 0.26), (2.40, 0.33)],
        wmax=[(-2.40, 0.80), (-2.25, 0.87), (-1.9, 0.905), (1.8, 0.905), (2.2, 0.86), (2.40, 0.76)],
        tuck=0.20, glass=(-2.30, -2.08, 0.42, 1.10), bpillar=0.0,
        handles=(0.30, -0.66), gaps=(None, 0.01, -1.02), tail_y=0.92,
    ),
    'coupe': dict(
        len=4.50, wr=0.33, axle=(1.35, -1.32), track=0.80,
        top=[(-2.25, 0.80), (-2.15, 0.92), (-1.9, 0.97), (-1.5, 1.00), (-0.70, 1.28), (-0.30, 1.33),
             (0.15, 1.33), (0.40, 1.28), (1.05, 0.96), (1.35, 0.92), (1.95, 0.83), (2.20, 0.71), (2.25, 0.62)],
        belt=[(-2.25, 0.80), (-2.15, 0.91), (-1.9, 0.95), (-1.0, 0.96), (0.6, 0.94), (1.05, 0.93),
              (1.35, 0.90), (1.95, 0.82), (2.20, 0.70), (2.25, 0.62)],
        bot=[(-2.25, 0.38), (-2.15, 0.25), (-1.85, 0.20), (1.85, 0.19), (2.15, 0.24), (2.25, 0.31)],
        wmax=[(-2.25, 0.82), (-2.1, 0.89), (-1.75, 0.93), (1.7, 0.92), (2.05, 0.87), (2.25, 0.77)],
        tuck=0.24, glass=(-1.45, -0.75, 0.38, 1.02), bpillar=None,
        handles=(-0.10,), gaps=(None, -0.55), nose_y=-0.03, tail_y=0.85,
    ),
    'super': dict(
        len=4.50, wr=0.35, axle=(1.35, -1.30), track=0.84,
        top=[(-2.25, 0.75), (-2.18, 0.88), (-1.9, 0.92), (-1.3, 0.98), (-0.75, 1.12), (-0.40, 1.16),
             (0.10, 1.15), (0.30, 1.10), (1.00, 0.80), (1.40, 0.74), (1.95, 0.62), (2.20, 0.50), (2.25, 0.44)],
        belt=[(-2.25, 0.75), (-2.18, 0.87), (-1.9, 0.90), (-1.0, 0.92), (0.0, 0.86), (0.6, 0.80),
              (1.0, 0.77), (1.40, 0.73), (1.95, 0.61), (2.20, 0.49), (2.25, 0.44)],
        bot=[(-2.25, 0.36), (-2.15, 0.22), (-1.85, 0.15), (1.85, 0.14), (2.15, 0.18), (2.25, 0.26)],
        wmax=[(-2.25, 0.88), (-2.1, 0.97), (-1.75, 1.00), (-0.5, 0.95), (1.0, 0.96), (1.75, 0.95),
              (2.05, 0.90), (2.25, 0.80)],
        tuck=0.28, glass=(-1.25, -0.70, 0.28, 0.98), bpillar=None,
        handles=(-0.30,), gaps=(None, -0.70), nose_y=-0.16, tail_y=0.80, grille=False,
    ),
    'formula': dict(
        formula=True, len=5.0, wr=0.34, axle=(1.60, -1.60), track=0.86, tyre_w=0.34,
        wmax=[(-2.4, 0.92), (2.8, 0.92)],   # (view frames only: the front wing's half span)
    ),
}


def smooth_keys(keys, x):
    """Monotone cubic (Fritsch-Carlson) through the keys at x."""
    xs = [k[0] for k in keys]
    ys = [k[1] for k in keys]
    if x <= xs[0]:
        return ys[0]
    if x >= xs[-1]:
        return ys[-1]
    n = len(xs)
    d = [(ys[i + 1] - ys[i]) / (xs[i + 1] - xs[i]) for i in range(n - 1)]
    m = [d[0]] + [0.0 if d[i - 1] * d[i] <= 0 else (d[i - 1] + d[i]) / 2 for i in range(1, n - 1)] + [d[-1]]
    for i in range(n - 1):
        if d[i] == 0:
            m[i] = m[i + 1] = 0
        else:
            a, b = m[i] / d[i], m[i + 1] / d[i]
            s = a * a + b * b
            if s > 9:
                t = 3 / math.sqrt(s)
                m[i], m[i + 1] = t * a * d[i], t * b * d[i]
    for i in range(n - 1):
        if xs[i] <= x <= xs[i + 1]:
            h = xs[i + 1] - xs[i]
            t = (x - xs[i]) / h
            h00, h10 = 2 * t ** 3 - 3 * t ** 2 + 1, t ** 3 - 2 * t ** 2 + t
            h01, h11 = -2 * t ** 3 + 3 * t ** 2, t ** 3 - t ** 2
            return h00 * ys[i] + h10 * h * m[i] + h01 * ys[i + 1] + h11 * h * m[i + 1]
    return ys[-1]


def catmull(pts, n):
    """Catmull-Rom through pts (2D tuples), n samples per segment, ends included."""
    out = []
    P = [pts[0]] + list(pts) + [pts[-1]]
    for i in range(1, len(P) - 2):
        p0, p1, p2, p3 = P[i - 1], P[i], P[i + 1], P[i + 2]
        for k in range(n):
            t = k / n
            t2, t3 = t * t, t * t * t
            out.append(tuple(0.5 * ((2 * p1[c]) + (-p0[c] + p2[c]) * t + (2 * p0[c] - 5 * p1[c] + 4 * p2[c] - p3[c]) * t2 +
                                    (-p0[c] + 3 * p1[c] - 3 * p2[c] + p3[c]) * t3) for c in range(2)))
    out.append(pts[-1])
    return out


# Profile rows (half section, centre top -> centre bottom); the segment index names the zone.
ROW_TOP, ROW_TOP2, ROW_GH, ROW_SH, ROW_SIDE1, ROW_SIDE2, ROW_ROCK, ROW_UNDER = range(8)


def section(s, x):
    """Key points (z, y) of the half section at x and the crease index (the beltline)."""
    top, belt, bot, w = (smooth_keys(s[k], x) for k in ('top', 'belt', 'bot', 'wmax'))
    g = max(0.0, min(1.0, (top - belt - 0.02) / 0.25))   # greenhouse factor
    wb = w - 0.05                                          # beltline half width
    wt = w - s['tuck'] - 0.06                              # roof edge half width
    # hood / deck: the top surface from the centre to the beltline, crowned
    hood_mid = (wb * 0.55, belt + (top - belt) * 0.0 + 0.025 * (1 - g))
    hood_edge = (wb * 0.9, belt + 0.01)
    roof_mid = (wt * 0.55, top - 0.012)
    roof_edge = (wt, top - 0.06)
    p1 = tuple(hood_mid[c] * (1 - g) + roof_mid[c] * g for c in range(2))
    p2 = tuple(hood_edge[c] * (1 - g) + roof_edge[c] * g for c in range(2))
    p0 = (0.0, top + 0.03 * (1 - g))
    pts = [p0, p1, p2, (wb, belt),                                     # crease at index 3
           (w - 0.005, belt - 0.07), (w + 0.008, belt - 0.24), (w, 0.48),
           (w - 0.035, bot + 0.09), (w - 0.10, bot), (0.0, bot)]
    return pts, g


def build_body(s, step, nseg, name):
    """Loft: sections every `step` m, `nseg` samples per profile segment. Half body (z >= 0),
    faces tagged by row (profile segment) in a 'row' int layer; the mirror makes the rest."""
    L = s['len']
    xs = [-L / 2 + i * step for i in range(int(L / step) + 1)]
    if xs[-1] < L / 2 - 1e-6:
        xs.append(L / 2)
    rings, segs = [], None
    for x in xs:
        pts, g = section(s, x)
        a = catmull(pts[:4], nseg)            # top surface to the belt crease
        b = catmull(pts[3:], nseg)            # crease down the side and under
        prof = a + b[1:]
        seg = [min(i // nseg, 2) for i in range(len(a) - 1)] + [3 + min(i // nseg, 5) for i in range(len(b) - 1)]
        rings.append([(x, y, z) for z, y in prof])
        segs = seg
    # rounded ends: two shrunken rings beyond each end, then a cap
    def shrink(ring, k, dx):
        cy = sum(p[1] for p in ring) / len(ring)
        return [(p[0] + dx, cy + (p[1] - cy) * k, p[2] * k) for p in ring]
    rings = [shrink(rings[0], 0.86, -0.035), shrink(rings[0], 0.96, -0.012)] + rings + \
            [shrink(rings[-1], 0.96, 0.012), shrink(rings[-1], 0.86, 0.035)]
    # wheel arches: side points inside the arch circle are pushed in to the well wall; a thin
    # flared lip just outside it
    R, zin = s['wr'] + 0.06, s['track'] - 0.15
    def arch(p):
        x, y, z = p
        for ax in s['axle']:
            d = math.hypot(x - ax, y - s['wr'])
            if z > zin and d < R - 0.075:
                return (x, y, zin)
            if z > zin and d < R:            # the lip row: snapped onto the arch circle
                k = R / max(d, 1e-6)
                return (ax + (x - ax) * k, s['wr'] + (y - s['wr']) * k, z)
            if z > 0.5 and d < R + 0.035:
                return (x, y, z + 0.012)
        return p
    rings = [[arch(p) for p in r] for r in rings]
    bm = bmesh.new()
    row = bm.faces.layers.int.new('row')
    sec = bm.faces.layers.float.new('x')
    V = [[bm.verts.new(B(*p)) for p in r] for r in rings]
    for i in range(len(V) - 1):
        for j in range(len(V[i]) - 1):
            f = bm.faces.new((V[i][j], V[i + 1][j], V[i + 1][j + 1], V[i][j + 1]))
            f[row] = segs[j]
            f[sec] = (rings[i][0][0] + rings[i + 1][0][0]) / 2
    for r, endx in ((V[0], -1), (V[-1], 1)):   # caps: a fan from the centre line
        c = bm.verts.new(sum((v.co for v in r), Vector()) / len(r))
        c.co.y = 0.0
        for j in range(len(r) - 1):
            f = bm.faces.new((c, r[j], r[j + 1]) if endx < 0 else (c, r[j + 1], r[j]))
            f[row] = 9
            f[sec] = endx * L / 2
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


# ---- materials -----------------------------------------------------------------------------
COLS = {
    'paint': (0.75, 0.04, 0.05, 0.25), 'glass': (0.02, 0.025, 0.035, 0.05), 'black': (0.012, 0.012, 0.014, 0.6),
    'trim': (0.03, 0.03, 0.035, 0.45), 'chrome': (0.6, 0.6, 0.62, 0.15), 'lamp': (0.85, 0.85, 0.82, 0.1),
    'tail': (0.45, 0.01, 0.01, 0.15), 'amber': (0.8, 0.3, 0.02, 0.15), 'grille': (0.02, 0.02, 0.022, 0.5),
    'plate': (0.8, 0.8, 0.75, 0.4), 'tyre': (0.02, 0.02, 0.02, 0.8), 'rim': (0.5, 0.5, 0.52, 0.3),
    'gap': (0.005, 0.005, 0.005, 0.9), 'carbon': (0.03, 0.03, 0.032, 0.35),
    'helmet': (0.85, 0.65, 0.05, 0.2), 'visor': (0.01, 0.01, 0.012, 0.05),
}
MATS = {}


def mat(name):
    if name in MATS:
        return MATS[name]
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get('Principled BSDF')
    r, g, b, rough = COLS[name]
    bsdf.inputs['Base Color'].default_value = (r, g, b, 1)
    bsdf.inputs['Roughness'].default_value = rough
    if name in ('chrome', 'rim'):
        bsdf.inputs['Metallic'].default_value = 1.0
    if name == 'paint':
        bsdf.inputs['Coat Weight'].default_value = 0.6
    MATS[name] = m
    return m


def assign(ob, fn):
    """fn(row, x, face) -> material name; materials appended on demand."""
    me = ob.data
    names = []
    bm = bmesh.new()
    bm.from_mesh(me)
    row = bm.faces.layers.int.get('row')
    sec = bm.faces.layers.float.get('x')
    for f in bm.faces:
        n = fn(f[row], f[sec], f)
        if n not in names:
            names.append(n)
        f.material_index = names.index(n)
    bm.to_mesh(me)
    bm.free()
    for n in names:
        me.materials.append(mat(n))


def body_zone(s):
    xrb, xr, xf, xwb = s['glass']
    def fn(row, x, f):
        if row == 9:
            return 'paint'
        if row in (ROW_TOP, ROW_TOP2):
            if xf + 0.04 < x < xwb - 0.02 or xrb + 0.02 < x < xr - 0.04:
                return 'glass'
            return 'paint'
        if row == ROW_GH:
            if xr - 0.10 < x < xf + 0.12:
                if s['bpillar'] is not None and abs(x - s['bpillar']) < 0.05:
                    return 'black'
                return 'glass'
            return 'paint'
        if row == ROW_UNDER:
            return 'black'
        if row == ROW_ROCK:
            return 'trim'
        return 'paint'
    return fn


def apply_mods(ob):
    bpy.context.view_layer.objects.active = ob
    for m in list(ob.modifiers):
        bpy.ops.object.modifier_apply(modifier=m.name)


def cutter(name, at, r, z0, z1):
    """Cylinder along our z from z0 to z1 at (x, y) = at, radius r (a wheel well)."""
    bpy.ops.mesh.primitive_cylinder_add(vertices=48, radius=r, depth=z1 - z0)
    c = bpy.context.active_object
    c.name = name
    c.rotation_euler = (math.pi / 2, 0, 0)
    c.location = B(at[0], at[1], (z0 + z1) / 2)
    return c


def build_car(s, hi=True):
    ob = build_body(s, 0.03 if hi else 0.22, 5 if hi else 1, 'body')
    assign(ob, body_zone(s))
    m = ob.modifiers.new('mirror', 'MIRROR')
    m.use_axis = (False, True, False)
    m.use_mirror_merge = True
    m.merge_threshold = 0.002
    apply_mods(ob)
    bm = bmesh.new()                       # outward normals (the boolean needs a closed, outward hull)
    bm.from_mesh(ob.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.0015)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    vol = bm.calc_volume(signed=True)
    if vol < 0 or 'flip' in ARGV:
        bmesh.ops.reverse_faces(bm, faces=bm.faces)
    print('carbl: hull non-manifold edges %d, volume %.2f' % (sum(1 for e in bm.edges if not e.is_manifold), vol))
    bm.to_mesh(ob.data)
    bm.free()
    me = ob.data
    for p in me.polygons:
        p.use_smooth = True
    me.set_sharp_from_angle(angle=math.radians(38))
    return ob


# ---- formula car: open wheels, so parts instead of one loft -------------------------------
def loft(name, secs, mname, n=2.6, z0=0.0, seg=28):
    """Closed loft of superellipse sections (x, half width, y bottom, y top) along x, at z0."""
    bm = bmesh.new()
    rings = []
    for x, hw, yb, yt in secs:
        yc, hh = (yb + yt) / 2, (yt - yb) / 2
        ring = []
        for k in range(seg):
            a = 2 * math.pi * k / seg
            c, s_ = math.cos(a), math.sin(a)
            z = z0 + hw * math.copysign(abs(c) ** (2 / n), c)
            y = yc + hh * math.copysign(abs(s_) ** (2 / n), s_)
            ring.append(bm.verts.new(B(x, y, z)))
        rings.append(ring)
    for r0, r1 in zip(rings, rings[1:]):
        for k in range(seg):
            bm.faces.new((r0[k], r0[(k + 1) % seg], r1[(k + 1) % seg], r1[k]))
    bm.faces.new(rings[0])
    bm.faces.new(list(reversed(rings[-1])))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    me.materials.append(mat(mname))
    sub = ob.modifiers.new('sub', 'SUBSURF')
    sub.levels = 1
    for p_ in me.polygons:
        p_.use_smooth = True
    return ob


def build_formula(s):
    parts = []
    # monocoque: nose tip to gearbox
    parts.append(loft('tub', [(2.78, 0.04, 0.30, 0.36), (2.55, 0.08, 0.27, 0.40), (2.15, 0.12, 0.24, 0.46),
                              (1.55, 0.19, 0.16, 0.55), (0.95, 0.27, 0.09, 0.66), (0.40, 0.33, 0.07, 0.70),
                              (-0.20, 0.36, 0.06, 0.70), (-0.80, 0.30, 0.07, 0.66), (-1.40, 0.22, 0.10, 0.56),
                              (-1.95, 0.13, 0.16, 0.44), (-2.15, 0.08, 0.20, 0.36)], 'paint'))
    # engine cover with the air box behind the driver
    parts.append(loft('cover', [(-0.05, 0.10, 0.62, 0.86), (-0.30, 0.15, 0.62, 1.00), (-0.60, 0.17, 0.60, 0.98),
                                (-1.05, 0.14, 0.56, 0.84), (-1.55, 0.09, 0.50, 0.66), (-1.90, 0.05, 0.44, 0.52)],
                      'paint', n=2.2))
    parts.append(add_box('intake', (-0.24, 0.92, 0.0), (0.03, 0.10, 0.14), None, 'black', 0.01))
    # side pods with their inlets
    for side in (1, -1):
        parts.append(loft('pod', [(0.70, 0.13, 0.12, 0.46), (0.45, 0.17, 0.10, 0.52), (-0.20, 0.17, 0.09, 0.50),
                                  (-0.80, 0.13, 0.10, 0.42), (-1.35, 0.07, 0.12, 0.30)], 'paint', n=4.5, z0=side * 0.47))
        parts.append(add_box('inlet', (0.71, 0.30, side * 0.47), (0.03, 0.26, 0.20), None, 'black', 0.02))
        parts.append(add_box('mirror', (0.70, 0.76, side * 0.42), (0.07, 0.06, 0.12), None, 'paint', 0.02))
        parts.append(add_box('mstalk', (0.66, 0.69, side * 0.36), (0.03, 0.10, 0.03), None, 'carbon', 0.005))
        # front wing end plates and flaps
        parts.append(add_box('fplate', (2.50, 0.18, side * 0.90), (0.52, 0.22, 0.025), None, 'carbon', 0.01))
        parts.append(add_box('fflap', (2.38, 0.19, side * 0.58), (0.22, 0.025, 0.62),
                             ((0.94, 0.34, 0), (-0.34, 0.94, 0), (0, 0, 1)), 'paint', 0.008))
        # rear wing end plates
        parts.append(add_box('rplate', (-2.20, 0.90, side * 0.52), (0.50, 0.40, 0.025), None, 'paint', 0.01))
        # suspension: upper and lower wishbones and the push rod, both axles
        for ax, y0 in ((s['axle'][0], 0.40), (s['axle'][1], 0.38)):
            hub = (ax, s['wr'], side * (s['track'] - s['tyre_w'] / 2 - 0.02))
            for dy, dx in ((0.10, 0.18), (-0.12, 0.22)):
                a = (hub[0], hub[1] + dy, hub[2])
                for fx in (dx, -dx):
                    parts.append(tube('wish', [(ax + fx, y0 + dy * 0.6, side * 0.16), a], 0.018, 'carbon'))
            parts.append(tube('push', [(ax, s['wr'] - 0.10, hub[2] - side * 0.04), (ax - 0.15, y0 + 0.22, side * 0.15)],
                              0.016, 'carbon'))
    # wings
    parts.append(add_box('fwing', (2.52, 0.10, 0.0), (0.42, 0.03, 1.80), None, 'carbon', 0.012))
    parts.append(add_box('pylon', (2.40, 0.20, 0.0), (0.18, 0.14, 0.05), None, 'carbon', 0.005))
    parts.append(add_box('rwing', (-2.22, 0.98, 0.0), (0.30, 0.04, 1.02), None, 'paint', 0.012))
    parts.append(add_box('rflap', (-2.12, 1.07, 0.0), (0.16, 0.03, 1.02),
                         ((0.94, 0.34, 0), (-0.34, 0.94, 0), (0, 0, 1)), 'black', 0.006))
    parts.append(add_box('rpylon', (-2.10, 0.66, 0.0), (0.16, 0.42, 0.04), None, 'carbon', 0.006))
    # floor, plank, diffuser, cockpit opening, driver
    parts.append(add_box('floor', (-0.25, 0.055, 0.0), (3.10, 0.03, 1.20), None, 'carbon', 0.01))
    parts.append(add_box('diffuser', (-1.92, 0.16, 0.0), (0.42, 0.16, 0.86), None, 'carbon', 0.01))
    parts.append(add_box('cockpit', (0.30, 0.69, 0.0), (0.86, 0.05, 0.40), None, 'black', 0.04))
    bpy.ops.mesh.primitive_uv_sphere_add(segments=20, ring_count=12, radius=0.14, location=B(0.12, 0.84, 0.0))
    h = bpy.context.active_object
    h.data.materials.append(mat('helmet'))
    for p_ in h.data.polygons:
        p_.use_smooth = True
    parts.append(h)
    parts.append(add_box('visor', (0.24, 0.86, 0.0), (0.05, 0.06, 0.20), None, 'visor', 0.02))
    # one mesh: curves and modifiers baked in, then joined
    bpy.ops.object.select_all(action='DESELECT')
    for o in parts:
        o.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]
    bpy.ops.object.convert(target='MESH')
    bpy.ops.object.join()
    body = bpy.context.active_object
    body.name = 'body'
    body.data.set_sharp_from_angle(angle=math.radians(38))
    return body


# ---- details (surface placed by ray casts) -------------------------------------------------
class Surf:
    def __init__(self, ob):
        dg = bpy.context.evaluated_depsgraph_get()
        self.t = BVHTree.FromObject(ob, dg)

    def hit(self, o, d):
        """First hit from our-axes point o along our-axes direction d -> (point, normal) ours."""
        loc, nrm, _, _ = self.t.ray_cast(B(*o), B(*d))
        if loc is None:
            return None
        return (loc.x, loc.z, -loc.y), (nrm.x, nrm.z, -nrm.y)


def add_box(name, centre, size, rot, mname, bevel=0.01):
    """Box in our axes: centre, size (x, y, z), rot = 3x3 rows (our axes) or None."""
    bpy.ops.mesh.primitive_cube_add(size=1)
    c = bpy.context.active_object
    c.name = name
    c.scale = (size[0], size[2], size[1])
    if rot is not None:
        M = Matrix(((rot[0][0], rot[1][0], rot[2][0]), (rot[0][1], rot[1][1], rot[2][1]), (rot[0][2], rot[1][2], rot[2][2])))
        C = Matrix(((1, 0, 0), (0, 0, -1), (0, 1, 0)))     # ours -> Blender
        c.rotation_euler = (C @ M @ C.inverted()).to_euler()
    c.location = B(*centre)
    if bevel > 0:
        bv = c.modifiers.new('bevel', 'BEVEL')
        bv.width = bevel
        bv.segments = 3
    c.data.materials.append(mat(mname))
    for p in c.data.polygons:
        p.use_smooth = True
    return c


def frame_on(n):
    """Rows (our axes) of a frame whose x axis is the surface normal n."""
    nx = Vector(n).normalized()
    up = Vector((0, 1, 0)) if abs(nx.y) < 0.9 else Vector((1, 0, 0))
    z = nx.cross(up).normalized()
    y = z.cross(nx).normalized()
    return [tuple(nx), tuple(y), tuple(z)]


def stick(surf, name, o, d, size, mname, out=0.0, bevel=0.01):
    """A box on the surface hit from o along d, its x axis along the surface normal, sunk so
    that `out` m stand proud of the paint."""
    h = surf.hit(o, d)
    if h is None:
        print('carbl: %s missed' % name)
        return None
    p, n = h
    R = frame_on(n)
    c = [p[i] + n[i] * (out - size[0] / 2) for i in range(3)]
    return add_box(name, c, size, R, mname, bevel)


def tube(name, pts, r, mname):
    """A thin tube through our-axes points (a panel gap)."""
    cu = bpy.data.curves.new(name, 'CURVE')
    cu.dimensions = '3D'
    cu.bevel_depth = r
    cu.bevel_resolution = 1
    sp = cu.splines.new('POLY')
    sp.points.add(len(pts) - 1)
    for i, p in enumerate(pts):
        sp.points[i].co = (*B(*p), 1)
    ob = bpy.data.objects.new(name, cu)
    bpy.context.scene.collection.objects.link(ob)
    ob.data.materials.append(mat(mname))
    return ob


def gap_line(surf, name, samples, d, sink=0.002):
    pts = []
    for o in samples:
        h = surf.hit(o, d)
        if h:
            p, n = h
            pts.append(tuple(p[i] - n[i] * sink for i in range(3)))
    if len(pts) > 1:
        tube(name, pts, 0.006, 'gap')


def details(s, body):
    S = Surf(body)
    L = s['len']
    xrb, xr, xf, xwb = s['glass']
    ny = s.get('nose_y', 0.0)                 # headlamp height offset (low noses)
    ty = s.get('tail_y', 0.86)                # tail lamp height
    for side in (1, -1):
        z = 0.56 * side
        # headlamp: lens, two projectors, a light strip
        stick(S, 'headlamp', (3, 0.70 + ny, z), (-1, 0, 0), (0.06, 0.13, 0.36), 'lamp', 0.008, 0.02)
        for k, dz in enumerate((-0.08, 0.08)):
            stick(S, 'proj', (3, 0.71 + ny, z + dz * side), (-1, 0, 0), (0.06, 0.07, 0.07), 'chrome', 0.016, 0.02)
        stick(S, 'drl', (3, 0.645 + ny, z), (-1, 0, 0), (0.05, 0.015, 0.30), 'lamp', 0.012, 0.004)
        stick(S, 'indic', (3, 0.70 + ny, side * 0.76), (-1, 0, 0), (0.05, 0.08, 0.06), 'amber', 0.008, 0.01)
        # tail lamp
        stick(S, 'tail', (-3, ty, side * 0.60), (1, 0, 0), (0.06, 0.12, 0.40), 'tail', 0.008, 0.015)
        stick(S, 'tailin', (-3, ty, side * 0.66), (1, 0, 0), (0.06, 0.05, 0.12), 'lamp', 0.014, 0.01)
        stick(S, 'fog', (-3, 0.42, side * 0.70), (1, 0, 0), (0.05, 0.04, 0.12), 'tail', 0.008, 0.008)
        # mirror on the door at the A pillar base
        h = S.hit((xwb - 0.18, smooth_keys(s['belt'], xwb - 0.18) - 0.05, side * 2), (0, 0, -side))
        if h:
            p, n = h
            add_box('mirror', (p[0], p[1] + 0.11, p[2] + side * 0.13), (0.10, 0.11, 0.18), None, 'paint', 0.03)
            add_box('mirrorarm', (p[0] + 0.02, p[1] + 0.07, p[2] + side * 0.05), (0.05, 0.03, 0.10), None, 'black', 0.008)
        # door handles
        for hx in s.get('handles', (0.30, -0.62)):
            y = smooth_keys(s['belt'], hx) - 0.10
            stick(S, 'handle', (hx, y, side * 2), (0, 0, -side), (0.03, 0.035, 0.16), 'chrome', 0.012, 0.01)
        # panel gaps: front door, rear door, fender / bumper lines
        for gx in [xwb - 0.05 if g is None else g for g in s.get('gaps', (None, 0.01, -0.98))]:
            ys = [smooth_keys(s['belt'], gx) - 0.01 - 0.05 * k for k in range(0, 14)]
            ys = [y for y in ys if y > smooth_keys(s['bot'], gx) + 0.06]
            gap_line(S, 'doorgap', [(gx - 0.05 * (k / len(ys)), y, side * 2) for k, y in enumerate(ys)], (0, 0, -side))
        xs = min(gx for gx in [xwb - 0.05 if g is None else g for g in s.get('gaps', (None, 0.01, -0.98))])
        sill = [(x, smooth_keys(s['bot'], x) + 0.13, side * 2) for x in [xwb - 0.05 - 0.1 * k for k in range(int((xwb - xs) / 0.1) + 1)]]
        gap_line(S, 'sill', sill, (0, 0, -side))
        # bumper lines (front / rear corners)
        for bx in (L / 2 - 0.28, -L / 2 + 0.30):
            ys = [smooth_keys(s['belt'], bx) - 0.06 - 0.05 * k for k in range(12)]
            gap_line(S, 'bumper', [(bx, y, side * 2) for y in ys if y > 0.3], (0, 0, -side))
    # grille, intake, plates
    if s.get('grille', True):
        stick(S, 'grille', (3, 0.58 + ny, 0.0), (-1, 0, 0), (0.06, 0.14, 0.62), 'grille', 0.004, 0.03)
        for k in range(4):
            stick(S, 'slat', (3, 0.535 + ny + 0.03 * k, 0.0), (-1, 0, 0), (0.05, 0.008, 0.58), 'chrome', 0.009, 0.0)
    stick(S, 'intake', (3, 0.36 + ny * 0.5, 0.0), (-1, 0, 0), (0.06, 0.10, 1.10), 'grille', 0.004, 0.03)
    stick(S, 'plate_f', (3, 0.45 + ny * 0.5, 0.0), (-1, 0, 0), (0.03, 0.11, 0.50), 'plate', 0.012, 0.005)
    stick(S, 'plate_r', (-3, ty - 0.20, 0.0), (1, 0, 0), (0.03, 0.11, 0.50), 'plate', 0.006, 0.005)
    stick(S, 'diffuser', (-3, 0.36, 0.0), (1, 0, 0), (0.06, 0.12, 1.30), 'black', 0.004, 0.02)
    # hood and boot shut lines across the top
    boot = xrb - 0.08 > -L / 2 + 0.45
    shuts = ((L / 2 - 0.30, 0.66), (xwb + 0.06, 0.60)) + (((-L / 2 + 0.32, 0.60), (xrb - 0.08, 0.62)) if boot else ())
    for bx, w in shuts:
        gap_line(S, 'shut', [(bx, 3, z * w / 10) for z in range(-10, 11)], (0, -1, 0))
    for side in (1, -1):    # hood / boot side lines along the shoulder
        for xa, xb in ((xwb + 0.06, L / 2 - 0.30),) + (((-L / 2 + 0.32, xrb - 0.08),) if boot else ()):
            pts = [(xa + (xb - xa) * k / 12, 3, side * 0.62) for k in range(13)]
            gap_line(S, 'shutside', pts, (0, -1, 0))


def wheels(s):
    wr = s['wr']
    for ax in s['axle']:
        for side in (1, -1):
            z = side * (s['track'])
            tw = s.get('tyre_w', 0.22)
            bpy.ops.mesh.primitive_cylinder_add(vertices=40, radius=wr, depth=tw)
            t = bpy.context.active_object
            t.rotation_euler = (math.pi / 2, 0, 0)
            t.location = B(ax, wr, z)
            bv = t.modifiers.new('b', 'BEVEL')
            bv.width = 0.05
            bv.segments = 4
            t.data.materials.append(mat('tyre'))
            for p in t.data.polygons:
                p.use_smooth = True
            bpy.ops.mesh.primitive_cylinder_add(vertices=40, radius=wr * 0.66, depth=0.02)
            r = bpy.context.active_object
            r.rotation_euler = (math.pi / 2, 0, 0)
            r.location = B(ax, wr, z + side * (tw / 2 - 0.005))
            r.data.materials.append(mat('rim'))


# ---- review render -------------------------------------------------------------------------
def look(cam, eye, at):
    cam.location = B(*eye)
    d = B(*at) - B(*eye)
    cam.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()


def render(out, views):
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.samples = 24
    sc.cycles.device = 'CPU'
    sc.render.resolution_x, sc.render.resolution_y = 640, 360
    w = bpy.data.worlds.new('w')
    w.use_nodes = True
    w.node_tree.nodes['Background'].inputs['Color'].default_value = (0.55, 0.62, 0.72, 1)
    w.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.8
    sc.world = w
    ld = bpy.data.lights.new('sun', 'SUN')
    ld.energy = 4.0
    sun = bpy.data.objects.new('sun', ld)
    sun.rotation_euler = (math.radians(40), math.radians(15), math.radians(30))
    sc.collection.objects.link(sun)
    bpy.ops.mesh.primitive_plane_add(size=40)
    g = bpy.context.active_object
    gm = bpy.data.materials.new('ground')
    gm.use_nodes = True
    gm.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.18, 0.18, 0.19, 1)
    g.data.materials.append(gm)
    cd = bpy.data.cameras.new('cam')
    cd.lens = 40
    cam = bpy.data.objects.new('cam', cd)
    sc.collection.objects.link(cam)
    sc.camera = cam
    for i, (eye, at) in enumerate(views):
        look(cam, eye, at)
        sc.render.filepath = out % i
        bpy.ops.render.render(write_still=True)


# ---- N64 export: orthographic texture pages + decimated low-poly bodies --------------------
# Views (our axes): centre, right, up, half extents (m). A point p maps to the view image at
# u = 0.5 + (p - c).right / (2 sx), v = 0.5 - (p - c).up / (2 sy) (v down). make_cars.py crops
# the pages out of these images and maps the low-poly faces by the same projection.
def views(s):
    L = s['len'] / 2 + 0.06
    W = max(1.0, max(w for _, w in s['wmax']) + 0.08)     # half width with the mirrors
    return {
        'side': dict(c=(0, 0.8, 0), r=(1, 0, 0), u=(0, 1, 0), f=(0, 0, -1), sx=L, sy=0.8, res=(1024, 334)),
        'top': dict(c=(0, 0.8, 0), r=(1, 0, 0), u=(0, 0, -1), f=(0, -1, 0), sx=L, sy=W, res=(1024, round(418 * W))),
        'front': dict(c=(0, 0.8, 0), r=(0, 0, -1), u=(0, 1, 0), f=(-1, 0, 0), sx=W, sy=0.8, res=(512, round(410 / W))),
        'rear': dict(c=(0, 0.8, 0), r=(0, 0, 1), u=(0, 1, 0), f=(1, 0, 0), sx=W, sy=0.8, res=(512, round(410 / W))),
    }


def set_mode(mode):
    """albedo: flat base colours (emission, black world); ao: white diffuse under a white sky;
    mask: paint white, the rest black."""
    for name, m in MATS.items():
        bsdf = m.node_tree.nodes.get('Principled BSDF')
        r, g, b, rough = COLS[name]
        base, emit, metal, coat = (0, 0, 0), (0, 0, 0), 0.0, 0.0
        if mode == 'albedo':
            emit = (r, g, b)
        elif mode == 'ao':
            base = (0.8, 0.8, 0.8)
        elif name == 'paint':
            emit = (1, 1, 1)
        bsdf.inputs['Base Color'].default_value = (*base, 1)
        bsdf.inputs['Emission Color'].default_value = (*emit, 1)
        bsdf.inputs['Emission Strength'].default_value = 1.0
        bsdf.inputs['Metallic'].default_value = metal
        bsdf.inputs['Coat Weight'].default_value = coat
        bsdf.inputs['Roughness'].default_value = 1.0
    w = bpy.context.scene.world
    bg = w.node_tree.nodes['Background']
    bg.inputs['Color'].default_value = (1, 1, 1, 1) if mode == 'ao' else (0, 0, 0, 1)
    bg.inputs['Strength'].default_value = 1.0


def bake_views(s, out, style):
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.view_settings.view_transform = 'Standard'
    sc.render.film_transparent = False
    w = bpy.data.worlds.new('w')
    w.use_nodes = True
    sc.world = w
    for o in sc.objects:                       # wheels are not part of the body pages
        if o.type == 'MESH' and o.data.materials and o.data.materials[0] and o.data.materials[0].name in ('tyre', 'rim'):
            o.hide_render = True
    cd = bpy.data.cameras.new('ortho')
    cd.type = 'ORTHO'
    cam = bpy.data.objects.new('ortho', cd)
    sc.collection.objects.link(cam)
    sc.camera = cam
    V = views(s)
    for vn, v in V.items():
        r, u, f = Vector(v['r']), Vector(v['u']), Vector(v['f'])
        M = Matrix((B(*r), B(*u), B(*(-f)))).transposed()
        cam.matrix_world = Matrix.Translation(B(*v['c']) - B(*f) * 10) @ M.to_4x4()
        cd.ortho_scale = 2 * max(v['sx'], v['sy'])
        cd.clip_end = 30
        sc.render.resolution_x, sc.render.resolution_y = v['res']
        for mode, spp in (('albedo', 16), ('ao', 64), ('mask', 8)):
            set_mode(mode)
            sc.cycles.samples = spp
            sc.render.filepath = os.path.join(out, '%s_%s.png' % (vn, mode))
            bpy.ops.render.render(write_still=True)
    return V


def lowpoly(body, ratio, name):
    """A decimated, triangulated copy of the body; returns triangles (our axes, material name)."""
    ob = body.copy()
    ob.data = body.data.copy()
    ob.name = name
    bpy.context.scene.collection.objects.link(ob)
    d = ob.modifiers.new('dec', 'DECIMATE')
    d.ratio = ratio
    d.use_collapse_triangulate = True
    t = ob.modifiers.new('tri', 'TRIANGULATE')
    apply_mods(ob)
    me = ob.data
    tris = []
    for p in me.polygons:
        vs = [me.vertices[i].co for i in p.vertices]
        m = me.materials[p.material_index].name if me.materials[p.material_index] else 'paint'
        tris.append([[round(c.x, 4), round(c.z, 4), round(-c.y, 4)] for c in vs] + [m])
    bpy.data.objects.remove(ob)
    return tris


def export(s, body, out, style):
    import json
    os.makedirs(out, exist_ok=True)
    n = len(body.data.polygons)
    near = lowpoly(body, s.get('near', 760) / (2 * n), 'near')
    far = lowpoly(body, s.get('far', 280) / (2 * n), 'far')
    V = bake_views(s, out, style)
    meta = dict(style=style, len=s['len'], wr=s['wr'], axle=s['axle'], track=s['track'],
                views={k: {kk: vv for kk, vv in v.items() if kk != 'res'} for k, v in V.items()}, near=near, far=far)
    json.dump(meta, open(os.path.join(out, 'car.json'), 'w'), separators=(',', ':'))
    print('carbl: %s export near %d far %d tris' % (style, len(near), len(far)))


def main():
    style = ARGV[0] if ARGV else 'saloon'
    out = os.path.abspath(ARGV[1] if len(ARGV) > 1 else '.')
    s = STYLES[style]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    if s.get('formula'):
        body = build_formula(s)
    else:
        body = build_car(s, hi=True)
        details(s, body)
    wheels(s)
    print('carbl: %s body %d faces' % (style, len(body.data.polygons)))
    if 'debug' in ARGV:
        for o in bpy.context.scene.objects:
            if o.type == 'MESH':
                print('carbl: obj %s mats %s loc %s dims %s' % (o.name, [m.name if m else None for m in o.data.materials],
                      tuple(round(v, 2) for v in o.location), tuple(round(v, 2) for v in o.dimensions)))
    if 'export' in ARGV:
        export(s, body, out, style)
    elif 'render' in ARGV:
        render(os.path.join(out, style + '_hi%d.png'), [((5.2, 1.6, -4.2), (0, 0.6, 0)), ((-5.0, 1.8, 4.4), (0, 0.6, 0)),
                                                         ((0.0, 1.0, -7.5), (0, 0.6, 0))])


main()
