# make_yacht.py: the demo 100 sailing yacht, modelled in Blender (own model, deterministic).
# A small cruiser-racer: lofted round-bilge hull (antifouling, boot stripe, painted topsides,
# teak deck), cabin trunk with windows and hatch, cockpit, keel fin, rudder and tiller, mast with
# spreaders and a pennant; the mainsail (roach, camber, twist, batten panels, colour band) on its
# boom, and the jib. Three objects:
#   hull  boat frame (everything fixed to the boat)
#   main  rig frame: origin on the mast axis, boom along -X (the demo swings it about the mast)
#   jib   boat frame, clew sheeted to starboard (the demo mirrors both sails for the other tack)
#
# Runs in Blender 4.x / 5.x, headless:
#   blender -b -P make_yacht.py -- build [preview_prefix]    builds the scene, writes yacht.blend,
#                                                            yacht.glb and ../yacht_mesh.h
#   blender -b yacht.blend -P make_yacht.py -- export        re-exports a hand-edited yacht.blend
#
# Axes: Blender X forward (bow +X), Y port, Z up; metres; waterline at z = 0.
# yacht_mesh.h (read by main.c) is in the demo's frame: x forward, y up, z starboard; quads of 4
# vertices (a triangle repeats its last one), millimetres, smooth normals (faces meeting under
# 50 degrees), colour = palette index (index 0 = the racer's paint). Materials whose name ends
# in "2S" are written with both windings (sails, pennant).
import math
import os
import sys

import bpy
import bmesh
from mathutils import Vector

HERE = os.path.dirname(os.path.abspath(__file__))
MAST_X = 0.5

# material: name, sRGB 0..255. 'Paint' is replaced per racer by the demo.
MATS = [('Paint', (230, 40, 40)), ('Bottom', (36, 52, 104)), ('Boot', (246, 246, 250)),
        ('Deck', (226, 190, 130)), ('Cabin', (250, 248, 240)), ('Glass', (44, 78, 128)),
        ('Wood', (150, 104, 62)), ('Alu', (214, 218, 226)), ('Roof', (224, 228, 236)),
        ('Sail2S', (253, 251, 243)), ('SailB2S', (230, 236, 246)), ('Paint2S', (230, 40, 40))]
MI = {n: i for i, (n, _) in enumerate(MATS)}


def lin(c):
    c /= 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def srgb8(c):
    c = c * 12.92 if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055
    return max(0, min(255, int(round(c * 255))))


class Mesh:
    """Welded quad soup: faces oriented by an outward hint."""

    def __init__(self):
        self.verts, self.index, self.faces = [], {}, []

    def v(self, p):
        k = (round(p[0], 4), round(p[1], 4), round(p[2], 4))
        if k not in self.index:
            self.index[k] = len(self.verts)
            self.verts.append(Vector(k))
        return self.index[k]

    def face(self, pts, out, mat):
        ids = []
        for p in pts:
            i = self.v(p)
            if i not in ids:
                ids.append(i)
        if len(ids) < 3:
            return
        a, b, c = (self.verts[i] for i in ids[:3])
        n = (b - a).cross(self.verts[ids[-1]] - a)
        if n.length < 1e-9:
            n = (b - a).cross(c - a)
        if out is not None and n.dot(Vector(out)) < 0:
            ids.reverse()
        self.faces.append((ids, MI[mat]))

    def box(self, lo, hi, mat, skip=''):
        x0, y0, z0 = lo
        x1, y1, z1 = hi
        if 'x' not in skip:
            self.face([(x0, y0, z0), (x0, y1, z0), (x0, y1, z1), (x0, y0, z1)], (-1, 0, 0), mat)
        if 'X' not in skip:
            self.face([(x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)], (1, 0, 0), mat)
        if 'y' not in skip:
            self.face([(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)], (0, -1, 0), mat)
        if 'Y' not in skip:
            self.face([(x0, y1, z0), (x1, y1, z0), (x1, y1, z1), (x0, y1, z1)], (0, 1, 0), mat)
        if 'z' not in skip:
            self.face([(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0)], (0, 0, -1), mat)
        if 'Z' not in skip:
            self.face([(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)], (0, 0, 1), mat)

    def to_object(self, name, loc=(0, 0, 0)):
        me = bpy.data.meshes.new(name)
        me.from_pydata([tuple(v) for v in self.verts], [], [f for f, _ in self.faces])
        for n, _ in MATS:
            me.materials.append(bpy.data.materials[n])
        for poly, (_, m) in zip(me.polygons, self.faces):
            poly.material_index = m
            poly.use_smooth = True
        me.update()
        ob = bpy.data.objects.new(name, me)
        ob.location = loc
        bpy.context.scene.collection.objects.link(ob)
        return ob


