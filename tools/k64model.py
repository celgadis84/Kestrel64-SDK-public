#!/usr/bin/env python3
"""k64model — glTF 2.0 (.glb) skinned or static model -> .k64m blob for the kgfx microcode.

Called by `k64bake.py model in.glb out.k64m`. Pipeline:

  1. load      all mesh primitives, merged into one mesh in skin (bind) space; a model
               without a skin is static: every primitive goes into model space through its
               node's world transform and the whole mesh hangs off one identity joint (one
               MTX for the model, one pose, no animation)
  2. atlas     every material into one small CI texture (body texture scaled, flat
               colours painted as blocks), UVs remapped; vertex colours white
  3. decimate  quadric edge collapse down to --tris (seams, borders kept; bone boundaries last)
  4. skin      top-2 joints per vertex, weight quantized to quarters -> "virtual bones"
               (a, b, w): the CPU blends w*skin[a] + (1-w)*skin[b] per frame, which is
               exact linear-blend skinning for that weight
  5. chunk     triangles into groups of <= 32 vertex cache slots; inside a chunk the vertices
               are grouped by virtual bone: MTX + LIGHT + VTX per group, then TRI/TRI2
               (vertices are transformed to clip space at VTX time, so a triangle can mix
               slots loaded under different matrices)
  6. animate   every animation sampled at --fps: local rotation (quaternion, Q15) and
               translation per joint and frame
  7. write     big-endian blob, layout in include/k64/model.h

--materials replaces step 2: every glTF material keeps its own texture (own format, optional
+mips via --mat-fmt), triangles are grouped in batches by texture, the base colour factor goes
to the vertex colours, and the blob is 'K6M3' (material table instead of the atlas). Textures
over TMEM are downscaled with a warning. See docs/MODELS.md.

numpy + PIL only.
"""
import contextlib, json, struct, sys, heapq, math
from collections import Counter
import numpy as np

# ------------------------------------------------------------------------------------------
# glTF loading

CTYPE = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
NCOMP = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}


class Gltf:
    def __init__(self, path):
        data = path if isinstance(path, bytes) else open(path, 'rb').read()     # or the .glb itself
        magic, ver, length = struct.unpack_from('<4sII', data, 0)
        if magic != b'glTF' or ver != 2:
            sys.exit('k64model: %s is not a glTF 2.0 binary' % path)
        off, self.bin = 12, b''
        while off < length:
            clen, ctype = struct.unpack_from('<II', data, off)
            chunk = data[off + 8: off + 8 + clen]
            if ctype == 0x4E4F534A:
                self.j = json.loads(chunk)
            elif ctype == 0x004E4942:
                self.bin = chunk
            off += 8 + clen

    def view(self, i):
        bv = self.j['bufferViews'][i]
        o = bv.get('byteOffset', 0)
        return self.bin[o: o + bv['byteLength']], bv.get('byteStride', 0)

    def acc(self, i):
        a = self.j['accessors'][i]
        dt, nc = CTYPE[a['componentType']], NCOMP[a['type']]
        n = a['count']
        buf, stride = self.view(a['bufferView'])
        o = a.get('byteOffset', 0)
        isz = np.dtype(dt).itemsize
        if stride and stride != isz * nc:
            raw = np.frombuffer(buf, np.uint8)[o: o + stride * (n - 1) + isz * nc]
            arr = np.lib.stride_tricks.as_strided(raw, (n, isz * nc), (stride, 1)).copy()
            arr = arr.view(dt).reshape(n, nc)
        else:
            arr = np.frombuffer(buf, dt, n * nc, o).reshape(n, nc)
        arr = arr.astype(np.float64) if dt == np.float32 else arr.copy()
        if a.get('normalized') and dt != np.float32:
            arr = arr.astype(np.float64) / np.iinfo(dt).max
        return arr if nc > 1 else arr[:, 0]

    def image(self, i):
        from PIL import Image
        import io
        buf, _ = self.view(self.j['images'][i]['bufferView'])
        return Image.open(io.BytesIO(buf))


def node_local(n):
    if 'matrix' in n:
        return np.array(n['matrix'], np.float64).reshape(4, 4).T
    t = np.array(n.get('translation', [0, 0, 0]), np.float64)
    r = np.array(n.get('rotation', [0, 0, 0, 1]), np.float64)
    s = np.array(n.get('scale', [1, 1, 1]), np.float64)
    return trs_matrix(t, r, s)


def quat_matrix(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def trs_matrix(t, r, s):
    m = np.eye(4)
    m[:3, :3] = quat_matrix(r) * s[None, :]
    m[:3, 3] = t
    return m


def srgb_to_byte(c):
    c = max(0.0, min(1.0, c))
    v = 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055
    return int(round(v * 255))


class Mesh:
    """Merged triangle mesh. Per vertex: pos (n,3), nrm (n,3), uv (n,2) atlas 0..1,
    joints (n,4) skin joint indices, weights (n,4); tris (m,3)."""


def load(g, atlas_w, atlas_h, ncol=0):
    from PIL import Image
    j = g.j
    static = not j.get('skins')
    par = {c: i for i, n in enumerate(j['nodes']) for c in n.get('children', [])}

    def world(i):
        M = np.eye(4)
        while i is not None:
            M = node_local(j['nodes'][i]) @ M
            i = par.get(i)
        return M
    prims = []                                             # (primitive, node world matrix)
    for ni, node in enumerate(j['nodes']):
        if 'mesh' not in node:
            continue
        for p in j['meshes'][node['mesh']]['primitives']:
            if p.get('mode', 4) != 4:
                continue
            prims.append((p, world(ni)))
    # Atlas: textured materials share the top of the atlas by area of their texture; flat
    # materials get an 8x8 block each along the bottom row.
    mats = j.get('materials', [])
    textured, flat = [], []
    for p, _ in prims:
        m = mats[p['material']] if 'material' in p else {}
        pbr = m.get('pbrMetallicRoughness', {})
        if 'baseColorTexture' in pbr and 'TEXCOORD_0' in p['attributes']:
            img = j['textures'][pbr['baseColorTexture']['index']]['source']
            textured.append((p, img))
        else:
            col = pbr.get('baseColorFactor', [1, 1, 1, 1])
            flat.append((p, tuple(srgb_to_byte(c) for c in col[:3])))
    imgs = sorted({i for _, i in textured}, key=lambda i: -g.image(i).size[0] * g.image(i).size[1])
    canvas = Image.new('RGB', (atlas_w, atlas_h), (0, 0, 0))
    rects = {}
    # Largest texture: full width, rows above the 8-pixel strip; the others: 8x8 cells in the
    # strip; flat colours after them.
    strip_y = atlas_h - 8
    cell = 0
    for k, i in enumerate(imgs):
        if k == 0:
            r = (0, 0, atlas_w, strip_y)
        else:
            r = (cell * 8, strip_y, 8, 8); cell += 1
        im = g.image(i).convert('RGB').resize((r[2], r[3]), Image.LANCZOS)
        canvas.paste(im, (r[0], r[1]))
        rects[i] = r
    flat_cells = {}
    for _, col in flat:
        if col not in flat_cells:
            r = (cell * 8, strip_y, 8, 8); cell += 1
            canvas.paste(Image.new('RGB', (8, 8), col), (r[0], r[1]))
            flat_cells[col] = r
    if cell * 8 > atlas_w:
        sys.exit('k64model: too many materials for the atlas strip')
    if ncol:
        # CI atlas: the textures get ncol - (flat colours) palette entries, the flat colours one
        # each (quantizing the whole atlas by pixel count would merge the small flat blocks)
        if len(flat_cells) >= ncol:
            sys.exit('k64model: %d flat colours do not fit a %d-colour palette' % (len(flat_cells), ncol))
        a = np.array(canvas)
        texm = np.zeros(a.shape[:2], bool)
        for x, y, w, h in rects.values():
            texm[y:y + h, x:x + w] = True
        if texm.any():
            k = ncol - len(flat_cells)
            q = Image.fromarray(a[texm][None]).quantize(colors=k, method=Image.Quantize.MEDIANCUT,
                                                        dither=Image.Dither.NONE)
            a[texm] = np.array(q.convert('RGB'))[0]
        used = texm.copy()
        for x, y, w, h in flat_cells.values():
            used[y:y + h, x:x + w] = True
        a[~used] = a[used][0]                              # unused strip: no palette entry of its own
        canvas = Image.fromarray(a)

    pos, nrm, uv, jt, wt, tris = [], [], [], [], [], []
    base = 0
    for p, X in prims:
        a = p['attributes']
        P = g.acc(a['POSITION'])
        N = g.acc(a['NORMAL']) if 'NORMAL' in a else None
        I = g.acc(p['indices']).astype(np.int64).reshape(-1, 3) if 'indices' in p else np.arange(len(P)).reshape(-1, 3)
        if static:
            J = np.zeros((len(P), 4), np.int64)
            W = np.zeros((len(P), 4)); W[:, 0] = 1
            P = P.astype(np.float64) @ X[:3, :3].T + X[:3, 3]
            if N is not None:
                N = N.astype(np.float64) @ np.linalg.inv(X[:3, :3])
            if np.linalg.det(X[:3, :3]) < 0:               # mirrored node: keep the winding
                I = I[:, [0, 2, 1]]
        else:
            J = g.acc(a['JOINTS_0']).astype(np.int64)
            W = g.acc(a['WEIGHTS_0']).astype(np.float64)
        tex = next((i for q, i in textured if q is p), None)
        if tex is not None:
            T = g.acc(a['TEXCOORD_0'])
            x, y, w, h = rects[tex]
            mn, mx = T[I].min(1), T[I].max(1)
            nrep = int((np.floor(mn) + 1 < mx - 1e-6).any(1).sum())
            if nrep:
                print('k64model: warning: %d triangles cross a texture repeat (the atlas cannot '
                      'repeat: they are stretched over the wrap)' % nrep, file=sys.stderr)
            # wrap into 0..1 (keeping 1.0: the far edge), then into the rect (half-texel inset
            # so bilinear stays inside)
            T = np.where((T >= 0) & (T <= 1), T, T - np.floor(T))
            U = (x + 0.5 + T[:, 0] * (w - 1)) / atlas_w
            V = (y + 0.5 + T[:, 1] * (h - 1)) / atlas_h
        else:
            col = next(c for q, c in flat if q is p)
            x, y, w, h = flat_cells[col]
            U = np.full(len(P), (x + w / 2) / atlas_w)
            V = np.full(len(P), (y + h / 2) / atlas_h)
        if N is None:
            N = np.zeros_like(P)
            fn = np.cross(P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]])
            for c in range(3):
                np.add.at(N, I[:, c], fn)
        N = N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-12)
        pos.append(P); nrm.append(N); uv.append(np.stack([U, V], 1)); jt.append(J); wt.append(W)
        tris.append(I + base)
        base += len(P)
    m = Mesh()
    m.pos, m.nrm, m.uv = np.concatenate(pos), np.concatenate(nrm), np.concatenate(uv)
    m.joints, m.weights = np.concatenate(jt), np.concatenate(wt)
    m.tris = np.concatenate(tris)
    return m, canvas


