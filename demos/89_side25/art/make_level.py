# Level of the 2.5D side-scroller demo (own design). Run headless:
#   blender -b --python make_level.py
# Writes ../level.glb (all) and ../render.glb (static geometry, for the world baker). Coordinates in this file are the game's: x east, y up, z south, metres.
# Only the Blender mesh swaps them (x, -z, y), so the glTF export comes back to the same axes.
#
# Node names are the contract of tools/k64level.py:
#   static pieces (ground, blocks, walls): plain names, drawn by the world baker and collision.
#   kin_lift, kin_disc: kinematic bodies, origin at their centre (extras move / period / spin).
#   path_main: loose edges, the 2.5D track (extras round).
#   trig_goal, trig_disc: trigger boxes (extras id). trig_disc is parented to kin_disc.
#   spawn_start: empty.
# Track: along +x from x = 0 to 20, 90 degree bend (radius 6) towards -z, then 20 m along -z.
import math
import os
import sys
import traceback

import bpy

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

HALF_W = 3.0            # half width of the ground
STRAIGHT = 20.0         # first straight
RADIUS = 6.0            # bend radius
SEG_ARC = 6             # arc segments
TAIL = 20.0             # last straight
GAP = (10.0, 12.0)      # hole in the ground along the first straight

COLORS = {
    'grass': (0.25, 0.55, 0.20),
    'stone': (0.55, 0.55, 0.58),
    'crate': (0.60, 0.40, 0.20),
    'brick': (0.70, 0.30, 0.25),
    'lift': (0.90, 0.60, 0.10),
    'disc': (0.20, 0.45, 0.85),
    'trig': (0.85, 0.15, 0.55),
}
MATS = {}


def mat(name):
    if name not in MATS:
        m = bpy.data.materials.new(name)
        m.use_nodes = True
        b = m.node_tree.nodes['Principled BSDF']
        c = COLORS[name]
        b.inputs['Base Color'].default_value = (c[0], c[1], c[2], 1.0)
        b.inputs['Roughness'].default_value = 0.9
        m.diffuse_color = (c[0], c[1], c[2], 1.0)
        MATS[name] = m
    return MATS[name]


def bl(p):
    """game (x, y, z) -> Blender (x, -z, y)"""
    return (p[0], -p[2], p[1])


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


class Soup:
    """Polygons in game coordinates; each one wound so its normal points away from `centre`
    (convex solids) or along `up` (flat ones)."""

    def __init__(self):
        self.v, self.f = [], []

    def poly(self, pts, centre=None, up=False):
        n = (0, 0, 0)
        for i in range(1, len(pts) - 1):
            c = cross(sub(pts[i], pts[0]), sub(pts[i + 1], pts[0]))
            n = (n[0] + c[0], n[1] + c[1], n[2] + c[2])
        if up:
            flip = n[1] < 0
        else:
            mid = tuple(sum(p[k] for p in pts) / len(pts) for k in range(3))
            flip = dot(n, sub(mid, centre)) < 0
        if flip:
            pts = pts[::-1]
        base = len(self.v)
        self.v += pts
        self.f.append(tuple(range(base, base + len(pts))))

    def box(self, lo, hi):
        c = tuple((lo[k] + hi[k]) / 2 for k in range(3))
        x0, y0, z0 = lo
        x1, y1, z1 = hi
        for q in (((x0, y0, z0), (x0, y1, z0), (x0, y1, z1), (x0, y0, z1)),
                  ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)),
                  ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)),
                  ((x0, y1, z0), (x1, y1, z0), (x1, y1, z1), (x0, y1, z1)),
                  ((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0)),
                  ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))):
            self.poly(list(q), centre=c)


def make_object(name, soup, material, loc=(0, 0, 0), parent=None):
    """Mesh object; soup is in the object's own space, loc is its game position (parent space)."""
    me = bpy.data.meshes.new(name)
    me.from_pydata([bl(p) for p in soup.v], [], soup.f)
    me.materials.append(mat(material))
    me.update()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    ob.location = bl(loc)
    if parent is not None:
        ob.parent = parent
    return ob


def ground_pieces():
    """Strips of the ground: (centre line points, heading unit vectors) per piece, gap left out."""
    pieces = []
    pieces.append([((0.0, 0.0), (1.0, 0.0)), ((GAP[0], 0.0), (1.0, 0.0))])
    pts = [((GAP[1], 0.0), (1.0, 0.0)), ((STRAIGHT, 0.0), (1.0, 0.0))]
    for i in range(1, SEG_ARC + 1):
        t = math.radians(90.0 * i / SEG_ARC)
        p = (STRAIGHT + RADIUS * math.sin(t), -RADIUS + RADIUS * math.cos(t))
        pts.append((p, (math.cos(t), -math.sin(t))))
    ex = STRAIGHT + RADIUS
    z = -RADIUS - 10.0
    pts.append(((ex, z), (0.0, -1.0)))
    pts.append(((ex, -RADIUS - TAIL), (0.0, -1.0)))
    pieces.append(pts)
    return pieces


