# meshkit: small procedural modelling kit for the showcase demos (own models, deterministic).
#
# Shapes are built in the bind pose and painted per vertex (glTF COLOR_0, multiplied by the
# material's base colour by `k64bake.py model --materials`), then written as a .glb with an
# optional skin (joints as pivots, inverse bind = translation) and sampled animations.
#
#   kit = Kit(joints)                      joints: [(name, parent index, (x, y, z) pivot)] or None
#   kit.loft(rings, paint, cap0, cap1)     vertical tube: rings (y, cx, cz, rx, rz, skin), smooth
#   kit.ellipsoid(c, r, skin, paint, ...)  ellipsoid (or a slice of it: v0..v1 in -1..1 of y)
#   kit.box(lo, hi, skin, paint, bevel)    box, flat faces, optional chamfered edges
#   kit.cyl(c, axis, r, h, skin, paint)    cylinder along x, y or z
#   kit.place(R, t)                        rotate / move the shapes that follow (place() resets)
#   kit.write(path, animations)            .glb; animations from Kit.clip(...)
#
# skin = joint name, or (joint a, joint b, weight of a). paint = (r, g, b) bytes, or a function
# (position, normal) -> (r, g, b). numpy only.
import json
import math
import struct

import numpy as np


def lin(c):
    c = c / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def _hash3(ix, iy, iz, seed):
    h = (ix * 374761393 + iy * 668265263 + iz * 2147483647 + seed * 144665) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0


def noise3(p, seed=0):
    """Smooth value noise in 0..1 (trilinear with smoothstep), deterministic."""
    x, y, z = p
    ix, iy, iz = math.floor(x), math.floor(y), math.floor(z)
    fx, fy, fz = x - ix, y - iy, z - iz
    sx, sy, sz = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy), fz * fz * (3 - 2 * fz)
    v = 0.0
    for dz in (0, 1):
        for dy in (0, 1):
            for dx in (0, 1):
                w = (sx if dx else 1 - sx) * (sy if dy else 1 - sy) * (sz if dz else 1 - sz)
                v += w * _hash3(ix + dx, iy + dy, iz + dz, seed)
    return v


def camo(colors, scale=7.0, seed=1):
    """Woodland-style camouflage: colors[0] base, then patches of the others by noise bands."""
    def paint(p, n):
        a = noise3((p[0] * scale, p[1] * scale, p[2] * scale), seed)
        b = noise3((p[0] * scale * 1.7 + 11, p[1] * scale * 1.7, p[2] * scale * 1.7), seed + 7)
        if b > 0.68 and len(colors) > 3:
            return colors[3]
        if a > 0.62:
            return colors[1]
        if a < 0.34 and len(colors) > 2:
            return colors[2]
        return colors[0]
    return paint


def shade(paint, ao=0.25):
    """Wraps a paint with a soft sky occlusion: faces pointing down darker by up to `ao`."""
    def f(p, n):
        c = paint(p, n) if callable(paint) else paint
        k = 1.0 - ao * (0.5 - 0.5 * n[1])
        return tuple(min(255, int(round(x * k))) for x in c)
    return f


