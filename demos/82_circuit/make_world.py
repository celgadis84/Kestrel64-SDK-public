# Demo 82: original procedural circuit (three-lobed closed road around a central massif, hills,
# wall blocks) written as a glb with big textures for `k64bake.py world`, plus the UI sprites.
#   make_world.py <out_dir>
# Everything comes from this script: no external assets. The path formula is shared with main.c.
import io
import json
import os
import struct
import sys

import numpy as np
from PIL import Image

R, LOBE = 200.0, 0.25      # r(th) = R (1 + LOBE cos 3 th)
HALF = 7.0                 # road half width
GROUND = 300.0             # the ground covers +-GROUND
STEP = 10.0
SUN = np.array((0.5, 0.75, 0.4)) / np.linalg.norm((0.5, 0.75, 0.4))
rng = np.random.default_rng(82)


def path(th):
    r = R * (1 + LOBE * np.cos(3 * th))
    return np.stack([r * np.cos(th), r * np.sin(th)], -1)


PATH = path(np.linspace(0, 2 * np.pi, 720, endpoint=False))


def dist_path(x, z):
    p = np.stack([x, z], -1).reshape(-1, 2)
    d = np.full(len(p), 1e9)
    for i in range(0, len(p), 4096):
        c = p[i:i + 4096][:, None, :] - PATH[None, :, :]
        d[i:i + 4096] = np.sqrt((c ** 2).sum(-1).min(1))
    return d.reshape(np.shape(x))


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def height(x, z):
    d = dist_path(x, z)
    r = np.hypot(x, z)
    rolling = 7 * np.sin(x * 0.031 + 1.3) * np.cos(z * 0.027) + 4 * np.sin(x * 0.083 + z * 0.061) + 2 * np.cos(z * 0.17 - x * 0.05)
    massif = 75 * smooth((130 - r) / 90)
    return -0.5 + smooth((d - 20) / 55) * (np.abs(rolling) * 1.6 + massif)


def noise(w, h, cells, octaves=4):
    out = np.zeros((h, w))
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        n = cells << o
        g = (rng.random((n, n)) * 255).astype(np.uint8)
        g = np.concatenate([g, g[:1]], 0)
        g = np.concatenate([g, g[:, :1]], 1)        # wraps, for the textures that repeat
        im = Image.fromarray(g).resize((w * (n + 1) // n, h * (n + 1) // n), Image.BICUBIC)
        out += np.asarray(im, np.float64)[:h, :w] / 255 * amp
        tot += amp
        amp *= 0.55
    return out / tot


def png(arr):
    b = io.BytesIO()
    Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8)).save(b, 'PNG')
    return b.getvalue()


def tex_ground():
    n = noise(512, 512, 6)
    fine = noise(512, 512, 40, 2)
    img = np.empty((512, 512, 3))
    grass = np.array((58, 104, 44), np.float64)
    earth = np.array((122, 96, 64), np.float64)
    rock = np.array((118, 112, 104), np.float64)
    # the road's margin, painted on a low resolution distance map
    c = (np.arange(128) + 0.5) / 128 * 2 * GROUND - GROUND
    x, z = np.meshgrid(c, c)
    d = np.asarray(Image.fromarray((np.clip(dist_path(x, z) / 80, 0, 1) * 255).astype(np.uint8)).resize((512, 512), Image.BICUBIC), np.float64) / 255 * 80
    r = np.asarray(Image.fromarray((np.clip(np.hypot(x, z) / 300, 0, 1) * 255).astype(np.uint8)).resize((512, 512), Image.BICUBIC), np.float64) / 255 * 300
    k_earth = smooth((26 - d + 12 * (n - 0.5)) / 10)[..., None]
    k_rock = smooth((125 - r + 50 * (n - 0.5)) / 40)[..., None]
    img = grass * (0.65 + 0.7 * n[..., None]) * (0.85 + 0.3 * fine[..., None])
    img = img * (1 - k_rock) + rock * (0.6 + 0.8 * n[..., None]) * k_rock
    img = img * (1 - k_earth) + earth * (0.75 + 0.5 * fine[..., None]) * k_earth
    return png(img)


