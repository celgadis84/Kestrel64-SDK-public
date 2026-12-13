# kestrel.py: the Kestrel64 boot-logo bird as a skinned, textured low-poly model.
# Runs in Blender 4.x / 5.x, headless:
#   blender -b -P kestrel.py -- OUT.glb [PREVIEW_PREFIX]
# OUT.glb: mesh + armature + clips (NLA tracks): flap, glide, hover, land, logo.
# PREVIEW_PREFIX: optional Workbench renders <prefix>_<clip>.png for review.
#
# Axes: Blender X forward (beak +X), Y left, Z up; metres (a common kestrel: 0.34 m long,
# 0.74 m wingspan). The glTF exporter turns it Y-up. The 'logo' pose is the label's
# silhouette: seen from the side, wings raised over the back, legs down, tail fanned.
#
# Plumage (male common kestrel): blue-grey head with a dark moustache, rufous back and
# inner wing with black spots, black primaries, buff underside with dark streaks, blue-grey
# tail with a black band and a white tip, yellow cere, eye ring and legs.
import math
import os
import sys

import bpy
import bmesh
import numpy as np
from mathutils import Euler, Matrix, Quaternion, Vector

# ---- palette (linear-ish sRGB 0..1, painted into the textures) -----------------------------
RUFOUS = (0.70, 0.32, 0.15)
RUFOUS_D = (0.55, 0.22, 0.10)
SPOT = (0.13, 0.09, 0.07)
SLATE = (0.46, 0.53, 0.64)
SLATE_D = (0.30, 0.35, 0.44)
BUFF = (0.92, 0.80, 0.60)
STREAK = (0.45, 0.30, 0.18)
BLACK = (0.08, 0.07, 0.07)
WHITE = (0.94, 0.92, 0.88)
YELLOW = (0.95, 0.72, 0.18)
CREAM = (0.94, 0.90, 0.82)

# ---- body loft: x, half width, top z, bottom z ----------------------------------------------
BODY = [
    (-0.090, 0.020, 0.012, -0.008),
    (-0.060, 0.034, 0.026, -0.024),
    (-0.020, 0.044, 0.036, -0.040),
    (0.020, 0.044, 0.038, -0.040),
    (0.055, 0.036, 0.036, -0.030),
    (0.085, 0.024, 0.032, -0.012),
    (0.105, 0.027, 0.042, -0.006),
    (0.128, 0.025, 0.040, -0.002),
    (0.148, 0.016, 0.030, 0.004),
    (0.160, 0.008, 0.022, 0.008),
]
RING = 12
BEAK_TIP = (0.176, 0.0, 0.006)

# ---- wing planform: span s, leading edge x, chord, thickness, dihedral z --------------------
WING = [
    (0.000, 0.040, 0.078, 0.014, 0.000),
    (0.060, 0.050, 0.084, 0.011, 0.004),
    (0.120, 0.058, 0.080, 0.009, 0.008),
    (0.180, 0.056, 0.070, 0.007, 0.010),
    (0.240, 0.040, 0.060, 0.005, 0.010),
    (0.295, 0.016, 0.046, 0.004, 0.008),
    (0.340, -0.012, 0.030, 0.003, 0.006),
    (0.368, -0.036, 0.012, 0.002, 0.004),
]
SHOULDER = (0.030, 0.036, 0.024)        # wing root, left side (right: y mirrored)
WING_JOINTS = (0.085, 0.180)            # elbow, wrist (span)
CHORD_N = 4                             # chord points per surface (leading .. trailing)

# ---- tail plate: distance from root, half width, thickness ----------------------------------
TAIL_ROOT = (-0.080, 0.0, 0.004)
TAIL = [(0.000, 0.016, 0.006), (0.050, 0.024, 0.005), (0.100, 0.034, 0.004), (0.130, 0.036, 0.003)]

HIP = (0.000, 0.018, -0.030)            # left leg top; tarsus down to the foot
FOOT = (0.006, 0.020, -0.078)

TEX = 64


# ============================================================================ mesh building
class Mesh:
    def __init__(self):
        self.v, self.f, self.uv, self.mat, self.w = [], [], [], [], []

    def vert(self, p, weights):
        self.v.append(tuple(p))
        self.w.append(weights)
        return len(self.v) - 1

    def face(self, idx, uvs, mat):
        self.f.append(tuple(idx))
        self.uv.append(tuple(uvs))
        self.mat.append(mat)


