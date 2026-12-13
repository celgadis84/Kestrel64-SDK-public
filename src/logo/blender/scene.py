# scene.py: the boot logo's set, title and flight, built in Blender.
#   blender -b -P scene.py -- OUTDIR [PREVIEW_PREFIX]
# OUTDIR gets:
#   set.glb     static canyon: ground, cliffs, three rock arches, hoodoos, the monolith
#   title.glb   'KESTREL64' + 'SDK', extruded letters (two materials)
#   track.json  60 Hz: bird position / orientation / clip, camera, effect envelopes, plus
#               the sun, the relief panel corners and the wind (see write_track)
# PREVIEW_PREFIX: Workbench renders of the camera at a few times (needs OUTDIR/kestrel.glb
# from kestrel.py for the bird).
#
# Blender axes: Z up, metres. The ROM side is the glTF frame (Y up): (x, y, z) -> (x, z, -y);
# track.json is written in that frame. The bird is the real kestrel x BIRD_SCALE: a logo-sized
# bird in a canyon of matching size.
#
# Story (seconds): 0-1.4 the flat label silhouette at the monolith turns into the lit bird;
# 1.4-2.0 take-off; 2.0-6.0 a loop through the three arches (flap / glide, chase camera,
# the sun behind on the way back); 6.0-7.2 hovering into the wind; 7.2-8.0 landing in the
# label pose; 8.0-9.4 title, light sweep over the relief, fade out.
import json
import math
import os
import sys

import bpy
import bmesh
import numpy as np
from mathutils import Matrix, Quaternion, Vector
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))
SDK = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
FONT = os.path.join(SDK, 'assets', 'fonts', 'Lato.ttf')

FPS = 60
CLIP_FPS = 30
BIRD_SCALE = 2.5
MONO = (1.3, 0.8, 1.5)                  # monolith width (x), depth (y), height (z)
REST = Vector((0.0, 0.0, MONO[2] + 0.19))  # bird root at rest: feet on the monolith top
SUN = Vector((-0.45, -0.85, 0.28)).normalized()   # towards the sun: low, behind the camera, left
WIND = Vector((-1.0, 0.15, 0.0)).normalized()     # the wind blows towards -X: the bird faces +X

# ---- flight: points the path runs through (Catmull-Rom), arches on the way ------------------
PATH = [
    REST,
    Vector((2.4, 0.6, 3.2)),
    Vector((7.0, 4.2, 3.7)),
    Vector((8.2, 9.0, 2.5)),       # arch A
    Vector((4.4, 13.8, 2.1)),      # arch B
    Vector((-2.6, 14.6, 3.0)),
    Vector((-7.4, 10.2, 2.3)),     # arch C
    Vector((-6.8, 4.4, 3.4)),
    Vector((-2.8, 0.8, 4.2)),      # hover from here
]
ARCHES = [3, 4, 6]                 # PATH indices
HOVER = [Vector((-2.8, 0.8, 4.2)), Vector((-1.2, 0.2, 3.7))]

T_TAKEOFF, T_LOOP, T_HOVER, T_LAND, T_REST, T_END = 1.4, 2.0, 6.0, 7.2, 8.0, 9.4
CAM_INTRO = (Vector((0.0, -3.0, 2.05)), Vector((0.0, 0.0, 1.95)), 34.0)
CAM_FINAL = (Vector((0.0, -6.2, 1.55)), Vector((0.0, 0.0, 1.3)), 36.0)


# ============================================================================ helpers
def smooth(t):
    t = min(max(t, 0.0), 1.0)
    return t * t * (3 - 2 * t)


def catmull(pts, u):
    """Point on the Catmull-Rom spline through pts at u in [0, len-1]."""
    n = len(pts)
    i = min(int(u), n - 2)
    t = u - i
    p0 = pts[max(i - 1, 0)]; p1 = pts[i]; p2 = pts[i + 1]; p3 = pts[min(i + 2, n - 1)]
    return 0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t
                  + (-p0 + 3 * p1 - 3 * p2 + p3) * t * t * t)


def arc_table(pts, steps=2000):
    us = np.linspace(0, len(pts) - 1, steps)
    ps = [catmull(pts, u) for u in us]
    d = [0.0]
    for a, b in zip(ps, ps[1:]):
        d.append(d[-1] + (b - a).length)
    return us, np.array(d)