# ------------------------------------------------------------------------------------------
# Decimation: quadric error metric, half-edge collapses (v moves onto u, no new positions).
#
# Vertices ("wedges") are welded by position; a triangle corner keeps its wedge, so UV and
# normal seams survive. A collapse v -> u remaps each wedge of v to the wedge of u it shares a
# triangle with across the edge; it is refused when that map is incomplete or ambiguous (v on
# a seam the edge does not follow), when it would move a border, break the link condition or
# flip a triangle.
# Collapses that join vertices skinned to different virtual bones come second: only once no
# other collapse is left (the floor), and their cost adds how far the removed vertex moves
# when it takes the kept one's skin, over the sampled frames (skin: virtual bone -> (F, 4, 4)
# matrices; without it they stay refused).

def weld(m, vb):
    """Same mesh with every triangle corner moved to one wedge per (position, virtual bone,
    material batch): UV and colour seams inside a batch close, so the decimator can collapse
    across them (far LODs: the texture smears a little along the old seams, unseen at range)."""
    key = np.round(m.pos * 1024).astype(np.int64)
    vm = m.vmat if hasattr(m, 'vmat') else [0] * len(m.pos)
    rep, first = [0] * len(m.pos), {}
    for w in range(len(m.pos)):
        k = (int(key[w][0]), int(key[w][1]), int(key[w][2]), vb[w], int(vm[w]))
        rep[w] = first.setdefault(k, w)
    r = Mesh()
    for f in ('pos', 'nrm', 'uv', 'joints', 'weights', 'vmat', 'col', 'texel'):
        if hasattr(m, f): setattr(r, f, getattr(m, f))
    r.tris = np.array([[rep[w] for w in t] for t in m.tris], np.int64)
    return r


def decimate(m, target, vb, skin=None, seam=None):
    key = np.round(m.pos * 1024).astype(np.int64)
    _, wpos, = np.unique(key, axis=0, return_inverse=True)[:2]
    wpos = wpos.reshape(-1)
    npos = int(wpos.max()) + 1
    P = np.zeros((npos, 3))
    P[wpos] = m.pos
    tris = [list(t) for t in m.tris]
    alive = [True] * len(tris)
    ptris = [set() for _ in range(npos)]
    for ti, t in enumerate(tris):
        a, b, c = (wpos[w] for w in t)
        if a == b or b == c or a == c:
            alive[ti] = False
            continue
        for w in t:
            ptris[wpos[w]].add(ti)
    Q = np.zeros((npos, 4, 4))

    def plane(t):
        a, b, c = (P[wpos[w]] for w in t)
        n = np.cross(b - a, c - a)
        ar = np.linalg.norm(n)
        if ar < 1e-12:
            return None, 0
        n = n / ar
        return np.append(n, -n.dot(a)), ar

    for ti, t in enumerate(tris):
        if not alive[ti]:
            continue
        pl, ar = plane(t)
        if pl is None:
            continue
        K = np.outer(pl, pl) * ar
        for w in t:
            Q[wpos[w]] += K
    # Border edges get a perpendicular constraint plane so they keep their shape.
    def edge_tris(a, b):
        return ptris[a] & ptris[b]

    # With seam (a class per vertex): the points between triangles of different classes never
    # move, so every region keeps its outline (a window cannot shrink away).
    locked = [False] * npos
    if seam is not None:
        for p in range(npos):
            cls = {seam[w] for ti in ptris[p] for w in tris[ti] if wpos[w] == p}
            if len(cls) > 1:
                locked[p] = True
    for p in range(npos):
        for ti in ptris[p]:
            for w in tris[ti]:
                x = wpos[w]
                if x > p and len(edge_tris(p, x)) == 1:
                    pl, _ = plane(tris[ti])
                    e = P[x] - P[p]
                    n = np.cross(e, pl[:3])
                    ln = np.linalg.norm(n)
                    if ln < 1e-12:
                        continue
                    n /= ln
                    bp = np.append(n, -n.dot(P[p]))
                    K = np.outer(bp, bp) * (e.dot(e)) * 10
                    Q[p] += K; Q[x] += K
    ver = [0] * npos
    dead = [False] * npos
    area = [0.0] * npos
    for ti, t in enumerate(tris):
        if alive[ti]:
            ar = plane(t)[1]
            for w in t:
                area[wpos[w]] += ar
    serr = {}
    floor = False

    def skin_err(p, a, b):
        # squared distance between p skinned by a and by b, worst sampled frame
        k = (p, a, b)
        if k not in serr:
            h = np.append(P[p], 1)
            d = (skin[a] - skin[b]) @ h
            serr[k] = float((d[:, :3] ** 2).sum(1).max())
        return serr[k]
    PL = P.tolist()

    def tri_normal(a, b, c):
        ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
        vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
        return (uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx)

    def neighbours(p):
        s = set()
        for ti in ptris[p]:
            for w in tris[ti]:
                s.add(wpos[w])
        s.discard(p)
        return s

    def is_border(p):
        return any(len(edge_tris(p, x)) == 1 for x in neighbours(p))

    def try_collapse(v, u, apply):
        if locked[v]:
            return None
        shared = edge_tris(v, u)
        if not shared:
            return None
        # border: v on a border may only slide along a border edge
        if len(shared) == 1:
            if not is_border(v):
                return None
        elif is_border(v):
            return None
        if len(shared) > 2:
            return None
        # link condition
        common = neighbours(v) & neighbours(u)
        if len(common) != len(shared):
            return None
        wmap = {}
        moved = 0.0
        for ti in shared:
            t = tris[ti]
            wv = next(w for w in t if wpos[w] == v)
            wu = next(w for w in t if wpos[w] == u)
            if wmap.get(wv, wu) != wu:
                return None
            if vb[wv] != vb[wu]:
                if skin is None:
                    return None
                moved = max(moved, skin_err(v, vb[wv], vb[wu]))
            wmap[wv] = wu
        for ti in ptris[v]:
            for w in tris[ti]:
                if wpos[w] == v and w not in wmap:
                    return None
        # flips
        for ti in ptris[v]:
            if ti in shared:
                continue
            t = tris[ti]
            a, b, c = (PL[wpos[w]] for w in t)
            n0 = tri_normal(a, b, c)
            a, b, c = (PL[u] if wpos[w] == v else PL[wpos[w]] for w in t)
            n1 = tri_normal(a, b, c)
            l0 = math.sqrt(n0[0] ** 2 + n0[1] ** 2 + n0[2] ** 2)
            l1 = math.sqrt(n1[0] ** 2 + n1[1] ** 2 + n1[2] ** 2)
            if l1 < 1e-9 * max(l0, 1e-9) or n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2] < 0.3 * l0 * l1:
                return None
        h = np.append(P[u], 1)
        cost = h.dot(Q[v] + Q[u]).dot(h)
        cost = (1 if moved and not floor else 0, cost + moved * area[v])
        if not apply:
            return cost
        for ti in shared:
            alive[ti] = False
            for w in tris[ti]:
                ptris[wpos[w]].discard(ti)
        for ti in list(ptris[v]):
            tris[ti] = [wmap[w] if wpos[w] == v else w for w in tris[ti]]
            ptris[u].add(ti)
        ptris[v] = set()
        Q[u] += Q[v]
        area[u] += area[v]
        dead[v] = True
        return len(shared)

    heap = []
    def push(p):
        for x in neighbours(p):
            for a, b in ((p, x), (x, p)):
                c = try_collapse(a, b, False)
                if c is not None:
                    heapq.heappush(heap, (c, a, b, ver[a], ver[b]))
    for p in range(npos):
        push(p)
    ntris = sum(alive)
    while ntris > target:
        if not heap or (heap[0][0][0] and not floor):
            # Collapses only get pushed for the neighbourhood of the last one: an edge refused
            # earlier (link, flip) may have become legal elsewhere, look again. Past the floor
            # the cross-bone collapses join the others in one cost order.
            floor = bool(heap)
            heap = []
            for p in range(npos):
                if not dead[p] and ptris[p]:
                    push(p)
            if not heap:
                break
        c, a, b, va, vbv = heapq.heappop(heap)
        if dead[a] or dead[b] or ver[a] != va or ver[b] != vbv:
            continue
        gone = try_collapse(a, b, True)
        if gone is None:
            continue
        ntris -= gone
        # Only the quadric of b changed: edges elsewhere keep their cost, and whether they are
        # still legal is checked again when they come out of the heap.
        ver[b] += 1
        push(b)
    out = [tris[ti] for ti in range(len(tris)) if alive[ti]]
    used = sorted({w for t in out for w in t})
    remap = {w: i for i, w in enumerate(used)}
    r = Mesh()
    idx = np.array(used)
    r.pos, r.nrm, r.uv = m.pos[idx], m.nrm[idx], m.uv[idx]
    r.joints, r.weights = m.joints[idx], m.weights[idx]
    if hasattr(m, 'vmat'):                                 # --materials: batch and colour per vertex
        r.vmat, r.col, r.texel = m.vmat[idx], m.col[idx], m.texel
    r.tris = np.array([[remap[w] for w in t] for t in out], np.int64)
    r.vb = [vb[w] for w in used]
    return r


