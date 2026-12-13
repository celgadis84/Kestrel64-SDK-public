#!/usr/bin/env python3
"""car_bake.py — bake helpers for demo 101's own cars (make_cars.py): weld corners, decimate
to LODs (tools/k64model.py quadric collapse), chunk into vertex cache loads, emit, preview.

Blob, big-endian, 16-byte aligned pieces:
  'K6CC' u16 nmodels u16 0, u32 offset per model
  model: u8 flags (1 = textured), u8 ntex, u16 0, u16 wheel radius and half track per half wheelbase
    (x 4096), u32 offset of each texture (.k64t), then 3 meshes
    (near body, far body, wheel), each
      u16 nverts, u16 nchunks, u16 ntris, u16 0
      nverts x { s16 x, y, z, s, t (x 4096; s, t: uv), s8 nx, ny, nz, 0,
                 u8 r, g, b, shade (0 = fixed colour, else paint: car colour * shade / 128) }
      nchunks x { u8 nv, u8 ntri, u16 first vertex }, ntris x u8 a, b, c (chunk-local), pad 4
"""
import os, sys, re, math, struct, colorsys
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', 'tools'))
import k64model as km   # noqa: E402
import k64bake          # noqa: E402

Q = 4096.0
COS_HARD = math.cos(math.radians(35))


def weld(P, N, U, C, T, cos_hard, key_uv=False):
    """Shared vertices: same position and attribute (colour, or uv when C is None), normals
    within the hard-edge angle (averaged). Returns pos, nrm, uv, col, tris."""
    attr = np.round(C / 20).astype(np.int64) if C is not None else np.round(U * 4096).astype(np.int64)
    if key_uv and C is not None:   # colour and uv both split vertices (atlas-mapped details)
        attr = np.c_[attr, np.round(U * 4096).astype(np.int64)]
    key = np.c_[np.round(P * 4096).astype(np.int64), attr]
    _, gid = np.unique(key, axis=0, return_inverse=True)
    gid = gid.reshape(-1)
    order = np.argsort(gid, kind='stable')
    vid = np.zeros(len(P), np.int64)
    out_p, out_n, out_u, out_c = [], [], [], []
    i = 0
    while i < len(order):
        j = i
        while j < len(order) and gid[order[j]] == gid[order[i]]:
            j += 1
        clusters = []   # [sum normal, [corner ids]]
        for k in order[i:j]:
            n = N[k]
            for cl in clusters:
                m = cl[0] / max(np.linalg.norm(cl[0]), 1e-12)
                if m.dot(n) >= cos_hard:
                    cl[0] = cl[0] + n
                    cl[1].append(k)
                    break
            else:
                clusters.append([n.copy(), [k]])
        for s, ks in clusters:
            for k in ks:
                vid[k] = len(out_p)
            out_p.append(P[ks[0]])
            out_n.append(s / max(np.linalg.norm(s), 1e-12))
            out_u.append(U[ks].mean(0))
            out_c.append(C[ks].mean(0) if C is not None else (255, 255, 255))
        i = j
    tris = vid[T]
    keep = (tris[:, 0] != tris[:, 1]) & (tris[:, 1] != tris[:, 2]) & (tris[:, 0] != tris[:, 2])
    return np.array(out_p), np.array(out_n), np.array(out_u), np.array(out_c, np.float64), tris[keep]


def mkmesh(p, n, u, c, t):
    m = km.Mesh()
    k = len(p)
    m.pos, m.nrm, m.uv, m.tris = p, n, u, t
    m.joints = np.zeros((k, 4), np.int64)
    m.weights = np.tile([1.0, 0, 0, 0], (k, 1))
    m.vmat, m.col, m.texel = np.zeros(k, np.int64), c, None   # decimate carries the colours
    m.vb = [0] * k
    return m


def submesh(m, keep):
    """The triangles keep of baked mesh m, vertices compacted."""
    t = m.tris[keep]
    used = np.unique(t)
    remap = np.full(len(m.pos), -1, np.int64)
    remap[used] = np.arange(len(used))
    return mkmesh(m.pos[used], m.nrm[used], m.uv[used], m.col[used], remap[t])


def lod(P, N, U, C, T, cos_hard, target, key_uv=False, seam_fn=None):
    """Welded, decimated to target triangles. seam_fn(col) -> a class per vertex: the borders
    between classes (e.g. glass / paint / the rest) keep their outline."""
    m = mkmesh(*weld(P, N, U, C, T, cos_hard, key_uv))
    if len(m.tris) > target:
        m = km.decimate(m, target, m.vb, seam=None if seam_fn is None else seam_fn(m.col))
        m.vb = [0] * len(m.pos)
    # hard edges everywhere (a vertex split by its normals cannot collapse): smooth normals
    if len(m.tris) > 2 * target and cos_hard > -1:
        return lod(P, N, U, C, T, -2.0, target, key_uv, seam_fn)
    return m


