# Blender (bpy) models of the first-person weapons and the hands holding them, own designs.
#   blender -b --python make_guns.py -- [PREVIEW_DIR]
# Writes ../gun_<name>.glb and ../guns.h.
# Gun space as in guns.h: metres, x right, y up, muzzle towards -z. Silhouette in low-poly
# sweeps and profile prisms; each zone is unwrapped onto its own painted texture (paint_tex.py).
import math
import os
import sys

import bmesh
import bpy
from mathutils import Vector

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
argv = sys.argv[sys.argv.index('--') + 1:]
PREVIEW = argv[0] if argv else None


class Build:
    def __init__(self):
        self.v, self.f, self.uv, self.m = [], [], [], []
        self.mats = {}
        self.xf = None

    def tube(self, path, radii, mat, seg=6, vrep=1.0, cap=None, ref=(0.0, 1.0, 0.0)):
        """Rings along path; radii [(side, up)] per point; v runs along the path, u around it."""
        P = [Vector(p) for p in path]
        L = [0.0]
        for i in range(1, len(P)):
            L.append(L[-1] + (P[i] - P[i - 1]).length)
        rings = []
        for i, p in enumerate(P):
            t = (P[min(i + 1, len(P) - 1)] - P[max(i - 1, 0)]).normalized()
            r = Vector(ref)
            if abs(t.dot(r)) > 0.95:
                r = Vector((0.0, 0.0, 1.0))
            s = t.cross(r).normalized()
            u = s.cross(t).normalized()
            rs, ru = radii[i]
            rings.append([p + s * (rs * math.cos(2 * math.pi * (k + 0.5) / seg)) +
                          u * (ru * math.sin(2 * math.pi * (k + 0.5) / seg)) for k in range(seg)])
        for i in range(len(P) - 1):
            v0, v1 = L[i] / L[-1] * vrep, L[i + 1] / L[-1] * vrep
            for k in range(seg):
                k1 = (k + 1) % seg
                a, b, c, d = rings[i][k], rings[i][k1], rings[i + 1][k1], rings[i + 1][k]
                out = (a + b + c + d) / 4 - (P[i] + P[i + 1]) / 2
                self.face([tuple(a), tuple(b), tuple(c), tuple(d)],
                          [(k / seg, v0), ((k + 1) / seg, v0), ((k + 1) / seg, v1), (k / seg, v1)], mat, tuple(out))
        if cap:
            r = rings[-1]
            c = sum(r, Vector((0, 0, 0))) / seg
            self.face([tuple(p) for p in r], [(0.5 + 0.5 * math.cos(2 * math.pi * (k + 0.5) / seg),
                                               0.5 + 0.5 * math.sin(2 * math.pi * (k + 0.5) / seg)) for k in range(seg)],
                      cap, tuple(c - P[-2]))

    def face(self, pts, uvs, mat, out):
        """Polygon with outward direction `out` (the winding is fixed from it)."""
        if self.xf:
            pts = [self.xf(p) for p in pts]
        n = Vector((0, 0, 0))
        P = [Vector(p) for p in pts]
        for i in range(len(P)):
            n += P[i].cross(P[(i + 1) % len(P)])
        if n.dot(Vector(out)) < 0:
            pts, uvs = pts[::-1], uvs[::-1]
        i = len(self.v)
        self.v += [(x, -z, y) for x, y, z in pts]            # gun space -> Blender (Z up, muzzle +Y)
        self.f.append(tuple(range(i, i + len(pts))))
        self.uv.append(list(uvs))
        self.m.append(self.mats.setdefault(mat, len(self.mats)))

    def sweep(self, sec, z0, z1, mats, cap0=None, cap1=None, urepeat=None):
        """Cross-section sec [(x, y)] swept from z0 to z1; mats per edge (u along z, v across)."""
        n = len(sec)
        cx = sum(p[0] for p in sec) / n
        cy = sum(p[1] for p in sec) / n
        for i in range(n):
            a, b = sec[i], sec[(i + 1) % n]
            mid = ((a[0] + b[0]) / 2 - cx, (a[1] + b[1]) / 2 - cy)
            ex, ey = b[0] - a[0], b[1] - a[1]
            nrm = (ey, -ex)
            if nrm[0] * mid[0] + nrm[1] * mid[1] < 0:
                nrm = (-ey, ex)
            mat = mats[i % len(mats)]
            if mat is None:
                continue
            u1 = urepeat.get(mat, 1.0) if urepeat else 1.0
            # the higher end of the edge is the top of the texture
            ta, tb = (0.0, 1.0) if a[1] >= b[1] else (1.0, 0.0)
            self.face([(a[0], a[1], z0), (b[0], b[1], z0), (b[0], b[1], z1), (a[0], a[1], z1)],
                      [(0, ta), (0, tb), (u1, tb), (u1, ta)], mat, (nrm[0], nrm[1], 0))
        for z, cap, s in ((z0, cap0, 1), (z1, cap1, -1)):
            if cap:
                xs = [p[0] for p in sec]
                ys = [p[1] for p in sec]
                w, h = max(xs) - min(xs) or 1, max(ys) - min(ys) or 1
                self.face([(p[0], p[1], z) for p in sec],
                          [((p[0] - min(xs)) / w, (max(ys) - p[1]) / h) for p in sec], cap,
                          (0, 0, s if z0 > z1 else -s))

    def prism(self, prof, x0, x1, side, strip, ubox=None):
        """Side profile prof [(z, y)] extruded in x; side faces map the profile's box onto the texture."""
        zs, ys = [p[0] for p in prof], [p[1] for p in prof]
        zmin, zmax, ymin, ymax = min(zs), max(zs), min(ys), max(ys)
        zspan, yspan = zmax - zmin or 1, ymax - ymin or 1
        (u0, v0, u1, v1) = ubox or (0, 0, 1, 1)
        uv = [(u0 + (u1 - u0) * (zmax - z) / zspan, v0 + (v1 - v0) * (ymax - y) / yspan) for z, y in prof]
        self.face([(x0, y, z) for z, y in prof], uv, side, (-1 if x0 < x1 else 1, 0, 0))
        self.face([(x1, y, z) for z, y in prof], uv, side, (1 if x0 < x1 else -1, 0, 0))
        n = len(prof)
        area = sum(prof[i][0] * prof[(i + 1) % n][1] - prof[(i + 1) % n][0] * prof[i][1] for i in range(n))
        for i in range(n):
            a, b = prof[i], prof[(i + 1) % n]
            ez, ey = b[0] - a[0], b[1] - a[1]
            L = math.hypot(ez, ey)
            nrm = (ey, -ez) if area > 0 else (-ey, ez)                 # (z, y) outward
            self.face([(x0, a[1], a[0]), (x1, a[1], a[0]), (x1, b[1], b[0]), (x0, b[1], b[0])],
                      [(0, 0), (1, 0), (1, max(L * 18, 0.1)), (0, max(L * 18, 0.1))], strip,
                      (0, nrm[1], nrm[0]))

    def cyl(self, x, y, r, z0, z1, mat, seg=6, cap=None, urep=1.0):
        sec = [(x + r * math.cos(2 * math.pi * (i + 0.5) / seg), y + r * math.sin(2 * math.pi * (i + 0.5) / seg))
               for i in range(seg)]
        n = seg
        for i in range(n):
            a, b = sec[i], sec[(i + 1) % n]
            m = ((a[0] + b[0]) / 2 - x, (a[1] + b[1]) / 2 - y)
            self.face([(a[0], a[1], z0), (b[0], b[1], z0), (b[0], b[1], z1), (a[0], a[1], z1)],
                      [(i / n, 0), ((i + 1) / n, 0), ((i + 1) / n, urep), (i / n, urep)], mat, (m[0], m[1], 0))
        if cap:
            self.face([(p[0], p[1], z1) for p in sec],
                      [((p[0] - x) / (2 * r) + 0.5, (p[1] - y) / (2 * r) + 0.5) for p in sec], cap,
                      (0, 0, 1 if z1 > z0 else -1))

    def finish(self, name, smooth=False):
        me = bpy.data.meshes.new(name)
        me.from_pydata(self.v, [], self.f)
        me.update()
        ul = me.uv_layers.new(name='UVMap')
        for pi, poly in enumerate(me.polygons):
            for k, li in enumerate(poly.loop_indices):
                ul.data[li].uv = (self.uv[pi][k][0], 1.0 - self.uv[pi][k][1])
        for pi, poly in enumerate(me.polygons):
            poly.material_index = self.m[pi]
            poly.use_smooth = smooth
        if smooth:                       # shared positions: the normals blend, the UV seams stay
            bm = bmesh.new()
            bm.from_mesh(me)
            bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
            bm.to_mesh(me)
            bm.free()
            me.update()
        names = sorted(self.mats, key=self.mats.get)
        for n in names:
            me.materials.append(material(n))
        ob = bpy.data.objects.new(name, me)
        bpy.context.scene.collection.objects.link(ob)
        return ob