def at_dist(pts, table, s):
    us, d = table
    u = float(np.interp(s, d, us))
    return catmull(pts, u), u


rng = np.random.default_rng(1964)


def noise3(p, freq, seed):
    """Cheap smooth value noise (sum of sines), deterministic."""
    x, y, z = p
    r = np.random.default_rng(seed)
    v = 0.0
    for k in range(4):
        a = r.uniform(0, 2 * math.pi, 3); f = freq * (1.9 ** k)
        dvec = r.normal(size=3); dvec /= np.linalg.norm(dvec)
        v += math.sin((x * dvec[0] + y * dvec[1] + z * dvec[2]) * f + a[0]) / (1.7 ** k)
    return v


# ============================================================================ textures
def tex_image(name, px):
    h, w, _ = px.shape
    im = bpy.data.images.new(name, w, h, alpha=False)
    im.pixels.foreach_set(np.flipud(px).astype(np.float32).ravel())
    im.pack()
    return im


def material(name, color=None, image=None):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = nt.nodes.get('Principled BSDF')
    bsdf.inputs['Roughness'].default_value = 0.9
    if image is not None:
        tn = nt.nodes.new('ShaderNodeTexImage')
        tn.image = image
        nt.links.new(tn.outputs['Color'], bsdf.inputs['Base Color'])
    else:
        bsdf.inputs['Base Color'].default_value = (*color, 1)
    return mat


def rock_tex(n=64):
    """Sandstone: strata along v (height), wavy, with grain."""
    v = np.linspace(0, 1, n, endpoint=False)[:, None]
    u = np.linspace(0, 1, n, endpoint=False)[None, :]
    wave = v + 0.03 * np.sin(u * 2 * math.pi * 2) + 0.015 * np.sin(u * 2 * math.pi * 5 + 1)
    band = 0.5 + 0.5 * np.sin(wave * 2 * math.pi * 6) * np.sin(wave * 2 * math.pi * 2 + 0.7)
    grain = rng.random((n, n)) * 0.12
    k = np.clip(band * 0.7 + grain, 0, 1)[..., None]
    lo, hi = np.array((0.50, 0.24, 0.14)), np.array((0.86, 0.55, 0.34))
    img = np.ones((n, n, 4)); img[..., :3] = lo + (hi - lo) * k
    return img


def ground_tex(n=64):
    img = np.ones((n, n, 4))
    base = np.array((0.55, 0.42, 0.24))
    g = rng.random((n, n))
    # tufts of dry grass: darker olive dots, light straw streaks
    img[..., :3] = base * (0.85 + 0.25 * g[..., None])
    m = rng.random((n, n)) < 0.10
    img[m, :3] = (0.36, 0.38, 0.18)
    m = rng.random((n, n)) < 0.05
    img[m, :3] = (0.80, 0.70, 0.45)
    return img


def mono_tex(n=32):
    g = rng.random((n, n))
    img = np.ones((n, n, 4))
    img[..., :3] = np.array((0.42, 0.40, 0.40)) * (0.8 + 0.3 * g[..., None])
    return img


# ============================================================================ geometry
class Builder:
    """Collects one object's polygons with a material index and UVs."""
    def __init__(self, name):
        self.name, self.v, self.f, self.uv, self.mi = name, [], [], [], []

    def add(self, pts, mat, uv=None):
        base = len(self.v)
        self.v += [tuple(p) for p in pts]
        self.f.append(tuple(range(base, base + len(pts))))
        self.uv.append(uv)
        self.mi.append(mat)

    def to_object(self, mats, smooth_shade=False):
        bm = bmesh.new()
        vs = []
        # weld equal positions: shared vertices keep the mesh closed for Gouraud
        key = {}
        for p in self.v:
            k = (round(p[0], 4), round(p[1], 4), round(p[2], 4))
            if k not in key:
                key[k] = bm.verts.new(p)
            vs.append(key[k])
        uvl = bm.loops.layers.uv.new('UVMap')
        for f, uv, mi in zip(self.f, self.uv, self.mi):
            try:
                face = bm.faces.new([vs[i] for i in f])
            except ValueError:
                continue
            face.material_index = mi
            face.smooth = smooth_shade
            for k, loop in enumerate(face.loops):
                if uv is None:
                    # triplanar: project on the plane the face looks along most
                    n = face.normal
                    p = loop.vert.co
                    if abs(n.z) > 0.7:
                        loop[uvl].uv = (p.x / 3.0, p.y / 3.0)
                    elif abs(n.x) > abs(n.y):
                        loop[uvl].uv = (p.y / 3.0, p.z / 2.2)
                    else:
                        loop[uvl].uv = (p.x / 3.0, p.z / 2.2)
                else:
                    loop[uvl].uv = uv[k]
        me = bpy.data.meshes.new(self.name)
        bm.to_mesh(me)
        bm.free()
        for m in mats:
            me.materials.append(m)
        ob = bpy.data.objects.new(self.name, me)
        bpy.context.scene.collection.objects.link(ob)
        return ob