MATS = ['plumage', 'wing', 'tail', 'yellow', 'eye']
M_PLUM, M_WING, M_TAIL, M_YEL, M_EYE = range(len(MATS))


def smoothstep(a, b, x):
    t = min(max((x - a) / (b - a), 0.0), 1.0)
    return t * t * (3 - 2 * t)


def body_weights(x):
    h = smoothstep(0.070, 0.095, x)
    t = 1 - smoothstep(-0.085, -0.065, x)
    b = max(0.0, 1 - h - t)
    w = {}
    if h > 0: w['head'] = h
    if t > 0: w['tail'] = t
    if b > 0: w['body'] = b
    return w


def build_body(m):
    x0, x1 = BODY[0][0], BEAK_TIP[0]
    rings = []
    for (x, hw, zt, zb) in BODY:
        zc, hz = (zt + zb) / 2, (zt - zb) / 2
        ring = []
        for k in range(RING):
            a = 2 * math.pi * k / RING            # 0 = bottom, pi/2 = left side, pi = top
            y = hw * math.sin(a)
            z = zc - hz * math.cos(a)
            # flatter belly, rounder back
            if math.cos(a) > 0: z = zc - hz * math.cos(a) ** 0.8
            ring.append(m.vert((x, y, z), body_weights(x)))
        rings.append(ring)
    for i in range(len(rings) - 1):
        u0 = (BODY[i][0] - x0) / (x1 - x0); u1 = (BODY[i + 1][0] - x0) / (x1 - x0)
        for k in range(RING):
            k1 = (k + 1) % RING
            v0, v1 = k / RING, (k + 1) / RING
            m.face([rings[i][k], rings[i][k1], rings[i + 1][k1], rings[i + 1][k]],
                   [(u0, v0), (u0, v1), (u1, v1), (u1, v0)], M_PLUM)
    # tail end cap
    c = m.vert((BODY[0][0] - 0.004, 0, (BODY[0][2] + BODY[0][3]) / 2), body_weights(BODY[0][0]))
    for k in range(RING):
        k1 = (k + 1) % RING
        m.face([c, rings[0][k1], rings[0][k]], [(0, 0.5), (0, (k + 1) / RING), (0, k / RING)], M_PLUM)
    # beak: a hooked cone from the last ring, slate-dark with a yellow cere ring before it
    tip = m.vert(BEAK_TIP, {'head': 1.0})
    last = rings[-1]
    for k in range(RING):
        k1 = (k + 1) % RING
        m.face([last[k], last[k1], tip], [(0.97, k / RING), (0.97, (k + 1) / RING), (1.0, 0.5)], M_PLUM)
    # eyes: small dark pyramids on the head sides
    for side in (1, -1):
        ex, ey, ez, r = 0.130, 0.022 * side, 0.024, 0.0075
        c = m.vert((ex, ey + 0.003 * side, ez), {'head': 1.0})
        pts = [m.vert((ex + r * math.cos(a), ey, ez + r * math.sin(a)), {'head': 1.0})
               for a in [2 * math.pi * j / 6 for j in range(6)]]
        for j in range(6):
            a, b = pts[j], pts[(j + 1) % 6]
            m.face([c, a, b] if side > 0 else [c, b, a], [(0.5, 0.5)] * 3, M_EYE)


def wing_weights(s, side):
    e, wr = WING_JOINTS
    sfx = '.L' if side > 0 else '.R'
    w2 = smoothstep(e - 0.02, e + 0.02, s)
    w3 = smoothstep(wr - 0.02, wr + 0.02, s)
    w = {}
    a, b, c = 1 - w2, w2 - w3, w3
    if a > 0.01: w['wing1' + sfx] = a
    if b > 0.01: w['wing2' + sfx] = b
    if c > 0.01: w['wing3' + sfx] = c
    if s < 0.01:                          # the root seam follows the body a little
        w = {'wing1' + sfx: 0.75, 'body': 0.25}
    return w