def material(tex):
    m = bpy.data.materials.get(tex)
    if m:
        return m
    m = bpy.data.materials.new(tex)
    m.use_nodes = True
    nt = m.node_tree
    b = nt.nodes['Principled BSDF']
    b.inputs['Roughness'].default_value = 0.6
    im = nt.nodes.new('ShaderNodeTexImage')
    im.image = bpy.data.images.load(os.path.join(HERE, 'tex', tex + '.png'))
    nt.links.new(im.outputs['Color'], b.inputs['Base Color'])
    return m


def rifle(b):
    # ---- upper receiver: chamfered sweep; port and bosses are painted on its flanks
    b.sweep([(0.022, 0.003), (0.022, 0.029), (0.015, 0.040), (-0.015, 0.040), (-0.022, 0.029), (-0.022, 0.003)],
            -0.17, 0.115, ['upper_side', 'dark', 'rail', 'dark', 'upper_side', 'dark'],
            cap0='dark', cap1='dark')
    # top rail: T section the length of the receiver, ribs repeat along it
    rail_sec = [(0.0105, 0.040), (0.0105, 0.044), (0.0125, 0.047), (-0.0125, 0.047), (-0.0105, 0.044), (-0.0105, 0.040)]
    b.sweep(rail_sec, -0.17, 0.11, ['dark', 'dark', 'rail', 'dark', 'dark', None], cap0='dark', cap1='dark',
            urepeat={'rail': 4.0})
    # charging handle
    b.sweep([(0.012, 0.029), (0.012, 0.038), (-0.012, 0.038), (-0.012, 0.029)], 0.115, 0.135,
            ['dark'], cap1='dark')
    # ---- lower receiver with magazine well and buttstock joint
    b.prism([(0.105, 0.003), (-0.10, 0.003), (-0.11, -0.012), (-0.098, -0.044), (-0.038, -0.044),
             (-0.02, -0.034), (0.065, -0.034), (0.092, -0.016)], -0.019, 0.019, 'lower_side', 'dark')
    # trigger guard, three bars
    b.prism([(-0.02, -0.034), (-0.012, -0.034), (-0.012, -0.062), (-0.02, -0.06)], -0.004, 0.004, 'dark', 'dark')
    b.prism([(-0.012, -0.056), (0.042, -0.056), (0.042, -0.062), (-0.012, -0.062)], -0.004, 0.004, 'dark', 'dark')
    b.prism([(0.012, -0.034), (0.006, -0.034), (0.008, -0.053), (0.014, -0.053)], -0.0025, 0.0025, 'barrel', 'barrel')
    # pistol grip
    b.prism([(0.040, -0.034), (0.086, -0.034), (0.098, -0.052), (0.116, -0.122), (0.094, -0.128),
             (0.066, -0.122), (0.058, -0.086), (0.045, -0.058)], -0.0155, 0.0155, 'grip', 'grip')
    # ---- magazine, curved
    b.prism([(-0.042, -0.044), (-0.058, -0.090), (-0.088, -0.150), (-0.112, -0.188),
             (-0.168, -0.175), (-0.142, -0.130), (-0.112, -0.082), (-0.098, -0.044)], -0.0135, 0.0135, 'mag', 'dark')
    # ---- handguard: octagon with flat slotted sides
    z0, z1 = -0.17, -0.445
    sec = [(0.030, -0.010), (0.030, 0.014), (0.017, 0.033), (-0.017, 0.033),
           (-0.030, 0.014), (-0.030, -0.010), (-0.017, -0.030), (0.017, -0.030)]
    b.sweep(sec, z0, z1, ['hg_side', 'hg_diag', 'hg_diag', 'hg_diag', 'hg_side', 'hg_diag', 'grip', 'hg_diag'],
            cap1='dark')
    rail2 = [(0.0105, 0.033), (0.0105, 0.037), (0.0125, 0.040), (-0.0125, 0.040), (-0.0105, 0.037), (-0.0105, 0.033)]
    b.sweep(rail2, z0, z1 + 0.01, ['dark', 'dark', 'rail', 'dark', 'dark', None], cap1='dark', urepeat={'rail': 4.0})
    # ---- barrel line
    b.cyl(0, 0.005, 0.0105, z1, -0.625, 'barrel', urep=2.0)
    b.sweep([(0.014, -0.008), (0.014, 0.016), (-0.014, 0.016), (-0.014, -0.008)], -0.475, -0.505,
            ['dark'], cap0='dark', cap1='dark')
    # front post on the gas block
    b.prism([(-0.480, 0.016), (-0.500, 0.016), (-0.496, 0.043), (-0.486, 0.043)], -0.004, 0.004, 'dark', 'dark')
    # muzzle brake: fat section, slots painted
    b.cyl(0, 0.005, 0.0165, -0.625, -0.680, 'muzzle', seg=6, cap='dark')
    b.cyl(0, 0.005, 0.0165, -0.625, -0.620, 'dark', seg=6, cap='dark')
    # ---- buffer tube and stock
    # (first-person model: the stock would only cover the view, so it stops at the tube)
    b.cyl(0, 0.008, 0.0155, 0.11, 0.22, 'dark', seg=6, cap='dark')
    # ---- red-dot sight on the top rail
    return reflex(b, 0.025, 0.047)