def rock_ring(c, rx, ry, z, seg, seed, rough):
    pts = []
    for k in range(seg):
        a = 2 * math.pi * k / seg
        r = 1 + rough * noise3((math.cos(a) * 2, math.sin(a) * 2, z * 0.7), 1.3, seed)
        pts.append(Vector((c.x + rx * r * math.cos(a), c.y + ry * r * math.sin(a), z)))
    return pts


def loft(b, rings, mat, cap_top=True):
    for r0, r1 in zip(rings, rings[1:]):
        n = len(r0)
        for k in range(n):
            k1 = (k + 1) % n
            b.add([r0[k], r0[k1], r1[k1], r1[k]], mat)
    if cap_top:
        b.add(rings[-1], mat)


def hoodoo(b, c, h, r, seed, mat):
    """Rock spire: stacked noisy rings, a wider cap rock on top."""
    rings = []
    zs = [0.0, h * 0.3, h * 0.6, h * 0.82, h * 0.88, h]
    rs = [r * 1.15, r * 0.85, r * 0.7, r * 0.6, r * 1.05, r * 0.9]
    for z, rr in zip(zs, rs):
        rings.append(rock_ring(c, rr, rr * 0.9, z - 0.3, 7, seed, 0.18))
    loft(b, rings, mat)


def arch(b, c, yaw, span, height, thick, depth, seed, mat):
    """Natural arch: two legs and a curved lintel, a noisy box section swept on a half
    ellipse. c: centre on the ground, yaw: direction the opening faces (radians)."""
    fwd = Vector((math.cos(yaw), math.sin(yaw), 0))
    side = Vector((-fwd.y, fwd.x, 0))
    n = 11
    sects = []
    for i in range(n + 3):
        if i == 0:
            a, lift = math.pi, -0.6         # leg feet below ground
        elif i == n + 2:
            a, lift = 0.0, -0.6
        else:
            a = math.pi * (1 - (i - 1) / n)
            lift = 0.0
        # centre line: half ellipse, legs vertical below the springing line
        x = math.cos(a) * span / 2
        z = height * 0.55 + math.sin(a) * height * 0.45 if lift == 0 else lift
        if i in (1, n + 1):
            z = height * 0.55
        p = c + side * x + Vector((0, 0, z))
        # section: thick x depth box, thicker at the top and the feet
        t = thick * (1.0 + 0.35 * math.sin(a) ** 4 + (0.5 if lift < 0 else 0))
        jit = 1 + 0.15 * noise3((p.x, p.y, p.z), 0.9, seed)
        # local frame: radial (in the arch plane), fwd (through the opening)
        rad = (side * math.cos(a) + Vector((0, 0, math.sin(a)))) if lift == 0 else side * math.copysign(1, x)
        ring = []
        for (sr, sf) in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            ring.append(p + rad * (sr * t * 0.5 * jit) + fwd * (sf * depth * 0.5 * (1 + 0.1 * sr * jit)))
        sects.append(ring)
    for s0, s1 in zip(sects, sects[1:]):
        for k in range(4):
            k1 = (k + 1) % 4
            b.add([s0[k], s1[k], s1[k1], s0[k1]], mat)


def ground(b, mat):
    """Canyon floor: flat near the monolith, rising to walls at the sides and far away."""
    x0, x1, y0, y1, n = -18.0, 18.0, -10.0, 24.0, 18
    def h(x, y):
        d = max(abs(x) - 11.0, y - 18.5, -y - 6.0, 0.0)
        return 0.25 * noise3((x, y, 0), 0.35, 7) + (d ** 1.6) * 1.2
    P = [[Vector((x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * j / n, 0)) for i in range(n + 1)] for j in range(n + 1)]
    for row in P:
        for p in row:
            p.z = h(p.x, p.y)
    for j in range(n):
        for i in range(n):
            q = [P[j][i], P[j][i + 1], P[j + 1][i + 1], P[j + 1][i]]
            b.add(q, mat, [(p.x / 3.0, p.y / 3.0) for p in q])


