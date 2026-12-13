# Level of the 3D platformer demo (own design, Blender free). Run:  python make_level.py
# Writes ../level.glb (everything the gameplay baker reads) and ../render.glb (static geometry
# with baked vertex light, for the world baker). Coordinates are the game's: x east, y up, z
# south, metres; glTF y-up comes out the same.
#
# Node names are the contract of tools/k64level.py:
#   plain names: static pieces (collision in level.glb, drawn from render.glb)
#   kin_slide, kin_spin: kinematic bodies (extras move / period / spin / phase), origin at the
#                        centre of the top face
#   trig_gem1..8: collectible boxes (extras id); spawn_start: empty.
# Route: plaza -> 2.8 m block (ledge grab) -> strip under a gate (low roof: the orbit camera has to
# pull in) -> gap crossed on a sliding platform -> strip -> jump onto a spinning plate -> goal.
import json
import math
import os
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SUN = np.array([0.45, 0.8, 0.35])
SUN /= np.linalg.norm(SUN)

GRASS = (0.30, 0.62, 0.26)
STONE = (0.60, 0.60, 0.64)
BRICK = (0.78, 0.40, 0.28)
WOOD = (0.62, 0.45, 0.25)
SAND = (0.86, 0.75, 0.50)
LIFT = (0.95, 0.62, 0.15)
PLATE = (0.25, 0.50, 0.90)
GEM = (0.95, 0.20, 0.60)

# (name, lo, hi, colour, checker)
SOLIDS = [
    ('plaza',   (-8, -1, -8),      (8, 0, 8),         GRASS, 2.0),
    ('wall_w',  (-8, 0, -8),       (-7.5, 5, 8),      STONE, 0),
    ('fence',   (5.975, 0, -6),    (6.025, 2, -3),    WOOD, 0),
    ('block',   (-2, 0, -6.5),     (2, 2.8, -3.5),    BRICK, 0),
    ('strip1',  (-3.5, -1, -13),   (3.5, 0, -8),      SAND, 1.75),
    ('pillar_a', (-3.5, 0, -12.5), (-3.0, 3.4, -9.5), STONE, 0),
    ('pillar_b', (3.0, 0, -12.5),  (3.5, 3.4, -9.5),  STONE, 0),
    ('roof',    (-3.5, 3.0, -12.5), (3.5, 3.4, -9.5), STONE, 0),
    ('strip2',  (-3.5, -1, -28.5), (3.5, 0, -23),     SAND, 1.75),
    ('goal',    (-5, -1, -46),     (5, 0, -37),       GRASS, 2.0),
    ('post_a',  (-4.9, 0, -38),    (-4.3, 3, -37.4),  STONE, 0),
    ('post_b',  (4.3, 0, -38),     (4.9, 3, -37.4),   STONE, 0),
    ('post_c',  (-4.9, 0, -45.6),  (-4.3, 3, -45),    STONE, 0),
    ('post_d',  (4.3, 0, -45.6),   (4.9, 3, -45),     STONE, 0),
]

# kinematic bodies: name, local box, base position, extras, colour
KINS = [
    ('kin_slide', (-1.6, -0.4, -1.6), (1.6, 0, 1.6), (0, 0, -14.4),
     dict(move=[0, 0, -8], period=9.0, spin=0.0, phase=0.0), LIFT),
    ('kin_spin', (-2.2, -0.4, -2.2), (2.2, 0, 2.2), (0, 0, -33.2),
     dict(move=[0, 0, 0], period=1.0, spin=1.2, phase=0.0), PLATE),
]

# gems: id, centre
GEMS = [(1, (0, 0.9, 3)), (2, (2.5, 0.9, -1)), (3, (0, 3.7, -5)), (4, (0, 0.9, -10.8)),
        (5, (0, 1.0, -18.4)), (6, (0, 0.9, -25)), (7, (0, 1.0, -33.2)), (8, (2.5, 0.9, -41.5))]
SPAWN = (0, 0, 6)


class Soup:
    def __init__(self):
        self.v, self.c, self.t = [], [], []

    def poly(self, pts, col, centre):
        pts = [np.array(p, float) for p in pts]
        n = np.cross(pts[1] - pts[0], pts[2] - pts[0])
        mid = sum(pts) / len(pts)
        if np.dot(n, mid - np.array(centre)) < 0:
            pts = pts[::-1]
            n = -n
        n /= np.linalg.norm(n)
        # baked light: sun + sky from above, a little darker towards the ground
        lit = 0.52 + 0.48 * max(0.0, float(np.dot(n, SUN)))
        base = len(self.v)
        for p in pts:
            ao = 0.8 + 0.2 * min(1.0, max(0.0, (p[1] + 1) / 3.0)) if abs(n[1]) < 0.5 else 1.0
            k = lit * ao
            self.v.append(p)
            self.c.append([min(1.0, col[i] * k) ** 2.2 for i in range(3)])
        for i in range(1, len(pts) - 1):
            self.t += [base, base + i, base + i + 1]

    def box(self, lo, hi, col, checker=0.0, fine=False):
        c = [(lo[k] + hi[k]) / 2 for k in range(3)]
        x0, y0, z0 = lo
        x1, y1, z1 = hi
        for q in (((x0, y0, z0), (x0, y1, z0), (x0, y1, z1), (x0, y0, z1)),
                  ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)),
                  ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)),
                  ((x0, y1, z0), (x1, y1, z0), (x1, y1, z1), (x0, y1, z1)),
                  ((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0)),
                  ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))):
            top = all(abs(p[1] - y1) < 1e-9 for p in q) and y1 - y0 > 0
            if fine and checker > 0 and top:
                nx = max(1, round((x1 - x0) / checker))
                nz = max(1, round((z1 - z0) / checker))
                for i in range(nx):
                    for j in range(nz):
                        a0, a1 = x0 + (x1 - x0) * i / nx, x0 + (x1 - x0) * (i + 1) / nx
                        b0, b1 = z0 + (z1 - z0) * j / nz, z0 + (z1 - z0) * (j + 1) / nz
                        k = 1.0 if (i + j) % 2 == 0 else 0.84
                        edge = min(i, j, nx - 1 - i, nz - 1 - j) == 0
                        k *= 0.93 if edge else 1.0
                        self.poly([(a0, y1, b0), (a1, y1, b0), (a1, y1, b1), (a0, y1, b1)],
                                  tuple(ch * k for ch in col), c)
            else:
                self.poly(list(q), col, c)