def proportions(p):
    """Chunkier section and a shorter nose and stock: first-person guns read by their mass."""
    x, y, z = p
    if z < -0.17:
        z = -0.17 + (z + 0.17) * 0.82
    elif z > 0.15:
        z = 0.15 + (z - 0.15) * 0.42     # collapsed stock: the first-person camera sits right on it
    return (x * 1.22, 0.02 + (y - 0.02) * 1.22, z)


def finger(b, pts, r):
    b.tube(pts, [(r, r * 0.85)] * len(pts), 'finger', seg=4, vrep=1.0, cap='finger')


def move(d):
    return lambda p: (p[0] + d[0], p[1] + d[1], p[2] + d[2])


def hands(b, lt=(0.0, 0.0, 0.0), left=True):
    """Gloved hands, sleeves running back past the camera. lt moves the supporting hand along the gun."""
    # right hand on the grip: fingers round its front, tips on the far side
    for i, zf in enumerate((0.050, 0.056, 0.061, 0.066)):
        y = -0.077 - i * 0.0205
        finger(b, [(0.031, y, zf + 0.034), (0.033, y, zf - 0.008), (0.002, y, zf - 0.017), (-0.025, y, zf + 0.008)], 0.0098)
    b.tube([(0.025, -0.056, 0.118), (-0.006, -0.048, 0.118), (-0.027, -0.052, 0.086), (-0.029, -0.056, 0.052)],
           [(0.012, 0.011), (0.0115, 0.010), (0.010, 0.009), (0.009, 0.008)], 'finger', seg=4, cap='finger')
    b.tube([(0.030, -0.098, 0.074), (0.030, -0.100, 0.110), (0.038, -0.108, 0.150), (0.052, -0.118, 0.185)],
           [(0.012, 0.042), (0.015, 0.042), (0.021, 0.032), (0.028, 0.030)], 'glove', seg=6)
    b.tube([(0.052, -0.118, 0.185), (0.058, -0.124, 0.215)], [(0.033, 0.034), (0.036, 0.036)], 'cuff', seg=6)
    b.tube([(0.058, -0.124, 0.215), (0.078, -0.155, 0.32), (0.095, -0.185, 0.42)],
           [(0.040, 0.038), (0.048, 0.045), (0.052, 0.050)], 'sleeve', seg=6, vrep=2.0)
    if not left:
        return
    b.xf = move(lt)
    # left hand cupping the handguard from below: fingers up the near side, thumb on the far one
    for z in (-0.355, -0.332, -0.309, -0.286):
        finger(b, [(-0.012, -0.056, z), (0.033, -0.057, z), (0.050, -0.032, z), (0.047, 0.012, z)], 0.0098)
    b.tube([(-0.026, -0.058, -0.262), (-0.052, -0.040, -0.276), (-0.056, -0.004, -0.312), (-0.050, 0.016, -0.350)],
           [(0.014, 0.013), (0.012, 0.011), (0.0105, 0.0095), (0.009, 0.008)], 'finger', seg=4, cap='finger')
    b.tube([(0.002, -0.068, -0.368), (-0.004, -0.070, -0.300), (-0.024, -0.080, -0.245), (-0.048, -0.090, -0.200)],
           [(0.040, 0.014), (0.042, 0.017), (0.033, 0.024), (0.030, 0.028)], 'glove', seg=6)
    b.tube([(-0.048, -0.090, -0.200), (-0.058, -0.097, -0.170)], [(0.034, 0.034), (0.037, 0.036)], 'cuff', seg=6)
    b.tube([(-0.058, -0.097, -0.170), (-0.150, -0.160, 0.08), (-0.210, -0.200, 0.36)],
           [(0.040, 0.038), (0.047, 0.044), (0.054, 0.050)], 'sleeve', seg=6, vrep=2.0)
    b.xf = None


