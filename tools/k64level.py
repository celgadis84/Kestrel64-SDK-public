#!/usr/bin/env python3
# k64level: bakes the gameplay side of a glTF level into a .k64l blob (include/k64/level.h).
#
#   k64level.py level.glb level.k64l [--cell 4] [--col-all] [--preview out.png]
#
# Nodes by name prefix (Blender object names; export with custom properties = glTF extras):
#   col*     level collision triangles, world space. With no col* node (or --col-all) every mesh
#            that is not one of the kinds below is collision.
#   kin_*    kinematic body: its mesh in its own space (origin + yaw of the node; scale and
#            tilt baked into the vertices). extras: move [x, y, z], period, spin, phase.
#   path_*   2.5D track: a chain of loose edges (a curve converted to mesh). Runs from the end
#            with the smallest x (extras reverse = 1 flips it); extras round (default 1 m).
#   trig_*   trigger: the box around its mesh. extras id. Parented to a kin_* it rides it.
#   spawn_*  empty: position + yaw.
# Triangles are one-sided (counter-clockwise from the solid side), as the glTF winding gives.
# Grids are built here exactly as k64_colmesh_build lays them out (float32 cell math), each
# triangle put in the cells of its box grown by 1 mm so the run-time queries stay conservative.
import argparse
import math
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import k64model as km

MAGIC = b'K64L'
VERSION = 2
HDR = '>4sHHHHHH'                    # magic, version, nkin, npath, ntrig, nspawn, pad
MESH = '>7I4Hf6ff'                   # offsets verts idx normals stamp cell_start cell_tris tbox; ntri gw gd pad; cell;
                                     # bounds; qscale (tbox: u16 lo xyz / hi xyz per triangle, k64/col/mesh.h)
MOTION = '>12f'                      # base[3] base_yaw move[3] period spin phase (+ 2 spare)
KIN_TAIL = '>I'
PATH = '>IIIHHff'                    # name, off_pts, off_cum, n, pad, round, len
TRIG = '>6fhHI'                      # lo[3] hi[3] kin id name
SPAWN = '>4fI'                       # pos[3] yaw name
OFFS = '>4I'                         # off_kin off_path off_trig off_spawn
EPS = 1e-3
KINDS = ('kin_', 'path_', 'trig_', 'spawn_')


def name_hash(s):
    h = 2166136261
    for c in s.encode('utf-8'):
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


class Blob:
    def __init__(self):
        self.b = bytearray()

    def align(self, a):
        while len(self.b) % a:
            self.b.append(0)

    def put(self, data, a=8):
        self.align(a)
        o = len(self.b)
        self.b += data
        return o


def node_tris(g, ni, M):
    """World (or M-space) positions and triangles of node ni's mesh (TRIANGLES primitives)."""
    n = g.j['nodes'][ni]
    P, T = [], []
    base = 0
    for prim in g.j['meshes'][n['mesh']]['primitives']:
        if prim.get('mode', 4) != 4:
            continue
        p = g.acc(prim['attributes']['POSITION'])
        idx = g.acc(prim['indices']).astype(np.int64) if 'indices' in prim else np.arange(len(p))
        ph = np.c_[p, np.ones(len(p))] @ M.T
        P.append(ph[:, :3])
        T.append(idx.reshape(-1, 3) + base)
        base += len(p)
    if not P:
        return np.zeros((0, 3)), np.zeros((0, 3), np.int64)
    return np.vstack(P), np.vstack(T)


def node_lines(g, ni, M):
    n = g.j['nodes'][ni]
    P, E = [], []
    base = 0
    for prim in g.j['meshes'][n['mesh']]['primitives']:
        mode = prim.get('mode', 4)
        if mode not in (1, 3):
            continue
        p = g.acc(prim['attributes']['POSITION'])
        idx = g.acc(prim['indices']).astype(np.int64) if 'indices' in prim else np.arange(len(p))
        e = idx.reshape(-1, 2) if mode == 1 else np.c_[idx[:-1], idx[1:]]
        P.append((np.c_[p, np.ones(len(p))] @ M.T)[:, :3])
        E.append(e + base)
        base += len(p)
    if not P:
        return np.zeros((0, 3)), np.zeros((0, 2), np.int64)
    return np.vstack(P), np.vstack(E)


def weld(P, tol=1e-4):
    key = np.round(P / tol).astype(np.int64)
    _, first, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
    return P[first], inv.reshape(-1)


def chain(P, E, reverse):
    P, remap = weld(P)
    E = remap[E]
    adj = {}
    for a, b in E:
        if a == b:
            continue
        adj.setdefault(a, set()).add(b)
        adj.setdefault(b, set()).add(a)
    ends = [v for v, s in adj.items() if len(s) == 1]
    if len(ends) != 2 or any(len(s) > 2 for s in adj.values()):
        sys.exit('k64level: a path must be one open chain of edges')
    start = min(ends, key=lambda v: (P[v][0], P[v][2]))
    order, prev, cur = [start], -1, start
    while True:
        nxt = [v for v in adj[cur] if v != prev]
        if not nxt:
            break
        prev, cur = cur, nxt[0]
        order.append(cur)
    pts = P[order]
    return pts[::-1] if reverse else pts