# ------------------------------------------------------------------------------------------
# Skinning

def virtual_bones(m):
    """Top-2 joints per vertex, weight of the first quantized to quarters: (a, b, q) means
    q/4 * skin[a] + (4-q)/4 * skin[b]; a single joint is (a, a, 4)."""
    out = []
    for J, W in zip(m.joints, m.weights):
        o = np.argsort(-W, kind='stable')
        a, b = int(J[o[0]]), int(J[o[1]])
        wa, wb = W[o[0]], W[o[1]]
        q = int(round(4 * wa / (wa + wb))) if wb > 0 else 4
        if q >= 4:
            out.append((a, a, 4))
        elif q <= 0:
            out.append((b, b, 4))
        else:
            out.append((a, b, q) if a < b else (b, a, 4 - q))
    return out


class Skeleton:
    """Joints in parent-before-child order. parent[i] = joint index or -1 (then the parent is
    the constant root matrix). Matrices are 4x4 float64 (column vectors)."""

    def __init__(self, g):
        j = g.j
        if not j.get('skins'):                             # static: one identity joint
            self.nodes, self.remap, self.parent = [None], {0: 0}, [-1]
            self.root, self.invbind = np.eye(4), np.array([np.eye(4)])
            self.rest = [(np.zeros(3), np.array([0.0, 0.0, 0.0, 1.0]))]
            return
        skin = j['skins'][0]
        nodes = skin['joints']
        par = {}
        for i, n in enumerate(j['nodes']):
            for c in n.get('children', []):
                par[c] = i
        jset = set(nodes)
        order, seen = [], set()

        def visit(n):
            if n in seen:
                return
            if par.get(n) in jset:
                visit(par[n])
            seen.add(n)
            order.append(n)
        for n in nodes:
            visit(n)
        self.nodes = order
        self.remap = {nodes.index(n): k for k, n in enumerate(order)}   # skin index -> ours
        idx = {n: k for k, n in enumerate(order)}
        self.parent = [idx.get(par.get(n), -1) for n in order]
        roots = {par.get(n) for k, n in enumerate(order) if self.parent[k] < 0}
        if len(roots) != 1:
            sys.exit('k64model: skeleton has several roots')
        top = roots.pop()
        R = np.eye(4)
        while top is not None:
            R = node_local(j['nodes'][top]) @ R
            top = par.get(top)
        self.root = R
        ib = g.acc(skin['inverseBindMatrices']).reshape(-1, 4, 4).transpose(0, 2, 1)
        self.invbind = np.array([ib[nodes.index(n)] for n in order])
        self.rest = []
        for n in order:
            nd = j['nodes'][n]
            if 'matrix' in nd:
                sys.exit('k64model: joint with a matrix transform (not TRS)')
            s = np.array(nd.get('scale', [1, 1, 1]))
            if np.abs(s - 1).max() > 1e-3:
                sys.exit('k64model: joint %s has a rest scale (not supported)' % nd.get('name'))
            self.rest.append((np.array(nd.get('translation', [0, 0, 0]), np.float64),
                              np.array(nd.get('rotation', [0, 0, 0, 1]), np.float64)))

    def sample(self, g, anim, fps):
        """Local (t, q) per frame and joint: arrays (F, J, 3) and (F, J, 4)."""
        j = g.j
        a = j['animations'][anim]
        idx = {n: k for k, n in enumerate(self.nodes)}
        dur = 0
        chans = []
        for ch in a['channels']:
            n = ch['target'].get('node')
            path = ch['target']['path']
            if n not in idx:
                continue
            smp = a['samplers'][ch['sampler']]
            ti, to = g.acc(smp['input']), g.acc(smp['output'])
            interp = smp.get('interpolation', 'LINEAR')
            if interp == 'CUBICSPLINE':
                to = to.reshape(len(ti), 3, -1)[:, 1]
            dur = max(dur, ti[-1])
            if path == 'scale':
                if np.abs(to - 1).max() > 1e-2:
                    sys.exit('k64model: animated scale (not supported)')
                continue
            chans.append((idx[n], path, ti, to, interp))
        nf = max(1, int(round(dur * fps)))
        T = np.array([[t for t, _ in self.rest]] * nf)
        Qr = np.array([[q for _, q in self.rest]] * nf)
        for k, path, ti, to, interp in chans:
            for f in range(nf):
                t = f / fps
                i = int(np.searchsorted(ti, t, side='right')) - 1
                if i < 0:
                    v = to[0]
                elif i >= len(ti) - 1:
                    v = to[-1]
                else:
                    u = (t - ti[i]) / (ti[i + 1] - ti[i]) if interp != 'STEP' else 0
                    a0, a1 = to[i], to[i + 1]
                    if path == 'rotation' and a0.dot(a1) < 0:
                        a1 = -a1
                    v = a0 * (1 - u) + a1 * u
                    if path == 'rotation':
                        v = v / np.linalg.norm(v)
                if path == 'rotation':
                    Qr[f, k] = v
                else:
                    T[f, k] = v
        # each joint's quaternions on one hemisphere frame to frame (the runtime nlerps)
        for k in range(len(self.nodes)):
            for f in range(1, nf):
                if Qr[f, k].dot(Qr[f - 1, k]) < 0:
                    Qr[f, k] = -Qr[f, k]
        return T, Qr

    def skin_mats(self, T, Qr, root, invbind):
        G = []
        for k, p in enumerate(self.parent):
            L = np.eye(4)
            L[:3, :3] = quat_matrix(Qr[k])
            L[:3, 3] = T[k]
            G.append((G[p] if p >= 0 else root) @ L)
        return [G[k] @ invbind[k] for k in range(len(G))]


def vb_matrix(S, v):
    a, b, q = v
    return S[a] * (q / 4) + S[b] * (1 - q / 4)


def pose_positions(pos, vbidx, vbs, S):
    M = np.array([vb_matrix(S, v) for v in vbs])
    h = np.concatenate([pos, np.ones((len(pos), 1))], 1)
    return np.einsum('nij,nj->ni', M[np.array(vbidx)], h)[:, :3]


# ------------------------------------------------------------------------------------------
# Command list: meshlets of <= 32 vertices, grouped by virtual bone

VCACHE = 32
OP_MTX, OP_VTX, OP_TRI, OP_LIGHT, OP_CULL, OP_RET = 0x11, 0x12, 0x13, 0x16, 0x18, 0x1A
MTX_LIGHTS = 1                          # MTX flag: the light block follows the matrix


def quad_affine(m, p, q, r, s):
    """The quad's attributes are one linear function over it: s's UV / colour as predicted from
    p, q, r (s - p in the q - p, r - p basis) within half a texel / a few colour steps. Such a
    quad sets w1 bit 30 too: kgfx's QUADTRAP piece may then draw it as two scanline-disjoint
    pieces whose planes come from either half (a non-affine quad would show a seam there)."""
    P = m.pos
    B = np.stack([P[q] - P[p], P[r] - P[p]], axis=1)
    k, *_ = np.linalg.lstsq(B, P[s] - P[p], rcond=None)
    if float(np.linalg.norm(B @ k - (P[s] - P[p]))) > 1e-3 * float(np.linalg.norm(P[s] - P[p])) + 1e-6:
        return False

    def ok(A, tol):
        A = np.asarray(A, dtype=np.float64)
        pred = A[p] + k[0] * (A[q] - A[p]) + k[1] * (A[r] - A[p])
        return float(np.max(np.abs(pred - A[s]))) <= tol
    if not ok(m.uv, 0.5 if getattr(m, 'texel', False) else 0.002):
        return False
    col = getattr(m, 'col', None)
    return col is None or ok(col, 6)


def quad_pairs(m):
    """--quads: {t: t + 1} for consecutive triangles (p, q, r), (p, r, s) that make a planar
    convex quad (the input order of a mesh exported from quads). Such a pair goes out as one
    TRI with w1 bit 31 set: kgfx's QUADDIAG piece may then draw it split along q-s instead,
    whichever diagonal spans fewer scanlines (any other kgfx ignores the bit)."""
    qp = {}
    if not getattr(m, 'quads', False):
        return qp
    T, P = m.tris, m.pos
    V = P.tolist()      # scalar maths: numpy on single 3-vectors is ~20x slower

    def cross(a, b, c):
        a, b, c = V[a], V[b], V[c]
        ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
        vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
        return uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
    t = 0
    while t + 1 < len(T):
        p, q, r = (int(v) for v in T[t])
        p2, r2, s = (int(v) for v in T[t + 1])
        if p2 == p and r2 == r and s not in (p, q, r):
            n = [cross(p, q, r), cross(p, r, s), cross(p, q, s), cross(q, r, s)]
            ln = [math.sqrt(x * x + y * y + z * z) for x, y, z in n]
            if min(ln) > 0 and all(n[0][0] * n[k][0] + n[0][1] * n[k][1] + n[0][2] * n[k][2] > 0.98 * ln[0] * ln[k]
                                   for k in (1, 2, 3)):
                qp[t] = t + 1
                if quad_affine(m, p, q, r, s):
                    m.qaffine = getattr(m, 'qaffine', set()) | {t}
                t += 2
                continue
        t += 1
    return qp