def chunk(p):
    """Same chunkier section as the carbine, lengths as modelled."""
    return (p[0] * 1.22, 0.02 + (p[1] - 0.02) * 1.22, p[2])


def receiver(b, z0, rail=True):
    b.sweep([(0.022, 0.003), (0.022, 0.029), (0.015, 0.040), (-0.015, 0.040), (-0.022, 0.029), (-0.022, 0.003)],
            z0, 0.115, ['upper_side', 'dark', 'rail', 'dark', 'upper_side', 'dark'], cap0='dark', cap1='dark')
    if rail:
        b.sweep([(0.0105, 0.040), (0.0105, 0.044), (0.0125, 0.047), (-0.0125, 0.047), (-0.0105, 0.044), (-0.0105, 0.040)],
                z0, 0.11, ['dark', 'dark', 'rail', 'dark', 'dark', None], cap0='dark', cap1='dark', urepeat={'rail': 4.0})


def lower(b, grip_mat='grip'):
    b.prism([(0.105, 0.003), (-0.10, 0.003), (-0.11, -0.012), (-0.098, -0.044), (-0.038, -0.044),
             (-0.02, -0.034), (0.065, -0.034), (0.092, -0.016)], -0.019, 0.019, 'lower_side', 'dark')
    fire_control(b, grip_mat)