def cliffs(b, mat):
    """Mesa walls around the canyon: a ring of tall noisy slabs, the horizon line."""
    seg = 22
    cx, cy = 0.0, 7.0
    ring_lo, ring_hi, ring_top = [], [], []
    for k in range(seg):
        a = 2 * math.pi * k / seg
        rx, ry = 19.0, 17.0
        r = 1 + 0.06 * noise3((math.cos(a) * 3, math.sin(a) * 3, 0), 1.0, 11)
        top = 9.0 + 3.0 * noise3((math.cos(a) * 2, math.sin(a) * 2, 1), 1.1, 12)
        p = Vector((cx + rx * r * math.cos(a), cy + ry * r * math.sin(a), 0))
        ring_lo.append(p + Vector((0, 0, -1)))
        ring_hi.append(p + Vector((0, 0, top)))
        ring_top.append(p * 1.08 + Vector((0, 0, top + 0.4)))
    for k in range(seg):
        k1 = (k + 1) % seg
        b.add([ring_lo[k], ring_hi[k], ring_hi[k1], ring_lo[k1]], mat)   # facing inwards
        b.add([ring_hi[k], ring_top[k], ring_top[k1], ring_hi[k1]], mat)


def monolith(b, mat):
    w, d, h = MONO
    lo = [Vector((sx * w / 2, sy * d / 2, -0.4)) for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    hi = [Vector((sx * w / 2 * 0.94, sy * d / 2 * 0.94, h + (0.04 if sx > 0 else 0.0)))
          for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    for k in range(4):
        k1 = (k + 1) % 4
        b.add([lo[k], lo[k1], hi[k1], hi[k]], mat)
    b.add(hi, mat)


def relief_corners():
    """The panel on the monolith's camera face that the ROM lights per pixel (palette
    normal map): four corners, a little in front of the face."""
    w, d, h = MONO
    y = -d / 2 * 0.97 - 0.01
    x0, x1, z0, z1 = -w * 0.36, w * 0.36, h * 0.30, h * 0.86
    return [Vector((x0, y, z0)), Vector((x1, y, z0)), Vector((x1, y, z1)), Vector((x0, y, z1))]


def build_set():
    mats = [material('rock', image=tex_image('rock', rock_tex())),
            material('ground', image=tex_image('ground', ground_tex())),
            material('mono', image=tex_image('mono', mono_tex()))]
    ROCK, GROUND, MONO_M = 0, 1, 2
    b = Builder('set')
    ground(b, GROUND)
    cliffs(b, ROCK)
    table = arc_table(PATH)
    for k, i in enumerate(ARCHES):
        p = PATH[i]
        t = (catmull(PATH, i + 0.01) - catmull(PATH, i - 0.01)).normalized()
        yaw = math.atan2(t.y, t.x)
        arch(b, Vector((p.x, p.y, 0)), yaw, 5.0 + k * 0.6, 4.4 + 0.4 * (k == 1), 1.1, 1.3, 20 + k, ROCK)
    for k, (x, y, h, r) in enumerate(((5.5, 1.5, 4.5, 0.7), (-5.0, 7.0, 6.0, 0.9), (10.5, 13.0, 7.0, 1.0),
                                      (-9.5, 15.0, 5.5, 0.8), (1.2, 9.0, 3.5, 0.6), (-3.8, 2.2, 2.8, 0.5))):
        hoodoo(b, Vector((x, y, 0)), h, r, 40 + k, ROCK)
    monolith(b, MONO_M)
    ob = b.to_object(mats)
    print('scene: set %d tris' % sum(len(f) - 2 for f in b.f))
    return ob


def build_title():
    font = bpy.data.fonts.load(FONT)
    obs = []
    for text, mat_name, col, size in (('KESTREL64', 'title', (0.92, 0.90, 0.86), 0.42),
                                      ('SDK', 'title2', (0.95, 0.66, 0.18), 0.27)):
        cu = bpy.data.curves.new(text, 'FONT')
        cu.body = text
        cu.font = font
        cu.size = size
        cu.extrude = 0.06
        cu.bevel_depth = 0.0
        cu.resolution_u = 1
        cu.align_x = 'LEFT'
        ob = bpy.data.objects.new(text, cu)
        bpy.context.scene.collection.objects.link(ob)
        ob.rotation_euler = (math.radians(90), 0, 0)       # standing up, facing -Y
        ob.data.materials.append(material(mat_name, color=col))
        obs.append(ob)
    bpy.context.view_layer.update()
    # convert to meshes, then lay out: 'KESTREL64 SDK' centred, standing in front of the monolith
    meshes = []
    for ob in obs:
        bpy.ops.object.select_all(action='DESELECT')
        ob.select_set(True)
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.convert(target='MESH')
        meshes.append(bpy.context.view_layer.objects.active)
    bpy.context.view_layer.update()
    def bbox(o):
        cs = [o.matrix_world @ Vector(c) for c in o.bound_box]
        return (min(c.x for c in cs), max(c.x for c in cs), min(c.z for c in cs), max(c.z for c in cs))
    k, s = meshes
    kb, sb = bbox(k), bbox(s)
    gap = 0.12
    total = (kb[1] - kb[0]) + gap + (sb[1] - sb[0])
    x = -total / 2
    k.location.x += x - kb[0]
    s.location.x += x + (kb[1] - kb[0]) + gap - sb[0]
    for o in meshes:
        o.location.y = -MONO[1] / 2 - 0.9
        o.location.z = 0.12
    bpy.context.view_layer.update()
    for o in meshes:
        bpy.ops.object.select_all(action='DESELECT')
        o.select_set(True)
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
        # fewer triangles: planar faces merged, then triangulated by the exporter
        dec = o.modifiers.new('dec', 'DECIMATE')
        dec.decimate_type = 'DISSOLVE'
        dec.angle_limit = math.radians(4)
        bpy.ops.object.modifier_apply(modifier='dec')
        # the back faces (+Y) are never seen: the camera stays in front of the title
        bm = bmesh.new()
        bm.from_mesh(o.data)
        bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.normal.y > 0.9], context='FACES')
        bm.to_mesh(o.data)
        bm.free()
    tris = sum(len(p.vertices) - 2 for o in meshes for p in o.data.polygons)
    print('scene: title %d tris, width %.2f m' % (tris, total))
    return meshes


