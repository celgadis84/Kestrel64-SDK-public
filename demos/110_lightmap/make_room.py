# Demo 110 — assets of the lightmap room (own content, plain python + numpy + PIL).
#   make_room.py <outdir>  ->  room.glb: one primitive per surface (a lightmap patch), brick texture and
#                              one lightmap chart image per surface embedded; TEXCOORD_1 = coordinates in
#                              the chart, primitive extras k64_lm = the chart's image index.
#   `k64bake.py world room.glb room.k64w --lm-glb` packs the charts into pages (tools/k64lightmap.py);
#   without --lm-glb the same file bakes the flat world (TEXCOORD_1 and the charts are ignored).
# A 6 x 3 x 6 m room with a pillar. One point light near the ceiling: inverse-square-ish falloff,
# N.L and a hard shadow of the pillar, evaluated per lightmap texel (a quarter of a metre).
# The base brick texture is 32x32 (one metre = one tile = 32 texels). Every surface has its own chart at
# 4 texels per metre; the baker resamples it to the page density (shift 3 here) and packs the charts
# into 64x32 pages: the six 6 m faces need one page each, so the world exercises several pages.
import io
import json
import os
import struct
import sys

import numpy as np
from PIL import Image

LIGHT = np.array([-1.6, 2.4, -1.2])
PILLAR = (np.array([0.6, 0.0, -0.5]), np.array([1.6, 1.6, 0.5]))
TEXELS_PER_M = 4                        # chart density (the baker brings it to the page's power-of-two density)


def surfaces():
    """(origin, a, b, size_a, size_b, inward normal): flat rectangles."""
    X, Y, Z = np.array([1., 0, 0]), np.array([0, 1., 0]), np.array([0, 0, 1.])
    lo, hi = PILLAR
    d = hi - lo
    return [
        (np.array([-3., 0, -3]), X, Z, 6, 6, Y),            # floor
        (np.array([-3., 3, -3]), X, Z, 6, 6, -Y),           # ceiling
        (np.array([-3., 0, -3]), X, Y, 6, 3, Z),            # walls
        (np.array([-3., 0, 3]), X, Y, 6, 3, -Z),
        (np.array([-3., 0, -3]), Z, Y, 6, 3, X),
        (np.array([3., 0, -3]), Z, Y, 6, 3, -X),
        (np.array([lo[0], 0, lo[2]]), Z, Y, d[2], d[1], -X),   # pillar sides, outward normals
        (np.array([hi[0], 0, lo[2]]), Z, Y, d[2], d[1], X),
        (np.array([lo[0], 0, lo[2]]), X, Y, d[0], d[1], -Z),
        (np.array([lo[0], 0, hi[2]]), X, Y, d[0], d[1], Z),
        (np.array([lo[0], hi[1], lo[2]]), X, Z, d[0], d[2], Y),
    ]


def shadowed(p, q):
    """True when the segment p -> q cuts the pillar (slab test)."""
    lo, hi = PILLAR
    d = q - p
    t0, t1 = 0.0, 1.0
    for k in range(3):
        if abs(d[k]) < 1e-9:
            if p[k] < lo[k] or p[k] > hi[k]:
                return False
            continue
        a, b = (lo[k] - p[k]) / d[k], (hi[k] - p[k]) / d[k]
        if a > b:
            a, b = b, a
        t0, t1 = max(t0, a), min(t1, b)
        if t0 > t1:
            return False
    return True


def light_at(p, n):
    l = LIGHT - p
    dist = float(np.linalg.norm(l))
    l /= dist
    ndl = max(0.0, float(np.dot(n, l)))
    lit = 0.0 if ndl <= 0 or shadowed(p + n * 0.03, LIGHT) else ndl / (1.0 + (dist / 2.4) ** 2)
    return min(1.0, 0.14 + 1.25 * lit)


def brick():
    im = Image.new('RGB', (32, 32))
    px = im.load()
    for y in range(32):
        row = y // 8
        for x in range(32):
            xx = (x + (8 if row & 1 else 0)) % 16
            mortar = (y % 8 == 0) or (xx == 0)
            k = ((x * 7 + y * 13 + row * 5) % 5)
            px[x, y] = (150, 150, 140) if mortar else (170 + 8 * k, 84 + 5 * k, 62 + 3 * k)
    return im