def chunk(m):
    nt = len(m.tris)
    qp = quad_pairs(m)
    vtris = [[] for _ in range(len(m.pos))]
    for ti, t in enumerate(m.tris):
        for v in t:
            vtris[v].append(ti)
    done = [False] * nt
    cen = m.pos[m.tris].mean(1)
    chunks = []
    nxt = 0
    while True:
        while nxt < nt and done[nxt]:
            nxt += 1
        if nxt >= nt:
            break
        verts, groups, tl = set(), set(), []
        cand = {nxt}
        while True:
            best, bs = None, None
            for ti in cand:
                new = [v for v in m.tris[ti] if v not in verts]
                if len(verts) + len(new) > VCACHE:
                    continue
                ng = len({m.vb[v] for v in new} - groups)
                score = (len(new) * 4 + ng * 6, ti)
                if bs is None or score < bs:
                    best, bs = ti, score
            if best is None and not cand and len(verts) + 3 <= VCACHE:
                # no neighbour left (unwelded or flat-shaded meshes): fill the cache with the
                # nearest triangle not done yet
                left = [t for t in range(nxt, nt) if not done[t]]
                if left:
                    c = cen[tl].mean(0)
                    best = min(left, key=lambda t: (len([v for v in m.tris[t] if v not in verts]),
                                                    float(((cen[t] - c) ** 2).sum()), t))
                    if len(verts) + len([v for v in m.tris[best] if v not in verts]) > VCACHE:
                        best = None
            if best is None:
                break
            take = [best]
            mate = qp.get(best, best - 1 if qp.get(best - 1) == best else None)
            if mate is not None and not done[mate]:
                if len(verts | set(int(v) for v in m.tris[best]) | set(int(v) for v in m.tris[mate])) <= VCACHE:
                    take.append(mate)   # the quad's other half, right after it
            for t1 in take:
                done[t1] = True
                tl.append(t1)
                cand.discard(t1)
                for v in m.tris[t1]:
                    if v not in verts:
                        verts.add(v)
                        groups.add(m.vb[v])
                        for t2 in vtris[v]:
                            if not done[t2]:
                                cand.add(t2)
        chunks.append((tl, verts))
    m.qpairs = qp
    return chunks


def order_chunks(m, chunks):
    """Chunk order and virtual-bone group order inside each chunk, so that a chunk starts
    with the group the previous one ended with (one MTX + LIGHT less): greedy, the next chunk
    contains the current group, and the group a chunk ends with is the one most of the chunks
    left contain."""
    groups = [sorted({m.vb[v] for v in verts}) for _, verts in chunks]
    left = set(range(len(chunks)))
    cnt = Counter(g for gs in groups for g in gs)
    cur, seq = None, []
    while left:
        cands = [c for c in left if cur in groups[c]] or list(left)

        def key(c):
            others = [g for g in groups[c] if g != cur]
            return (-max([cnt[g] for g in others] + [0]), len(groups[c]), c)
        c = min(cands, key=key)
        left.discard(c)
        for g in groups[c]:
            cnt[g] -= 1
        others = [g for g in groups[c] if g != cur]
        last = max(others, key=lambda g: (cnt[g], -g)) if others else cur
        order = ([cur] if cur in groups[c] else []) + [g for g in others if g != last]
        if last != cur:
            order.append(last)
        seq.append((chunks[c], order))
        cur = order[-1]
    return seq


def build_cmds(m, chunks, flip, vout=None, tri_key=None, key_cmds=None, cull_min=0):
    """vout: vertex output list to continue (--materials: one vertex buffer, one list per batch).
    tri_key / key_cmds (k64world lightmap patches): each chunk's triangles are ordered by tri_key(ti)
    (the key the previous chunk ended with first) and key_cmds(key) is inserted before the first
    triangle of every run of one key, so several keys share one vertex load.
    cull_min > 0 (a list of more than one chunk): after a chunk's vertex load, a CULL over its slots
    skips its triangles when they all lie outside one frustum plane, if at least cull_min triangle
    units are in the skipped range. The range ends before the last key run's commands, which then come
    whole (key_cmds(key, True)): the state a skipped chunk would have set is set anyway, and the last
    run's triangles (outside that plane too) are rejected one by one."""
    cmds = []
    vout = [] if vout is None else vout
    cur = None
    ckey = [None]
    cull_ok = cull_min > 0 and len(chunks) > 1
    for (tl, verts), order in order_chunks(m, chunks):
        if tri_key is not None:
            tl = sorted(tl, key=lambda t: (tri_key(t) != ckey[0], tri_key(t)))
        byvb = {}
        for v in sorted(verts):
            byvb.setdefault(m.vb[v], []).append(v)
        slot = {}
        for g in order:
            vs = byvb[g]
            if g != cur:
                cmds.append((OP_MTX << 24 | MTX_LIGHTS, g))   # matrix + light block
                cur = g
            dest = len(slot)
            cmds.append(((OP_VTX << 24) | (dest << 16) | (len(vs) << 8), len(vout) * 16))
            for v in vs:
                slot[v] = len(slot)
                vout.append(v)
        def ref(ti):
            a, b, c = (0x20 + slot[v] * 5 for v in m.tris[ti])   # K64_KGFX_VREF
            return (a, c, b) if flip else (a, b, c)
        qp = getattr(m, 'qpairs', {})
        qa = getattr(m, 'qaffine', set())
        inl = set(tl)
        units = []          # (refs, refs of the quad's second half or None, affine)
        for ti in tl:
            if ti in qp and qp[ti] in inl:
                r1, r2 = ref(ti), ref(qp[ti])
                # (p, q, r) + (p, r, s); flipped they are (p, r, q) + (p, s, r): second first
                units.append(((r2, r1) if flip else (r1, r2)) + (ti in qa, tri_key(ti) if tri_key else None))
            elif not (qp.get(ti - 1) == ti and ti - 1 in inl):
                units.append((ref(ti), None, False, tri_key(ti) if tri_key else None))
        # CULL range: every unit, or (keys) the units before the last key run when that run sets its state
        cpos, last_run = None, None
        if cull_ok and units:
            nr = len(units)
            if tri_key is not None:
                j = len(units) - 1
                while j > 0 and units[j - 1][3] == units[-1][3]:
                    j -= 1
                if j > 0 or units[0][3] != ckey[0]:
                    nr, last_run = j, j
            if nr >= cull_min:
                cpos = len(cmds)
                cmds.append((OP_CULL << 24, (1 << len(slot)) - 1 if len(slot) < 32 else 0xFFFFFFFF))
            else:
                last_run = None
        singles = []
        for ui, (r1, r2, aff, k) in enumerate(units):
            if tri_key is not None and k != ckey[0]:
                if singles:
                    a, b, c = singles[0]
                    cmds.append(((OP_TRI << 24) | (a << 16) | (b << 8) | c, 0))
                    singles = []
                if cpos is not None and ui == last_run:
                    cmds[cpos] = (cmds[cpos][0] | (len(cmds) - cpos - 1), cmds[cpos][1])
                    cpos = None
                    cmds += key_cmds(k, True)
                else:
                    cmds += key_cmds(k)
                ckey[0] = k
            if r2 is not None:
                a, b, c = r1
                d, e, f = r2
                cmds.append(((OP_TRI << 24) | (a << 16) | (b << 8) | c,
                             ((0xC1 if aff else 0x81) << 24) | (d << 16) | (e << 8) | f))   # bit 31: quad, 30: affine
            else:
                singles.append(r1)
            if len(singles) == 2:
                (a, b, c), (d, e, f) = singles
                cmds.append(((OP_TRI << 24) | (a << 16) | (b << 8) | c,
                             (1 << 24) | (d << 16) | (e << 8) | f))
                singles = []
        if singles:
            a, b, c = singles[0]
            cmds.append(((OP_TRI << 24) | (a << 16) | (b << 8) | c, 0))
        if cpos is not None:                # no closing key run: the range is the whole chunk
            cmds[cpos] = (cmds[cpos][0] | (len(cmds) - cpos - 1), cmds[cpos][1])
    cmds.append((OP_RET << 24, 0))
    return cmds, vout


def pack_normal(n):
    def tc(v, lo, hi):
        i = int(v)
        return lo if i < lo else hi if i > hi else i
    nx, ny, nz = tc(n[0] * 15.5, -16, 15), tc(n[1] * 31.5, -32, 31), tc(n[2] * 15.5, -16, 15)
    return ((nx & 31) << 11) | ((ny & 63) << 5) | (nz & 31)


# ------------------------------------------------------------------------------------------
# Multi-material models (--materials): one texture per batch instead of one atlas.
#
# A batch is every primitive that uses the same (image, format, mips): all the untextured
# materials are ONE flat batch. The base colour factor (times COLOR_0 if present) goes into the vertex colours, so
# materials that share a texture share a batch. Each batch gets its own command lists (per LOD)
# and the runtime switches texture + render mode between them (k64_model_draw_mats).

MAT_TEXTURED, MAT_WRAP, MAT_EXTERN = 1, 2, 4   # material flags (include/k64/model.h)
FMT_BITS = {'rgba32': 32, 'rgba16': 16, 'yuv16': 16, 'ci4': 4, 'ci8': 8, 'ci4ia': 4, 'ci8ia': 8,
            'i4': 4, 'i8': 8, 'ia4': 4, 'ia8': 8, 'ia16': 16}


def parse_mat_fmt(s):
    """'default=ci8,Brick=rgba16+mips,Road=ci8+split,2=ia8' -> {key: (format, mips, split)};
    key = glTF material name or index."""
    out = {'default': ('ci8', False, False)}
    for part in filter(None, (s or '').split(',')):
        k, v = part.split('=')
        f, *opts = v.split('+')
        if f not in FMT_BITS or set(opts) - {'mips', 'split'}:
            sys.exit('k64model: --mat-fmt: unknown format %s' % v)
        if 'split' in opts and f == 'yuv16':
            sys.exit('k64model: --mat-fmt: yuv16 cannot be split')
        out[k.strip()] = (f, 'mips' in opts, 'split' in opts)
    return out


