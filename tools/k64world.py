# k64world: bakes a static glTF scene into a sectorised world (.k64w, include/k64/world.h).
#
#   k64bake.py world scene.glb scene.k64w --cell 40 --mat-fmt default=ci8,Ground=ci8+split
#
# The triangles go to the cells of an XZ grid (by centroid): each non-empty cell is a sector
# with its bounding box and one kgfx sublist per material. Positions are snapped to one global
# lattice (power-of-two step), stored relative to the sector, so a vertex shared by two sectors
# lands on the same world point. The material table is the one of `model --materials`, so
# +split cuts textures that do not fit TMEM into tiles at full resolution.
#
# PVS (--no-pvs to skip): sector A sees B when a segment from a sample eye over A reaches a
# sample point of B with no triangle in between. Only triangles of the sectors along the line
# are tested. It samples, so the result grows by one ring of neighbours; small things seen
# through small gaps can still be missed: raise --samples if the scene needs it.
import copy
import hashlib
import math
import os
import struct
import sys
import time

import numpy as np

import k64model as km

HDR = '>4sHHIIHHHHffffIIIIIIII'     # k64_world_hdr_t
HDR_SIZE = 72
OP_RAWRUN, HDR_RAWRUN = 0x17, 2   # K64_KGFX_OP_RAWRUN (kgfx piece RAWRUN), K64_WORLD_HDR_RAWRUN
LM_HDR = '>IbbHHHI'                 # k64_world_lm_t (K6W2 blobs: after the header)
LM_HDR_SIZE = 16
MAT_LIGHTMAP = 8                    # K64_WORLD_MAT_LIGHTMAP
MAT_XLU = 16                        # K64_WORLD_MAT_XLU (glTF material named XLU_*)
NOPAGE = 0xFFFF                     # K64_WORLD_NOPAGE
VREF_EXTENT = 4096.0                # sector vertices stay within +-this many lattice steps