def main(outdir):
    os.makedirs(outdir, exist_ok=True)
    surf = surfaces()
    pos, nrm, uv, uv1, prims, charts = [], [], [], [], [], []
    for pid, (o, a, b, sa, sb, n) in enumerate(surf):
        # chart: texel (i, j) holds the light at u = (i + 0.5) / W * sa, v likewise
        cw, ch = int(np.ceil(sa * TEXELS_PER_M)), int(np.ceil(sb * TEXELS_PER_M))
        chart = np.zeros((ch, cw, 3), np.uint8)
        for j in range(ch):
            for i in range(cw):
                l = light_at(o + a * ((i + 0.5) / cw * sa) + b * ((j + 0.5) / ch * sb), n)
                chart[j, i] = np.round(np.array([255, 236, 205]) * l).astype(np.uint8)
        charts.append(chart)
        # one quad per metre: the RSP rejects triangles crossing the near plane, so no giant ones
        na, nb = int(np.ceil(sa - 1e-6)), int(np.ceil(sb - 1e-6))
        flip = float(np.dot(np.cross(a, b), n)) < 0
        idx, base = [], 0
        for j in range(nb):
            for i in range(na):
                a0, a1 = i * sa / na, (i + 1) * sa / na
                b0, b1 = j * sb / nb, (j + 1) * sb / nb
                q = [(a0, b0), (a1, b0), (a1, b1), (a0, b1)]
                if flip:
                    q = q[::-1]
                for u, v in q:
                    p = o + a * u + b * v
                    pos.append(p)
                    nrm.append(n)
                    uv.append([float(np.dot(p, a)), float(np.dot(p, b))])
                    uv1.append([u / sa, v / sb])
                idx += [base, base + 1, base + 2, base, base + 2, base + 3]
                base += 4
        prims.append((len(pos) - base, base, idx))
    # ---- glb
    P = np.array(pos, np.float32)
    N = np.array(nrm, np.float32)
    T = np.array(uv, np.float32)
    T1 = np.array(uv1, np.float32)
    C = np.ones((len(P), 3), np.float32)
    bin_ = bytearray()
    views, accs = [], []

    def add(data, target=None):
        while len(bin_) % 4:
            bin_.append(0)
        views.append(dict(buffer=0, byteOffset=len(bin_), byteLength=len(data)))
        if target:
            views[-1]['target'] = target
        bin_.extend(data)
        return len(views) - 1

    def acc(arr, ct, ty, tg, rng=None):
        a = dict(bufferView=add(arr.tobytes(), tg), componentType=ct, count=len(arr), type=ty)
        if rng is not None:
            a['min'], a['max'] = rng.min(0).tolist(), rng.max(0).tolist()
        accs.append(a)
        return len(accs) - 1
    ap = [acc(P, 5126, 'VEC3', 34962, P), acc(N, 5126, 'VEC3', 34962), acc(T, 5126, 'VEC2', 34962),
          acc(T1, 5126, 'VEC2', 34962), acc(C, 5126, 'VEC3', 34962)]
    png = io.BytesIO()
    brick().save(png, 'PNG')
    images = [dict(bufferView=add(png.getvalue()), mimeType='image/png')]
    primitives = []
    for pid, (v0, nv, idx) in enumerate(prims):
        buf = io.BytesIO()
        Image.fromarray(charts[pid]).save(buf, 'PNG')
        images.append(dict(bufferView=add(buf.getvalue()), mimeType='image/png'))
        # one primitive per patch: its own accessor slices over the shared vertex arrays
        sl = []
        for arr, ct, ty in ((P, 5126, 'VEC3'), (N, 5126, 'VEC3'), (T, 5126, 'VEC2'), (T1, 5126, 'VEC2'), (C, 5126, 'VEC3')):
            sl.append(acc(arr[v0:v0 + nv], ct, ty, 34962, arr[v0:v0 + nv] if arr is P else None))
        ia = acc(np.array(idx, np.uint16), 5123, 'SCALAR', 34963)
        primitives.append(dict(attributes=dict(POSITION=sl[0], NORMAL=sl[1], TEXCOORD_0=sl[2], TEXCOORD_1=sl[3], COLOR_0=sl[4]),
                               indices=ia, material=0, mode=4, extras=dict(k64_lm=pid + 1)))
    j = dict(asset=dict(version='2.0', generator='k64 demo 110 make_room.py'), scene=0, scenes=[dict(nodes=[0])],
             nodes=[dict(name='room', mesh=0)], meshes=[dict(primitives=primitives)],
             materials=[dict(name='brick', pbrMetallicRoughness=dict(baseColorTexture=dict(index=0), metallicFactor=0.0,
                                                                     roughnessFactor=1.0))],
             textures=[dict(source=0)], images=images,
             accessors=accs, bufferViews=views, buffers=[dict(byteLength=len(bin_))])
    js = json.dumps(j).encode()
    js += b' ' * (-len(js) % 4)
    bb = bytes(bin_) + bytes(-len(bin_) % 4)
    with open(os.path.join(outdir, 'room.glb'), 'wb') as f:
        f.write(struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(js) + 8 + len(bb)))
        f.write(struct.pack('<II', len(js), 0x4E4F534A) + js)
        f.write(struct.pack('<II', len(bb), 0x004E4942) + bb)
    print('make_room: %d patches, %d tris' % (len(surf), sum(len(p[2]) // 3 for p in prims)))


if __name__ == '__main__':
    main(sys.argv[1])