# ============================================================================ flight track
CLIPS = ['flap', 'glide', 'hover', 'land', 'logo']


def bird_frame(fwd, up_hint, bank):
    """Orientation matrix (columns: forward X, left Y, up Z) for a heading and bank."""
    f = fwd.normalized()
    l = up_hint.cross(f).normalized()
    u = f.cross(l).normalized()
    R = Matrix((f, l, u)).transposed()
    return R @ Matrix.Rotation(bank, 3, 'X')


CAM_PAD = 0.45                      # metres kept between the camera and the rock


def boom(bvh, pivot, eye):
    """Camera boom: pulls `eye` in towards `pivot` (the bird) where rock stands between them,
    and pushes it off any surface closer than CAM_PAD."""
    if bvh is None:
        return eye
    d = eye - pivot
    n = d.length
    if n > 1e-4:
        hit = bvh.ray_cast(pivot, d / n, n + CAM_PAD)
        if hit[0] is not None:
            eye = pivot + d / n * max(0.3, hit[3] - CAM_PAD)
    near = bvh.find_nearest(eye)
    if near[0] is not None and near[3] < CAM_PAD:
        eye = near[0] + (eye - near[0]).normalized() * CAM_PAD if near[3] > 1e-5 else eye + near[1] * CAM_PAD
    return eye