def yaw_of(M):
    # rotate_y(yaw) maps local x to (cos, 0, -sin)
    return math.atan2(-M[2, 0], M[0, 0])


def rot_y(v, yaw):
    s, c = math.sin(yaw), math.cos(yaw)
    return np.c_[c * v[:, 0] + s * v[:, 2], v[:, 1], -s * v[:, 0] + c * v[:, 2]]


def f32(x):
    return np.float32(x)


def build_grid(P, T, cell):
    """Grid exactly as k64_colmesh_build lays it out. Returns dict of arrays + fields."""
    P = P.astype(np.float32)
    T = T.astype(np.int64)
    if len(T) > 0xFFFF or len(P) > 0xFFFF:
        sys.exit('k64level: mesh over 65535 triangles / vertices')
    tri = P[T]                                         # (n, 3, 3)
    lo = tri.min((0, 1)).astype(np.float32)
    hi = tri.max((0, 1)).astype(np.float32)
    inv = f32(1.0) / f32(cell)
    gw = int(math.floor(f32(hi[0] - lo[0]) * inv)) + 1
    gd = int(math.floor(f32(hi[2] - lo[2]) * inv)) + 1

    def cell_of(v, a, n):
        return min(max(int(math.floor(f32(f32(v) - lo[a]) * inv)), 0), n - 1)

    cells = [[] for _ in range(gw * gd)]
    for t in range(len(T)):
        tlo, thi = tri[t].min(0), tri[t].max(0)
        x0, x1 = cell_of(tlo[0] - EPS, 0, gw), cell_of(thi[0] + EPS, 0, gw)
        z0, z1 = cell_of(tlo[2] - EPS, 2, gd), cell_of(thi[2] + EPS, 2, gd)
        for z in range(z0, z1 + 1):
            for x in range(x0, x1 + 1):
                cells[z * gw + x].append(t)
    start = [0]
    for c in cells:
        start.append(start[-1] + len(c))
    if start[-1] > 0xFFFF:
        sys.exit('k64level: over 65535 triangle-cell references: raise --cell')
    a, b, c = tri[:, 0].astype(np.float64), tri[:, 1].astype(np.float64), tri[:, 2].astype(np.float64)
    nrm = np.cross(b - a, c - a)
    ln = np.linalg.norm(nrm, axis=1)
    nrm = np.where(ln[:, None] > 1e-9, nrm / np.maximum(ln, 1e-30)[:, None], 0.0)
    # quantised triangle bounds, as k64_colmesh_build's fill_tbox (lo rounded down - 1, hi + 2)
    e = f32(max(f32(hi[0] - lo[0]), f32(hi[1] - lo[1]), f32(hi[2] - lo[2])))
    qs = f32(f32(65000.0) / e) if e > 1e-6 else f32(1.0)
    tlo = np.floor((tri.min(1) - lo).astype(np.float32) * qs).astype(np.int64) - 1
    thi = np.floor((tri.max(1) - lo).astype(np.float32) * qs).astype(np.int64) + 2
    tbox = np.clip(np.c_[tlo, thi], 0, 0xFFFF).astype(np.uint16)
    return dict(P=P, T=T, normals=nrm.astype(np.float32), start=np.array(start, np.uint16),
                tris=np.array([t for c in cells for t in c], np.uint16), gw=gw, gd=gd, cell=cell, lo=lo, hi=hi,
                tbox=tbox, qscale=float(qs))


def put_mesh(blob, gr):
    ov = blob.put(gr['P'].astype('>f4').tobytes(), 16)
    oi = blob.put(gr['T'].astype('>u2').tobytes(), 4)
    on = blob.put(gr['normals'].astype('>f4').tobytes(), 16)
    os_ = blob.put(bytes(2 * len(gr['T'])), 4)
    oc = blob.put(gr['start'].astype('>u2').tobytes(), 4)
    ot = blob.put(gr['tris'].astype('>u2').tobytes(), 4)
    ob = blob.put(gr['tbox'].astype('>u2').tobytes(), 4)
    return struct.pack(MESH, ov, oi, on, os_, oc, ot, ob, len(gr['T']), gr['gw'], gr['gd'], 0, gr['cell'],
                       *gr['lo'].tolist(), *gr['hi'].tolist(), gr['qscale'])