def tex_road():
    w, h = 128, 256
    n = noise(w, h, 8, 3)
    img = np.repeat((62 + 34 * n)[..., None], 3, 2) * np.array((1.0, 1.0, 1.04))
    img[:, :5] = img[:, -5:] = (205, 205, 200)                     # edge lines
    img[:h // 2, w // 2 - 2:w // 2 + 2] = (222, 200, 90)           # centre dash
    return png(img)


def tex_wall():
    w, h = 64, 32
    n = noise(w, h, 4, 3)
    img = np.empty((h, w, 3))
    img[:] = (150, 92, 70)
    img = img * (0.75 + 0.5 * n[..., None])
    for y in range(0, h, 8):
        img[y] = (88, 80, 72)
        sh = 0 if (y // 8) % 2 else 8
        for x in range(sh, w, 16):
            img[y:y + 8, x] = (88, 80, 72)
    return png(img)


class Writer:
    def __init__(self):
        self.bin = bytearray()
        self.j = {'asset': {'version': '2.0', 'generator': 'kestrel64-sdk make_world.py'}, 'scene': 0,
                  'scenes': [{'nodes': []}], 'nodes': [], 'meshes': [], 'materials': [], 'accessors': [],
                  'bufferViews': [], 'buffers': [], 'textures': [], 'images': [], 'samplers': [{}]}

    def view(self, data):
        self.bin += bytes((-len(self.bin)) & 3)
        self.j['bufferViews'].append({'buffer': 0, 'byteOffset': len(self.bin), 'byteLength': len(data)})
        self.bin += data
        return len(self.j['bufferViews']) - 1

    def acc(self, arr, typ, ctype=5126):
        arr = np.asarray(arr)
        a = {'bufferView': self.view(arr.astype('<f4' if ctype == 5126 else '<u4').tobytes()),
             'componentType': ctype, 'count': len(arr), 'type': typ}
        if typ == 'VEC3':
            a['min'] = arr.min(0).tolist()
            a['max'] = arr.max(0).tolist()
        self.j['accessors'].append(a)
        return len(self.j['accessors']) - 1

    def material(self, name, data=None):
        pbr = {'metallicFactor': 0.0}
        if data is not None:
            self.j['images'].append({'bufferView': self.view(data), 'mimeType': 'image/png'})
            self.j['textures'].append({'source': len(self.j['images']) - 1, 'sampler': 0})
            pbr['baseColorTexture'] = {'index': len(self.j['textures']) - 1}
        self.j['materials'].append({'name': name, 'pbrMetallicRoughness': pbr})
        return len(self.j['materials']) - 1

    def mesh(self, mat, P, N, T, C, I):
        attr = {'POSITION': self.acc(P, 'VEC3'), 'NORMAL': self.acc(N, 'VEC3'), 'COLOR_0': self.acc(C, 'VEC3')}
        if T is not None:
            attr['TEXCOORD_0'] = self.acc(T, 'VEC2')
        prim = {'attributes': attr, 'indices': self.acc(np.asarray(I).reshape(-1), 'SCALAR', 5125), 'material': mat}
        self.j['meshes'].append({'primitives': [prim]})
        self.j['nodes'].append({'mesh': len(self.j['meshes']) - 1})
        self.j['scenes'][0]['nodes'].append(len(self.j['nodes']) - 1)

    def save(self, path_):
        self.j['buffers'].append({'byteLength': len(self.bin)})
        js = json.dumps(self.j, separators=(',', ':')).encode()
        js += b' ' * ((-len(js)) & 3)
        self.bin += bytes((-len(self.bin)) & 3)
        with open(path_, 'wb') as f:
            f.write(struct.pack('<III', 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(self.bin)))
            f.write(struct.pack('<I', len(js)) + b'JSON' + js)
            f.write(struct.pack('<I', len(self.bin)) + b'BIN\0' + bytes(self.bin))


def light(N, ao=1.0):
    return np.clip(((0.42 + 0.68 * np.maximum((N * SUN).sum(-1), 0)) * ao), 0, 1) ** 2.2


class Quads:
    """Quads whose winding is fixed to face the normal given."""
    def __init__(self):
        self.P, self.N, self.T, self.C, self.I = [], [], [], [], []

    def add(self, p, n, t, col):
        p = np.asarray(p, np.float64)
        n = np.asarray(n, np.float64) / np.linalg.norm(n)
        k = sum(len(x) for x in self.P)
        order = [0, 1, 2, 0, 2, 3]
        if np.dot(np.cross(p[1] - p[0], p[2] - p[0]), n) < 0:
            order = [0, 2, 1, 0, 3, 2]
        self.P.append(p)
        self.N.append(np.tile(n, (4, 1)))
        self.T.append(np.asarray(t, np.float64))
        self.C.append(np.asarray(col, np.float64) if np.ndim(col) == 2 else np.tile(col, (4, 1)))
        self.I.append(np.array(order) + k)

    def write(self, w, mat, tex=True):
        w.mesh(mat, np.concatenate(self.P), np.concatenate(self.N), np.concatenate(self.T) if tex else None,
               np.concatenate(self.C), np.concatenate(self.I))


def ground(w, mat):
    c = np.arange(-GROUND, GROUND + STEP / 2, STEP)
    n = len(c)
    x, z = np.meshgrid(c, c)
    y = height(x, z)
    e = 1.0
    dx = (height(x + e, z) - height(x - e, z)) / (2 * e)
    dz = (height(x, z + e) - height(x, z - e)) / (2 * e)
    N = np.stack([-dx, np.ones_like(x), -dz], -1)
    N /= np.linalg.norm(N, axis=-1, keepdims=True)
    P = np.stack([x, y, z], -1).reshape(-1, 3)
    T = np.stack([(x + GROUND) / (2 * GROUND), (z + GROUND) / (2 * GROUND)], -1).reshape(-1, 2)
    C = np.repeat(light(N.reshape(-1, 3))[..., None], 3, 1)
    I = []
    for j in range(n - 1):
        for i in range(n - 1):
            a, b, d, e_ = j * n + i, (j + 1) * n + i, (j + 1) * n + i + 1, j * n + i + 1
            I += [a, b, d, a, d, e_]                 # counter-clockwise seen from above
    w.mesh(mat, P, N.reshape(-1, 3), T, C, I)


def road(w, mat_road, mat_kerb):
    n = 360
    th = np.linspace(0, 2 * np.pi, n + 1)
    p = path(th)
    t = np.gradient(p, axis=0)
    t[0] = t[-1] = (t[0] + t[-1]) * 0.5
    t /= np.linalg.norm(t, axis=1, keepdims=True)
    side = np.stack([-t[:, 1], t[:, 0]], -1)
    s = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))])
    v = s / s[-1] * round(s[-1] / 40)
    a, b = p + side * HALF, p - side * HALF
    P = np.empty((2 * (n + 1), 3))
    P[0::2] = np.c_[a[:, 0], np.zeros(n + 1), a[:, 1]]
    P[1::2] = np.c_[b[:, 0], np.zeros(n + 1), b[:, 1]]
    N = np.tile((0.0, 1.0, 0.0), (len(P), 1))
    T = np.empty((len(P), 2))
    T[0::2] = np.c_[np.zeros(n + 1), v]
    T[1::2] = np.c_[np.ones(n + 1), v]
    C = np.repeat(light(N)[..., None], 3, 1)
    I = []
    q0 = P[0] + 0
    flip = np.dot(np.cross(P[2] - q0, P[1] - q0), (0, 1, 0)) < 0
    for i in range(n):
        q = [2 * i, 2 * i + 2, 2 * i + 3, 2 * i + 1]
        if flip:
            q = q[::-1]
        I += [q[0], q[1], q[2], q[0], q[2], q[3]]
    w.mesh(mat_road, P, N, T, C, I)
    # kerbs: sloped strips from the road's edge down to the ground, red and white
    Kb = Quads()
    for i in range(n):
        red = np.array((0.75, 0.08, 0.06)) if i // 2 % 2 else np.array((0.9, 0.9, 0.9))
        for e0, e1, off in ((a[i], a[i + 1], side[i]), (b[i], b[i + 1], -side[i])):
            o0, o1 = e0 + off * 1.5, e1 + off * 1.5
            Kb.add([(e0[0], 0, e0[1]), (e1[0], 0, e1[1]), (o1[0], -0.5, o1[1]), (o0[0], -0.5, o0[1])],
                   (0, 1, 0), np.zeros((4, 2)), red * 0.8)
    Kb.write(w, mat_kerb, tex=False)