def fire_control(b, grip_mat='grip'):
    b.prism([(-0.02, -0.034), (-0.012, -0.034), (-0.012, -0.062), (-0.02, -0.06)], -0.004, 0.004, 'dark', 'dark')
    b.prism([(-0.012, -0.056), (0.042, -0.056), (0.042, -0.062), (-0.012, -0.062)], -0.004, 0.004, 'dark', 'dark')
    b.prism([(0.012, -0.034), (0.006, -0.034), (0.008, -0.053), (0.014, -0.053)], -0.0025, 0.0025, 'barrel', 'barrel')
    b.prism([(0.040, -0.034), (0.086, -0.034), (0.098, -0.052), (0.116, -0.122), (0.094, -0.128),
             (0.066, -0.122), (0.058, -0.086), (0.045, -0.058)], -0.0155, 0.0155, grip_mat, grip_mat)


def handguard(b, z0, z1, tint='', cap='dark'):
    sec = [(0.030, -0.010), (0.030, 0.014), (0.017, 0.033), (-0.017, 0.033),
           (-0.030, 0.014), (-0.030, -0.010), (-0.017, -0.030), (0.017, -0.030)]
    b.sweep(sec, z0, z1, ['hg_side' + tint, 'hg_diag' + tint, 'hg_diag' + tint, 'hg_diag' + tint, 'hg_side' + tint,
                          'hg_diag' + tint, 'grip' + tint, 'hg_diag' + tint], cap1=cap)


def tube_end(b):
    b.cyl(0, 0.008, 0.0155, 0.11, 0.18, 'dark', seg=6, cap='dark')


def reflex(b, z, y):
    """Compact open-frame red dot on a rail whose top is at y; returns the reticle height."""
    w, i, l = 0.0165, 0.0125, 0.027                # half width, inner half width, half length
    b.sweep([(w, y), (w, y + 0.006), (-w, y + 0.006), (-w, y)], z - l - 0.006, z + l + 0.006, ['dark'],
            cap0='dark', cap1='dark')
    t, u = y + 0.006, y + 0.036
    b.sweep([(-i, t), (-i, u), (-w, u), (-w, t)], z - l, z + l,
            ['dark', 'dark', 'optic', 'dark'], cap0='dark', cap1='dark')
    b.sweep([(w, t), (w, u), (i, u), (i, t)], z - l, z + l,
            ['optic', 'dark', 'dark', 'dark'], cap0='dark', cap1='dark')
    b.sweep([(w, u), (w, u + 0.005), (-w, u + 0.005), (-w, u)], z - l, z + l,
            ['dark', 'optic', 'dark', 'dark'], cap0='dark', cap1='dark')
    ry = y + 0.021
    dot =[(0.0048 * math.cos(math.pi * (k + 0.5) / 4), ry + 0.0048 * math.sin(math.pi * (k + 0.5) / 4)) for k in range(8)]
    b.face([(p[0], p[1], z) for p in dot], [(0.5 + p[0] / 0.0096, 0.5 - (p[1] - ry) / 0.0096) for p in dot], 'lens', (0, 0, 1))
    return ry