def main():
    ap = argparse.ArgumentParser(description='bake the gameplay side of a glTF level (.k64l)')
    ap.add_argument('glb')
    ap.add_argument('out')
    ap.add_argument('--cell', type=float, default=4.0, help='collision grid cell, metres')
    ap.add_argument('--col-all', action='store_true', help='every plain mesh is collision')
    a = ap.parse_args()

    g = km.Gltf(a.glb)
    nodes = g.j['nodes']
    world, parent = {}, {}

    def walk(ni, M, par):
        Mw = M @ km.node_local(nodes[ni])
        world[ni], parent[ni] = Mw, par
        for c in nodes[ni].get('children', []):
            walk(c, Mw, ni)

    scene = g.j['scenes'][g.j.get('scene', 0)]
    for r in scene['nodes']:
        walk(r, np.eye(4), None)

    def name(ni):
        return nodes[ni].get('name', '')

    def extras(ni):
        return nodes[ni].get('extras', {}) or {}

    meshes = [ni for ni in world if 'mesh' in nodes[ni]]
    col = [ni for ni in meshes if name(ni).startswith('col')]
    if a.col_all or not col:
        col = [ni for ni in meshes if not name(ni).startswith(KINDS)]
    kin = sorted([ni for ni in meshes if name(ni).startswith('kin_')], key=name)
    paths = sorted([ni for ni in meshes if name(ni).startswith('path_')], key=name)
    trigs = sorted([ni for ni in meshes if name(ni).startswith('trig_')], key=name)
    spawns = sorted([ni for ni in world if name(ni).startswith('spawn_')], key=name)

    P, T, base = [], [], 0
    for ni in col:
        p, t = node_tris(g, ni, world[ni])
        P.append(p)
        T.append(t + base)
        base += len(p)
    if not base:
        sys.exit('k64level: no collision triangles')
    gr = build_grid(np.vstack(P), np.vstack(T), a.cell)

    blob = Blob()
    blob.put(bytes(struct.calcsize(HDR) + struct.calcsize(MESH) + struct.calcsize(OFFS)), 4)
    mesh_rec = put_mesh(blob, gr)

    kin_recs, kin_frame = [], {}
    for ni in kin:
        M = world[ni]
        pos, yaw = M[:3, 3].copy(), yaw_of(M)
        kin_frame[ni] = (pos, yaw)
        p, t = node_tris(g, ni, M)
        local = rot_y(p - pos, -yaw)
        ex = extras(ni)
        mv = ex.get('move', [0, 0, 0])
        motion = struct.pack(MOTION, *pos.tolist(), yaw, *[float(v) for v in mv], float(ex.get('period', 1.0)),
                             float(ex.get('spin', 0.0)), float(ex.get('phase', 0.0)), 0.0, 0.0)
        kin_recs.append(put_mesh(blob, build_grid(local, t, a.cell)) + motion + struct.pack(KIN_TAIL, name_hash(name(ni))))

    path_recs = []
    for ni in paths:
        p, e = node_lines(g, ni, world[ni])
        ex = extras(ni)
        pts = chain(p, e, bool(ex.get('reverse', 0)))
        pts[:, 1] = 0.0
        seg = np.linalg.norm(np.diff(pts[:, [0, 2]].astype(np.float32), axis=0), axis=1)
        cum = np.r_[0.0, np.cumsum(seg)].astype(np.float32)
        op = blob.put(pts.astype('>f4').tobytes(), 16)
        oc = blob.put(cum.astype('>f4').tobytes(), 4)
        path_recs.append(struct.pack(PATH, name_hash(name(ni)), op, oc, len(pts), 0, float(ex.get('round', 1.0)), float(cum[-1])))

    trig_recs = []
    for ni in trigs:
        par, ki = parent[ni], -1
        if par in kin_frame:
            pos, yaw = kin_frame[par]
            ki = kin.index(par)
            p, _ = node_tris(g, ni, world[ni])
            p = rot_y(p - pos, -yaw)
        else:
            p, _ = node_tris(g, ni, world[ni])
        lo, hi = p.min(0), p.max(0)
        trig_recs.append(struct.pack(TRIG, *lo.tolist(), *hi.tolist(), ki, int(extras(ni).get('id', 0)), name_hash(name(ni))))

    spawn_recs = [struct.pack(SPAWN, *world[ni][:3, 3].tolist(), yaw_of(world[ni]), name_hash(name(ni))) for ni in spawns]

    ok = blob.put(b''.join(kin_recs), 4)
    opa = blob.put(b''.join(path_recs), 4)
    otr = blob.put(b''.join(trig_recs), 4)
    osp = blob.put(b''.join(spawn_recs), 4)
    blob.align(16)
    hdr = struct.pack(HDR, MAGIC, VERSION, len(kin), len(paths), len(trigs), len(spawns), 0)
    head = hdr + mesh_rec + struct.pack(OFFS, ok, opa, otr, osp)
    blob.b[:len(head)] = head
    open(a.out, 'wb').write(bytes(blob.b))
    print('k64level: %s  col %d tris (grid %dx%d)  kin %d  paths %d  triggers %d  spawns %d  %d bytes'
          % (os.path.basename(a.out), len(gr['T']), gr['gw'], gr['gd'], len(kin), len(paths), len(trigs), len(spawns), len(blob.b)))


if __name__ == '__main__':
    main()