def lerp(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def bil(q, u, v):
    """Point of the quad q (4 corners, u along 0->1, v along 0->3)."""
    return lerp(lerp(q[0], q[1], u), lerp(q[3], q[2], u), v)


def inset(m, q, u0, u1, v0, v1, off, out, mat):
    """A panel floating `off` metres outside the quad q (windows, hatches)."""
    n = Vector(out).normalized() * off
    pts = [bil(q, u0, v0), bil(q, u1, v0), bil(q, u1, v1), bil(q, u0, v1)]
    m.face([tuple(Vector(p) + n) for p in pts], out, mat)


# ---- hull --------------------------------------------------------------------------------------
# stations: x, half beam at the sheer, sheer height, keel height
ST = [(-3.10, 0.70, 0.80, 0.16), (-2.40, 0.90, 0.76, -0.10), (-1.40, 1.04, 0.72, -0.32),
      (-0.30, 1.10, 0.71, -0.42), (0.80, 1.05, 0.73, -0.42), (1.80, 0.88, 0.78, -0.34),
      (2.60, 0.60, 0.86, -0.16), (3.20, 0.30, 0.94, 0.18), (3.60, 0.03, 1.02, 0.64)]
# section from the keel up: (fraction of the half beam, fraction of the depth), zone above it
SEC = [(0.00, 0.00, 'Bottom'), (0.46, 0.10, 'Bottom'), (0.82, 0.34, 'Bottom'), (0.95, 0.52, 'Boot'),
       (0.985, 0.61, 'Paint'), (1.00, 1.00, None)]


def build_hull():
    m = Mesh()
    sec = []
    for x, b, zs, zk in ST:
        sec.append([[(x, s * b * fw, zk + (zs - zk) * fz) for fw, fz, _ in SEC] for s in (1, -1)])
    for i in range(len(ST) - 1):
        for s in (0, 1):
            sy = 1 if s == 0 else -1
            for k in range(len(SEC) - 1):
                a, b = sec[i][s], sec[i + 1][s]
                m.face([a[k], b[k], b[k + 1], a[k + 1]], (0, sy, -0.6 if k < 2 else 0.1), SEC[k][2])
        # deck, crowned along the centre line
        c0 = (ST[i][0], 0, ST[i][2] + 0.05)
        c1 = (ST[i + 1][0], 0, ST[i + 1][2] + 0.05)
        for s in (0, 1):
            m.face([sec[i][s][-1], sec[i + 1][s][-1], c1, c0], (0, 0, 1), 'Deck')
    # transom
    for k in range(len(SEC) - 1):
        m.face([sec[0][0][k], sec[0][1][k], sec[0][1][k + 1], sec[0][0][k + 1]], (-1, 0, 0),
               'Paint' if k >= 2 else 'Bottom')
    m.face([sec[0][0][-1], sec[0][1][-1], (ST[0][0], 0, ST[0][2] + 0.05)], (-1, 0, 0), 'Paint')
    # toe rail: a thin dark strip along the sheer
    for i in range(len(ST) - 2):
        for s in (0, 1):
            a, b = sec[i][s][-1], sec[i + 1][s][-1]
            m.face([a, b, (b[0], b[1] * 0.93, b[2] + 0.07), (a[0], a[1] * 0.93, a[2] + 0.07)],
                   (0, 1 if s == 0 else -1, 0.2), 'Wood')
            m.face([(a[0], a[1] * 0.93, a[2] + 0.07), (b[0], b[1] * 0.93, b[2] + 0.07),
                    (b[0], b[1] * 0.90, b[2] + 0.01), (a[0], a[1] * 0.90, a[2] + 0.01)],
                   (0, -1 if s == 0 else 1, 0.6), 'Wood')
    # cabin trunk: sloped front, tumblehome sides
    zb, zt = 0.74, 1.20
    base = [(-1.40, 0.56), (0.42, 0.50)]            # x, half width on deck (rear, front)
    top = [(-1.34, 0.46), (0.02, 0.40)]
    for sy in (1, -1):
        q = [(base[0][0], sy * base[0][1], zb), (base[1][0], sy * base[1][1], zb),
             (top[1][0], sy * top[1][1], zt), (top[0][0], sy * top[0][1], zt)]
        m.face(q, (0, sy, 0.2), 'Cabin')
        out = (0, sy, 0.22)
        inset(m, q, 0.10, 0.36, 0.34, 0.76, 0.015, out, 'Glass')
        inset(m, q, 0.42, 0.68, 0.34, 0.76, 0.015, out, 'Glass')
        inset(m, q, 0.74, 0.90, 0.38, 0.72, 0.015, out, 'Glass')
    qf = [(base[1][0], -base[1][1], zb), (base[1][0], base[1][1], zb), (top[1][0], top[1][1], zt),
          (top[1][0], -top[1][1], zt)]
    m.face(qf, (1, 0, 0.5), 'Cabin')
    inset(m, qf, 0.12, 0.88, 0.30, 0.82, 0.015, (1, 0, 0.87), 'Glass')
    qr = [(base[0][0], -base[0][1], zb), (base[0][0], base[0][1], zb), (top[0][0], top[0][1], zt),
          (top[0][0], -top[0][1], zt)]
    m.face(qr, (-1, 0, 0), 'Cabin')
    inset(m, qr, 0.36, 0.64, 0.00, 0.90, 0.015, (-1, 0, 0.1), 'Wood')          # companionway
    # roof with a crown and the sliding hatch
    m.face([(top[0][0], top[0][1], zt), (top[1][0], top[1][1], zt), (top[1][0], 0, zt + 0.05),
            (top[0][0], 0, zt + 0.05)], (0, 0, 1), 'Roof')
    m.face([(top[0][0], -top[0][1], zt), (top[1][0], -top[1][1], zt), (top[1][0], 0, zt + 0.05),
            (top[0][0], 0, zt + 0.05)], (0, 0, 1), 'Roof')
    m.box((-1.30, -0.22, zt + 0.03), (-0.70, 0.22, zt + 0.10), 'Wood', skip='z')
    # cockpit: coamings and a teak sole laid on the deck, the tiller over it
    for sy in (1, -1):
        y0, y1 = sorted((sy * 0.50, sy * 0.60))
        m.box((-2.75, y0, 0.74), (-1.40, y1, 0.96), 'Cabin', skip='z')
    m.face([(-2.75, -0.50, 0.80), (-1.40, -0.50, 0.80), (-1.40, 0.50, 0.80), (-2.75, 0.50, 0.80)], (0, 0, 1), 'Wood')
    m.box((-2.95, -0.03, 1.00), (-2.05, 0.03, 1.05), 'Wood')
    m.box((-2.98, -0.035, 0.80), (-2.90, 0.035, 1.05), 'Wood', skip='zZ')     # rudder post
    # keel fin and rudder
    for x0, x1, xb0, xb1, zr, zt_, w in ((-0.55, 0.75, -0.40, 0.35, -1.55, -0.36, 0.07),
                                         (-2.95, -2.55, -2.92, -2.68, -0.95, 0.10, 0.04)):
        for sy in (1, -1):
            m.face([(x0, sy * w, zt_), (x1, sy * w, zt_), (xb1, sy * w * 0.6, zr), (xb0, sy * w * 0.6, zr)],
                   (0, sy, 0), 'Bottom')
        m.face([(x1, -w, zt_), (x1, w, zt_), (xb1, w * 0.6, zr), (xb1, -w * 0.6, zr)], (1, 0, -0.2), 'Bottom')
        m.face([(x0, -w, zt_), (x0, w, zt_), (xb0, w * 0.6, zr), (xb0, -w * 0.6, zr)], (-1, 0, -0.2), 'Bottom')
        m.face([(xb0, -w * 0.6, zr), (xb1, -w * 0.6, zr), (xb1, w * 0.6, zr), (xb0, w * 0.6, zr)], (0, 0, -1), 'Bottom')
    # mast: tapered hexagon in two lengths, spreaders, masthead pennant
    rings = [(0.76, 0.070), (4.00, 0.058), (7.05, 0.040)]
    for (z0, r0), (z1, r1) in zip(rings, rings[1:]):
        for k in range(6):
            a0, a1 = k * math.pi / 3, (k + 1) * math.pi / 3
            am = (a0 + a1) / 2
            m.face([(MAST_X + r0 * math.cos(a0), r0 * math.sin(a0), z0), (MAST_X + r0 * math.cos(a1), r0 * math.sin(a1), z0),
                    (MAST_X + r1 * math.cos(a1), r1 * math.sin(a1), z1), (MAST_X + r1 * math.cos(a0), r1 * math.sin(a0), z1)],
                   (math.cos(am), math.sin(am), 0), 'Alu')
    m.box((MAST_X - 0.04, -0.62, 3.98), (MAST_X + 0.04, 0.62, 4.03), 'Alu', skip='yY')
    m.face([(MAST_X - 0.04, 0, 7.05), (MAST_X - 0.04, 0, 6.80), (MAST_X - 0.62, 0, 6.93)], None, 'Paint2S')
    # pulpit: bow rail as two bent bars
    for sy in (1, -1):
        m.box((3.02, min(sy * 0.02, sy * 0.30), 1.30), (3.06, max(sy * 0.02, sy * 0.30), 1.34), 'Alu', skip='yY')
        y0, y1 = sorted((sy * 0.28, sy * 0.32))
        m.box((3.02, y0, 0.96), (3.06, y1, 1.34), 'Alu', skip='zZ')
    return m


# ---- sails -------------------------------------------------------------------------------------
def main_pt(u, v):
    """Mainsail in the rig frame: u along the chord from the luff, v up the mast; belly to -Y."""
    chord = 3.15 * (1 - v) ** 0.82 + 0.20
    belly = 0.13 * chord * math.sin(math.pi * u ** 0.85) + 0.22 * v * u * chord   # camber + twist
    return (-0.09 - u * chord, -belly, 1.78 + 5.10 * v)


def build_main():
    m = Mesh()
    NU, NV = 4, 6
    band = ['Sail2S', 'Paint2S', 'Sail2S', 'SailB2S', 'Sail2S', 'SailB2S']
    for j in range(NV):
        for i in range(NU):
            u0, u1, v0, v1 = i / NU, (i + 1) / NU, j / NV, (j + 1) / NV
            m.face([main_pt(u0, v0), main_pt(u1, v0), main_pt(u1, v1), main_pt(u0, v1)], (0, -1, 0), band[j])
    m.box((-3.50, -0.05, 1.62), (0.0, 0.05, 1.73), 'Alu')
    return m


def jib_pt(u, v):
    """Jib in the boat frame: tack at the stem, head on the mast, clew sheeted to -Y (starboard)."""
    tk, cl, hd = (3.45, 0, 1.08), (MAST_X - 0.30, -0.78, 1.32), (MAST_X + 0.10, 0, 5.75)
    p = lerp(lerp(tk, cl, u), hd, v)
    return (p[0], p[1] - 0.30 * math.sin(math.pi * u) * (1 - v), p[2])


def build_jib():
    m = Mesh()
    NU, NV = 3, 4
    for j in range(NV):
        for i in range(NU):
            u0, u1, v0, v1 = i / NU, (i + 1) / NU, j / NV, (j + 1) / NV
            m.face([jib_pt(u0, v0), jib_pt(u1, v0), jib_pt(u1, v1), jib_pt(u0, v1)], (0, -1, 0.1),
                   'SailB2S' if j == 0 else 'Sail2S')
    return m


# ---- scene -------------------------------------------------------------------------------------
def build_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    for n, rgb in MATS:
        mat = bpy.data.materials.new(n)
        mat.diffuse_color = (lin(rgb[0]), lin(rgb[1]), lin(rgb[2]), 1.0)
        mat.use_backface_culling = not n.endswith('2S')
    build_hull().to_object('hull')
    build_main().to_object('main', (MAST_X, 0, 0))
    build_jib().to_object('jib')


def export_header(path):
    out = ['// Generated by blender/make_yacht.py from yacht.blend: do not edit.',
           '// Demo frame (x forward, y up, z starboard), millimetres; quads of 4 vertices; normal x 127;',
           '// c = index into yacht_pal (0 = the racer paint). `main` is in the rig frame (mast axis).',
           'typedef struct { s16 p[3]; s8 n[3]; u8 c; } yacht_vtx_t;',
           '#define YACHT_MAST_X %.3ff' % MAST_X]
    pal = [tuple(srgb8(c) for c in bpy.data.materials[n].diffuse_color[:3]) for n, _ in MATS]
    out.append('static const u8 yacht_pal[%d][3] = { %s };' % (len(pal), ', '.join('{ %d, %d, %d }' % p for p in pal)))
    cos_lim = math.cos(math.radians(50))
    for name in ('hull', 'main', 'jib'):
        ob = bpy.data.objects[name]
        me = ob.data
        names = [s.name for s in me.materials]
        faces = []
        for poly in me.polygons:
            ids = list(poly.vertices)
            mname = names[poly.material_index]
            col = MI.get(mname.split('.')[0], MI['Cabin'])
            n = Vector(poly.normal)
            # fan anything above a quad
            parts = [ids] if len(ids) <= 4 else [[ids[0], ids[k], ids[k + 1]] for k in range(1, len(ids) - 1)]
            for part in parts:
                faces.append((part, n, poly.area, col))
                if mname.split('.')[0].endswith('2S'):
                    faces.append((part[::-1], -n, poly.area, col))
        at = {}
        for part, n, area, _ in faces:
            for i in part:
                k = tuple(round(c, 4) for c in me.vertices[i].co)
                at.setdefault(k, []).append((n, area))
        rows = []
        for part, n, area, col in faces:
            q = part + [part[-1]] * (4 - len(part))
            vs = []
            for i in q:
                co = me.vertices[i].co
                k = tuple(round(c, 4) for c in co)
                s = Vector((0, 0, 0))
                for fn, fa in at[k]:
                    if fn.dot(n) > cos_lim:
                        s += fn * fa
                s = s.normalized() if s.length > 1e-9 else n
                # Blender (X, Y, Z) -> demo (x, y, z) = (X, Z, -Y)
                vs.append('{ { %d, %d, %d }, { %d, %d, %d }, %d }' % (
                    round(co.x * 1000), round(co.z * 1000), round(-co.y * 1000),
                    round(s.x * 127), round(s.z * 127), round(-s.y * 127), col))
            rows.append('  { ' + ', '.join(vs) + ' },')
        out.append('#define YACHT_%s_NQ %d' % (name.upper(), len(rows)))
        out.append('static const yacht_vtx_t yacht_%s[YACHT_%s_NQ][4] = {' % (name, name.upper()))
        out += rows
        out.append('};')
        print('[yacht] %s: %d quads' % (name, len(rows)))
    with open(path, 'w', newline='\n') as f:
        f.write('\n'.join(out) + '\n')


def preview(prefix):
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.render.resolution_x, sc.render.resolution_y = 640, 480
    sh = sc.display.shading
    sh.light = 'STUDIO'
    sh.color_type = 'MATERIAL'
    sh.show_object_outline = True
    sh.show_backface_culling = False
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    sc.collection.objects.link(cam)
    sc.camera = cam
    for tag, pos in (('side', (0.5, -15, 3.2)), ('quarter', (-9, -9, 5)), ('bow', (11, 6, 3)), ('top', (0.3, -0.5, 18))):
        cam.location = pos
        d = Vector((0.3, 0, 3.0 if tag != 'top' else 0.5)) - Vector(pos)
        cam.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        sc.render.filepath = '%s_%s.png' % (prefix, tag)
        bpy.ops.render.render(write_still=True)


def main():
    args = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else ['build']
    if args[0] == 'build':
        build_scene()
        bpy.ops.wm.save_as_mainfile(filepath=os.path.join(HERE, 'yacht.blend'), compress=True)
        bpy.ops.export_scene.gltf(filepath=os.path.join(HERE, 'yacht.glb'), export_format='GLB')
    export_header(os.path.join(HERE, '..', 'yacht_mesh.h'))
    if len(args) > 1:
        preview(args[1])


main()