def pad4(b):
    return b + b'\0' * (-len(b) % 4)


def write_glb(path, nodes):
    """nodes: dicts name, soup (Soup|None), translation, rotation, extras."""
    bin_ = bytearray()
    views, accs, meshes, jnodes = [], [], [], []

    def add(data, target=None):
        while len(bin_) % 4:
            bin_.append(0)
        views.append(dict(buffer=0, byteOffset=len(bin_), byteLength=len(data)))
        if target:
            views[-1]['target'] = target
        bin_.extend(data)
        return len(views) - 1

    for n in nodes:
        jn = dict(name=n['name'])
        if n.get('translation') is not None:
            jn['translation'] = [float(x) for x in n['translation']]
        if n.get('rotation') is not None:
            jn['rotation'] = [float(x) for x in n['rotation']]
        if n.get('extras'):
            jn['extras'] = n['extras']
        s = n.get('soup')
        if s is not None:
            P = np.array(s.v, np.float32)
            C = np.array(s.c, np.float32)
            T = np.array(s.t, np.uint16)
            assert len(P) < 65535
            nrm = np.zeros_like(P)
            for i in range(0, len(T), 3):
                a, b, c = P[T[i]], P[T[i + 1]], P[T[i + 2]]
                f = np.cross(b - a, c - a)
                nrm[T[i]] = nrm[T[i + 1]] = nrm[T[i + 2]] = f / max(np.linalg.norm(f), 1e-12)
            ids = []
            for arr, ct, ty, tg, mm in ((P, 5126, 'VEC3', 34962, True), (nrm, 5126, 'VEC3', 34962, False),
                                        (C, 5126, 'VEC3', 34962, False), (T, 5123, 'SCALAR', 34963, False)):
                a = dict(bufferView=add(arr.tobytes(), tg), componentType=ct, count=len(arr), type=ty)
                if mm:
                    a['min'] = P.min(0).tolist()
                    a['max'] = P.max(0).tolist()
                accs.append(a)
                ids.append(len(accs) - 1)
            meshes.append(dict(name=n['name'], primitives=[dict(
                attributes=dict(POSITION=ids[0], NORMAL=ids[1], COLOR_0=ids[2]), indices=ids[3], material=0, mode=4)]))
            jn['mesh'] = len(meshes) - 1
        jnodes.append(jn)
    j = dict(asset=dict(version='2.0', generator='k64 demo 95 make_level.py'), scene=0,
             scenes=[dict(nodes=list(range(len(jnodes))))], nodes=jnodes, meshes=meshes,
             materials=[dict(name='paint', pbrMetallicRoughness=dict(baseColorFactor=[1, 1, 1, 1], metallicFactor=0.0,
                                                                     roughnessFactor=1.0))],
             accessors=accs, bufferViews=views, buffers=[dict(byteLength=len(bin_))])
    js = json.dumps(j).encode()
    js += b' ' * (-len(js) % 4)
    bb = bytes(bin_) + b'\0' * (-len(bin_) % 4)
    total = 12 + 8 + len(js) + 8 + len(bb)
    with open(path, 'wb') as f:
        f.write(struct.pack('<4sII', b'glTF', 2, total))
        f.write(struct.pack('<II', len(js), 0x4E4F534A) + js)
        f.write(struct.pack('<II', len(bb), 0x004E4942) + bb)


def main():
    static_l, static_r = [], []
    for name, lo, hi, col, chk in SOLIDS:
        sl, sr = Soup(), Soup()
        sl.box(lo, hi, col)
        sr.box(lo, hi, col, chk, fine=True)
        static_l.append(dict(name=name, soup=sl))
        static_r.append(dict(name=name, soup=sr))
    kins = []
    for name, lo, hi, pos, ex, col in KINS:
        s = Soup()
        s.box(lo, hi, col)
        kins.append(dict(name=name, soup=s, translation=pos, extras=ex))
    trigs = []
    for gid, c in GEMS:
        s = Soup()
        s.box((c[0] - 0.35, c[1] - 0.35, c[2] - 0.35), (c[0] + 0.35, c[1] + 0.35, c[2] + 0.35), GEM)
        trigs.append(dict(name='trig_gem%d' % gid, soup=s, extras=dict(id=gid)))
    spawn = dict(name='spawn_start', translation=SPAWN, rotation=(0, 0, 0, 1))
    write_glb(os.path.join(ROOT, 'level.glb'), static_l + kins + trigs + [spawn])
    write_glb(os.path.join(ROOT, 'render.glb'), static_r)
    print('make_level: level.glb (%d solids, %d bodies, %d triggers), render.glb' % (len(static_l), len(kins), len(trigs)))


if __name__ == '__main__':
    main()