def build_wing(m, side):
    sx, sy, sz = SHOULDER
    top, bot = [], []
    for (s, lx, ch, th, dz) in WING:
        rt, rb = [], []
        for j in range(CHORD_N):
            f = j / (CHORD_N - 1)
            x = sx + lx - 0.040 - f * ch                  # leading edge forward of the shoulder
            camber = th * (0.65 * math.sin(math.pi * min(1.0, f * 1.15)) + 0.15)
            y = side * (sy + s)
            z = sz + dz
            ww = wing_weights(s, side)
            rt.append(m.vert((x, y, z + camber), ww))
            rb.append(m.vert((x, y, z - th * 0.25 * math.sin(math.pi * f)), ww))
        top.append(rt); bot.append(rb)
    smax = WING[-1][0]
    for i in range(len(WING) - 1):
        u0, u1 = WING[i][0] / smax, WING[i + 1][0] / smax
        for j in range(CHORD_N - 1):
            v0, v1 = j / (CHORD_N - 1) * 0.5, (j + 1) / (CHORD_N - 1) * 0.5
            q = [top[i][j], top[i + 1][j], top[i + 1][j + 1], top[i][j + 1]]
            uv = [(u0, v0), (u1, v0), (u1, v1), (u0, v1)]
            if side < 0: q, uv = q[::-1], uv[::-1]
            m.face(q, uv, M_WING)
            q = [bot[i][j], bot[i][j + 1], bot[i + 1][j + 1], bot[i + 1][j]]
            uv = [(u0, 0.5 + v0), (u0, 0.5 + v1), (u1, 0.5 + v1), (u1, 0.5 + v0)]
            if side < 0: q, uv = q[::-1], uv[::-1]
            m.face(q, uv, M_WING)
        # leading and trailing edges are shared lines (top and bottom meet): close them
        for j, v in ((0, 0.0), (CHORD_N - 1, 0.5)):
            q = [top[i][j], bot[i][j], bot[i + 1][j], top[i + 1][j]]
            uv = [(u0, v), (u0, v + 0.01), (u1, v + 0.01), (u1, v)]
            if j == 0: q, uv = q[::-1], uv[::-1]
            if side < 0: q, uv = q[::-1], uv[::-1]
            m.face(q, uv, M_WING)
    # tip cap
    i = len(WING) - 1
    for j in range(CHORD_N - 1):
        q = [top[i][j], top[i][j + 1], bot[i][j + 1], bot[i][j]]
        if side < 0: q = q[::-1]
        m.face(q, [(1, 0.2)] * 4, M_WING)


def build_tail(m):
    rx, ry, rz = TAIL_ROOT
    top, bot = [], []
    L = TAIL[-1][0]
    for (d, hw, th) in TAIL:
        rt, rb = [], []
        for j in range(5):
            f = -1 + 2 * j / 4
            y = hw * f
            x = rx - d - (0.006 * (1 - f * f) if d == L else 0)   # rounded tip
            z = rz - 0.004 * d / L
            rt.append(m.vert((x, y, z + th * 0.5 * (1 - 0.5 * f * f)), {'tail': 1.0}))
            rb.append(m.vert((x, y, z - th * 0.5), {'tail': 1.0}))
        top.append(rt); bot.append(rb)
    for i in range(len(TAIL) - 1):
        u0, u1 = TAIL[i][0] / L, TAIL[i + 1][0] / L
        for j in range(4):
            v0, v1 = j / 4 * 0.5, (j + 1) / 4 * 0.5
            m.face([top[i][j], top[i][j + 1], top[i + 1][j + 1], top[i + 1][j]],
                   [(u0, v0), (u0, v1), (u1, v1), (u1, v0)], M_TAIL)
            m.face([bot[i][j], bot[i + 1][j], bot[i + 1][j + 1], bot[i][j + 1]],
                   [(u0, 0.5 + v0), (u1, 0.5 + v0), (u1, 0.5 + v1), (u0, 0.5 + v1)], M_TAIL)
        for j, (a, b) in ((0, (0, 0)), (4, (4, 4))):
            q = [top[i][j], top[i + 1][j], bot[i + 1][j], bot[i][j]]
            if j == 4: q = q[::-1]
            m.face(q, [(u0, 0.1), (u1, 0.1), (u1, 0.11), (u0, 0.11)], M_TAIL)
    i = len(TAIL) - 1
    for j in range(4):
        m.face([top[i][j], bot[i][j], bot[i][j + 1], top[i][j + 1]], [(1, 0.2)] * 4, M_TAIL)