def build_ground():
    s = Soup()
    for pts in ground_pieces():
        sides = []
        for (x, z), (hx, hz) in pts:
            nx, nz = -hz, hx                       # left of the heading in the x/z plane
            sides.append(((x + nx * HALF_W, 0.0, z + nz * HALF_W), (x - nx * HALF_W, 0.0, z - nz * HALF_W)))
        for a, b in zip(sides[:-1], sides[1:]):
            s.poly([a[0], b[0], b[1], a[1]], up=True)
    make_object('ground', s, 'grass')


def build_blocks():
    # name, lo, hi
    pieces = [
        ('block_1', (4.0, 0.0, -1.5), (6.0, 1.0, 1.5), 'crate'),
        ('block_2', (16.0, 0.0, -1.5), (18.0, 1.5, 1.5), 'crate'),
        ('block_3', (23.5, 0.0, -17.0), (28.5, 2.0, -15.0), 'crate'),
        ('wall_ledge', (13.5, 0.0, -3.0), (14.5, 1.8, 3.0), 'stone'),
        ('wall_end', (23.0, 0.0, -27.0), (29.0, 3.0, -26.0), 'brick'),
    ]
    for name, lo, hi, m in pieces:
        s = Soup()
        s.box(lo, hi)
        make_object(name, s, m)


def build_lift():
    s = Soup()
    s.box((-1.0, -0.15, -1.0), (1.0, 0.15, 1.0))
    ob = make_object('kin_lift', s, 'lift', loc=(8.0, 1.0, 0.0))
    ob['move'] = [0.0, 3.0, 0.0]
    ob['period'] = 4.0
    return ob


def build_disc():
    s = Soup()
    r, h = 1.5, 0.15
    top = [(r * math.cos(2 * math.pi * i / 8), h, -r * math.sin(2 * math.pi * i / 8)) for i in range(8)]
    bot = [(p[0], -h, p[2]) for p in top]
    s.poly(top, up=True)
    s.poly(bot[::-1], centre=(0, 0, 0))
    for i in range(8):
        j = (i + 1) % 8
        s.poly([bot[i], bot[j], top[j], top[i]], centre=(0, 0, 0))
    ob = make_object('kin_disc', s, 'disc', loc=(26.0, 2.5, -10.0))
    ob['spin'] = 0.8
    return ob


def build_trigs(disc):
    s = Soup()
    s.box((-1.0, -1.5, -1.0), (1.0, 1.5, 1.0))
    g = make_object('trig_goal', s, 'trig', loc=(26.0, 1.5, -24.0))
    g['id'] = 1
    s = Soup()
    s.box((-0.25, -0.25, -0.25), (0.25, 0.25, 0.25))
    t = make_object('trig_disc', s, 'trig', loc=(0.0, 0.4, 0.0), parent=disc)
    t['id'] = 2


def build_path():
    pts = [(float(x), 0.0, 0.0) for x in range(0, int(STRAIGHT) + 1, 5)]
    for i in range(1, SEG_ARC + 1):
        t = math.radians(90.0 * i / SEG_ARC)
        pts.append((STRAIGHT + RADIUS * math.sin(t), 0.0, -RADIUS + RADIUS * math.cos(t)))
    ex = STRAIGHT + RADIUS
    for k in range(1, int(TAIL / 5) + 1):
        pts.append((ex, 0.0, -RADIUS - 5.0 * k))
    me = bpy.data.meshes.new('path_main')
    me.from_pydata([bl(p) for p in pts], [(i, i + 1) for i in range(len(pts) - 1)], [])
    me.update()
    ob = bpy.data.objects.new('path_main', me)
    bpy.context.scene.collection.objects.link(ob)
    ob['round'] = 1.5
    return pts


def build_spawn():
    ob = bpy.data.objects.new('spawn_start', None)
    ob.empty_display_type = 'ARROWS'
    bpy.context.scene.collection.objects.link(ob)
    ob.location = bl((1.0, 0.1, 0.0))


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    build_ground()
    build_blocks()
    build_lift()
    disc = build_disc()
    build_trigs(disc)
    build_path()
    build_spawn()
    tris = sum(len(p.vertices) - 2 for o in bpy.data.objects if o.type == 'MESH' for p in o.data.polygons)
    opts = dict(export_format='GLB', export_yup=True, export_extras=True, use_mesh_edges=True,
                export_apply=True, export_materials='EXPORT', export_cameras=False, export_lights=False)
    path = os.path.join(ROOT, 'level.glb')            # everything: gameplay baker (k64level.py)
    bpy.ops.export_scene.gltf(filepath=path, **opts)
    # static geometry only: the world baker draws every triangle mesh it finds, so the moving
    # bodies (kin_*), triggers, paths and spawns stay out; the demo draws the bodies at run time
    bpy.ops.object.select_all(action='DESELECT')
    for o in bpy.data.objects:
        if o.type == 'MESH' and not o.name.startswith(('kin_', 'trig_', 'path_', 'spawn_')):
            o.select_set(True)
    bpy.ops.export_scene.gltf(filepath=os.path.join(ROOT, 'render.glb'), use_selection=True, **opts)
    print('SIDE25 LEVEL tris %d -> %s' % (tris, path))


try:
    main()
except BaseException:
    traceback.print_exc()
    print('SIDE25 LEVEL FAILED')
    sys.exit(1)
sys.exit(0)