def flight(bvh=None):
    """Per 60 Hz frame: bird position, rotation (3x3), clip, clip frame (30 Hz units),
    camera eye / at / fov and envelopes. `bvh`: the set, which the chase camera keeps out of."""
    frames = []
    loop_pts = PATH
    table = arc_table(loop_pts)
    L = table[1][-1]
    nf = int(T_END * FPS)
    cam_eye = cam_at = None
    prev_pos = None
    hover_from = HOVER[0]
    for fi in range(nf):
        t = fi / FPS
        clip, cf = 'logo', 0.0
        if t < T_TAKEOFF:
            pos, fwd, bank = REST.copy(), Vector((1, 0, 0)), 0.0
        elif t < T_HOVER:
            # take-off and loop: one arc-length ramp, easing in from rest
            k = (t - T_TAKEOFF) / (T_HOVER - T_TAKEOFF)
            s = L * (k * k * (1.6 - 0.6 * k)) / 1.0
            s = min(s, L)
            pos, u = at_dist(loop_pts, table, s)
            ahead, _ = at_dist(loop_pts, table, min(s + 0.6, L))
            behind, _ = at_dist(loop_pts, table, max(s - 0.6, 0))
            fwd = (ahead - behind)
            # bank from the turn: horizontal curvature
            a2 = (ahead + behind - 2 * pos)
            bank = max(-0.9, min(0.9, -a2.dot(Vector((-fwd.y, fwd.x, 0)).normalized()) * 4.0))
            climbing = fwd.normalized().z > 0.05
            if t < T_LOOP or climbing or (k > 0.55 and k < 0.7):
                clip, cf = 'flap', (t * CLIP_FPS * 1.2) % 10
            else:
                clip, cf = 'glide', (t * CLIP_FPS) % 40
        elif t < T_LAND:
            k = smooth((t - T_HOVER) / (T_LAND - T_HOVER))
            pos = HOVER[0].lerp(HOVER[1], k) + Vector((0, 0, 0.06 * math.sin(t * 7)))
            fwd, bank = -WIND, 0.04 * math.sin(t * 5)
            clip, cf = 'hover', (t * CLIP_FPS * 1.5) % 8
        elif t < T_REST:
            k = (t - T_LAND) / (T_REST - T_LAND)
            ks = smooth(k)
            pos = HOVER[1].lerp(REST, ks) + Vector((0, 0, 0.5 * math.sin(math.pi * ks) * (1 - ks)))
            fwd, bank = Vector((1, 0, 0)).lerp(-WIND, 1 - ks), 0.0
            clip, cf = 'land', min(29.0, k * 30.0)
        else:
            pos, fwd, bank = REST.copy(), Vector((1, 0, 0)), 0.0
        R = bird_frame(fwd, Vector((0, 0, 1)), bank)
        # blend the loop heading in and out of the rest pose
        if T_TAKEOFF <= t < T_TAKEOFF + 0.25:
            R = Matrix.Identity(3).to_quaternion().slerp(R.to_quaternion(), smooth((t - T_TAKEOFF) / 0.25)).to_matrix()
        # camera: intro (fixed) -> chase -> final (fixed)
        if prev_pos is None:
            vel = Vector((1, 0, 0))
        else:
            vel = pos - prev_pos
        prev_pos = pos.copy()
        h = Vector((fwd.x, fwd.y, 0))
        h = h.normalized() if h.length > 1e-4 else Vector((1, 0, 0))
        side = Vector((-h.y, h.x, 0))
        chase_eye = pos - h * 3.0 + Vector((0, 0, 0.9)) - side * 1.0
        chase_at = pos + h * 1.6 + Vector((0, 0, 0.2))
        if cam_eye is None:
            cam_eye, cam_at = chase_eye.copy(), chase_at.copy()
        cam_eye = boom(bvh, pos + Vector((0, 0, 0.1)), cam_eye.lerp(chase_eye, 0.16))
        cam_at = cam_at.lerp(chase_at, 0.3)
        wi = smooth((t - T_TAKEOFF) / 1.0)             # intro -> chase
        wf = smooth((t - (T_HOVER - 0.3)) / 1.6)       # chase -> final
        eye = CAM_INTRO[0].lerp(cam_eye, wi).lerp(CAM_FINAL[0], wf)
        at = CAM_INTRO[1].lerp(cam_at, wi).lerp(CAM_FINAL[1], wf)
        fov = CAM_INTRO[2] + (52.0 - CAM_INTRO[2]) * wi
        fov = fov + (CAM_FINAL[2] - fov) * wf
        if t < T_TAKEOFF:
            eye = CAM_INTRO[0].copy(); at = CAM_INTRO[1].copy(); fov = CAM_INTRO[2]
            cam_eye, cam_at = chase_eye.copy(), chase_at.copy()
        env = dict(
            flat=1 - smooth((t - 0.35) / 0.7),           # label silhouette -> lit bird
            inflate=smooth((t - 0.2) / 0.8),             # Z (side) scale of the bird
            world=smooth((t - 0.9) / 0.9),               # the set and sky fade in
            title=smooth((t - (T_REST - 0.1)) / 0.6),
            sweep=min(max((t - (T_REST + 0.2)) / 0.9, 0), 1),
            fade=1 - smooth((t - (T_END - 0.45)) / 0.45),
            dust=max(0.0, 1 - abs(t - (T_REST - 0.08)) / 0.25),
        )
        frames.append(dict(pos=pos, R=R, clip=clip, cf=cf, eye=eye, at=at, fov=fov, env=env))
    return frames