def tile_bytes(iw, ih, fmt, levels=1):
    """TMEM bytes of a tile of iw x ih texels with `levels` mip levels."""
    bits = FMT_BITS[fmt]
    align = 16 if fmt in ('rgba32', 'yuv16') else 8
    total = 0
    for _ in range(levels):
        total += (((iw * bits + 7) // 8 + align - 1) // align * align) * ih
        iw, ih = max(1, iw // 2), max(1, ih // 2)
    return total


def plan_tiles(W, H, fmt, mips):
    """Tile size for a W x H texture: (iw, ih) image texels, stepping iw - 1 / ih - 1 so each
    tile repeats its neighbour's first row and column (seamless bilinear). Fewest tiles wins,
    then the squarest. With mips the sides are powers of two and three levels must fit."""
    limit = 2048 if fmt.startswith('ci') else 4096
    levels = 3 if mips else 1
    best = None
    pot = [1 << i for i in range(1, 11)]
    for ih in (pot if mips else range(2, min(H + 1, 1024) + 1)):
        for iw in (pot if mips else range(2, min(W + 1, 1024) + 1)):
            if tile_bytes(iw, ih, fmt, levels) > limit:
                break
            nx, ny = -(-W // (iw - 1)), -(-H // (ih - 1))
            score = (nx * ny, abs(iw - ih), iw)
            if best is None or score < best[0]:
                best = (score, iw, ih, nx, ny)
    if best is None:
        sys.exit('k64model: +split: no tile of %s fits TMEM' % fmt)
    return best[1:]


def split_edge(a, b, axis, line):
    """Point where the segment a-b crosses `line` on attribute `axis`; vertices are
    (attributes, {joint: weight})."""
    t = (line - a[0][axis]) / (b[0][axis] - a[0][axis])
    p = a[0] + (b[0] - a[0]) * t
    p[axis] = line
    jw = {j: w * (1 - t) for j, w in a[1].items()}
    for j, w in b[1].items():
        jw[j] = jw.get(j, 0.0) + w * t
    return p, jw


def split_poly(poly, axis, line):
    """Convex polygon -> the parts below and above `line`."""
    lo, hi = [], []
    for i, a in enumerate(poly):
        b = poly[(i + 1) % len(poly)]
        da, db = a[0][axis] - line, b[0][axis] - line
        if da <= 0:
            lo.append(a)
        if da >= 0:
            hi.append(a)
        if da * db < 0:
            x = split_edge(a, b, axis, line)
            lo.append(x)
            hi.append(x)
    return lo, hi


def tile_lines(v0, v1, size, step, n):
    """Tile boundaries strictly inside v0..v1 (every repeat of the texture)."""
    out = []
    for k in range(math.floor(v0 / size), math.floor(v1 / size) + 1):
        out += [k * size + c * step for c in range(n)]
    return [x for x in out if v0 + 1e-6 < x < v1 - 1e-6]


def tile_cell(v, size, step, n):
    """(tile index, origin of the tile in unwrapped texels) of the texel coordinate v."""
    k = math.floor(v / size)
    c = min(int((v - k * size) / step), n - 1)
    return c, k * size + c * step


def apply_splits(m, batches):
    """Cuts the triangles of every '+split' batch at its tile boundaries and gives each tile
    used its own batch and texture: full resolution, every tile fits TMEM. Cuts land at the
    same points on both sides of an edge, so no cracks. Returns the new batch list."""
    from PIL import Image
    tb = m.vmat[m.tris[:, 0]]
    out, remap, keep = [], {}, np.zeros(len(m.tris), bool)
    ATTR = ('pos', 'nrm', 'uv', 'col')
    added = {k: [] for k in ATTR + ('jw', 'vmat')}
    new_tris = []
    base = len(m.pos)
    for b, bt in enumerate(batches):
        if not bt.get('split'):
            remap[b] = len(out)
            out.append(bt)
            keep |= tb == b
            continue
        W, H = bt['size']
        rows = bt['split'] == 'rows'
        if rows:
            # power-of-two width: tiles of whole rows, repeated across by the hardware (S wrap),
            # so the triangles are cut only along T
            limit = 2048 if bt['fmt'].startswith('ci') else 4096
            ih = 2
            while ih * 2 <= 1024 and tile_bytes(W, ih * 2, bt['fmt'], 1) <= limit:
                ih *= 2
            iw, nx, ny = W, 1, -(-H // (ih - 1))
        else:
            iw, ih, nx, ny = plan_tiles(W, H, bt['fmt'], bt['mips'])
        px, py = iw - 1, ih - 1
        idx = m.tris[tb == b]
        st = m.uv[idx.reshape(-1)]
        repeat = bool(st.min() < -1e-3 or (st.max(0) > np.array([W, H]) + 1e-3).any())
        arr = np.asarray(bt['img'])
        tiles, seen = {}, {}
        for tri in idx:
            poly = [(np.concatenate([m.pos[v], m.nrm[v], m.uv[v], m.col[v].astype(np.float64)]),
                     {int(j): float(w) for j, w in zip(m.joints[v], m.weights[v]) if w > 0}) for v in tri]
            pieces = [poly]
            for axis, size, step, n in ((6, W, px, nx), (7, H, py, ny)):
                if rows and axis == 6:
                    continue
                vals = [p[0][axis] for p in poly]
                for line in tile_lines(min(vals), max(vals), size, step, n):
                    nxt = []
                    for pc in pieces:
                        nxt += [x for x in split_poly(pc, axis, line) if len(x) >= 3]
                    pieces = nxt
            for pc in pieces:
                cs = sum(p[0][6] for p in pc) / len(pc)
                ct = sum(p[0][7] for p in pc) / len(pc)
                if rows:                         # whole periods off S: the tile wraps it
                    cx, ox = 0, math.floor(min(p[0][6] for p in pc) / W) * W
                else:
                    cx, ox = tile_cell(cs, W, px, nx)
                cy, oy = tile_cell(ct, H, py, ny)
                tile = tiles.setdefault((cy, cx), len(tiles))
                ids = []
                for a, jw in pc:
                    p = a.copy()
                    p[6] -= ox
                    p[7] -= oy
                    p[6:8] = np.clip(p[6:8], 0, [1023.9 if rows else px, py])
                    n3 = p[3:6]
                    p[3:6] = n3 / max(np.linalg.norm(n3), 1e-12)
                    key = (tile, tuple(np.round(p[:3] * 1e4).astype(np.int64)), tuple(np.round(p[3:6] * 1e3).astype(np.int64)),
                           tuple(np.round(p[6:8] * 1e3).astype(np.int64)), tuple(np.round(p[8:]).astype(np.int64)),
                           tuple(sorted((j, round(w, 3)) for j, w in jw.items())))
                    i = seen.get(key)
                    if i is None:
                        i = seen[key] = base + len(added['vmat'])
                        added['pos'].append(p[:3]); added['nrm'].append(p[3:6]); added['uv'].append(p[6:8])
                        added['col'].append(p[8:]); added['jw'].append(jw); added['vmat'].append(tile + 1000000 * (b + 1))
                    ids.append(i)
                for k in range(1, len(ids) - 1):
                    if len({ids[0], ids[k], ids[k + 1]}) == 3:
                        new_tris.append((ids[0], ids[k], ids[k + 1]))
        # one texture per tile used; neighbours supply the shared row / column
        order = sorted(tiles)
        renum = {tiles[k]: i for i, k in enumerate(order)}
        first = len(out)
        for (cy, cx) in order:
            xs = np.arange(iw) + cx * px
            ys = np.arange(ih) + cy * py
            xs = xs % W if repeat or rows else np.minimum(xs, W - 1)
            ys = ys % H if repeat else np.minimum(ys, H - 1)
            im = Image.fromarray(arr[ys][:, xs], 'RGBA')
            out.append(dict(img=im, fmt=bt['fmt'], mips=bt['mips'], flags=MAT_TEXTURED | (MAT_WRAP if rows else 0),
                            size=(iw, ih), name='%s#%d,%d' % (bt['name'], cx, cy)))
        added['vmat'] = [first + renum[v % 1000000] if v // 1000000 == b + 1 else v for v in added['vmat']]
        print('k64model: texture %s %dx%d %s: %d tiles of %dx%d (%d used), no downscale'
              % (bt['name'], W, H, bt['fmt'], nx * ny, iw, ih, len(order)))
    if len(out) > 512:
        sys.exit('k64model: %d batches (most is 512, K64_MODEL_MAT_MAX)' % len(out))
    vm = np.array([remap.get(int(v), 0) for v in m.vmat], np.int64)
    n_new = len(added['vmat'])
    if n_new:
        jt = np.zeros((n_new, 4), np.int64)
        wt = np.zeros((n_new, 4))
        for i, jw in enumerate(added['jw']):
            top = sorted(jw.items(), key=lambda x: (-x[1], x[0]))[:4]
            s = sum(w for _, w in top) or 1.0
            for k, (j, w) in enumerate(top):
                jt[i, k], wt[i, k] = j, w / s
        m.pos = np.concatenate([m.pos, np.array(added['pos'])])
        m.nrm = np.concatenate([m.nrm, np.array(added['nrm'])])
        m.uv = np.concatenate([m.uv, np.array(added['uv'])])
        m.col = np.concatenate([m.col, np.clip(np.round(np.array(added['col'])), 0, 255).astype(np.uint8)])
        m.joints = np.concatenate([m.joints, jt])
        m.weights = np.concatenate([m.weights, wt])
        vm = np.concatenate([vm, np.array(added['vmat'], np.int64)])
    tris = m.tris[keep]
    if new_tris:
        tris = np.concatenate([tris, np.array(new_tris, np.int64)])
    # drop the vertices only the cut triangles used
    used, inv = np.unique(tris, return_inverse=True)
    m.tris = inv.reshape(-1, 3)
    for k in ('pos', 'nrm', 'uv', 'col', 'joints', 'weights'):
        setattr(m, k, getattr(m, k)[used])
    m.vmat = vm[used]
    return out


def tex_fit(w, h, fmt):
    """Largest size (both sides halved together, aspect kept) whose level 0 fits TMEM:
    4 KB, 2 KB for CI (the palette takes the other half)."""
    bits = FMT_BITS[fmt]
    align = 16 if fmt in ('rgba32', 'yuv16') else 8
    limit = 2048 if fmt.startswith('ci') else 4096
    while (((w * bits + 7) // 8 + align - 1) // align * align) * h > limit:
        w, h = max(1, w // 2), max(1, h // 2)
    return w, h


def load_mats(g, fmts):
    """Like load(), but per-material textures. Returns (mesh, batches): batches are dicts
    {img: PIL RGBA or None, fmt, mips, flags, size}; mesh.vmat = batch per vertex, mesh.col =
    RGBA8 vertex colours (base colour factor), mesh.uv in texels of the batch's texture."""
    from PIL import Image
    j = g.j
    static = not j.get('skins')
    par = {c: i for i, n in enumerate(j['nodes']) for c in n.get('children', [])}

    def world(i):
        M = np.eye(4)
        while i is not None:
            M = node_local(j['nodes'][i]) @ M
            i = par.get(i)
        return M
    prims = []
    for ni, node in enumerate(j['nodes']):
        if 'mesh' not in node:
            continue
        for p in j['meshes'][node['mesh']]['primitives']:
            if p.get('mode', 4) == 4:
                prims.append((p, world(ni)))
    mats = j.get('materials', [])

    def mat_info(p):
        mi = p.get('material')
        mt = mats[mi] if mi is not None else {}
        pbr = mt.get('pbrMetallicRoughness', {})
        col = [srgb_to_byte(c) for c in pbr.get('baseColorFactor', [1, 1, 1, 1])[:3]] + [255]
        if 'baseColorTexture' in pbr and 'TEXCOORD_0' in p['attributes']:
            img = j['textures'][pbr['baseColorTexture']['index']]['source']
            f, mp, sp = fmts.get(mt.get('name')) or fmts.get(str(mi)) or fmts['default']
            return (img, f, mp, sp), col
        return None, col
    def pbr_lin(p):
        mi = p.get('material')
        mt = mats[mi] if mi is not None else {}
        return mt.get('pbrMetallicRoughness', {}).get('baseColorFactor', [1, 1, 1, 1])[:3]
    keys = {mat_info(p)[0] for p, _ in prims}
    names = {}                                  # batch key -> name of its first material
    for p, _ in prims:
        mi = p.get('material')
        names.setdefault(mat_info(p)[0], (mats[mi].get('name') if mi is not None else None) or str(mi))
    order = ([None] if None in keys else []) + sorted(keys - {None}, key=lambda k: (k[1], k[2], k[0]))
    bidx = {k: i for i, k in enumerate(order)}
    batches = []
    for k in order:
        if k is None:
            batches.append(dict(img=None, fmt='ci8', mips=False, flags=0, size=(0, 0)))
            continue
        im = g.image(k[0]).convert('RGBA')
        w, h = tex_fit(im.size[0], im.size[1], k[1])
        if k[3] and (w, h) != im.size:           # +split: keeps its size, cut in tiles later
            batches.append(dict(img=im, fmt=k[1], mips=k[2], flags=MAT_TEXTURED, size=im.size, name=names[k], split=True))
            continue
        if (w, h) != im.size:
            print('k64model: warning: material texture %dx%d does not fit TMEM as %s: downscaled to %dx%d'
                  % (im.size[0], im.size[1], k[1], w, h), file=sys.stderr)
            im = im.resize((w, h), Image.LANCZOS)
        batches.append(dict(img=im, fmt=k[1], mips=k[2], flags=MAT_TEXTURED, size=(w, h), name=names[k]))

    pos, nrm, uv, jt, wt, tris, vcol, vmat = [], [], [], [], [], [], [], []
    base = 0
    for p, X in prims:
        a = p['attributes']
        P = g.acc(a['POSITION'])
        N = g.acc(a['NORMAL']) if 'NORMAL' in a else None
        I = g.acc(p['indices']).astype(np.int64).reshape(-1, 3) if 'indices' in p else np.arange(len(P)).reshape(-1, 3)
        if static:
            J = np.zeros((len(P), 4), np.int64)
            W = np.zeros((len(P), 4)); W[:, 0] = 1
            P = P.astype(np.float64) @ X[:3, :3].T + X[:3, 3]
            if N is not None:
                N = N.astype(np.float64) @ np.linalg.inv(X[:3, :3])
            if np.linalg.det(X[:3, :3]) < 0:
                I = I[:, [0, 2, 1]]
        else:
            J = g.acc(a['JOINTS_0']).astype(np.int64)
            W = g.acc(a['WEIGHTS_0']).astype(np.float64)
        key, col = mat_info(p)
        b = bidx[key]
        vc = np.tile(np.array(col, np.uint8), (len(P), 1))
        if 'COLOR_0' in a:
            # glTF vertex colours (linear) multiply the base colour factor
            C = np.clip(g.acc(a['COLOR_0'])[:, :3].astype(np.float64), 0, 1)
            lin = np.array(pbr_lin(p), np.float64)
            vc[:, :3] = [[srgb_to_byte(x) for x in row] for row in C * lin]
        if key is not None:
            bt = batches[b]
            w, h = bt['size']
            T = g.acc(a['TEXCOORD_0'])
            if bt.get('split'):
                pass                             # unwrapped texels: apply_splits sorts it out
            elif not ((T >= 0) & (T <= 1)).all():
                if w & (w - 1) == 0 and h & (h - 1) == 0:
                    # repeat: keep the UVs (moved so the smallest is in 0..1: the tile wraps them)
                    T = T - np.floor(T.min(0))
                    bt['flags'] |= MAT_WRAP
                    if (T.max(0) * [w, h] >= 1023).any():
                        print('k64model: warning: UVs repeat too far (s10.5 range): clamped', file=sys.stderr)
                else:
                    mn, mx = T[I].min(1), T[I].max(1)
                    nrep = int((np.floor(mn) + 1 < mx - 1e-6).any(1).sum())
                    if nrep:
                        print('k64model: warning: %d triangles cross a texture repeat of a %dx%d texture '
                              '(not a power of two: no hardware repeat)' % (nrep, w, h), file=sys.stderr)
                    T = np.where((T >= 0) & (T <= 1), T, T - np.floor(T))
            S = T * [w, h] if bt.get('split') else np.clip(T * [w, h], -1023.9, 1023.9)
        else:
            S = np.zeros((len(P), 2))
        if N is None:
            N = np.zeros_like(P)
            fn = np.cross(P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]])
            for c in range(3):
                np.add.at(N, I[:, c], fn)
        N = N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-12)
        pos.append(P); nrm.append(N); uv.append(S); jt.append(J); wt.append(W)
        vcol.append(vc); vmat.append(np.full(len(P), b, np.int64))
        tris.append(I + base)
        base += len(P)
    m = Mesh()
    m.pos, m.nrm, m.uv = np.concatenate(pos), np.concatenate(nrm), np.concatenate(uv)
    m.joints, m.weights = np.concatenate(jt), np.concatenate(wt)
    m.tris = np.concatenate(tris)
    m.col, m.vmat, m.texel = np.concatenate(vcol), np.concatenate(vmat), True
    if any(bt.get('split') for bt in batches):
        batches = apply_splits(m, batches)
    return m, batches


def chunk_seq(m):
    """--painter: chunks that keep the triangle order (farthest first): a new vertex load only
    when the next triangle's vertices no longer fit."""
    chunks, verts, tl = [], set(), []
    for ti, t in enumerate(m.tris):
        new = {int(v) for v in t} - verts
        if len(verts) + len(new) > VCACHE:
            chunks.append((tl, verts))
            verts, tl, new = set(), [], {int(v) for v in t}
        verts |= new
        tl.append(ti)
    if tl:
        chunks.append((tl, verts))
    m.qpairs = {}
    return chunks


def painter_views(spec):
    """--painter "ox,oy,oz,ry/...": camera poses of the model (camera = T(o) Ry(ry) model,
    metres and radians, camera looking down -z)."""
    out = []
    for s in spec.split('/'):
        v = [float(x) for x in s.split(',') if x.strip()]
        if len(v) != 4:
            sys.exit('k64model: --painter: each pose is ox,oy,oz,ry')
        out.append(v)
    return out


def painter_raster(pos, tris, view, W=320, H=240, fov=math.radians(60.0)):
    """Per pixel, the nearest front-facing triangle and the others under it in one view.
    Returns (edges: {(behind, front): pixels})."""
    ox, oy, oz, ry = view
    c, s = math.cos(ry), math.sin(ry)
    R = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
    P = pos @ R.T + np.array([ox, oy, oz])
    f = 1.0 / math.tan(fov / 2)
    asp = W / H
    t3 = P[tris]                                            # (n, 3, 3) camera space
    n = np.cross(t3[:, 1] - t3[:, 0], t3[:, 2] - t3[:, 0])
    front = (n * (-t3[:, 0])).sum(1) > 0                   # eye at the camera origin
    pix, iz, tid = [], [], []
    for ti in np.nonzero(front)[0]:
        v = t3[ti]
        if (v[:, 2] > -0.03).any():                         # near plane: skip (never on screen whole)
            continue
        w = -v[:, 2]
        sx = (v[:, 0] * f / asp / w * 0.5 + 0.5) * W
        sy = (0.5 - v[:, 1] * f / w * 0.5) * H
        x0, x1 = max(0, int(sx.min())), min(W - 1, int(sx.max()) + 1)
        y0, y1 = max(0, int(sy.min())), min(H - 1, int(sy.max()) + 1)
        if x0 > x1 or y0 > y1:
            continue
        xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        d = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0])
        if abs(d) < 1e-9:
            continue
        b1 = ((xs - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (ys - sy[0])) / d
        b2 = ((sx[1] - sx[0]) * (ys - sy[0]) - (xs - sx[0]) * (sy[1] - sy[0])) / d
        b0 = 1 - b1 - b2
        msk = (b0 >= 0) & (b1 >= 0) & (b2 >= 0)
        if not msk.any():
            continue
        inv = b0 / w[0] + b1 / w[1] + b2 / w[2]             # 1/depth, linear on screen
        pix.append((ys[msk].astype(np.int64) * W + xs[msk].astype(np.int64)))
        iz.append(inv[msk])
        tid.append(np.full(int(msk.sum()), ti))
    edges = Counter()
    if not pix:
        return edges
    pix, iz, tid = np.concatenate(pix), np.concatenate(iz), np.concatenate(tid)
    o = np.lexsort((-iz, pix))                              # by pixel, nearest first
    pix, tid = pix[o], tid[o]
    start = np.r_[0, np.nonzero(np.diff(pix))[0] + 1]
    end = np.r_[start[1:], len(pix)]
    for a0, a1 in zip(start, end):
        if a1 - a0 < 2:
            continue
        top = int(tid[a0])
        for t in set(int(x) for x in tid[a0 + 1:a1]):
            if t != top:
                edges[(t, top)] += 1
    return edges


PAINTER_SLACK = 6     # --painter: pixels a material run may get wrong to stay one batch


def painter_order(lods, batches, views):
    """--painter: one triangle order that is right for every camera pose (drawn without Z):
    per pixel of each pose the visible triangle goes after the ones it hides; a topological
    order of those constraints (cycles cut at the fewest pixels), keeping a material's
    triangles together while it can, farthest first otherwise. Batches become the runs of one
    material in that order (a material can come back in a later batch: texture shared)."""
    if len(lods) != 1:
        sys.exit('k64model: --painter needs a single level of detail (use --tris, not --lods)')
    m = lods[0]
    nt = len(m.tris)
    edges = Counter()
    for v in views:
        edges.update(painter_raster(m.pos, m.tris, v))
    succ = [dict() for _ in range(nt)]
    indeg = np.zeros(nt, dtype=np.int64)
    inw = np.zeros(nt, dtype=np.int64)
    for (a, b), w in edges.items():
        succ[a][b] = w
        indeg[b] += 1
        inw[b] += w
    tmat = m.vmat[m.tris[:, 0]]
    eye = -np.mean([np.array(v[:3]) for v in views], 0)    # rough eye for the tie-break
    dist = np.linalg.norm(m.pos[m.tris].mean(1) - eye, axis=1)
    placed = np.zeros(nt, dtype=bool)
    order, cut, cur = [], 0, -1
    ready = set(int(t) for t in np.nonzero(indeg == 0)[0])
    while len(order) < nt:
        if not ready:                                       # cycle: the one with the least pixels against
            left = np.nonzero(~placed)[0]
            t = int(left[np.argmin(inw[left])])
            cut += int(inw[t])
            ready.add(t)
        same = [t for t in ready if tmat[t] == cur]
        if not same and cur >= 0:
            # the material goes on if what still has to come first covers a few pixels only:
            # fewer batches (texture loads, MTX) for a handful of wrong pixels
            left = np.nonzero((~placed) & (tmat == cur) & (inw <= PAINTER_SLACK))[0]
            if len(left):
                t = int(left[np.argmin(inw[left])])
                cut += int(inw[t])
                same = [t]
        pool = same or list(ready)
        t = max(pool, key=lambda x: (dist[x], -x))
        ready.discard(t)
        placed[t] = True
        order.append(t)
        cur = tmat[t]
        for b, w in succ[t].items():
            if placed[b]:
                continue
            indeg[b] -= 1
            inw[b] -= w
            if indeg[b] == 0:
                ready.add(b)
    runs = []                                               # (material, [triangle])
    for t in order:
        if runs and runs[-1][0] == tmat[t]:
            runs[-1][1].append(t)
        else:
            runs.append((int(tmat[t]), [t]))
    print('k64model: --painter: %d constraints over %d poses, %d pixels against (cycles), %d batches '
          '(%d materials)' % (len(edges), len(views), cut, len(runs), len(batches)))
    old = list(batches)
    batches[:] = [old[mt] for mt, _ in runs]
    m.tris = m.tris[np.array(order)]
    m.painter_runs = []
    k = 0
    for _, ts in runs:
        m.painter_runs.append((k, k + len(ts)))
        k += len(ts)


def build_mat_cmds(m, nbatches, flip):
    """One command list per batch (each ends with RET and starts with its own MTX), back to
    back; all lists load from one vertex buffer. Returns cmds, vout, [(first, count)], chunks."""
    import copy
    runs = getattr(m, 'painter_runs', None)
    tb = m.vmat[m.tris[:, 0]]
    cmds, vout, ranges, chunks = [], [], [], []
    for b in range(nbatches):
        v = copy.copy(m)
        v.tris = m.tris[runs[b][0]:runs[b][1]] if runs else m.tris[tb == b]
        ch = (chunk_seq(v) if runs else chunk(v)) if len(v.tris) else []
        c, vout = build_cmds(v, ch, flip, vout)
        ranges.append((len(cmds), len(c)))
        cmds += c
        chunks += ch
    return cmds, vout, ranges, chunks


# ------------------------------------------------------------------------------------------
# Bake

HDR ='>4sHHHHIIIIIIIIIfII6fIII'   # layout: include/k64/model.h (k64_model_hdr_t)
HDR_SIZE = 96
EXTENT = 4096.0                   # model space: positions and the posed model within +-EXTENT


def name_hash(s):
    """FNV-1a 32 of the UTF-8 name (the runtime hashes the same way, k64_model_hash)."""
    h = 2166136261
    for c in s.encode('utf-8'):
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


def bake(a):
    import k64bake
    g = Gltf(a.src)
    aw, ah, afmt = parse_tex(a.tex)
    if a.materials:
        if a.ext_tex and '+split' in a.mat_fmt:
            sys.exit('k64model: --ext-tex and +split do not combine (tiles are baked into the blob)')
        m, batches = load_mats(g, parse_mat_fmt(a.mat_fmt))
        atlas = None
    else:
        m, atlas = load(g, aw, ah, {'ci4': 16, 'ci8': 256}.get(afmt, 0))
    sk = Skeleton(g)
    m.joints = np.vectorize(lambda x: sk.remap[int(x)])(m.joints)
    vb = virtual_bones(m)
    clips = []                                             # (name, first frame, frame count)
    if g.j.get('animations') and g.j.get('skins'):
        Ts, Qs, nf0 = [], [], 0
        for ci, an in enumerate(g.j['animations']):
            t_, q_ = sk.sample(g, ci, a.fps)
            clips.append((an.get('name') or 'clip%d' % ci, nf0, len(t_)))
            Ts.append(t_); Qs.append(q_); nf0 += len(t_)
        T, Qr = np.concatenate(Ts), np.concatenate(Qs)
    else:
        T = np.array([[t for t, _ in sk.rest]])
        Qr = np.array([[q for _, q in sk.rest]])
        clips.append(('rest', 0, 1))
    # skin matrices of every virtual bone over up to 16 frames, for the decimator's floor
    fr = sorted(set(np.linspace(0, len(T) - 1, min(len(T), 16)).round().astype(int)))
    Ss = [sk.skin_mats(T[f], Qr[f], sk.root, sk.invbind) for f in fr]
    skin = {v: np.array([vb_matrix(S, v) for S in Ss]) for v in set(vb)}
    full = m
    if a.tris and a.tris < len(m.tris):
        m = decimate(full, a.tris, vb, skin)
    else:
        m.vb = vb
    # LOD 0 = m; the others are decimated from the full mesh. They share the skeleton, the
    # virtual bones, the quantization and the atlas: only the vertices and the list differ.
    lods = [m]
    for t in a.lods:
        if isinstance(t, str) and t.endswith('w'):   # 'Nw': N triangles with the seams welded (far LOD)
            t = int(t[:-1])
            if t >= len(lods[-1].tris):
                sys.exit('k64model: --lods %dw: not fewer triangles than the previous LOD (%d)' % (t, len(lods[-1].tris)))
            lods.append(decimate(weld(full, vb), t, vb, skin))
            if len(lods[-1].tris) > t * 1.1:
                print('k64model: warning: LOD %d stops at %d triangles (asked %dw)' % (len(lods) - 1, len(lods[-1].tris), t))
            continue
        if isinstance(t, str):              # 'N%': percent of LOD 0, levels that cannot drop are skipped
            t = int(round(len(m.tris) * float(t[:-1]) / 100.0))
            if t < 12 or t >= len(lods[-1].tris) * 0.9 or len(lods) >= 4:
                continue
            L = decimate(full, t, vb, skin)
            if len(L.tris) >= len(lods[-1].tris) * 0.9:
                print('k64model: LOD %d left out: the decimator stops at %d triangles (asked %d)' % (len(lods), len(L.tris), t))
                continue
            lods.append(L)
            continue
        if t >= len(lods[-1].tris):
            sys.exit('k64model: --lods %d: not fewer triangles than the previous LOD (%d)' % (t, len(lods[-1].tris)))
        lods.append(decimate(full, t, vb, skin))
        if len(lods[-1].tris) > t * 1.1:
            print('k64model: warning: LOD %d stops at %d triangles (asked %d): the decimator keeps '
                  'texture seams and borders' % (len(lods) - 1, len(lods[-1].tris), t))
    vbs = sorted(set().union(*(set(x.vb) for x in lods)))
    vbi = {v: i for i, v in enumerate(vbs)}
    for x in lods:
        x.vb = [vbi[v] for v in x.vb]
    if getattr(a, 'painter', None):
        if not a.materials:
            sys.exit('k64model: --painter needs --materials')
        painter_order(lods, batches, painter_views(a.painter))

    # s16 positions = mesh * qin; the dequantization goes into the inverse binds. The root is
    # scaled so the posed model (every frame) stays within +-EXTENT too: matrices near unit
    # scale keep the s15.16 MVP precise, and clip coordinates stay in range.
    qin = EXTENT / max(np.abs(x.pos).max() for x in lods)
    ext = 0
    for f in range(len(T)):
        S = sk.skin_mats(T[f], Qr[f], sk.root, sk.invbind)
        for x in lods:
            ext = max(ext, np.abs(pose_positions(x.pos, x.vb, vbs, S)).max())
    root = np.diag([EXTENT / ext] * 3 + [1]) @ sk.root
    deq = np.diag([1 / qin] * 3 + [1])
    invbind = [ib @ deq for ib in sk.invbind]
    for x in lods:
        x.qpos = np.clip(np.round(x.pos * qin), -32768, 32767).astype(np.int64)
        x.quads = getattr(a, 'quads', False)
        if a.materials:
            x.cmds, x.vout, x.ranges, x.chunks = build_mat_cmds(x, len(batches), a.flip)
        else:
            x.chunks = chunk(x)
            x.cmds, x.vout = build_cmds(x, x.chunks, a.flip)
    qpos, chunks, cmds, vout = m.qpos, m.chunks, m.cmds, m.vout

    tmax = max(np.abs(T).max(), 1e-6)
    tscale = 2.0 ** math.ceil(math.log2(tmax / 32000))
    lo, hi = np.full(3, 1e30), np.full(3, -1e30)
    for f in range(len(T)):
        S = sk.skin_mats(T[f], Qr[f], root, invbind)
        P = pose_positions(qpos.astype(np.float64), m.vb, vbs, S)
        lo, hi = np.minimum(lo, P.min(0)), np.maximum(hi, P.max(0))
    if a.preview and atlas is None:
        print('k64model: --preview: no atlas with --materials (skipped)', file=sys.stderr)
    elif a.preview:
        from PIL import Image
        atlas.resize((aw * 4, ah * 4), Image.NEAREST).save(a.preview + '_atlas.png')
        for f in (0, len(T) // 2):
            S = sk.skin_mats(T[f], Qr[f], root, invbind)
            preview(pose_positions(qpos.astype(np.float64), m.vb, vbs, S), m.tris,
                    '%s_f%d.png' % (a.preview, f), lo, hi)

    # ---- blob
    body = bytearray()

    def put(b, align=16):
        body.extend(bytes((-(len(body) + HDR_SIZE)) & (align - 1)))
        off = len(body) + HDR_SIZE
        body.extend(b)
        return off
    lodtab = bytearray()
    for L in lods:
        vbytes = bytearray()
        for v in L.vout:
            x, y, z = (int(c) for c in L.qpos[v])
            u, w = L.uv[v]
            if a.materials:                                # colour = base factor, ST in texels of the batch's texture
                vbytes += struct.pack('>hhhHBBBBhh', x, y, z, pack_normal(L.nrm[v]), *(int(c) for c in L.col[v]),
                                      int(round(u * 32)), int(round(w * 32)))
                continue
            vbytes += struct.pack('>hhhHBBBBhh', x, y, z, pack_normal(L.nrm[v]), 255, 255, 255, 255,
                                  int(round(u * aw * 32)), int(round(w * ah * 32)))
        L.off_verts = put(vbytes)
        L.off_cmds = put(b''.join(struct.pack('>II', h, l) for h, l in L.cmds))
        lodtab += struct.pack('>IIIII', len(L.cmds), L.off_cmds, L.off_verts, len(L.vout), len(L.tris))
    off_verts, off_cmds = m.off_verts, m.off_cmds
    off_lods = put(bytes(lodtab), 4)
    nj = len(sk.nodes)
    off_parent = put(struct.pack('>%db' % nj, *sk.parent), 4)

    def mat(M):
        # column-major, like k64_mat4_t. No denormals: the VR4300 traps on them as operands
        # (unimplemented operation, even with FCSR.FS set).
        v = M.T.reshape(-1)
        v = np.where(np.abs(v) < 1e-30, 0.0, v)
        return struct.pack('>16f', *v)
    off_invbind = put(b''.join(mat(M) for M in invbind))
    off_root = put(mat(root))
    off_vb = put(b''.join(struct.pack('>BBBB', x, y, q, 0) for x, y, q in vbs), 4)
    anim = bytearray()
    for f in range(len(T)):
        for k in range(nj):
            q = np.clip(np.round(Qr[f, k] * 32767), -32767, 32767).astype(int)
            t = np.clip(np.round(T[f, k] / tscale), -32768, 32767).astype(int)
            anim += struct.pack('>4h3hh', *q, *t, 0)
    off_anim = put(bytes(anim))
    # Clip table (k64_model_clips_t): clip count, joint-name hash table, then per clip the name
    # hash, first frame and frame count. Clip 0 starts at frame 0, so the header's nframes and
    # off_anim still describe it for readers that know nothing about clips.
    off_jh = put(b''.join(struct.pack('>I', name_hash(
        (g.j['nodes'][n].get('name') or '') if n is not None else '')) for n in sk.nodes), 4)
    off_clips = put(struct.pack('>II', len(clips), off_jh)
                    + b''.join(struct.pack('>III', name_hash(n), f0, nf) for n, f0, nf in clips), 4)
    if a.materials:
        # textures first, then the material table (off_tex points to it: the runtime flushes
        # the blob up to there): u32 nmats, per batch {off_tex, flags, first[4], count[4]}
        # --ext-tex: no texture data; off_tex = name hash of the material, the program binds a
        # texture baked elsewhere with the same size and format (k64_model_bind_tex)
        ext = getattr(a, 'ext_tex', False)
        for bt in batches:
            if ext and bt['img'] is not None:
                bt['flags'] |= MAT_EXTERN
        offs, seen = [], {}                     # --painter: batches of one material share its texture
        for bt in batches:
            if bt['img'] is None:
                offs.append(0)
            elif ext:
                offs.append(name_hash(bt['name']))
            else:
                k = (id(bt['img']), bt['fmt'], bt['mips'])
                if k not in seen:
                    seen[k] = put(k64bake.tex_blob(bt['img'], bt['fmt'], a.src, bt['mips']))
                offs.append(seen[k])
        tab = struct.pack('>I', len(batches))
        for i, bt in enumerate(batches):
            first = [L.ranges[i][0] for L in lods] + [0] * (4 - len(lods))      # K64_MODEL_LODS = 4
            count = [L.ranges[i][1] for L in lods] + [0] * (4 - len(lods))
            tab += struct.pack('>II4I4I', offs[i], bt['flags'], *first, *count)
        off_tex = put(tab, 4)
    else:
        off_tex = put(k64bake.tex_blob(atlas, afmt, a.src))
    hdr = struct.pack(HDR, b'K6M3' if a.materials else b'K6M2', nj, len(vbs), clips[0][2], a.fps, len(cmds), off_cmds, off_verts, len(vout),
                      off_parent, off_invbind, off_root, off_vb, off_anim, tscale, off_tex, len(m.tris),
                      *lo, *hi, len(lods), off_lods, off_clips)
    assert len(hdr) <= HDR_SIZE
    hdr += bytes(HDR_SIZE - len(hdr))
    with (contextlib.nullcontext(a.dst) if hasattr(a.dst, 'write') else open(a.dst, 'wb')) as f:
        f.write(hdr + body)
    nsw = sum(1 for h, _ in cmds if h >> 24 == OP_MTX)
    nvtx = sum(1 for h, _ in cmds if h >> 24 == OP_VTX)
    print('k64model: %s: %d tris, %d verts (%d loaded by %d VTX), %d virtual bones (%d switches), '
          '%d chunks, %d commands, %d frames in %d clip(s), %d bytes'
          % (a.dst, len(m.tris), len(m.pos), len(vout), nvtx, len(vbs), nsw, len(chunks), len(cmds), len(T),
             len(clips), len(hdr) + len(body)))
    for n, f0, nf in clips if len(clips) > 1 else []:
        print('k64model:   clip %-16s frames %d..%d' % (n, f0, f0 + nf - 1))
    for i, L in enumerate(lods[1:], 1):
        print('k64model:   LOD %d: %d tris, %d verts loaded by %d VTX, %d commands'
              % (i, len(L.tris), len(L.vout), sum(1 for h, _ in L.cmds if h >> 24 == OP_VTX), len(L.cmds)))


def parse_tex(s):
    size, fmt = s.split(':')
    w, h = (int(x) for x in size.split('x'))
    return w, h, fmt


def preview(pos, tris, path, lo=None, hi=None, size=400):
    """Flat-shaded side + front orthographic views (development aid)."""
    from PIL import Image, ImageDraw
    im = Image.new('RGB', (size * 2, size), (40, 40, 60))
    d = ImageDraw.Draw(im)
    if lo is None:
        lo, hi = pos.min(0), pos.max(0)
    sc = 0.9 * size / (hi - lo).max()
    T = pos[tris]
    n = np.cross(T[:, 1] - T[:, 0], T[:, 2] - T[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    for ax, dep, ox in ((2, 0, 0), (0, 2, size)):
        order = np.argsort(T[:, :, dep].mean(1))
        for i in order:
            sh = int(60 + 180 * abs(n[i].dot([0.4, 0.8, 0.45])))
            pts = [(ox + size / 2 + (p[ax] - (lo[ax] + hi[ax]) / 2) * sc, size * 0.95 - (p[1] - lo[1]) * sc)
                   for p in T[i]]
            d.polygon(pts, fill=(sh, sh, sh))
    im.save(path)