def smg(b):
    """Compact, integrally suppressed, stick magazine."""
    receiver(b, -0.13)
    lower(b)
    b.prism([(-0.046, -0.044), (-0.050, -0.205), (-0.094, -0.205), (-0.096, -0.044)], -0.0125, 0.0125, 'mag', 'dark')
    b.prism([(-0.053, -0.205), (-0.047, -0.205), (-0.047, -0.214), (-0.097, -0.214), (-0.097, -0.205)], -0.0145, 0.0145, 'dark', 'dark')
    handguard(b, -0.13, -0.27)
    b.cyl(0, 0.005, 0.0225, -0.27, -0.45, 'jacket', seg=8, cap='dark', urep=2.0)
    b.cyl(0, 0.005, 0.0235, -0.262, -0.276, 'dark', seg=8)
    tube_end(b)
    # iron sights: aperture ears at the rear, hooded post at the front of the handguard
    s = 0.066
    b.sweep([(0.013, 0.047), (0.013, 0.053), (-0.013, 0.053), (-0.013, 0.047)], 0.045, 0.075, ['dark'], cap0='dark', cap1='dark')
    for x in (0.0045, -0.0125):
        b.prism([(0.05, 0.053), (0.07, 0.053), (0.07, s + 0.008), (0.05, s + 0.008)], x, x + 0.008, 'dark', 'dark')
    for x in (0.008, -0.012):
        b.prism([(-0.262, 0.033), (-0.242, 0.033), (-0.242, s + 0.006), (-0.262, s + 0.006)], x, x + 0.004, 'dark', 'dark')
    b.prism([(-0.256, 0.033), (-0.248, 0.033), (-0.248, s), (-0.256, s)], -0.002, 0.002, 'dark', 'dark')
    return (0.0, 0.005, -0.45), s, dict(lt=(0.0, 0.0, 0.115))


def shotgun(b):
    """Pump action with a magazine tube and a side-saddle of shells."""
    receiver(b, -0.17)
    lower(b)
    b.prism([(-0.105, -0.022), (-0.015, -0.022), (-0.015, 0.024), (-0.105, 0.024)], -0.0275, -0.0205, 'shell', 'dark')
    b.cyl(0, 0.016, 0.012, -0.17, -0.66, 'barrel', urep=3.0, cap='dark')
    b.cyl(0, -0.012, 0.0155, -0.11, -0.585, 'barrel', urep=3.0, cap='dark')
    b.sweep([(0.021, -0.032), (0.021, 0.030), (-0.021, 0.030), (-0.021, -0.032)], -0.56, -0.578, ['dark'],
            cap0='dark', cap1='dark')
    b.sweep([(0.032, -0.026), (0.032, 0.004), (0.018, 0.018), (-0.018, 0.018),
             (-0.032, 0.004), (-0.032, -0.026), (-0.018, -0.040), (0.018, -0.040)], -0.26, -0.42,
            ['pump', 'dark', 'dark', 'dark', 'pump', 'dark', 'pump', 'dark'], cap0='dark', cap1='dark')
    b.prism([(-0.652, 0.028), (-0.642, 0.028), (-0.644, 0.037), (-0.650, 0.037)], -0.0028, 0.0028, 'barrel', 'barrel')
    b.prism([(0.05, 0.047), (0.085, 0.047), (0.085, 0.052), (0.05, 0.052)], -0.016, 0.016, 'dark', 'dark')
    b.prism([(0.06, 0.052), (0.075, 0.052), (0.075, 0.071), (0.06, 0.071)], 0.010, 0.016, 'dark', 'dark')
    b.prism([(0.06, 0.052), (0.075, 0.052), (0.075, 0.071), (0.06, 0.071)], -0.016, -0.010, 'dark', 'dark')
    tube_end(b)
    return (0.0, 0.016, -0.66), 0.062, dict(lt=(0.0, -0.012, -0.02))


def sniper(b):
    """Bolt-action on an olive chassis, long fluted barrel, big scope."""
    receiver(b, -0.17)
    lower(b, 'grip_od')
    b.prism([(-0.042, -0.044), (-0.052, -0.105), (-0.106, -0.105), (-0.098, -0.044)], -0.0125, 0.0125, 'mag', 'dark')
    handguard(b, -0.17, -0.50, '_od')
    b.cyl(0, 0.005, 0.0115, -0.50, -0.82, 'barrel', urep=3.0)
    b.cyl(0, 0.005, 0.019, -0.82, -0.89, 'muzzle', seg=6, cap='dark')
    y = 0.092
    for z in (-0.085, 0.045):
        b.sweep([(0.009, 0.047), (0.009, y - 0.014), (-0.009, y - 0.014), (-0.009, 0.047)], z, z + 0.022, ['dark'],
                cap0='dark', cap1='dark')
    b.cyl(0, y, 0.0215, -0.13, 0.09, 'scope', seg=8)
    b.tube([(0, y, -0.13), (0, y, -0.165)], [(0.0215, 0.0215), (0.031, 0.031)], 'scope', seg=8)
    b.cyl(0, y, 0.031, -0.165, -0.25, 'scope', seg=8, cap='scope_end')
    b.tube([(0, y, 0.09), (0, y, 0.135)], [(0.0215, 0.0215), (0.027, 0.027)], 'scope', seg=8, cap='scope_end')
    b.prism([(-0.035, y + 0.020), (-0.005, y + 0.020), (-0.005, y + 0.036), (-0.035, y + 0.036)], -0.012, 0.012, 'dark', 'dark')
    b.prism([(0.088, 0.024), (0.108, 0.024), (0.118, -0.026), (0.100, -0.026)], 0.022, 0.030, 'barrel', 'barrel')
    for x in (0.012, -0.018):
        b.prism([(-0.47, -0.031), (-0.21, -0.031), (-0.21, -0.041), (-0.47, -0.041)], x, x + 0.006, 'dark', 'dark')
    tube_end(b)
    return (0.0, 0.005, -0.89), y, dict(lt=(0.0, 0.0, -0.03))