def walls(w, mat):
    q = Quads()
    n = 96
    for i in range(n):
        if i % 4 == 3:
            continue                                 # gaps
        th0, th1 = 2 * np.pi * i / n, 2 * np.pi * (i + 0.8) / n
        for offset, hgt in ((-18.0, 9.0 + 4 * (i % 3)), (20.0, 7.0)):
            if offset > 0 and i % 2:
                continue
            p0, p1 = path(np.array(th0)), path(np.array(th1))
            d0, d1 = p0 / np.linalg.norm(p0), p1 / np.linalg.norm(p1)
            a, b = p0 + d0 * offset, p1 + d1 * offset
            along = (b - a) / np.linalg.norm(b - a)
            out = np.array((along[1], -along[0]))
            c, d = a + out * 2.5, b + out * 2.5
            L = float(np.linalg.norm(b - a)) / 8
            y0, y1 = -1.0, hgt
            V = hgt / 4
            faces = [((a, b, b, a), -out), ((c, d, d, c), out), ((a, c, c, a), -along), ((b, d, d, b), along)]
            for (e0, e1, e2, e3), nrm in faces:
                n3 = np.array((nrm[0], 0.0, nrm[1]))
                shade = np.array([0.55, 0.55, 1.0, 1.0])[:, None] * light(n3)
                q.add([(e0[0], y0, e0[1]), (e1[0], y0, e1[1]), (e2[0], y1, e2[1]), (e3[0], y1, e3[1])], n3,
                      [(0, V), (L, V), (L, 0), (0, 0)], np.repeat(shade, 3, 1))
            top = np.array((0.0, 1.0, 0.0))
            q.add([(a[0], y1, a[1]), (b[0], y1, b[1]), (d[0], y1, d[1]), (c[0], y1, c[1])], top,
                  [(0, 0), (L, 0), (L, 0.25), (0, 0.25)], np.tile(light(top), (4, 3)))
    q.write(w, mat)


def ui(out):
    # panel: 16x16 frame with soft corners
    p = np.zeros((16, 16, 4), np.uint8)
    for y in range(16):
        for x in range(16):
            cx, cy = min(x, 15 - x), min(y, 15 - y)
            if cx + cy < 3:
                continue
            edge = cx < 2 or cy < 2
            p[y, x] = (150, 170, 220, 240) if edge else (20, 28, 56, 210)
    Image.fromarray(p, 'RGBA').save(os.path.join(out, 'panel.png'))
    # needle: 32x4, pivot on the left
    n = np.zeros((4, 32, 4), np.uint8)
    for x in range(32):
        h = 2 - x // 16
        n[2 - h:2 + h, x] = (250, 70, 40, 255)
    Image.fromarray(n, 'RGBA').save(os.path.join(out, 'needle.png'))


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    w = Writer()
    g = w.material('Ground', tex_ground())
    r = w.material('Road', tex_road())
    wl = w.material('Wall', tex_wall())
    k = w.material('Kerb')
    ground(w, g)
    road(w, r, k)
    walls(w, wl)
    w.save(os.path.join(out, 'circuit.glb'))
    ui(out)


main()