class Kit:
    def __init__(self, joints=None):
        self.joints = joints or []
        self.ji = {n: i for i, (n, _, _) in enumerate(self.joints)}
        self.P, self.N, self.C, self.J, self.W, self.I = [], [], [], [], [], []
        self.tf = None          # (R 3x3, t): applied to the shapes that follow (Kit.place)

    def place(self, R=None, t=(0, 0, 0)):
        """Shapes that follow are rotated by R (3x3) then moved by t; place() resets. Paint
        functions see the final position and normal."""
        self.tf = None if R is None and not any(t) else (np.eye(3) if R is None else np.asarray(R, float),
                                                        np.asarray(t, float))

    @staticmethod
    def rotx(deg):
        a = math.radians(deg); c, s = math.cos(a), math.sin(a)
        return np.array([[1, 0, 0], [0, c, -s], [0, s, c]])

    # ---- helpers
    def _skin(self, s):
        if not self.joints:
            return (0, 0, 1.0)
        if isinstance(s, str):
            return (self.ji[s], self.ji[s], 1.0)
        a, b, w = s
        return (self.ji[a], self.ji[b], float(w))

    def _emit(self, P, N, I, skins, paint):
        base = len(self.P)
        for k, (p, n) in enumerate(zip(P, N)):
            n = np.asarray(n, float)
            if self.tf is not None:
                p = self.tf[0] @ np.asarray(p, float) + self.tf[1]
                n = self.tf[0] @ n
            n = n / max(np.linalg.norm(n), 1e-9)
            c = paint(p, n) if callable(paint) else paint
            a, b, w = skins[k] if isinstance(skins, list) else skins
            self.P.append(np.asarray(p, float)); self.N.append(n)
            self.C.append([lin(c[0]), lin(c[1]), lin(c[2])])
            self.J.append([a, b, 0, 0]); self.W.append([w, 1.0 - w, 0, 0])
        self.I += [x + base for x in I]

    @staticmethod
    def _smooth(P, I):
        N = np.zeros((len(P), 3))
        P = np.asarray(P, float)
        for t in range(0, len(I), 3):
            a, b, c = I[t], I[t + 1], I[t + 2]
            fn = np.cross(P[b] - P[a], P[c] - P[a])
            N[a] += fn; N[b] += fn; N[c] += fn
        return N

    # ---- shapes
    def loft(self, rings, paint, cap0=True, cap1=True, seg=8, phase=0.0):
        """Vertical tube through rings (y, cx, cz, rx, rz, skin), bottom to top or top to bottom;
        outward faces either way. Caps close the ends with a centre vertex."""
        rings = sorted(rings, key=lambda r: r[0])
        P, I, S = [], [], []
        for y, cx, cz, rx, rz, sk in rings:
            for k in range(seg):
                a = 2 * math.pi * (k + phase) / seg
                P.append((cx + rx * math.sin(a), y, cz + rz * math.cos(a)))
                S.append(self._skin(sk))
        nr = len(rings)
        for r in range(nr - 1):
            for k in range(seg):
                a, b = r * seg + k, r * seg + (k + 1) % seg
                c, d = a + seg, b + seg
                I += [a, b, d, a, d, c]
        for cap, r, sgn in ((cap0, 0, -1), (cap1, nr - 1, 1)):
            if not cap:
                continue
            y, cx, cz, _, _, sk = rings[r]
            ci = len(P)
            P.append((cx, y + sgn * 0.0, cz)); S.append(self._skin(sk))
            for k in range(seg):
                a, b = r * seg + k, r * seg + (k + 1) % seg
                I += [ci, b, a] if sgn < 0 else [ci, a, b]
        N = self._smooth(P, I)
        self._emit(P, N, I, S, paint)

    def ellipsoid(self, c, r, skin, paint, seg=10, rings=6, v0=-1.0, v1=1.0):
        """Ellipsoid centre c, radii r; only the slice of latitudes v0..v1 (sin of latitude)."""
        cx, cy, cz = c
        lat0, lat1 = math.asin(max(-1, min(1, v0))), math.asin(max(-1, min(1, v1)))
        P, N, I = [], [], []
        full0, full1 = v0 <= -1, v1 >= 1
        rows = []
        for i in range(rings + 1):
            la = lat0 + (lat1 - lat0) * i / rings
            row = []
            if (i == 0 and full0) or (i == rings and full1):
                row = [len(P)] * seg
                P.append((cx, cy + r[1] * math.sin(la), cz)); N.append((0, math.sin(la), 0))
            else:
                for k in range(seg):
                    a = 2 * math.pi * k / seg
                    u = (math.cos(la) * math.sin(a), math.sin(la), math.cos(la) * math.cos(a))
                    row.append(len(P))
                    P.append((cx + r[0] * u[0], cy + r[1] * u[1], cz + r[2] * u[2]))
                    N.append((u[0] / r[0], u[1] / r[1], u[2] / r[2]))
            rows.append(row)
        for i in range(rings):
            for k in range(seg):
                a, b = rows[i][k], rows[i][(k + 1) % seg]
                c_, d = rows[i + 1][k], rows[i + 1][(k + 1) % seg]
                if a != b:
                    I += [a, b, d]
                if c_ != d:
                    I += [a, d, c_]
        if not full0:        # flat bottom cap
            ci = len(P); P.append((cx, cy + r[1] * math.sin(lat0), cz)); N.append((0, -1, 0))
            for k in range(seg):
                I += [ci, rows[0][(k + 1) % seg], rows[0][k]]
        self._emit(P, N, I, self._skin(skin), paint)

    def box(self, lo, hi, skin, paint, bevel=0.0):
        """Axis box lo..hi; bevel > 0 chamfers the vertical edges (octagonal prism)."""
        lo, hi = np.array(lo, float), np.array(hi, float)
        if bevel <= 0:
            c, s = (lo + hi) / 2, (hi - lo) / 2
            faces = [((1, 0, 0), (0, 0, -1), (0, 1, 0)), ((-1, 0, 0), (0, 0, 1), (0, 1, 0)),
                     ((0, 1, 0), (1, 0, 0), (0, 0, -1)), ((0, -1, 0), (1, 0, 0), (0, 0, 1)),
                     ((0, 0, 1), (1, 0, 0), (0, 1, 0)), ((0, 0, -1), (-1, 0, 0), (0, 1, 0))]
            P, N, I = [], [], []
            for n, u, v in faces:
                n, u, v = (np.array(x, float) for x in (n, u, v))
                b = len(P)
                for a, d in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    P.append(c + (n + a * u + d * v) * s); N.append(n)
                I += [b, b + 1, b + 2, b, b + 2, b + 3]
            self._emit(P, N, I, self._skin(skin), paint)
            return
        x0, y0, z0 = lo
        x1, y1, z1 = hi
        e = bevel
        ring = [(x0 + e, z0), (x1 - e, z0), (x1, z0 + e), (x1, z1 - e), (x1 - e, z1), (x0 + e, z1), (x0, z1 - e), (x0, z0 + e)]
        P, N, I = [], [], []
        for k in range(8):
            (ax, az), (bx, bz) = ring[k], ring[(k + 1) % 8]
            n = np.array((bz - az, 0, -(bx - ax)))
            b = len(P)
            P += [(ax, y0, az), (bx, y0, bz), (bx, y1, bz), (ax, y1, az)]; N += [n] * 4
            I += [b, b + 2, b + 1, b, b + 3, b + 2]
        for y, ny in ((y0, -1), (y1, 1)):
            b = len(P)
            for x, z in ring:
                P.append((x, y, z)); N.append((0, ny, 0))
            for k in range(1, 7):
                I += [b, b + k, b + k + 1] if ny < 0 else [b, b + k + 1, b + k]
        self._emit(P, N, I, self._skin(skin), paint)

    def cyl(self, c, axis, r, h, skin, paint, seg=8, caps=True):
        """Cylinder centred at c along axis 'x' / 'y' / 'z', radius r (or (r0, r1)), length h."""
        r0, r1 = (r, r) if not isinstance(r, tuple) else r
        P, I = [], []
        ax = 'xyz'.index(axis)
        u, v = [i for i in range(3) if i != ax]
        for end, rr in ((-0.5, r0), (0.5, r1)):
            for k in range(seg):
                a = 2 * math.pi * k / seg
                p = list(c)
                p[ax] += end * h
                p[u] += rr * math.cos(a)
                p[v] += rr * math.sin(a)
                P.append(tuple(p))
        for k in range(seg):
            a, b = k, (k + 1) % seg
            I += [a, b + seg, b, a, a + seg, b + seg]
        N = self._smooth(P, I)
        # side normals: radial only (the smoothed caps would tilt them)
        for k in range(2 * seg):
            n = np.array(P[k], float) - np.array(c, float)
            n[ax] = 0
            N[k] = n
        self._emit(P, N, I, self._skin(skin), paint)
        if caps:
            for end in (-0.5, 0.5):
                cp = list(c); cp[ax] += end * h
                ring = P[:seg] if end < 0 else P[seg:]
                Pc = [tuple(cp)] + list(ring)
                n = [0, 0, 0]; n[ax] = 1 if end > 0 else -1
                Ic = []
                for k in range(seg):
                    a, b = 1 + k, 1 + (k + 1) % seg
                    Ic += [0, a, b] if end > 0 else [0, b, a]
                self._emit(Pc, [n] * len(Pc), Ic, self._skin(skin), paint)
        # winding check: make the side outward-facing
        return

    def fix_winding(self):
        """Flips every triangle whose face normal disagrees with its vertex normals."""
        P, N = np.array(self.P), np.array(self.N)
        I = self.I
        for t in range(0, len(I), 3):
            a, b, c = I[t], I[t + 1], I[t + 2]
            fn = np.cross(P[b] - P[a], P[c] - P[a])
            if np.dot(fn, N[a] + N[b] + N[c]) < 0:
                I[t + 1], I[t + 2] = c, b

    @property
    def ntris(self):
        return len(self.I) // 3

    # ---- animation
    @staticmethod
    def qaxis(axis, deg):
        h = math.radians(deg) / 2
        s = math.sin(h)
        return [axis[0] * s, axis[1] * s, axis[2] * s, math.cos(h)]

    @staticmethod
    def qmul(a, b):
        ax, ay, az, aw = a
        bx, by, bz, bw = b
        return [aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz]

    @classmethod
    def rot(cls, x=0.0, y=0.0, z=0.0):
        """y (yaw) * x (pitch) * z (roll), degrees."""
        return cls.qmul(cls.qmul(cls.qaxis((0, 1, 0), y), cls.qaxis((1, 0, 0), x)), cls.qaxis((0, 0, 1), z))

    def clip(self, name, dur, pose, fps=30, root='hips_t'):
        """pose(t in 0..1) -> {joint: (x, y, z) degrees, root: (dx, dy, dz)}; sampled at fps,
        last sample = first for loops."""
        n = max(2, int(round(dur * fps)) + 1)
        return (name, [dur * k / (n - 1) for k in range(n)], [pose(k / (n - 1)) for k in range(n)], root)

    # ---- output
    def write(self, path, animations=(), material='body', generator='meshkit'):
        self.fix_winding()
        bin_ = bytearray()
        views, accs = [], []

        def acc(arr, typ, ctype, dt, minmax=False):
            nonlocal bin_
            arr = np.asarray(arr)
            bin_ += bytes((-len(bin_)) & 3)
            views.append({'buffer': 0, 'byteOffset': len(bin_), 'byteLength': arr.astype(dt).nbytes})
            bin_ += arr.astype(dt).tobytes()
            a = {'bufferView': len(views) - 1, 'componentType': ctype, 'count': len(arr), 'type': typ}
            if minmax:
                a['min'] = [float(x) for x in np.atleast_1d(arr.min(axis=0))]
                a['max'] = [float(x) for x in np.atleast_1d(arr.max(axis=0))]
            accs.append(a)
            return len(accs) - 1

        attr = {'POSITION': acc(self.P, 'VEC3', 5126, '<f4', True), 'NORMAL': acc(self.N, 'VEC3', 5126, '<f4'),
                'COLOR_0': acc(self.C, 'VEC3', 5126, '<f4')}
        skinned = bool(self.joints)
        if skinned:
            attr['JOINTS_0'] = acc(self.J, 'VEC4', 5121, 'u1')
            attr['WEIGHTS_0'] = acc(self.W, 'VEC4', 5126, '<f4')
        prim = {'attributes': attr, 'indices': acc(self.I, 'SCALAR', 5123 if len(self.P) < 65536 else 5125,
                                                    '<u2' if len(self.P) < 65536 else '<u4'), 'material': 0}
        nodes = []
        j = {'asset': {'version': '2.0', 'generator': generator}, 'scene': 0,
             'meshes': [{'primitives': [prim]}],
             'materials': [{'name': material, 'pbrMetallicRoughness': {'baseColorFactor': [1, 1, 1, 1], 'metallicFactor': 0.0}}]}
        if skinned:
            J = self.joints
            ibm = acc([np.array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -p[0], -p[1], -p[2], 1]) for _, _, p in J],
                      'MAT4', 5126, '<f4')
            nodes.append({'name': 'rig', 'children': [1]})
            for i, (n, par, p) in enumerate(J):
                pp = (0, 0, 0) if par < 0 else J[par][2]
                nd = {'name': n, 'translation': [p[k] - pp[k] for k in range(3)]}
                ch = [k + 1 for k, (_, q, _) in enumerate(J) if q == i]
                if ch:
                    nd['children'] = ch
                nodes.append(nd)
            nodes.append({'name': 'body', 'mesh': 0, 'skin': 0})
            j['skins'] = [{'joints': list(range(1, len(J) + 1)), 'inverseBindMatrices': ibm}]
            anims = []
            for name, times, poses, root in animations:
                samplers, channels = [], []
                t = acc(times, 'SCALAR', 5126, '<f4', True)
                for ji, (jn, _, _) in enumerate(J):
                    q = [self.rot(*p.get(jn, (0, 0, 0))) for p in poses]
                    samplers.append({'input': t, 'output': acc(q, 'VEC4', 5126, '<f4'), 'interpolation': 'LINEAR'})
                    channels.append({'sampler': len(samplers) - 1, 'target': {'node': ji + 1, 'path': 'rotation'}})
                tr = [[a + b for a, b in zip(J[0][2], p.get(root, (0, 0, 0)))] for p in poses]
                samplers.append({'input': t, 'output': acc(tr, 'VEC3', 5126, '<f4'), 'interpolation': 'LINEAR'})
                channels.append({'sampler': len(samplers) - 1, 'target': {'node': 1, 'path': 'translation'}})
                anims.append({'name': name, 'samplers': samplers, 'channels': channels})
            if anims:
                j['animations'] = anims
            j['scenes'] = [{'nodes': [0, len(nodes) - 1]}]
        else:
            nodes.append({'name': 'body', 'mesh': 0})
            j['scenes'] = [{'nodes': [0]}]
        j['nodes'] = nodes
        j['accessors'], j['bufferViews'] = accs, views
        bin_ += bytes((-len(bin_)) & 3)
        j['buffers'] = [{'byteLength': len(bin_)}]
        js = json.dumps(j, separators=(',', ':')).encode()
        js += b' ' * ((-len(js)) & 3)
        out = struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(js) + 8 + len(bin_))
        out += struct.pack('<II', len(js), 0x4E4F534A) + js + struct.pack('<II', len(bin_), 0x004E4942) + bytes(bin_)
        with open(path, 'wb') as f:
            f.write(out)