def sample_points(P, tris, n, rng, up=None):
    """Up to n points on the triangles: centroids spread over the triangle list, plus the
    highest vertices (tall things are what shows over an occluder)."""
    tr = P[tris]
    cen = tr.mean(1)
    if up is not None:
        nrm = np.cross(tr[:, 1] - tr[:, 0], tr[:, 2] - tr[:, 0])
        keep = nrm[:, 1] > 0.5 * np.maximum(np.linalg.norm(nrm, axis=1), 1e-12)
        if keep.any():
            cen = cen[keep]
        return cen[rng.choice(len(cen), min(n, len(cen)), replace=False)] + (0, up, 0)
    pts = cen[rng.choice(len(cen), min(n, len(cen)), replace=False)]
    v = tr.reshape(-1, 3)
    return np.concatenate([pts, v[np.argsort(-v[:, 1], kind='stable')[:max(2, n // 3)]]])


def cuts(o, d, tri):
    """Per segment (o, o + d): does a triangle of tri (m, 3, 3) cut it? Moller-Trumbore."""
    v0 = tri[:, 0]
    e1, e2 = tri[:, 1] - v0, tri[:, 2] - v0
    o_, d_ = o[:, None, :], d[:, None, :]
    p = np.cross(d_, e2[None, :, :])
    det = (p * e1[None, :, :]).sum(-1)
    with np.errstate(divide='ignore', invalid='ignore'):
        inv = 1.0 / det
        s = o_ - v0[None, :, :]
        u = (s * p).sum(-1) * inv
        q = np.cross(s, e1[None, :, :])
        v = (d_ * q).sum(-1) * inv
        t = (e2[None, :, :] * q).sum(-1) * inv
        hit = (np.abs(det) > 1e-9) & (u >= 0) & (v >= 0) & (u + v <= 1) & (t > 1e-3) & (t < 0.98)
    return hit.any(1)


CUT_BLOCK = 1 << 20     # segments x triangles per numpy block (bounds the temporaries)


def cuts_blocked(o, d, tri):
    """cuts() in blocks of segments so that segments x triangles stays bounded."""
    step = max(1, CUT_BLOCK // max(1, len(tri)))
    if len(o) <= step:
        return cuts(o, d, tri)
    return np.concatenate([cuts(o[i:i + step], d[i:i + step], tri) for i in range(0, len(o), step)])


def sees(eyes, targets, cells, tri_w, secs, tri_bb=None):
    """Does a segment eye -> target get past the triangles of `cells`? Walks the cells along the
    line, testing only the segments that touch each one and dropping those already cut. With
    tri_bb (per cell: triangle min / max corners) only the triangles whose box meets the box of the
    surviving segments are tested: exact, a triangle outside it cannot cut any of them."""
    if not len(eyes):
        return False
    o = np.repeat(eyes, len(targets), axis=0)
    d = np.tile(targets, (len(eyes), 1)) - o
    for k in cells:
        e = o + d
        near = np.nonzero(((np.minimum(o, e) <= secs[k]['hi']) & (np.maximum(o, e) >= secs[k]['lo'])).all(1))[0]
        if not len(near):
            continue
        tri = tri_w[k]
        if tri_bb is not None:
            on, en = o[near], e[near]
            slo, shi = np.minimum(on, en).min(0) - 1e-4, np.maximum(on, en).max(0) + 1e-4
            sel = ((tri_bb[k][0] <= shi) & (tri_bb[k][1] >= slo)).all(1)
            if not sel.any():
                continue
            tri = tri[sel]
        hit = cuts_blocked(o[near], d[near], tri)
        if hit.any():
            keep = np.ones(len(o), bool)
            keep[near[hit]] = False
            o, d = o[keep], d[keep]
            if not len(o):
                return False
    return True


def cuts_flat(o, d, tv0, te1, te2):
    """Moller-Trumbore on flat (segment, triangle) pairs: rows of o / d (segment) and v0 / e1 / e2
    (triangle), one pair per row. Same predicate as cuts(), without the broadcast temporaries."""
    dx, dy, dz = d[:, 0], d[:, 1], d[:, 2]
    e1x, e1y, e1z = te1[:, 0], te1[:, 1], te1[:, 2]
    e2x, e2y, e2z = te2[:, 0], te2[:, 1], te2[:, 2]
    px, py, pz = dy * e2z - dz * e2y, dz * e2x - dx * e2z, dx * e2y - dy * e2x
    det = px * e1x + py * e1y + pz * e1z
    sx, sy, sz = o[:, 0] - tv0[:, 0], o[:, 1] - tv0[:, 1], o[:, 2] - tv0[:, 2]
    qx, qy, qz = sy * e1z - sz * e1y, sz * e1x - sx * e1z, sx * e1y - sy * e1x
    inv = 1.0 / det                     # warnings off (np.seterr in _pvs_init): det 0 -> inf / nan, rejected below
    u = (sx * px + sy * py + sz * pz) * inv
    v = (dx * qx + dy * qy + dz * qz) * inv
    t = (e2x * qx + e2y * qy + e2z * qz) * inv
    return (np.abs(det) > 1e-9) & (u >= 0) & (v >= 0) & (u + v <= 1) & (t > 1e-3) & (t < 0.98)


class PvsCtx:
    """Per-bake data of the visibility test, flat so that one pair of sectors is a handful of numpy
    calls: triangles of all sectors concatenated (v0, e1, e2, box), per-sector slices."""

    def __init__(self, secs, tri_w):
        self.at = {(s['ix'], s['iz']): i for i, s in enumerate(secs)}
        self.lo = np.array([s['lo'] for s in secs])
        self.hi = np.array([s['hi'] for s in secs])
        self.cix = np.array([s['ix'] for s in secs])
        self.ciz = np.array([s['iz'] for s in secs])
        cnt = np.array([len(t) for t in tri_w], dtype=np.int64)
        self.start = np.concatenate([[0], np.cumsum(cnt)])
        allt = np.concatenate(tri_w) if len(tri_w) else np.zeros((0, 3, 3))
        self.v0 = np.ascontiguousarray(allt[:, 0])
        self.e1 = np.ascontiguousarray(allt[:, 1] - allt[:, 0])
        self.e2 = np.ascontiguousarray(allt[:, 2] - allt[:, 0])
        self.tri_idx = [np.arange(a, b) for a, b in zip(self.start[:-1].tolist(), self.start[1:].tolist())]
        self.tlo = allt.min(1) - 1e-4
        self.thi = allt.max(1) + 1e-4

    def cells(self, si, sj):
        """Sectors along the line A-B, one cell either side (as the original walk), from A to B."""
        steps = 2 * max(abs(si['ix'] - sj['ix']), abs(si['iz'] - sj['iz'])) + 1
        t = np.linspace(0, 1, steps)
        cx = np.rint(si['ix'] + (sj['ix'] - si['ix']) * t).astype(np.int64)
        cz = np.rint(si['iz'] + (sj['iz'] - si['iz']) * t).astype(np.int64)
        out = {}                        # insertion-ordered
        at = self.at
        for x, z in zip(cx.tolist(), cz.tolist()):
            for dx in (-1, 0, 1):
                for dz in (-1, 0, 1):
                    k = at.get((x + dx, z + dz))
                    if k is not None:
                        out[k] = True
        return np.fromiter(out, dtype=np.int64, count=len(out))

    CHUNK = 6                           # sectors per step along the line
    GROUPS = (1, 2, 4, 8, 16, 32, 64, 128, 256)

    def sees(self, eyes, targets, cells):
        """Does some segment eye -> target get past every triangle of `cells` (A to B order)?
        Exact: the predicate of sees() (a triangle whose box misses the segment box cannot cut it).
        Segments go in groups of growing size, so that a clear line ends the test on its first
        segment; within a group, sectors go in steps from A and the test ends when every segment
        of the group is cut."""
        if not len(eyes):
            return False
        o = np.repeat(eyes, len(targets), axis=0)
        e = np.tile(targets, (len(eyes), 1))
        d = e - o
        smin, smax = np.minimum(o, e), np.maximum(o, e)
        g0 = 0
        for gs in self.GROUPS:
            if g0 >= len(o):
                break
            alive = np.arange(g0, min(len(o), g0 + gs))
            g0 += gs
            for c0 in range(0, len(cells), self.CHUNK):
                cc = cells[c0:c0 + self.CHUNK]
                mn, mx = smin[alive][:, None, :], smax[alive][:, None, :]
                near = ((mn <= self.hi[cc][None]) & (mx >= self.lo[cc][None])).all(2).any(0)
                cc = cc[near]
                if not len(cc):
                    continue
                tri = np.concatenate([self.tri_idx[k] for k in cc.tolist()])
                sel = ((mn <= self.thi[tri][None]) & (mx >= self.tlo[tri][None])).all(2)
                si, ti = np.nonzero(sel)
                if not len(si):
                    continue
                ti = tri[ti]
                sg = alive[si]
                hit = cuts_flat(o[sg], d[sg], self.v0[ti], self.e1[ti], self.e2[ti])
                if hit.any():
                    cut = np.zeros(len(alive), bool)
                    cut[si[hit]] = True
                    alive = alive[~cut]
                    if not len(alive):
                        break
            if len(alive):
                return True
        return False


_CTX = None


def _pvs_init(secs, tri_w, eyes, targets, shm_name=None, n=0):
    """Worker state. F (n x n bytes) is the final PVS matrix, shared between the workers (or private
    when shm_name is None): only ever set to 1, so a race can only miss a skip, never add a bit."""
    global _CTX
    np.seterr(divide='ignore', invalid='ignore')
    ctx = PvsCtx(secs, tri_w)
    shm = None
    if shm_name is None:
        F = np.zeros((len(secs), len(secs)), np.uint8)
    else:
        from multiprocessing import shared_memory
        shm = shared_memory.SharedMemory(name=shm_name)
        F = np.ndarray((n, n), np.uint8, buffer=shm.buf)
    nb = []                              # sector + its (up to 8) neighbours
    for s in secs:
        nb.append(np.array([ctx.at[k] for k in ((s['ix'] + dx, s['iz'] + dz) for dx in (-1, 0, 1) for dz in (-1, 0, 1))
                            if k in ctx.at], dtype=np.int64))
    _CTX = (secs, ctx, eyes, targets, F, nb, shm)


def _pvs_mark(F, nb, i, j):
    """Effect of "sector i sees j" on the final matrix: grown[a] |= vis[k] for k with a in N[k],
    then grown | grown.T: F[N[i], j], F[N[j], i] and their transposes."""
    F[nb[i], j] = 1
    F[j, nb[i]] = 1
    F[nb[j], i] = 1
    F[i, nb[j]] = 1


def _pvs_pairs(pairs):
    """Tests the (i, j) pairs; a pair whose effect is already in F is skipped (exact: F only holds
    effects of pairs proven visible)."""
    secs, ctx, eyes, targets, F, nb, _ = _CTX
    for i, j in pairs:
        if F[nb[i], j].all() and F[nb[j], i].all():
            continue
        if ctx.sees(eyes[i], targets[j], ctx.cells(secs[i], secs[j])) or                 ctx.sees(eyes[j], targets[i], ctx.cells(secs[i], secs[j])):
            _pvs_mark(F, nb, i, j)
    return len(pairs)


def build_pvs(m, secs, a, nx, nz, walk, jobs=None):
    """sectors = [{ix, iz, tris}]: visibility bit matrix (n, n) of bool. walk(s) = mask of the
    sector's triangles a camera can be over. Pairs go nearest first (a visible pair marks all the
    pairs its 3x3 dilation implies, which are then skipped) over `jobs` processes (default: the
    CPUs; env K64_PVS_JOBS); the result does not depend on either."""
    n = len(secs)
    rng = np.random.default_rng(1234)
    tri_w = [m.pos[s['tris']] for s in secs]
    eyes = [sample_points(m.pos, s['tris'][walk(s)], a.samples, rng, up=a.eye) if walk(s).any() else np.zeros((0, 3))
            for s in secs]
    targets = [sample_points(m.pos, s['tris'], a.samples, rng) for s in secs]
    ix = np.array([s['ix'] for s in secs])
    iz = np.array([s['iz'] for s in secs])
    ii, jj = np.triu_indices(n, 1)
    dist = np.maximum(np.abs(ix[ii] - ix[jj]), np.abs(iz[ii] - iz[jj]))
    adj = dist <= 1
    order = np.lexsort((jj, ii, dist))
    ii, jj, dist, adj = ii[order], jj[order], dist[order], adj[order]
    todo = np.stack([ii[~adj], jj[~adj]], 1)
    jobs = jobs or int(os.environ.get('K64_PVS_JOBS', 0)) or os.cpu_count() or 1
    t0 = time.time()
    chunk = 24
    chunks = [todo[k:k + chunk].tolist() for k in range(0, len(todo), chunk)]
    shm = None
    try:
        if jobs > 1 and n >= 64:
            import multiprocessing as mp
            from multiprocessing import shared_memory
            shm = shared_memory.SharedMemory(create=True, size=n * n)
            F = np.ndarray((n, n), np.uint8, buffer=shm.buf)
            F[:] = 0
            main = (secs, PvsCtx(secs, tri_w))
        else:
            _pvs_init(secs, tri_w, eyes, targets)
            F = _CTX[4]
        nb_l = None
        if shm is not None:
            # the main process marks the diagonal and the adjacent pairs; workers start from that
            ctx = main[1]
            nb_l = [np.array([ctx.at[k] for k in ((s['ix'] + dx, s['iz'] + dz) for dx in (-1, 0, 1) for dz in (-1, 0, 1))
                              if k in ctx.at], dtype=np.int64) for s in secs]
        else:
            nb_l = _CTX[5]
        for k in range(n):
            _pvs_mark(F, nb_l, k, k)
        for i, j in zip(ii[adj].tolist(), jj[adj].tolist()):
            _pvs_mark(F, nb_l, i, j)
        if shm is not None:
            with mp.get_context('spawn').Pool(min(jobs, n), _pvs_init, (secs, tri_w, eyes, targets, shm.name, n)) as pool:
                done = 0
                for k, c in enumerate(pool.imap_unordered(_pvs_pairs, chunks)):
                    done += c
                    if (k + 1) % 200 == 0:
                        print('k64world: PVS %d / %d pairs, %.0f s' % (done, len(todo), time.time() - t0), flush=True)
        else:
            for c in chunks:
                _pvs_pairs(c)
        res = F.astype(bool)
    finally:
        if shm is not None:
            shm.close()
            shm.unlink()
    return res | res.T


def build_pvs_ref(m, secs, a, nx, nz, walk):
    """sectors = [{ix, iz, tris}]: visibility bit matrix (n, n) of bool. walk(s) = mask of the
    sector's triangles a camera can be over."""
    n = len(secs)
    rng = np.random.default_rng(1234)
    at = {(s['ix'], s['iz']): i for i, s in enumerate(secs)}
    tri_w = [m.pos[s['tris']] for s in secs]
    tri_bb = [(t.min(1), t.max(1)) for t in tri_w]
    eyes = [sample_points(m.pos, s['tris'][walk(s)], a.samples, rng, up=a.eye) if walk(s).any() else np.zeros((0, 3))
            for s in secs]
    targets = [sample_points(m.pos, s['tris'], a.samples, rng) for s in secs]
    vis = np.eye(n, dtype=bool)
    for i in range(n):
        for j in range(i + 1, n):
            si, sj = secs[i], secs[j]
            if max(abs(si['ix'] - sj['ix']), abs(si['iz'] - sj['iz'])) <= 1:
                vis[i, j] = vis[j, i] = True
                continue
            # triangles of the cells along the line A-B, one cell either side
            steps = 2 * max(abs(si['ix'] - sj['ix']), abs(si['iz'] - sj['iz'])) + 1
            cells = {}                  # insertion-ordered: from A to B
            for t in np.linspace(0, 1, steps):
                cx = int(round(si['ix'] + (sj['ix'] - si['ix']) * t))
                cz = int(round(si['iz'] + (sj['iz'] - si['iz']) * t))
                for dx in (-1, 0, 1):
                    for dz in (-1, 0, 1):
                        k = at.get((cx + dx, cz + dz))
                        if k is not None:
                            cells[k] = True
            # visibility is symmetric: A->B proven visible skips B->A (or) and the pair is filled both ways
            if sees(eyes[i], targets[j], cells, tri_w, secs, tri_bb) or sees(eyes[j], targets[i], cells, tri_w, secs, tri_bb):
                vis[i, j] = vis[j, i] = True
    grown = vis.copy()
    for i, s in enumerate(secs):
        for dx in (-1, 0, 1):
            for dz in (-1, 0, 1):
                k = at.get((s['ix'] + dx, s['iz'] + dz))
                if k is not None:
                    grown[i] |= vis[k]
    return grown | grown.T


def build_dpvs(m, secs, a, walk, vis, dtris, dsec, log=print):
    """Draw-level PVS: bool matrix (sectors, draws). Draw d (triangles dtris[d] of sector dsec[d]) is
    visible from sector A when a segment from a sample eye over A (or over a neighbour of A) reaches a
    sample point of the draw. A sector and its neighbours always see all the draws of the sector. Only
    tested where the sector PVS lets A see the draw's sector."""
    import time
    n, nd = len(secs), len(dtris)
    rng = np.random.default_rng(1234)
    at = {(s['ix'], s['iz']): i for i, s in enumerate(secs)}
    tri_w = [m.pos[s['tris']] for s in secs]
    tri_bb = [(t.min(1), t.max(1)) for t in tri_w]
    eyes = [sample_points(m.pos, s['tris'][walk(s)], a.samples, rng, up=a.eye) if walk(s).any() else np.zeros((0, 3))
            for s in secs]
    rng = np.random.default_rng(4321)
    raw = np.zeros((n, nd), bool)
    t0 = time.time()
    for d in range(nd):
        j = dsec[d]
        sj = secs[j]
        raw[j, d] = True
        tg = sample_points(m.pos, dtris[d], a.samples, rng)
        for i in range(n):
            if i == j or not vis[i, j]:
                continue
            si = secs[i]
            steps = 2 * max(abs(si['ix'] - sj['ix']), abs(si['iz'] - sj['iz'])) + 1
            cells = {}
            for t in np.linspace(0, 1, steps):
                cx = int(round(si['ix'] + (sj['ix'] - si['ix']) * t))
                cz = int(round(si['iz'] + (sj['iz'] - si['iz']) * t))
                for dx in (-1, 0, 1):
                    for dz in (-1, 0, 1):
                        k = at.get((cx + dx, cz + dz))
                        if k is not None:
                            cells[k] = True
            raw[i, d] = sees(eyes[i], tg, cells, tri_w, secs, tri_bb)
        if d % 100 == 99:
            log('k64world: draw PVS %d/%d draws, %.0f s' % (d + 1, nd, time.time() - t0))
    out = raw.copy()
    for i, sc in enumerate(secs):
        for dx in (-1, 0, 1):
            for dz in (-1, 0, 1):
                k = at.get((sc['ix'] + dx, sc['iz'] + dz))
                if k is not None:
                    out[i] |= raw[k]
    return out


def bake(a):
    import k64bake
    g = km.Gltf(a.src)
    if g.j.get('skins'):
        sys.exit('k64world: skinned meshes are not world geometry')
    m, batches = km.load_mats(g, km.parse_mat_fmt(a.mat_fmt))
    if len(batches) > 0xFFFF:
        sys.exit('k64world: too many materials')
    tb = m.vmat[m.tris[:, 0]]
    lo, hi = m.pos[m.tris].reshape(-1, 3).min(0), m.pos[m.tris].reshape(-1, 3).max(0)
    cell = a.cell or float(max(hi[0] - lo[0], hi[2] - lo[2])) / 12
    nx = max(1, int(math.ceil((hi[0] - lo[0]) / cell)))
    nz = max(1, int(math.ceil((hi[2] - lo[2]) / cell)))
    if nx * nz > 4096:
        sys.exit('k64world: grid %dx%d too fine (raise --cell)' % (nx, nz))
    cen = m.pos[m.tris].mean(1)
    ix = np.clip(((cen[:, 0] - lo[0]) / cell).astype(np.int64), 0, nx - 1)
    iz = np.clip(((cen[:, 2] - lo[2]) / cell).astype(np.int64), 0, nz - 1)
    ids = iz * nx + ix
    secs = []
    for c in np.unique(ids):
        t = np.nonzero(ids == c)[0]
        p = m.pos[m.tris[t]].reshape(-1, 3)
        secs.append(dict(ix=int(c % nx), iz=int(c // nx), tris=m.tris[t], tid=t, lo=p.min(0), hi=p.max(0)))
    # eye -> sector: empty or outside cells take the nearest sector
    grid = []
    pts = np.array([(s['ix'], s['iz']) for s in secs])
    for z in range(nz):
        for x in range(nx):
            grid.append(int(np.argmin(((pts - (x, z)) ** 2).sum(1))))
    vis = None
    if not a.no_pvs:
        names = [x.strip() for x in a.eye_mat.split(',') if x.strip()]
        ok = np.array([not names or bt.get('name', '').split('#')[0] in names for bt in batches])
        if not ok.any():
            sys.exit('k64world: --eye-mat matches no material')
        # Cache next to the output, keyed by a hash of the geometry, sector layout and PVS options:
        # unchanged input skips the bake. A missing / unreadable / stale file just recomputes.
        h = hashlib.sha1(b'k64pvs1')
        h.update(np.ascontiguousarray(m.pos[m.tris], dtype=np.float64).tobytes())
        h.update(np.array([(s['ix'], s['iz'], len(s['tris'])) for s in secs], dtype=np.int64).tobytes())
        h.update(np.concatenate([ok[tb[s['tid']]] for s in secs]).tobytes())
        h.update(repr((a.eye, a.samples, nx, nz)).encode())
        key, cpath = h.hexdigest(), os.path.join(os.path.dirname(os.path.abspath(a.dst)), 'pvs_' + h.hexdigest()[:20] + '.bin')
        vis = None
        try:
            with open(cpath, 'rb') as f:
                if f.read(40) == key.encode():
                    vis = np.frombuffer(f.read(), dtype=np.uint8).astype(bool)
                    vis = vis.reshape(len(secs), len(secs)) if vis.size == len(secs) ** 2 else None
        except (OSError, ValueError):
            vis = None
        if vis is not None:
            print('k64world: PVS from cache %s' % cpath)
        else:
            vis = build_pvs(m, secs, a, nx, nz, lambda s: ok[tb[s['tid']]])
            try:
                with open(cpath, 'wb') as f:
                    f.write(key.encode() + vis.astype(np.uint8).tobytes())
            except OSError:
                pass
    dpvs = None
    if vis is not None and a.draw_pvs:
        def dpvs(dtris, dsec):
            h2 = hashlib.sha1(b'k64dpvs1' + key.encode())
            for t in dtris:
                h2.update(np.ascontiguousarray(t, dtype=np.int64).tobytes())
            h2.update(np.array(dsec, dtype=np.int64).tobytes())
            cp = os.path.join(os.path.dirname(os.path.abspath(a.dst)), 'dpvs_' + h2.hexdigest()[:20] + '.bin')
            try:
                raw = open(cp, 'rb').read()
                if len(raw) == len(secs) * len(dtris):
                    print('k64world: draw PVS from cache %s' % cp)
                    return np.frombuffer(raw, dtype=np.uint8).astype(bool).reshape(len(secs), len(dtris))
            except OSError:
                pass
            r = build_dpvs(m, secs, a, lambda sc: ok[tb[sc['tid']]], vis, dtris, dsec)
            try:
                open(cp, 'wb').write(r.astype(np.uint8).tobytes())
            except OSError:
                pass
            return r
    lm = None
    if a.lightmap:
        import json
        from PIL import Image
        jd = json.load(open(a.lightmap))
        pg = jd['page'] if isinstance(jd['page'], list) else [jd['page']]
        base = os.path.dirname(os.path.abspath(a.lightmap))
        lm = dict(jd, pages=[Image.open(os.path.join(base, x)) for x in pg])
        lm['shift'] = tuple(jd.get('shift', (2, 2)))
        lm.setdefault('lm_tmem', 0)
        lm.setdefault('base_tmem', 0x400)
        lm.setdefault('patch_page', [0] * len(lm['patches']))
    elif a.lm_glb:
        import k64lightmap as kl
        uv1, tp, imgs = kl.read_glb(g, m)
        if a.lm_floor > 0.0:                # minimum light (0..255) so unlit surfaces keep a hint of their texture
            imgs = [np.maximum(im, a.lm_floor) for im in imgs]
        if a.lm_gamma != 1.0:               # brighten dark light before the 16-colour quantiser (more palette steps in the darks)
            imgs = [255.0 * (im / 255.0) ** (1.0 / a.lm_gamma) for im in imgs]
        if (tp < 0).any():                  # triangles without a lightmap: one fullbright patch (all light = white)
            tp = np.where(tp < 0, len(imgs), tp)
            imgs.append(np.full((2, 2, 3), 255.0))
        tsec = np.zeros(len(m.tris), np.int64)
        for si, sc in enumerate(secs):
            tsec[sc['tid']] = si
        tsec += m.vmat[m.tris[:, 0]].astype(np.int64) * len(secs)   # packing order (material, sector): a material's patches share few pages
        pw, ph = (int(x) for x in a.lm_page.lower().split('x'))
        base_tmem = pw * ph // 2
        for bt in batches:
            if bt['img'] is not None and bt['fmt'] == 'ci4' and not bt.get('split') and not bt['mips']:
                w0, h0 = bt['size']
                w, h = w0, h0
                while w * h // 2 > 2048 - base_tmem and w * h > 16:    # halve the longer side until it fits next to the page
                    if w >= h:
                        w //= 2
                    else:
                        h //= 2
                if (w, h) != (w0, h0):
                    from PIL import Image
                    print('k64world: %s %dx%d -> %dx%d to fit TMEM next to a %dx%d lightmap page'
                          % (bt.get('name', '?'), w0, h0, w, h, pw, ph), file=sys.stderr)
                    bt['img'] = bt['img'].resize((w, h), Image.LANCZOS)
                    bt['size'] = (w, h)
            elif bt['img'] is not None and bt['fmt'] == 'ci4' and bt['size'][0] * bt['size'][1] // 2 > 2048 - base_tmem:
                print('k64world: warning: %s (%dx%d) does not fit TMEM next to a %dx%d page: no lightmap'
                      % (bt.get('name', '?'), bt['size'][0], bt['size'][1], pw, ph), file=sys.stderr)
                bt['nolm'] = True
        key, make = kl.build(m, uv1, tp, imgs, tsec, pw, ph, a.lm_bias, 0, base_tmem)
        lm = kl.cached(a.dst + '.lm', key, make)
        lm['shift'] = (0, 0)
        print('k64world: lightmap: %d patches in %d pages of %dx%d' % (len(lm['patches']), len(lm['pages']), pw, ph))
    if lm:
        lm['mips'] = a.lm_mips
    blob, info = write_blob(m, batches, secs, a.flip, src=a.src, grid=(float(lo[0]), float(lo[2]), cell, nx, nz, grid), vis=vis, lm=lm, dpvs=dpvs,
                            dbox=a.draw_box or a.draw_facing > 0, cull_min=a.chunk_cull, rawrun=a.lm_rawrun, split=a.draw_split,
                            facing=a.draw_facing)
    try:
        same = open(a.dst, 'rb').read() == blob
    except OSError:
        same = False
    if not same:                            # an identical output keeps its time stamp: nothing downstream rebuilds
        with open(a.dst, 'wb') as f:
            f.write(blob)
    print('k64world: %s: %d tris, %d verts, %d sectors (%dx%d, cell %g), %d materials, %d draws, %d commands, '
          'lattice %g, %s, %d bytes'
          % (a.dst, len(m.tris), info['verts'], len(secs), nx, nz, cell, len(batches), info['draws'], info['cmds'],
             info['scale'], 'PVS %.1f sectors seen on average' % info['npvs'] if vis is not None else 'no PVS', len(blob)))


def lm_cmds(sl4, tl4, shift, psize, tmem, tile=1, pal=1):
    """Per-patch lightmap state as three raw RDP commands of a kgfx sublist (8 bytes each, opcode |
    0xC0): SYNC_TILE, SET_TILE (format CI = 2, size 4 bit = 0: the CI4 page tile with this patch's shift) and SET_TILE_SIZE(tile, sl, tl)
    in 10.2 texels, taken modulo the repeating page."""
    pw, ph = psize
    line = pw // 2 // 8                                         # CI4 row in 64-bit words
    sf = lambda v: v if v >= 0 else 16 + v                      # shift field: 11..15 shift up
    t = ((0xC0 | 0x35) << 56 | 2 << 53 | 0 << 51 | (line & 0x1FF) << 41 | (tmem // 8) << 32 | tile << 24 | pal << 20
         | (ph.bit_length() - 1) << 14 | sf(shift[1]) << 10 | (pw.bit_length() - 1) << 4 | sf(shift[0]))
    w = (0xC0 | 0x32) << 56 | (sl4 & 0xFFF) << 44 | (tl4 & 0xFFF) << 32 | tile << 24 | ((sl4 + 4) & 0xFFF) << 12 | ((tl4 + 4) & 0xFFF)
    return [((0xC0 | 0x28) << 24, 0), (t >> 32, t & 0xFFFFFFFF), (w >> 32, w & 0xFFFFFFFF)]


def lm_patch_offsets(m, lm):
    """Per patch: (sl4, tl4) of its SET_TILE_SIZE. lm['patches'][p] = (ox, oy): where, in lightmap
    texels, the patch's smallest base texel coordinate (over its triangles' vertices) lands; the lightmap
    coordinate is (base s >> shift) - sl, so sl = smin / 2^shift - ox (quarter texels). The shift is
    lm['patch_shift'][p] or the global lm['shift']."""
    tp = np.asarray(lm['tri_patch'], dtype=np.int64)
    if len(tp) != len(m.tris):
        sys.exit('k64world: lightmap tri_patch has %d entries, the mesh %d triangles' % (len(tp), len(m.tris)))
    out = []
    for p, (ox, oy) in enumerate(lm['patches']):
        ss, st = lm['patch_shift'][p] if 'patch_shift' in lm else lm['shift']
        sel = np.nonzero(tp == p)[0]
        if len(sel) == 0:
            out.append((0, 0))
            continue
        uv = m.uv[m.tris[sel]].reshape(-1, 2)
        smin, tmin = float(uv[:, 0].min()), float(uv[:, 1].min())
        out.append((int(round((smin / 2.0 ** ss - ox) * 4)) & 0xFFF, int(round((tmin / 2.0 ** st - oy) * 4)) & 0xFFF))
    return out


def rawrun_face(c, vout, pos):
    """RAWRUN facing test (kgfx piece RAWRUN, vtx.S): for each RAWRUN header in the draw's commands c whose run is
    followed by TRI slots of one plane (a lightmap patch; the shared fullbright patch is not planar), the header
    gets the skip count (w0 bits 15..8) and the refs of the run's largest triangle (w1 bits 23..0): the RSP skips
    the state and those TRIs when that triangle clearly faces away. vout: vertex index per VTX offset / 16."""
    slots, n = {}, 0
    for i, (w0, w1) in enumerate(c):
        op = w0 >> 24
        if op == km.OP_VTX:
            dest, cnt = (w0 >> 16) & 0xFF, (w0 >> 8) & 0xFF
            for k in range(cnt):
                slots[dest + k] = vout[w1 // 16 + k]
            continue
        if op != OP_RAWRUN:
            continue
        j = i + 1 + (w0 & 0xFF)
        tris = []
        while j < len(c) and c[j][0] >> 24 == km.OP_TRI:
            tris.append(c[j][0] & 0xFFFFFF)
            if c[j][1] >> 24:
                tris.append(c[j][1] & 0xFFFFFF)
            j += 1
        skip = j - (i + 1 + (w0 & 0xFF))
        if not tris or skip > 255:
            continue
        P = np.array([[pos[slots[(((t >> sh) & 0xFF) - 0x20) // 5]] for sh in (16, 8, 0)] for t in tris],
                     dtype=np.float64)
        nr = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
        area = np.linalg.norm(nr, axis=1)
        b = int(np.argmax(area))
        if area[b] <= 0:
            continue
        nb = nr[b] / area[b]
        ext = float(np.ptp(P.reshape(-1, 3), axis=0).max()) or 1.0
        # one plane: every triangle with area faces like the largest one, every vertex on its plane
        if (nr[area > 0] @ nb <= 0.9999 * area[area > 0]).any() or np.abs((P.reshape(-1, 3) - P[b, 0]) @ nb).max() > 1e-4 * ext:
            continue
        c[i] = (OP_RAWRUN << 24 | skip << 8 | (w0 & 0xFF), tris[b])
        n += 1
    return n


def facing_keys(m, st, flip, fmin):
    """--draw-facing: a key per triangle of st, the same for triangles of one exact facing when at least fmin of them share it
    (k64_world_draw then skips the whole group when it faces away), -1 for the rest (one mixed draw)."""
    tr = m.pos[st]
    nn = np.cross(tr[:, 1] - tr[:, 0], tr[:, 2] - tr[:, 0])
    if flip:
        nn = -nn
    ln = np.linalg.norm(nn, axis=1)
    nn = nn / np.maximum(ln, 1e-12)[:, None]
    q = np.round(nn * 1024.0).astype(np.int64)
    k = (q[:, 0] + 2048) * 4096 * 4096 + (q[:, 1] + 2048) * 4096 + (q[:, 2] + 2048)
    k[ln <= 0] = -1
    u, inv, cnt = np.unique(k, return_inverse=True, return_counts=True)
    keep = (cnt >= fmin) & (u >= 0)
    return np.where(keep[inv], k, -1)


def write_blob(m, batches, secs, flip, src='world', grid=None, vis=None, lm=None, dpvs=None, dbox=False, cull_min=0, rawrun=False, split=0.0,
               facing=0):
    """Mesh (k64model.load_mats layout) + sectors -> 'K6W1' blob bytes and stats. secs: dicts with
    'tris' (vertex index triples), 'tid' (triangle indices into m.tris), 'lo', 'hi'. grid:
    (x0, z0, cell, nx, nz, cell -> sector list) or None (one cell, sector 0). vis: bool matrix
    sector x sector (PVS) or None. lm: lightmap description (docs/LIGHTMAPS.md) or None -> 'K6W1':
    {'pages': [PIL image (CI4 page, <= 16 colours, all the same power-of-two size)], 'shift': (ss, st),
     'patch_shift': optional [(ss, st)] per patch, 'patch_page': page per patch,
     'lm_tmem': int, 'base_tmem': int, 'tri_patch': patch id per triangle of m.tris,
     'patches': [(ox, oy)] lightmap texel of each patch's smallest base coordinate}. Textured ci4
    batches become K64_WORLD_MAT_LIGHTMAP materials; the draws are (material, page, sector) sublists, cut
    per patch, each led by that patch's lightmap state; sorted by material, then page (patches are packed in
    (material, sector) order, so a material's pages are a contiguous range and the page left by one material
    often starts the next), then sector. Output 'K6W2'."""
    k6w2 = bool(lm) or (dpvs is not None and vis is not None)   # K6W2 header: lightmaps, or a draw PVS alone (no pages)
    hs = HDR_SIZE + (LM_HDR_SIZE if k6w2 else 0)
    import k64bake
    tb = m.vmat[m.tris[:, 0]]
    if grid is None:
        grid = (0.0, 0.0, 1.0, 1, 1, [0])
    if len(secs) > 0xFFFE:
        sys.exit('k64world: too many sectors')
    # lattice: power-of-two step so origins are exact floats; sector extents fit the s16 range
    # comfortably (small coordinates keep the s15.16 matrix precise)
    half = max(float((s['hi'] - s['lo']).max()) * 0.5 for s in secs)
    scale = 2.0 ** math.ceil(math.log2(max(half, 1e-6) / VREF_EXTENT))
    G = np.round(m.pos / scale).astype(np.int64)
    # one sublist per (material, sector); the draw table is sorted by material, then sector
    vout, vsec, cmds, draws, mats = [], [], [], [], []
    dv0 = []                                # first vertex (in vout) of each draw: its vertices are contiguous
    dtris = []
    # rawrun: a patch's raw RDP state goes as one K64_KGFX_OP_RAWRUN command (n in w0 bits 7..0) + its n raw slots
    # (header flag K64_WORLD_HDR_RAWRUN; kgfx piece RAWRUN). CULL ranges count slots, so they stay right.
    run = (lambda c: [(OP_RAWRUN << 24 | len(c), 0)] + c) if rawrun else (lambda c: c)
    nface = [0]
    if lm:
        offs_lm = lm_patch_offsets(m, lm)
        tp = np.asarray(lm['tri_patch'], dtype=np.int64)
        psize = lm['pages'][0].size
        pp = lm['patch_page']
        for bt in batches:
            if bt['img'] is not None and bt['fmt'] == 'ci4' and not bt['mips'] and not bt.get('split') and not bt.get('nolm'):
                bt['flags'] |= MAT_LIGHTMAP
                if lm.get('mips', 0) > 1 and min(bt['size']) >= 4:
                    bt['lmmips'] = lm['mips']
                if bt.get('name', '').startswith('XLU_'):
                    bt['flags'] |= MAT_XLU
    for b in range(len(batches)):
        first = len(draws)
        lmb = bool(lm) and bool(batches[b]['flags'] & MAT_LIGHTMAP)
        jobs = []                               # (page, sector, [(patch, triangles)])
        for si, s in enumerate(secs):
            sel = tb[s['tid']] == b
            if not sel.any():
                continue
            if lmb:
                pid = tp[s['tid'][sel]]
                byp = {}
                for p in np.unique(pid):
                    byp.setdefault(pp[int(p)], []).append((int(p), s['tris'][sel][pid == p]))
                for pg, groups in byp.items():
                    jobs.append((pg, si, groups))
            elif split > 0 or facing > 0:
                # --draw-split: the sector's triangles of this material cut by centroid into an XZ grid of `split`
                # units, one draw each: smaller draw boxes, so k64_world_draw's box / facing tests skip more.
                # --draw-facing N: also one draw per exact facing shared by at least N triangles (the rest: one mixed
                # draw), so a wall group facing away from the eye is skipped whole, its vertices included
                st = s['tris'][sel]
                k = np.zeros(len(st), dtype=np.int64)
                if split > 0:
                    c = m.pos[st].mean(axis=1)
                    kx = np.floor((c[:, 0] - s['lo'][0]) / split).astype(np.int64)
                    kz = np.floor((c[:, 2] - s['lo'][2]) / split).astype(np.int64)
                    k = kx * 4096 + kz
                if facing > 0:
                    fk = facing_keys(m, st, flip, facing)
                    _, fk = np.unique(fk, return_inverse=True)
                    k = k * 65536 + fk.reshape(-1)
                for u in np.unique(k):
                    jobs.append((NOPAGE, si, [(None, st[k == u])]))
            else:
                jobs.append((NOPAGE, si, [(None, s['tris'][sel])]))
        jobs.sort(key=lambda j: (j[0] if lmb else 0, j[1]))
        for pg, si, groups in jobs:
            draws.append((len(cmds), si, pg))
            dv0.append(len(vout))
            dtris.append(np.concatenate([gt for _, gt in groups]))
            if groups[0][0] is not None and not os.environ.get('K64WORLD_PATCH_LOADS'):
                # Lightmapped draw: all its patches share the vertex loads (one VTX per cache-full chunk instead
                # of one per patch); each chunk's triangles go by patch and a patch's lightmap state (raw RDP:
                # SYNC_TILE, SET_TILE only when the shift changes, SET_TILE_SIZE) comes before its first triangle.
                allt = np.concatenate([gt for _, gt in groups])
                tpat = np.concatenate([np.full(len(gt), pat, dtype=np.int64) for pat, gt in groups])
                uniq, inv = np.unique(allt, return_inverse=True)
                v = copy.copy(m)
                v.pos, v.tris, v.vb = m.pos[uniq], inv.reshape(-1, 3), [0] * len(uniq)
                last_t = [None]

                def key_cmds(pat, full=False):
                    # full: the patch closing a chunk behind a CULL (the SET_TILE before it may have been skipped)
                    sh = lm['patch_shift'][pat] if 'patch_shift' in lm else lm['shift']
                    c3 = lm_cmds(*offs_lm[pat], sh, psize, lm['lm_tmem'])
                    if c3[1] == last_t[0] and not full:
                        return run([c3[0], c3[2]])
                    last_t[0] = c3[1]
                    return run(c3)
                n0 = len(vout)
                c, vout = km.build_cmds(v, km.chunk(v), flip, vout, tri_key=lambda t: int(tpat[t]), key_cmds=key_cmds,
                                        cull_min=cull_min)
                vout[n0:] = [int(uniq[x]) for x in vout[n0:]]
                vsec += [si] * (len(vout) - n0)
                c = [x for x in c if x[0] >> 24 != km.OP_MTX]
                if rawrun:
                    nface[0] += rawrun_face(c, vout, m.pos)
                cmds += c
                continue
            for gi, (pat, gt) in enumerate(groups):
                uniq, inv = np.unique(gt, return_inverse=True)   # only this draw's vertices
                v = copy.copy(m)
                v.pos, v.tris, v.vb = m.pos[uniq], inv.reshape(-1, 3), [0] * len(uniq)
                n0 = len(vout)
                c, vout = km.build_cmds(v, km.chunk(v), flip, vout, cull_min=cull_min)
                vout[n0:] = [int(uniq[x]) for x in vout[n0:]]
                vsec += [si] * (len(vout) - n0)
                c = [x for x in c if x[0] >> 24 != km.OP_MTX]      # the runtime loads the sector's
                if pat is not None:
                    sh = lm['patch_shift'][pat] if 'patch_shift' in lm else lm['shift']
                    cmds += run(lm_cmds(*offs_lm[pat], sh, psize, lm['lm_tmem']))
                if gi < len(groups) - 1:
                    c = [x for x in c if x[0] >> 24 != km.OP_RET]  # one RET at the end of the draw
                cmds += c
        mats.append((first, len(draws) - first))
    if rawrun:
        print('k64world: rawrun: %d patch runs with a facing test' % nface[0])
    for s in secs:
        c = (s['lo'] + s['hi']) * 0.5
        s['o'] = np.round(c / scale).astype(np.int64)
    # ---- blob
    body = bytearray()

    def put(data, align=16):
        body.extend(bytes((-(len(body) + hs)) & (align - 1)))
        off = len(body) + hs
        body.extend(data)
        return off
    vb = bytearray()
    for v, si in zip(vout, vsec):
        x, y, z = (int(c) for c in G[v] - secs[si]['o'])
        if max(abs(x), abs(y), abs(z)) > 32767:
            sys.exit('k64world: vertex out of the sector range (a triangle far bigger than --cell?)')
        s_, t_ = m.uv[v]
        vb += struct.pack('>hhhHBBBBhh', x, y, z, km.pack_normal(m.nrm[v]), *(int(c) for c in m.col[v]),
                          int(round(float(np.clip(s_, -1023.9, 1023.9)) * 32)),
                          int(round(float(np.clip(t_, -1023.9, 1023.9)) * 32)))
    off_verts = put(bytes(vb))
    off_cmds = put(b''.join(struct.pack('>II', h, l) for h, l in cmds))
    gx0, gz0, cell, nx, nz, cells = grid
    off_grid = put(struct.pack('>%dH' % len(cells), *cells), 4)
    pvs_bytes, off_pvs, npvs = 0, 0, 0.0
    if vis is not None:
        npvs = float(vis.sum()) / len(secs)
        pvs_bytes = (len(secs) + 7) // 8
        bits = bytearray(pvs_bytes * len(secs))
        for i in range(len(secs)):
            for j in np.nonzero(vis[i])[0]:
                bits[i * pvs_bytes + (int(j) >> 3)] |= 0x80 >> (int(j) & 7)
        off_pvs = put(bytes(bits), 1)
    off_dpvs = 0
    if dpvs is not None and vis is not None:
        dv = dpvs(dtris, [d[1] for d in draws])
        db = (len(draws) + 7) // 8
        bits = bytearray(db * len(secs))
        for i in range(len(secs)):
            for j in np.nonzero(dv[i])[0]:
                bits[i * db + (int(j) >> 3)] |= 0x80 >> (int(j) & 7)
        off_dpvs = put(bytes(bits), 1)
        dsecs = [d[1] for d in draws]
        print('k64world: draw PVS: %.1f of %d draws seen on average (sector PVS alone: %.1f)' % (
            dv.sum() / len(secs), len(draws), sum(float(vis[i][dsecs].sum()) for i in range(len(secs))) / len(secs)))
    off_sectors = put(b''.join(struct.pack('>9f', *s['lo'], *s['hi'], *(s['o'] * scale)) for s in secs), 4)
    off_draws = put(b''.join(struct.pack('>IHH', off_cmds + c * 8, si, pg) for c, si, pg in draws), 4)
    hflags = HDR_RAWRUN if (rawrun and lm) else 0
    if dbox:
        # Per draw, right after the draw table (header flags bit 0, K64_WORLD_HDR_DBOX), 8 bytes: the box of its vertices in
        # units of 2^k lattice steps from the sector origin (s8 lo xyz rounded down, hi xyz rounded up; k = header flags
        # bits 4..7, the smallest that fits every box) and, when all its triangles share one facing, the index (1..255) of
        # that normal in a palette of 256 x (s8 xyz x127, pad) after the boxes (0 = several, or a normal past the palette's
        # 255): the runtime skips a draw whose box is outside the view frustum, or that is wholly behind its planes.
        ends = dv0[1:] + [len(vout)]
        boxes, norms = [], []
        for di, (c, si, pg) in enumerate(draws):
            g = G[np.asarray(vout[dv0[di]:ends[di]], dtype=np.int64)] - secs[si]['o']
            boxes.append((g.min(0), g.max(0)))
            tr = m.pos[dtris[di]]
            nn = np.cross(tr[:, 1] - tr[:, 0], tr[:, 2] - tr[:, 0])
            if flip:
                nn = -nn
            ln = np.linalg.norm(nn, axis=1)
            nq = None
            if (ln > 0).all() and len(nn):
                nn = nn / ln[:, None]
                mn = nn.mean(0)
                mn /= max(np.linalg.norm(mn), 1e-12)
                if (nn @ mn).min() > 0.9999:
                    nq = tuple(int(x) for x in np.clip(np.round(mn * 127.0), -127, 127))
            norms.append(nq)
        ext = max([max(int(-lo.min()), int(hi.max())) for lo, hi in boxes] + [1])
        bk = 0
        while (ext + (1 << bk) - 1) >> bk > 127:
            bk += 1
        if bk > 15:
            sys.exit('k64world: draw box too big for the box format')
        from collections import Counter
        pal = [n for n, _ in Counter(n for n in norms if n is not None).most_common(255)]
        pidx = {n: i + 1 for i, n in enumerate(pal)}
        dbb = bytearray()
        none1 = 0
        for (lo3, hi3), nq in zip(boxes, norms):
            ni = pidx.get(nq, 0) if nq is not None else 0
            none1 += ni != 0
            dbb += struct.pack('>6bBB', *(int(x) >> bk for x in lo3), *(-((-int(x)) >> bk) for x in hi3), ni, 0)
        dbb += bytes(4) + b''.join(struct.pack('>3bB', *n, 0) for n in pal) + bytes(4 * (255 - len(pal)))
        off_dbox = put(bytes(dbb), 4)
        assert off_dbox == off_draws + 8 * len(draws)
        hflags |= 1 | bk << 4
        print('k64world: draw boxes: %d draws (units of %d lattice steps), %d with one facing (palette %d)' % (
            len(draws), 1 << bk, none1, len(pal)))
    # the RSP reads everything up to here: the runtime writes it back from the blob's start
    flush_end = len(body) + hs
    offs = [put(k64bake.tex_blob(bt['img'], bt['fmt'], src, bt['mips'] or bt.get('lmmips', False))) if bt['img'] is not None else 0 for bt in batches]
    if lm:
        pofs = [put(k64bake.tex_blob(im, 'ci4', src)) for im in lm['pages']]
        off_lm = put(b''.join(struct.pack('>I', o) for o in pofs), 4)
    else:
        off_lm = 0
    off_mats = put(b''.join(struct.pack('>IIII', offs[i], batches[i]['flags'], mats[i][0], mats[i][1])
                            for i in range(len(batches))), 4)
    hdr = struct.pack(HDR, b'K6W2' if k6w2 else b'K6W1', len(batches), len(secs), len(draws), len(cmds), nx, nz, pvs_bytes, hflags,
                      gx0, gz0, cell, scale,
                      off_mats, off_sectors, off_draws, off_cmds, off_verts, off_grid, off_pvs, flush_end)
    assert len(hdr) == HDR_SIZE
    if lm:
        hdr += struct.pack(LM_HDR, off_lm, lm['shift'][0], lm['shift'][1], lm['lm_tmem'], lm['base_tmem'], len(lm['pages']), off_dpvs)
    elif k6w2:                               # draw PVS without lightmaps: an empty page table (off_lm points past the commands)
        hdr += struct.pack(LM_HDR, off_dpvs, 0, 0, 0, 0x400, 0, off_dpvs)
    nvtx = sum(1 for h, _ in cmds if h >> 24 == km.OP_VTX)
    nraw = sum(1 for h, _ in cmds if h >> 24 >= 0xC0)
    print('k64world: commands: %d VTX (%.1f vertices each), %d raw RDP' % (nvtx, len(vout) / max(nvtx, 1), nraw))
    return hdr + bytes(body), dict(verts=len(vout), draws=len(draws), cmds=len(cmds), scale=scale, npvs=npvs)


def add_args(sp):
    w = sp.add_parser('world', help='static scene -> sectors, sublists per material, PVS (k64/world.h)')
    w.add_argument('src'); w.add_argument('dst')
    w.add_argument('--cell', type=float, default=0, help='sector side in scene units (0 = about 12 per side)')
    w.add_argument('--mat-fmt', default='', help='format per material, as in `model --materials` (+split to tile)')
    w.add_argument('--eye', type=float, default=1.5, help='PVS: eye height over the surfaces, scene units')
    w.add_argument('--eye-mat', default='', help='PVS: materials the camera moves over, comma separated (default all); '
                   'from anywhere else the PVS only holds what sees that place, so keep the camera over them')
    w.add_argument('--samples', type=int, default=12, help='PVS: eye and target samples per sector')
    w.add_argument('--draw-pvs', action='store_true', help='also a PVS per draw (sector x draw bit matrix, k64_world_lm_t.off_dpvs; '
                   'a K6W2 blob, with no lightmap pages when there is no --lightmap)')
    w.add_argument('--draw-split', type=float, default=0, help='with --draw-box: cut the draws of each sector (one per material) by triangle '
                   'centroid into an XZ grid of this side, scene units (smaller boxes to cull; 0 = one draw per material and sector)')
    w.add_argument('--draw-facing', type=int, default=0, help='N > 0 (implies --draw-box): one draw per exact facing shared by at '
                   'least N triangles of a material in a sector (the rest: one mixed draw), so k64_world_draw skips the groups '
                   'facing away from the eye, vertex loads included')
    w.add_argument('--draw-box', action='store_true', help='per draw: box + single facing after the draw table (header pad bit 0): '
                   'the runtime skips draws outside the frustum or facing away (k64_world_draw)')
    w.add_argument('--lm-rawrun', action='store_true', help='each lightmap patch state as one RAWRUN command + its raw '
                   'slots (header flag 2; needs a libk64 with the kgfx RAWRUN piece)')
    w.add_argument('--chunk-cull', type=int, default=0, help='N > 0: a CULL after each vertex load of a draw of several loads, '
                   'when at least N triangle units would be skipped (all its vertices outside one frustum plane)')
    w.add_argument('--no-pvs', action='store_true', help='skip the PVS: every sector may see every other')
    w.add_argument('--lightmap', default='', help='lightmap description (JSON: page, shift, lm_tmem, base_tmem, '
                   'tri_patch, patches; docs/LIGHTMAPS.md): K6W2 blob, ci4 materials drawn in two cycles')
    w.add_argument('--lm-glb', action='store_true', help='lightmaps from the glTF: TEXCOORD_1 + primitive extras '
                   'k64_lm (an image index) per patch (tools/k64lightmap.py): atlas packed and quantised here')
    w.add_argument('--lm-page', default='64x32', help='lightmap page size (power-of-two WxH CI4 texels; page + base '
                   'texture must fit the 2 KB of TMEM texels: 64x32 leaves 32x32 for the base)')
    w.add_argument('--lm-floor', type=float, default=0.0, help='lightmap floor, 0..255 (before --lm-gamma)')
    w.add_argument('--lm-gamma', type=float, default=1.0, help='lightmap display gamma: light = light^(1/gamma) before '
                   'quantising (>1 brightens dark scenes)')
    w.add_argument('--lm-mips', type=int, default=0, help='mip chain of the lightmapped ci4 materials (levels, level 0 included; '
                   '0 = none): the runtime picks one level per sector by distance (k64_world_t.lod_dist), see docs/LIGHTMAPS.md')
    w.add_argument('--lm-bias', type=int, default=0, help='lightmap density: +1 halves the texels per base texel')
    w.add_argument('--flip', action='store_true', help='reverse the winding')
