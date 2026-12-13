# Generates the demo 100 speedboats (deterministic, committed): boat_<colour>.glb, one per racer.
# Own procedural model: a lofted V hull (deep-V bottom, flared topsides, raked bow), a painted
# foredeck, a teak aft deck, a cockpit with two bucket seats, a console with a wraparound
# windscreen, chrome grab rails and an outboard motor at the transom.
# Textures (generated here, embedded as PNG):
#   hull  128x32 CI4: left half = port side, right half = starboard (each mirrored so the racing
#         number reads the right way on both): rub rail, white topsides, racing stripe with a
#         flash, the number in a white roundel, boot stripe, antifouling bottom
#   teak   32x32 CI8, repeats: planks with caulking lines and grain
# Everything else is flat (vertex colours). The boat lies along +x (bow), y up, waterline at
# y = 0, metres; bounds x -3.1..3.1 (the demo derives its scale from them: BOAT_LEN).
# Regenerate with `python make_boat.py` (numpy + Pillow).
import io
import json
import math
import os
import struct

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
RACERS = [('red', (230, 40, 40), 1), ('blue', (40, 110, 230), 2), ('yellow', (250, 190, 30), 3)]

# hull stations: x, deck half width, deck height, chine half width, chine height, keel height
ST = [(-2.60, 0.95, 0.45, 0.82, 0.02, -0.33),
      (-1.80, 0.99, 0.46, 0.85, 0.00, -0.38),
      (-0.80, 1.00, 0.48, 0.85, -0.01, -0.40),
      (0.20, 0.98, 0.51, 0.82, 0.00, -0.39),
      (1.10, 0.90, 0.55, 0.72, 0.04, -0.34),
      (1.90, 0.74, 0.60, 0.55, 0.12, -0.24),
      (2.50, 0.50, 0.65, 0.33, 0.24, -0.08),
      (2.90, 0.24, 0.69, 0.13, 0.38, 0.12),
      (3.10, 0.03, 0.72, 0.01, 0.55, 0.40)]
X0, X1 = -3.1, 3.1                       # bounds along x (outboard .. bow tip)


# ---- textures ------------------------------------------------------------------------------
DIGITS = {1: ['010', '110', '010', '010', '111'], 2: ['111', '001', '111', '100', '111'],
          3: ['111', '001', '111', '001', '111']}


def hull_tex(rgb, num):
    """One side 64x32 (u: stern -> bow, v: deck edge -> keel), the other its mirror."""
    W, H = 64, 32
    dark = tuple(int(c * 0.55) for c in rgb)
    a = np.zeros((H, W, 3), np.uint8)
    for y in range(H):
        for x in range(W):
            if y < 2:
                c = (40, 42, 48)                                   # rub rail
            elif y < 21:
                c = (242, 242, 246)                                # white topsides
            elif y < 23:
                c = (30, 30, 36)                                   # boot stripe (waterline)
            else:
                c = (150, 40, 36)                                  # antifouling
            # racing stripe: a band rising towards the bow plus a flash near the stern
            t = x / (W - 1)
            top = 13 - 7 * t
            if top <= y < top + 5 and y < 21:
                c = rgb
            if top + 5 <= y < top + 6 and y < 21:
                c = dark
            if 6 <= x < 22 and abs((y - 10) - (x - 6) * 0.45) < 1.6 and y < 21:
                c = dark
            a[y, x] = c
    # number roundel near the bow, on the stripe
    cx, cy, r = 44, 9, 6.2
    for y in range(H):
        for x in range(W):
            d = math.hypot(x + 0.5 - cx, y + 0.5 - cy)
            if d < r:
                a[y, x] = (250, 250, 250)
            elif d < r + 1:
                a[y, x] = (30, 30, 36)
    g = DIGITS[num]
    for gy in range(5):
        for gx in range(3):
            if g[gy][gx] == '1':
                a[cy - 5 + gy * 2:cy - 5 + gy * 2 + 2, cx - 3 + gx * 2:cx - 3 + gx * 2 + 2] = (20, 20, 24)
    # the starboard half: bow on the left there, so the side image is mirrored
    full = np.concatenate([a, a[:, ::-1]], axis=1)
    return Image.fromarray(full, 'RGB')