def lmg(b):
    """Belt-fed: feed cover, ammunition box, heavy jacketed barrel, carry handle."""
    receiver(b, -0.19, rail=False)
    b.sweep([(0.024, 0.040), (0.024, 0.052), (0.012, 0.060), (-0.012, 0.060), (-0.024, 0.052), (-0.024, 0.040)], -0.17, 0.05,
            ['optic', 'dark', 'rail', 'dark', 'optic', None], cap0='dark', cap1='dark', urepeat={'rail': 3.0})
    lower(b)
    b.prism([(-0.142, -0.034), (-0.015, -0.034), (-0.015, -0.168), (-0.142, -0.168)], -0.036, 0.036, 'box', 'dark')
    b.prism([(-0.125, -0.034), (-0.055, -0.034), (-0.055, 0.022), (-0.125, 0.022)], -0.0375, -0.0245, 'belt', 'dark')
    handguard(b, -0.19, -0.40)
    b.cyl(0, 0.005, 0.0215, -0.40, -0.61, 'jacket', seg=8, cap='dark', urep=2.0)
    b.cyl(0, 0.005, 0.0125, -0.61, -0.75, 'barrel', urep=2.0)
    b.cyl(0, 0.005, 0.0175, -0.75, -0.80, 'muzzle', seg=6, cap='dark')
    # carry handle: three bars
    b.prism([(-0.305, 0.036), (-0.292, 0.036), (-0.280, 0.076), (-0.293, 0.076)], -0.006, 0.006, 'dark', 'dark')
    b.prism([(-0.205, 0.036), (-0.192, 0.036), (-0.204, 0.076), (-0.217, 0.076)], -0.006, 0.006, 'dark', 'dark')
    b.prism([(-0.293, 0.074), (-0.204, 0.074), (-0.204, 0.086), (-0.293, 0.086)], -0.009, 0.009, 'grip', 'grip')
    for x in (0.012, -0.018):
        b.prism([(-0.62, -0.031), (-0.42, -0.031), (-0.42, -0.041), (-0.62, -0.041)], x, x + 0.006, 'dark', 'dark')
    tube_end(b)
    s = reflex(b, -0.02, 0.060)
    return (0.0, 0.005, -0.80), s, dict(lt=(0.0, 0.0, 0.045))


def pistol(b):
    """Polymer-frame service pistol held in one hand."""
    b.sweep([(0.0145, 0.005), (0.0145, 0.032), (0.010, 0.040), (-0.010, 0.040), (-0.0145, 0.032), (-0.0145, 0.005)],
            -0.13, 0.105, ['slide', 'dark', 'dark', 'dark', 'slide', 'dark'], cap0='dark', cap1='dark')
    b.prism([(-0.12, 0.005), (0.098, 0.005), (0.102, -0.016), (0.04, -0.034), (-0.02, -0.034), (-0.12, -0.016)],
            -0.0125, 0.0125, 'frame', 'dark')
    fire_control(b)
    b.prism([(0.066, -0.122), (0.094, -0.128), (0.116, -0.122), (0.118, -0.131), (0.066, -0.133)], -0.0165, 0.0165, 'dark', 'dark')
    b.prism([(0.08, 0.040), (0.098, 0.040), (0.098, 0.052), (0.08, 0.052)], -0.0075, 0.0075, 'dark', 'dark')
    b.prism([(-0.122, 0.040), (-0.110, 0.040), (-0.110, 0.051), (-0.122, 0.051)], -0.003, 0.003, 'dark', 'dark')
    b.cyl(0, 0.021, 0.0075, -0.13, -0.135, 'barrel', seg=6, cap='dark')
    return (0.0, 0.021, -0.135), 0.051, dict(left=False)


def carbine(b):
    s = rifle(b)
    return (0.0, 0.005, -0.68), s, {}