def sample(atlas, uv):
    a = np.asarray(atlas.convert('RGB'))
    h, w = a.shape[:2]
    px = np.clip(np.floor(uv[:, 0] % 1.0 * w).astype(int), 0, w - 1)
    py = np.clip(np.floor(uv[:, 1] % 1.0 * h).astype(int), 0, h - 1)
    return a[py, px].astype(np.float64)


def paint_mask(m):
    """Vertices in the body colour: the saturated hue covering the most triangle area."""
    col = m.col
    hsv = np.array([colorsys.rgb_to_hsv(*(c / 255.0)) for c in col])
    sat = (hsv[:, 1] > 0.3) & (hsv[:, 2] > 0.2)
    T = m.pos[m.tris]
    area = np.linalg.norm(np.cross(T[:, 1] - T[:, 0], T[:, 2] - T[:, 0]), axis=1)
    bins = np.zeros(36)
    for t, a in zip(m.tris, area):
        for v in t:
            if sat[v]:
                bins[int(hsv[v, 0] * 36) % 36] += a
    if bins.max() == 0:
        return np.zeros(len(col), bool), 1.0
    hb = (np.argmax(bins) + 0.5) / 36
    dh = np.abs(((hsv[:, 0] - hb) + 0.5) % 1.0 - 0.5)
    mask = sat & (dh < 0.05)
    ref = np.median(hsv[mask, 2]) if mask.any() else 1.0
    return mask, ref


def emit(m, paint):
    mask, ref = paint_mask(m) if paint else (np.zeros(len(m.pos), bool), 1.0)
    verts, chs, tris = [], [], []
    for tl, vs in km.chunk(m):
        vs = sorted(vs)
        slot = {v: i for i, v in enumerate(vs)}
        chs.append((len(vs), len(tl), len(verts)))
        for v in vs:
            p = np.clip(np.round(m.pos[v] * Q), -32768, 32767).astype(int)
            uv = np.clip(np.round(m.uv[v] * Q), -32768, 32767).astype(int)
            n = np.clip(np.round(m.nrm[v] * 127), -127, 127).astype(int)
            c = m.col[v]
            if mask[v]:
                sh, rgb = int(np.clip(round(max(c) / 255.0 / ref * 128), 1, 255)), (255, 255, 255)
            else:
                sh, rgb = 0, tuple(int(x) for x in c)
            verts.append(struct.pack('>5h3bx4B', *p, *uv, *n, *rgb, sh))
        for t in tl:
            tris.append(bytes(slot[v] for v in m.tris[t]))
    b = struct.pack('>4H', len(verts), len(chs), len(tris), 0) + b''.join(verts)
    b += b''.join(struct.pack('>BBH', *c) for c in chs) + b''.join(tris)
    return b + b'\0' * (-len(b) % 16)


# ---- preview (development aid): side and 3/4 views, flat shaded --------------------------

def preview(m, img, path):
    from PIL import ImageDraw
    S = 320
    im = Image.new('RGB', (S * 2, S), (60, 70, 90))
    d = ImageDraw.Draw(im)
    T = m.pos[m.tris] * np.array([1.35, 0.33, 0.8])   # a typical car: wheelbase 2.7, wheel r 0.33, track 1.6
    n = np.cross(T[:, 1] - T[:, 0], T[:, 2] - T[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    if img is not None:
        col = sample(img, m.uv[m.tris].mean(1))
    else:
        col = m.col[m.tris].mean(1)
    views = [np.array([[1, 0, 0], [0, 1, 0], [0, 0, 1]]),                     # side: x right, y up
             np.array([[0.8, 0, -0.6], [-0.25, 0.92, -0.33], [0.55, 0.4, 0.73]])]  # 3/4 front-left-above
    for vi, R in enumerate(views):
        V = T @ R.T
        lo, hi = m.pos.min(0) @ np.abs(R.T), m.pos.max(0) @ np.abs(R.T)
        sc = 0.9 * S / 5.0
        order = np.argsort(V[:, :, 2].mean(1))
        for i in order:
            nv = n[i] @ R.T
            if nv[2] < 0 and vi == 1:
                continue
            sh = 0.35 + 0.65 * abs(n[i].dot([0.3, 0.8, -0.5]))
            pts = [(vi * S + S / 2 + p[0] * sc, S * 0.8 - p[1] * sc) for p in V[i]]
            d.polygon(pts, fill=tuple(int(min(255, c * sh)) for c in col[i]))
    im.save(path)


# ---- one model ---------------------------------------------------------------------------