def gl(v):
    return [round(v.x, 4), round(v.z, 4), round(-v.y, 4)]


C = Matrix(((1, 0, 0), (0, 0, 1), (0, -1, 0)))       # Blender -> glTF


def write_track(path, frames):
    out = dict(fps=FPS, clip_fps=CLIP_FPS, clips=CLIPS, bird_scale=BIRD_SCALE,
               sun=gl(SUN), wind=gl(WIND), relief=[gl(p) for p in relief_corners()],
               rest=gl(REST), frames=[])
    for f in frames:
        q = (C @ f['R'] @ C.transposed()).to_quaternion()
        out['frames'].append(dict(
            p=gl(f['pos']), q=[round(q.w, 5), round(q.x, 5), round(q.y, 5), round(q.z, 5)],
            c=CLIPS.index(f['clip']), cf=round(f['cf'], 3), e=gl(f['eye']), a=gl(f['at']),
            fov=round(f['fov'], 2), env={k: round(v, 4) for k, v in f['env'].items()}))
    with open(path, 'w') as fp:
        json.dump(out, fp, separators=(',', ':'))
    print('scene: track %d frames -> %s' % (len(frames), path))


# ============================================================================ previews
def render_previews(prefix, frames, outdir):
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.display.shading.light = 'STUDIO'
    sc.display.shading.color_type = 'TEXTURE'
    sc.render.resolution_x, sc.render.resolution_y = 320, 240
    sc.world = bpy.data.worlds.new('w'); sc.world.color = (0.55, 0.45, 0.42)
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    sc.collection.objects.link(cam); sc.camera = cam
    bird = None
    glb = os.path.join(outdir, 'kestrel.glb')
    if os.path.exists(glb):
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=glb)
        new = [o for o in bpy.data.objects if o not in before]
        bird = bpy.data.objects.new('bird_root', None)
        sc.collection.objects.link(bird)
        for o in new:
            if o.parent is None:
                o.parent = bird
        rig = next((o for o in new if o.type == 'ARMATURE'), None)
        if rig is not None and rig.animation_data:
            for tr in rig.animation_data.nla_tracks:
                tr.mute = True
    for t in (0.0, 1.8, 2.6, 3.4, 4.2, 5.0, 5.6, 6.4, 7.4, 8.6):
        f = frames[min(int(t * FPS), len(frames) - 1)]
        if bird is not None:
            if rig is not None:
                # the frame's clip, posed at its clip frame (scene at 60 fps: 2 per clip frame)
                act = next((a for a in bpy.data.actions if a.name.startswith(f['clip'])), None)
                if act is not None:
                    rig.animation_data.action = act
                    sc.frame_set(int(f['cf'] * 2) + int(act.frame_range[0]))
            M = f['R'].to_4x4() * BIRD_SCALE
            M[3][3] = 1
            M.translation = f['pos']
            bird.matrix_world = M
        cam.data.angle_y = math.radians(f['fov'])
        cam.data.sensor_fit = 'VERTICAL'
        cam.location = f['eye']
        d = (f['at'] - f['eye'])
        cam.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        sc.render.filepath = '%s_%04.1f.png' % (prefix, t)
        bpy.ops.render.render(write_still=True)


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    outdir = argv[0] if argv else '.'
    os.makedirs(outdir, exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.render.fps = FPS
    s = build_set()
    bpy.ops.object.select_all(action='DESELECT'); s.select_set(True)
    bpy.ops.export_scene.gltf(filepath=os.path.join(outdir, 'set.glb'), use_selection=True,
                              export_format='GLB', export_yup=True, export_animations=False)
    title = build_title()
    bpy.ops.object.select_all(action='DESELECT')
    for o in title: o.select_set(True)
    bpy.ops.export_scene.gltf(filepath=os.path.join(outdir, 'title.glb'), use_selection=True,
                              export_format='GLB', export_yup=True, export_animations=False)
    dg = bpy.context.evaluated_depsgraph_get()
    frames = flight(BVHTree.FromObject(s, dg))
    write_track(os.path.join(outdir, 'track.json'), frames)
    if len(argv) > 1 and argv[1]:
        render_previews(argv[1], frames, outdir)


main()