def build_leg(m, side):
    sfx = '.L' if side > 0 else '.R'
    hx, hy, hz = HIP
    fx, fy, fz = FOOT
    r = 0.0045
    a, b = Vector((hx, hy * side, hz)), Vector((fx, fy * side, fz))
    n = 4
    ra, rb = [], []
    for k in range(n):
        t = 2 * math.pi * k / n + math.pi / 4
        o = Vector((r * math.cos(t), r * math.sin(t), 0))
        ra.append(m.vert(a + o * 1.6, {'leg' + sfx: 1.0}))   # feathered thigh, thicker
        rb.append(m.vert(b + o, {'leg' + sfx: 1.0}))
    for k in range(n):
        k1 = (k + 1) % n
        q = [ra[k], rb[k], rb[k1], ra[k1]]
        if side < 0: q = q[::-1]
        m.face(q, [(0.5, 0.5)] * 4, M_YEL)
    # three forward toes and one back toe: thin flat wedges
    for ang, ln in ((-0.5, 0.026), (0.0, 0.030), (0.5, 0.026), (math.pi, 0.018)):
        d = Vector((math.cos(ang), math.sin(ang) * side, 0))
        p0 = m.vert(b + Vector((0, 0, 0.003)), {'leg' + sfx: 1.0})
        p1 = m.vert(b + d * ln + Vector((0, 0, -0.004)), {'leg' + sfx: 1.0})
        p2 = m.vert(b + Vector((-d.y, d.x, 0)) * 0.004, {'leg' + sfx: 1.0})
        p3 = m.vert(b - Vector((-d.y, d.x, 0)) * 0.004, {'leg' + sfx: 1.0})
        m.face([p0, p2, p1], [(0.5, 0.5)] * 3, M_YEL)
        m.face([p0, p1, p3], [(0.5, 0.5)] * 3, M_YEL)


# ============================================================================ textures
def paint_rect(img, u0, u1, v0, v1, col):
    h, w, _ = img.shape
    img[int(v0 * h):max(int(v0 * h) + 1, int(v1 * h)), int(u0 * w):max(int(u0 * w) + 1, int(u1 * w)), :3] = col


def spots(img, rng, u0, u1, v0, v1, n, r, col):
    h, w, _ = img.shape
    yy, xx = np.mgrid[0:h, 0:w]
    for _ in range(n):
        cu, cv = rng.uniform(u0, u1), rng.uniform(v0, v1)
        rr = r * rng.uniform(0.6, 1.2)
        d = ((xx / w - cu) / (rr * 0.8)) ** 2 + ((yy / h - cv) / (rr * 1.4)) ** 2
        img[d < 1, :3] = col


def plumage_tex(rng):
    """Body: u = tail (0) -> beak (1), v = angle around the body (0 bottom, .25 left side,
    .5 top, .75 right side)."""
    img = np.zeros((TEX, TEX, 4)); img[..., 3] = 1
    u = np.linspace(0, 1, TEX)[None, :]; v = np.linspace(0, 1, TEX)[:, None]
    top = np.cos((v - 0.5) * 2 * math.pi)                 # 1 on the back, -1 on the belly
    col = np.where(top[..., None] > -0.15, np.array(RUFOUS), np.array(BUFF))
    img[..., :3] = col * np.ones((TEX, TEX, 1))
    head = 0.70
    hmask = (u > head) & (top > -0.45)
    img[hmask, :3] = SLATE
    # back spots and belly streaks
    spots(img, rng, 0.05, head - 0.05, 0.35, 0.65, 40, 0.035, SPOT)
    for side in (0.0, 1.0):
        spots(img, rng, 0.10, head, side * 0.85 + 0.0, side * 0.85 + 0.15, 22, 0.025, STREAK)
        spots(img, rng, 0.10, head, 0.15 + side * 0.55, 0.30 + side * 0.55, 14, 0.02, STREAK)
    # face: cream cheek under the eye, dark moustache, yellow cere just before the beak
    for c in (0.25, 0.75):
        paint_rect(img, 0.78, 0.92, c - 0.10, c + 0.10, CREAM)
        paint_rect(img, 0.84, 0.88, c - 0.08, c + 0.02 if c < 0.5 else c + 0.08, BLACK)
    paint_rect(img, 0.95, 0.975, 0.0, 1.0, YELLOW)
    paint_rect(img, 0.975, 1.0, 0.0, 1.0, SLATE_D)
    return img