def teak_tex():
    rs = np.random.RandomState(7)
    a = np.zeros((32, 32, 3), np.float64)
    for y in range(32):
        plank = y // 4
        base = np.array([176, 124, 74]) * (0.9 + 0.2 * ((plank * 37) % 5) / 4)
        for x in range(32):
            grain = 0.9 + 0.1 * math.sin((x + plank * 11) * 0.7 + 2 * math.sin(y * 1.3 + plank))
            c = base * grain * (0.96 + 0.08 * rs.rand())
            if y % 4 == 3:
                c = np.array([40, 30, 24])                     # caulking
            if x == (plank * 13) % 32:
                c = c * 0.6                                    # plank butt joint
            a[y, x] = c
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8), 'RGB')


def png(im):
    b = io.BytesIO()
    im.save(b, 'PNG', optimize=False)
    return b.getvalue()


# ---- geometry ------------------------------------------------------------------------------
class Mesh:
    def __init__(self):
        self.p, self.uv, self.idx = [], [], []

    def quad(self, a, b, c, d, uv=None, inside=None):
        """Two triangles; turned to face away from `inside` (a point) when given."""
        uv = uv or [(0, 0)] * 4
        if inside is not None:
            n = np.cross(np.subtract(b, a), np.subtract(d, a)) + np.cross(np.subtract(d, c), np.subtract(b, c))
            cen = np.mean([a, b, c, d], axis=0)
            if np.dot(n, cen - np.array(inside)) < 0:
                a, b, c, d = a, d, c, b
                uv = [uv[0], uv[3], uv[2], uv[1]]
        o = len(self.p)
        self.p += [a, b, c, d]
        self.uv += list(uv)
        self.idx += [o, o + 1, o + 2, o, o + 2, o + 3]

    def grid(self, rows, uvs, inside):
        """rows[i][j]: a surface patch with shared vertices (smooth normals inside it)."""
        o = len(self.p)
        nr, nc = len(rows), len(rows[0])
        for i in range(nr):
            for j in range(nc):
                self.p.append(rows[i][j])
                self.uv.append(uvs[i][j])
        for i in range(nr - 1):
            for j in range(nc - 1):
                q = [o + i * nc + j, o + (i + 1) * nc + j, o + (i + 1) * nc + j + 1, o + i * nc + j + 1]
                P = [np.array(self.p[k]) for k in q]
                n = np.cross(P[1] - P[0], P[3] - P[0]) + np.cross(P[3] - P[2], P[1] - P[2])
                cen = np.mean(P, axis=0)
                ins = inside(cen)
                if np.dot(n, cen - ins) < 0:
                    q = [q[0], q[3], q[2], q[1]]
                self.idx += [q[0], q[1], q[2], q[0], q[2], q[3]]

    def box(self, lo, hi):
        x0, y0, z0 = lo
        x1, y1, z1 = hi
        c = ((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2)
        v = lambda i: (x1 if i & 1 else x0, y1 if i & 2 else y0, z1 if i & 4 else z0)
        for f in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
            self.quad(*[v(i) for i in f], inside=c)


def build(rgb):
    parts = {}                                             # material name -> Mesh
    M = lambda n: parts.setdefault(n, Mesh())

    def sec(s, side):
        x, w, d, cw, ch, k = s
        return [(x, d, side * w), (x, (d + ch) / 2 + 0.02, side * (w + cw) / 2 * 1.04), (x, ch, side * cw),
                (x, (ch + k) / 2 - 0.03, side * cw * 0.5), (x, k, 0.0)]

    span = X1 - X0
    for side, u0 in ((1, 0.0), (-1, 0.5)):
        # topsides (deck edge .. chine) and bottom (chine .. keel): two patches, crease at the chine
        top, topuv, bot, botuv = [], [], [], []
        for s in ST:
            P = sec(s, side)
            u = (s[0] - X0) / span * 0.5
            u = u0 + (u if side == 1 else 0.5 - u)
            top.append(P[0:3]); topuv.append([(u, 0.0), (u, 0.33), (u, 0.66)])
            bot.append(P[2:5]); botuv.append([(u, 0.70), (u, 0.85), (u, 1.0)])
        ins = lambda c: np.array([c[0], 0.2, 0.0])
        M('hull').grid(top, topuv, ins)
        M('hull').grid(bot, botuv, ins)
    # transom
    s = ST[0]
    tr = [sec(s, 1), sec(s, -1)]
    M('white').grid([tr[0], tr[1]], [[(0, 0)] * 5] * 2, lambda c: np.array([c[0] + 1, c[1], 0.0]))
    # deck: cambered, teak aft of the console, painted forward
    for lo, hi, mat in ((0, 4, 'teak'), (3, 8, 'paint')):
        rows, uvs = [], []
        for s in ST[lo:hi + 1]:
            x, w, d = s[0], s[1], s[2]
            if mat == 'teak' and x > 0.25:
                x = 0.25
            row, ruv = [], []
            for f in (-1, -0.5, 0, 0.5, 1):
                row.append((x, d + 0.05 * (1 - f * f), f * w))
                ruv.append((x * 1.0, f * w / 0.8))
            rows.append(row); uvs.append(ruv)
        M(mat).grid(rows, uvs, lambda c: np.array([c[0], c[1] - 1, c[2]]))
    # white centre stripe on the foredeck
    for i in range(3, 7):
        a, b = ST[i], ST[i + 1]
        e = 0.004
        M('white').quad((a[0], a[2] + 0.05 + e, 0.1), (b[0], b[2] + 0.05 + e, 0.1 * (b[1] / a[1])),
                        (b[0], b[2] + 0.05 + e, -0.1 * (b[1] / a[1])), (a[0], a[2] + 0.05 + e, -0.1),
                        inside=(0, -5, 0))
    # cockpit: two bucket seats (cushion, back, side bolsters), engine hatch
    for z in (-0.45, 0.45):
        M('seat').box((-1.25, 0.50, z - 0.28), (-0.65, 0.66, z + 0.28))
        M('seat').box((-1.40, 0.55, z - 0.28), (-1.22, 1.05, z + 0.28))
        M('piping').box((-1.42, 1.02, z - 0.30), (-1.20, 1.08, z + 0.30))
        M('piping').box((-1.40, 0.62, z - 0.31), (-0.68, 0.72, z - 0.25))
        M('piping').box((-1.40, 0.62, z + 0.25), (-0.68, 0.72, z + 0.31))
    M('paint').box((-2.45, 0.50, -0.55), (-1.70, 0.62, 0.55))                 # engine hatch
    # console + wraparound windscreen (front pane and two raked side panes)
    M('console').box((0.05, 0.50, -0.85), (0.45, 0.80, 0.85))
    sw = [(0.30, 0.80, -0.92), (0.45, 0.80, -0.62), (0.45, 0.80, 0.62), (0.30, 0.80, 0.92)]
    tw = [(0.10, 1.12, -0.86), (0.22, 1.12, -0.56), (0.22, 1.12, 0.56), (0.10, 1.12, 0.86)]
    for i in range(3):
        M('glass').quad(sw[i], sw[i + 1], tw[i + 1], tw[i], inside=(-1.0, 0.8, 0.0))
        M('glass').quad(sw[i + 1], sw[i], tw[i], tw[i + 1], inside=(2.0, 0.8, 0.0))   # inner face
        a, b = tw[i], tw[i + 1]
        M('chrome').box((min(a[0], b[0]) - 0.02, 1.11, min(a[2], b[2])), (max(a[0], b[0]) + 0.02, 1.15, max(a[2], b[2])))
    M('dark').box((-0.05, 0.80, -0.55), (0.10, 0.92, -0.25))                  # wheel boss
    M('dark').box((-0.08, 0.72, -0.62), (-0.03, 1.02, -0.18))                 # wheel rim
    # grab rails along the foredeck
    for z in (-1, 1):
        for i in range(3, 6):
            a, b = ST[i], ST[i + 1]
            za, zb = z * a[1] * 0.8, z * b[1] * 0.8
            ya, yb = a[2] + 0.12, b[2] + 0.12
            M('chrome').quad((a[0], ya, za - 0.02), (b[0], yb, zb - 0.02), (b[0], yb, zb + 0.02), (a[0], ya, za + 0.02),
                             inside=(0, -5, 0))
            M('chrome').quad((a[0], ya - 0.03, za + 0.02), (b[0], yb - 0.03, zb + 0.02), (b[0], yb, zb + 0.02),
                             (a[0], ya, za + 0.02), inside=(a[0], ya, za - 1))
            M('chrome').quad((a[0], ya - 0.03, za - 0.02), (b[0], yb - 0.03, zb - 0.02), (b[0], yb, zb - 0.02),
                             (a[0], ya, za - 0.02), inside=(a[0], ya, za + 1))
    # outboard: cowl (two stacked boxes, the top one narrower), stripe, leg, plate, prop
    M('cowl').box((-3.10, 0.35, -0.26), (-2.62, 0.82, 0.26))
    M('cowl').box((-3.04, 0.82, -0.22), (-2.66, 1.00, 0.22))
    M('paint').box((-3.11, 0.60, -0.27), (-2.61, 0.68, 0.27))
    M('leg').box((-2.98, -0.45, -0.07), (-2.74, 0.36, 0.07))
    M('leg').box((-3.05, -0.12, -0.20), (-2.66, -0.09, 0.20))
    M('dark').box((-3.08, -0.62, -0.05), (-3.00, -0.30, 0.05))                 # prop blades
    M('dark').box((-3.08, -0.50, -0.17), (-3.00, -0.42, 0.17))
    M('leg').box((-2.70, -0.06, -0.03), (-2.60, 0.40, 0.03))                   # bracket
    return parts


# ---- glTF ----------------------------------------------------------------------------------
def lin(c):
    c = c / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def write(name, rgb, num):
    parts = build(rgb)
    flat = {'white': (240, 240, 244), 'paint': rgb, 'seat': (226, 214, 190), 'piping': tuple(int(c * 0.6) for c in rgb),
            'console': (38, 40, 46), 'glass': (40, 60, 80), 'chrome': (200, 204, 212), 'dark': (26, 26, 30),
            'cowl': (32, 32, 36), 'leg': (70, 72, 78)}
    bin_ = bytearray()
    views, accs = [], []

    def blob(data, target=None):
        while len(bin_) % 4:
            bin_.append(0)
        views.append({'buffer': 0, 'byteOffset': len(bin_), 'byteLength': len(data)})
        if target:
            views[-1]['target'] = target
        bin_.extend(data)
        return len(views) - 1

    def acc(arr, typ, ctype, dt, minmax=False, target=34962):
        a = np.asarray(arr, dtype=dt)
        v = blob(a.tobytes(), target)
        ac = {'bufferView': v, 'componentType': ctype, 'count': len(a), 'type': typ}
        if minmax:
            ac['min'] = a.min(0).tolist()
            ac['max'] = a.max(0).tolist()
        accs.append(ac)
        return len(accs) - 1

    images = [{'bufferView': blob(png(hull_tex(rgb, num))), 'mimeType': 'image/png'},
              {'bufferView': blob(png(teak_tex())), 'mimeType': 'image/png'}]
    textures = [{'source': 0, 'sampler': 0}, {'source': 1, 'sampler': 1}]
    samplers = [{'wrapS': 33071, 'wrapT': 33071}, {'wrapS': 10497, 'wrapT': 10497}]
    materials, prims = [], []
    for mname in sorted(parts):
        m = parts[mname]
        if mname == 'hull':
            mat = {'name': 'hull', 'pbrMetallicRoughness': {'baseColorTexture': {'index': 0}, 'metallicFactor': 0.0}}
        elif mname == 'teak':
            mat = {'name': 'teak', 'pbrMetallicRoughness': {'baseColorTexture': {'index': 1}, 'metallicFactor': 0.0}}
        else:
            c = flat[mname]
            mat = {'name': mname, 'pbrMetallicRoughness': {'baseColorFactor': [lin(c[0]), lin(c[1]), lin(c[2]), 1.0],
                                                           'metallicFactor': 0.0}}
        materials.append(mat)
        attrs = {'POSITION': acc(m.p, 'VEC3', 5126, '<f4', True)}
        if mname in ('hull', 'teak'):
            attrs['TEXCOORD_0'] = acc(m.uv, 'VEC2', 5126, '<f4')
        prims.append({'attributes': attrs, 'indices': acc(m.idx, 'SCALAR', 5123, '<u2', target=34963),
                      'material': len(materials) - 1})
    j = {'asset': {'version': '2.0', 'generator': 'kestrel64-sdk make_boat.py'},
         'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': [{'name': 'boat', 'mesh': 0}],
         'meshes': [{'primitives': prims}], 'materials': materials, 'textures': textures, 'samplers': samplers,
         'images': images, 'accessors': accs, 'bufferViews': views}
    while len(bin_) % 4:
        bin_.append(0)
    j['buffers'] = [{'byteLength': len(bin_)}]
    js = json.dumps(j, separators=(',', ':')).encode()
    js += b' ' * ((-len(js)) & 3)
    out = struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(js) + 8 + len(bin_))
    out += struct.pack('<II', len(js), 0x4E4F534A) + js + struct.pack('<II', len(bin_), 0x004E4942) + bytes(bin_)
    open(os.path.join(HERE, name), 'wb').write(out)
    ntri = sum(len(m.idx) for m in parts.values()) // 3
    print('%s: %d triangles, %d materials' % (name, ntri, len(materials)))


for n, rgb, num in RACERS:
    write('boat_%s.glb' % n, rgb, num)