def preview(ob, name):
    """Cycles previews from the same cameras as the reference sheets."""
    s = bpy.context.scene
    s.render.engine = 'CYCLES'
    s.cycles.device = 'CPU'
    s.cycles.samples = 24
    s.cycles.use_denoising = False
    s.render.resolution_x = 560
    s.render.resolution_y = 380
    s.view_settings.view_transform = 'Standard'
    w = bpy.data.worlds.new('w')
    w.use_nodes = True
    w.node_tree.nodes['Background'].inputs[0].default_value = (0.32, 0.34, 0.38, 1)
    s.world = w
    sun = bpy.data.lights.new('s', 'SUN')
    sun.energy = 3.0
    so = bpy.data.objects.new('s', sun)
    so.rotation_euler = (math.radians(50), math.radians(15), math.radians(30))
    s.collection.objects.link(so)
    bs = [ob.matrix_world @ Vector(c) for c in ob.bound_box]
    lo = Vector([min(p[i] for p in bs) for i in range(3)])
    hi = Vector([max(p[i] for p in bs) for i in range(3)])
    c, size = (lo + hi) / 2, hi - lo
    R = size.length
    for tag, off, ortho in (('side', (1.6, 0, 0), True), ('fp', (0.45, -0.95, 0.35), False)):
        cam = bpy.data.cameras.new('c')
        co = bpy.data.objects.new('c', cam)
        s.collection.objects.link(co)
        cam.clip_end = 1000.0
        cam.clip_start = 0.001
        if ortho:
            cam.type = 'ORTHO'
            cam.ortho_scale = max(size.y, size.z * 1.48) * 1.08
        else:
            cam.lens = 35
        co.location = c + Vector(off) * R
        co.rotation_euler = (c - co.location).to_track_quat('-Z', 'Y').to_euler()
        s.camera = co
        s.render.filepath = os.path.join(PREVIEW, 'r_%s_%s.png' % (name, tag))
        bpy.ops.render.render(write_still=True)


WEAPONS = [('carbine', carbine, proportions), ('smg', smg, chunk), ('shotgun', shotgun, chunk),
           ('sniper', sniper, chunk), ('lmg', lmg, chunk), ('pistol', pistol, chunk)]
rows = []
for name, build, xf in WEAPONS:
    bpy.ops.wm.read_factory_settings(use_empty=True)
    b = Build()
    b.xf = xf
    muzzle, sight, grip = build(b)
    muzzle = xf(muzzle)
    sight = xf((0.0, sight, 0.0))[1]
    gun = b.finish(name)
    h = Build()
    hands(h, **grip)
    hob = h.finish('hands', smooth=True)
    tg = sum(len(p.vertices) - 2 for p in gun.data.polygons)
    th = sum(len(p.vertices) - 2 for p in hob.data.polygons)
    mats = {m.name for m in gun.data.materials} | {m.name for m in hob.data.materials}
    ext = max(max(abs(c) for c in v) for v in b.v + h.v)
    print('GUN %-8s tris gun %d hands %d textures %d muzzle z %.3f sight %.3f ext %.3f' % (
        name, tg, th, len(mats), muzzle[2], sight, ext))
    rows.append('  { "%s", %.4ff, { %.4ff, %.4ff, %.4ff }, %.4ff },' % (name.upper(), ext, *muzzle, sight))
    bpy.ops.object.select_all(action='DESELECT')
    gun.select_set(True)
    hob.select_set(True)
    bpy.context.view_layer.objects.active = gun
    bpy.ops.export_scene.gltf(filepath=os.path.join(ROOT, 'gun_%s.glb' % name), export_format='GLB', use_selection=True,
                              export_yup=True, export_apply=False, export_materials='EXPORT', export_image_format='AUTO')
    if PREVIEW:
        hob.hide_render = True                        # the sheets compare the weapon alone
        preview(gun, name)

with open(os.path.join(ROOT, 'guns.h'), 'w', newline='\n') as f:
    f.write('// Generated by art/make_guns.py: first-person weapon geometry (gun space, metres).\n')
    f.write('// ext: farthest coordinate (the baker maps it to 4096 units); muzzle: barrel tip; sight: sight line y.\n')
    f.write('#pragma once\n')
    f.write('enum { GUN_CARBINE, GUN_SMG, GUN_SHOTGUN, GUN_SNIPER, GUN_LMG, GUN_PISTOL, GUN_COUNT };\n')
    f.write('typedef struct { const char *name; float ext; float muzzle[3]; float sight; } gun_geo_t;\n')
    f.write('static const gun_geo_t gun_geo[GUN_COUNT] = {\n')
    f.write('\n'.join(rows) + '\n};\n')