def wing_tex(rng):
    """u = span (root 0 .. tip 1), v = chord on top (0 .. .5) then on the underside."""
    img = np.zeros((TEX, TEX, 4)); img[..., 3] = 1
    img[:, :, :3] = RUFOUS
    # coverts spotted, secondaries (trailing) dark grey-brown, primaries (outer) black
    spots(img, rng, 0.0, 0.55, 0.02, 0.32, 36, 0.03, SPOT)
    paint_rect(img, 0.0, 0.55, 0.36, 0.5, SLATE_D)
    paint_rect(img, 0.52, 1.0, 0.0, 0.5, BLACK)
    for k in range(8):                                     # feather lines on the primaries
        x = 0.55 + k * 0.055
        paint_rect(img, x, x + 0.012, 0.15, 0.5, (0.18, 0.16, 0.15))
    # underside pale with fine spots, dark barred tip
    paint_rect(img, 0.0, 1.0, 0.5, 1.0, CREAM)
    spots(img, rng, 0.0, 0.8, 0.52, 0.98, 50, 0.018, STREAK)
    for k in range(5):
        x = 0.62 + k * 0.08
        paint_rect(img, x, x + 0.03, 0.70, 1.0, (0.35, 0.33, 0.32))
    return img


def tail_tex(rng):
    img = np.zeros((TEX // 2, TEX // 2, 4)); img[..., 3] = 1
    img[..., :3] = SLATE
    paint_rect(img, 0.70, 0.90, 0.0, 1.0, BLACK)
    paint_rect(img, 0.90, 1.0, 0.0, 1.0, WHITE)
    paint_rect(img, 0.0, 0.70, 0.5, 1.0, (0.78, 0.76, 0.74))
    for k in range(5):
        paint_rect(img, 0.08 + k * 0.12, 0.10 + k * 0.12, 0.5, 1.0, (0.55, 0.53, 0.52))
    return img


def make_image(name, px):
    h, w, _ = px.shape
    im = bpy.data.images.new(name, w, h, alpha=False)
    im.pixels.foreach_set(np.flipud(px).astype(np.float32).ravel())   # Blender rows: bottom up
    im.pack()
    return im


def make_material(name, color=None, image=None):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = nt.nodes.get('Principled BSDF')
    bsdf.inputs['Roughness'].default_value = 0.8
    if image is not None:
        tn = nt.nodes.new('ShaderNodeTexImage')
        tn.image = image
        tn.interpolation = 'Closest'
        nt.links.new(tn.outputs['Color'], bsdf.inputs['Base Color'])
    else:
        bsdf.inputs['Base Color'].default_value = (*color, 1)
    return mat


# ============================================================================ armature
BONES = [  # name, parent, head, tail
    ('root', None, (0, 0, 0), (0, 0, 0.05)),
    ('body', 'root', (-0.06, 0, 0), (0.06, 0, 0)),
    ('head', 'body', (0.08, 0, 0.01), (0.16, 0, 0.01)),
    ('tail', 'body', TAIL_ROOT, (TAIL_ROOT[0] - 0.13, 0, TAIL_ROOT[2])),
]
for sfx, sd in (('.L', 1), ('.R', -1)):
    sx, sy, sz = SHOULDER
    e, wr = WING_JOINTS
    BONES += [
        ('wing1' + sfx, 'body', (sx, sd * sy, sz), (sx + 0.01, sd * (sy + e), sz + 0.004)),
        ('wing2' + sfx, 'wing1' + sfx, (sx + 0.01, sd * (sy + e), sz + 0.004), (sx + 0.016, sd * (sy + wr), sz + 0.008)),
        ('wing3' + sfx, 'wing2' + sfx, (sx + 0.016, sd * (sy + wr), sz + 0.008), (sx - 0.05, sd * (sy + 0.368), sz + 0.004)),
        ('leg' + sfx, 'body', (HIP[0], sd * HIP[1], HIP[2]), (FOOT[0], sd * FOOT[1], FOOT[2])),
    ]


def build_armature():
    ad = bpy.data.armatures.new('kestrel_rig')
    ob = bpy.data.objects.new('kestrel_rig', ad)
    bpy.context.scene.collection.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode='EDIT')
    for name, parent, h, t in BONES:
        b = ad.edit_bones.new(name)
        b.head, b.tail = Vector(h), Vector(t)
        b.roll = 0
        if parent:
            b.parent = ad.edit_bones[parent]
            b.use_connect = False
    bpy.ops.object.mode_set(mode='OBJECT')
    return ob


# ---- poses: per bone a rotation in armature axes (degrees about X, Y, Z), applied on top of
# the parent; mirrored for the right side (X and Z angles flip sign). Root carries the body
# pitch (about Y: nose up = negative).
def pose(rig, p):
    for pb in rig.pose.bones:
        pb.rotation_mode = 'QUATERNION'
        pb.rotation_quaternion = Quaternion()
        pb.location = Vector()
    for name, ang in p.items():
        if name.endswith('*'):
            base = name[:-1]
            items = [(base + '.L', ang), (base + '.R', (-ang[0], ang[1], -ang[2]))]
        else:
            items = [(name, ang)]
        for bn, (ax, ay, az) in items:
            pb = rig.pose.bones[bn]
            d = Euler((math.radians(ax), math.radians(ay), math.radians(az)), 'XYZ').to_matrix()
            r = pb.bone.matrix_local.to_3x3()
            pb.rotation_quaternion = (r.inverted() @ d @ r).to_quaternion()


# wings: X = roll (up +, for the left wing), Z = sweep (back -), Y = twist
POSES = {
    'glide':  {'wing1*': (8, 0, 0), 'wing2*': (-4, 0, -4), 'wing3*': (-6, 0, -10),
               'leg*': (0, 70, 0), 'tail': (0, -4, 0)},
    'up':     {'wing1*': (62, 0, 6), 'wing2*': (-18, 0, -26), 'wing3*': (-20, 0, -30),
               'leg*': (0, 70, 0), 'tail': (0, -8, 0), 'body': (0, 3, 0)},
    'down':   {'wing1*': (-38, 0, 4), 'wing2*': (-6, 0, 2), 'wing3*': (-12, 0, 4),
               'leg*': (0, 70, 0), 'tail': (0, -2, 0), 'body': (0, -3, 0)},
    'hup':    {'root': (0, -28, 0), 'wing1*': (38, 0, 12), 'wing2*': (-10, 0, -16), 'wing3*': (-10, 0, -20),
               'head': (0, 28, 0), 'tail': (0, 22, 0), 'leg*': (0, 35, 0)},
    'hdown':  {'root': (0, -28, 0), 'wing1*': (-20, 0, 14), 'wing2*': (-4, 0, 0), 'wing3*': (-8, 0, 0),
               'head': (0, 28, 0), 'tail': (0, 22, 0), 'leg*': (0, 35, 0)},
    # the label: wings up over the back, swept back, tail fanned down, legs down and forward
    'logo':   {'root': (0, -18, 0), 'wing1*': (80, 0, -22), 'wing2*': (-12, 0, -30), 'wing3*': (-18, 0, -34),
               'head': (0, 14, 0), 'tail': (0, 26, 0), 'leg*': (0, -18, 0)},
}


def key(rig, frame):
    for pb in rig.pose.bones:
        pb.keyframe_insert('rotation_quaternion', frame=frame)
        pb.keyframe_insert('location', frame=frame)


def blend_pose(a, b, t):
    out = {}
    for k in set(a) | set(b):
        va, vb = a.get(k, (0, 0, 0)), b.get(k, (0, 0, 0))
        out[k] = tuple(x + (y - x) * t for x, y in zip(va, vb))
    return out


CLIPS = {
    # name: list of (frame, pose dict); 30 fps
    'flap':  [(0, POSES['up']), (5, POSES['down']), (10, POSES['up'])],
    'glide': [(0, POSES['glide']), (20, blend_pose(POSES['glide'], POSES['down'], 0.18)), (40, POSES['glide'])],
    'hover': [(0, POSES['hup']), (4, POSES['hdown']), (8, POSES['hup'])],
    'land':  [(0, POSES['glide']), (8, blend_pose(POSES['up'], POSES['logo'], 0.4)),
              (16, blend_pose(POSES['down'], POSES['logo'], 0.5)), (30, POSES['logo'])],
    'logo':  [(0, POSES['logo']), (1, POSES['logo'])],
}


def build_clips(rig):
    rig.animation_data_create()
    for name, keys in CLIPS.items():
        act = bpy.data.actions.new(name)
        rig.animation_data.action = act
        for f, p in keys:
            pose(rig, p)
            key(rig, f)
        track = rig.animation_data.nla_tracks.new()
        track.name = name
        track.strips.new(name, 0, act)
        rig.animation_data.action = None


# ============================================================================ main
def build():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.render.fps = 30                     # clip keys are 30 Hz frames
    rng = np.random.default_rng(64)
    m = Mesh()
    build_body(m)
    for sd in (1, -1):
        build_wing(m, sd)
        build_leg(m, sd)
    build_tail(m)

    me = bpy.data.meshes.new('kestrel')
    me.from_pydata(m.v, [], m.f)
    uvl = me.uv_layers.new(name='UVMap')
    li = 0
    for poly, uvs in zip(me.polygons, m.uv):
        for k, loop in enumerate(poly.loop_indices):
            uvl.data[loop].uv = (uvs[k][0], 1 - uvs[k][1])
    mats = [make_material('plumage', image=make_image('plumage', plumage_tex(rng))),
            make_material('wing', image=make_image('wing', wing_tex(rng))),
            make_material('tail', image=make_image('tail', tail_tex(rng))),
            make_material('yellow', color=YELLOW),
            make_material('eye', color=BLACK)]
    for mt in mats:
        me.materials.append(mt)
    for poly, mi in zip(me.polygons, m.mat):
        poly.material_index = mi
    me.validate()
    for p in me.polygons:
        p.use_smooth = True
    ob = bpy.data.objects.new('kestrel', me)
    bpy.context.scene.collection.objects.link(ob)

    rig = build_armature()
    for name, *_ in BONES:
        ob.vertex_groups.new(name=name)
    for vi, ws in enumerate(m.w):
        for bn, wt in ws.items():
            ob.vertex_groups[bn].add([vi], wt, 'REPLACE')
    ob.parent = rig
    mod = ob.modifiers.new('rig', 'ARMATURE')
    mod.object = rig
    build_clips(rig)
    print('kestrel: %d verts, %d faces, %d tris' % (len(me.vertices), len(me.polygons),
          sum(len(p.vertices) - 2 for p in me.polygons)))
    return ob, rig


def render_previews(prefix, ob, rig):
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.display.shading.light = 'STUDIO'
    sc.display.shading.color_type = 'TEXTURE'
    sc.render.resolution_x, sc.render.resolution_y = 640, 480
    sc.render.film_transparent = False
    sc.world = bpy.data.worlds.new('w'); sc.world.color = (0.2, 0.24, 0.3)
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    sc.collection.objects.link(cam); sc.camera = cam
    cam.data.lens = 50
    views = {'side': ((0.0, -1.3, 0.05), (math.radians(88), 0, 0)),
             'top': ((0.0, -0.55, 0.95), (math.radians(30), 0, 0)),
             'front': ((1.1, -0.7, 0.25), (math.radians(80), 0, math.radians(57)))}
    for name in ('logo', 'glide', 'flap', 'hover'):
        tr = rig.animation_data.nla_tracks
        for t in tr: t.mute = t.name != name
        sc.frame_set(3 if name in ('flap', 'hover') else 0)
        for vn, (loc, rot) in views.items():
            if name != 'logo' and vn == 'front': continue
            cam.location, cam.rotation_euler = loc, rot
            sc.render.filepath = '%s_%s_%s.png' % (prefix, name, vn)
            bpy.ops.render.render(write_still=True)
    for t in rig.animation_data.nla_tracks: t.mute = False


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    ob, rig = build()
    if argv and argv[0]:
        os.makedirs(os.path.dirname(os.path.abspath(argv[0])), exist_ok=True)
        bpy.ops.object.select_all(action='DESELECT')
        ob.select_set(True); rig.select_set(True)
        bpy.ops.export_scene.gltf(filepath=argv[0], use_selection=True, export_format='GLB',
                                  export_animation_mode='NLA_TRACKS', export_skins=True,
                                  export_yup=True)
        print('kestrel: wrote', argv[0])
    if len(argv) > 1 and argv[1]:
        render_previews(argv[1], ob, rig)


main()
