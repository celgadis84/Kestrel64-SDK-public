#!/usr/bin/env python3
"""car_pages.py — the paged cars of make_cars.py: bodies modelled in Blender (blender/carbl.py
exports cars/<style>/: car.json with the decimated near / far bodies and the view frames, and
orthographic albedo / ao / paint-mask renders of the detailed car).

Texture pages (CI4, one palette each): 0 side 128x32, 1 top 128x32 (one half: the mirror makes
the other), 2 front | rear 64x64 (a half of each), 3 wheel 64x64 (the shared atlas layout).
Palette entries 0..NPAINT-1 are paint: stored as grey levels, owncars.c tints them with the car
colour at build time; the rest is a median cut of the other texels of the page.
A face takes the page its normal faces (z mirrored to the right side); underside faces point at
a black texel. Chunk 'first vertex' carries the page in its top 4 bits (model flag 4).
"""
import os, json, math, struct
import numpy as np
from PIL import Image

import car_bake as cc

HERE = os.path.dirname(os.path.abspath(__file__))
NPAINT = 6
LEVELS = (0.34, 0.5, 0.64, 0.77, 0.89, 1.0)
PAGES = ((128, 32), (128, 32), (64, 64), (64, 64))
P_SIDE, P_TOP, P_FR, P_WHEEL = range(4)
UNDER_UV = (0.5, 0.985)          # side page bottom row between the (hidden) wheels: black


def view_uv(v, p):
    c, r, u = (np.array(v[k], np.float64) for k in ('c', 'r', 'u'))
    d = p - c
    return 0.5 + d @ r / (2 * v['sx']), 0.5 - d @ u / (2 * v['sy'])


def load(name):
    d = os.path.join(HERE, 'cars', name)
    meta = json.load(open(os.path.join(d, 'car.json')))
    img = {}
    for vn in meta['views']:
        for mode in ('albedo', 'ao', 'mask'):
            img[vn, mode] = Image.open(os.path.join(d, '%s_%s.png' % (vn, mode))).convert('RGB')
    return meta, img


def crop(img, vn, box, size):
    """View vn's images cropped to box (u0, v0, u1, v1 in view coords), resized: albedo x ao, mask."""
    out = []
    for mode in ('albedo', 'ao', 'mask'):
        im = img[vn, mode]
        w, h = im.size
        c = im.crop((round(box[0] * w), round(box[1] * h), round(box[2] * w), round(box[3] * h)))
        out.append(np.asarray(c.resize(size, Image.BOX), np.float64) / 255.0)
    alb, ao, mask = out
    occ = np.clip(ao.mean(2, keepdims=True) / 0.8, 0, 1) ** 0.8
    return alb * occ, occ[:, :, 0], mask.mean(2) > 0.5


def page_images(meta, img):
    """Per page: colour (h, w, 3), paint level (h, w), paint mask (h, w)."""
    pages = []
    pages.append(crop(img, 'side', (0, 0, 1, 1), PAGES[P_SIDE]))
    pages.append(crop(img, 'top', (0, 0.5, 1, 1), PAGES[P_TOP]))
    f = crop(img, 'front', (0, 0, 0.5, 1), (32, 64))
    r = crop(img, 'rear', (0.5, 0, 1, 1), (32, 64))
    pages.append(tuple(np.concatenate((a, b), axis=1) for a, b in zip(f, r)))
    return pages


def quantise(col, level, mask):
    """CI4 indices and the 16 RGBA5551 entries: paint levels, then a median cut of the rest."""
    h, w = mask.shape
    idx = np.zeros((h, w), np.int64)
    lv = np.array(LEVELS)
    idx[mask] = np.abs(level[mask][:, None] - lv[None, :]).argmin(1)
    tl = [cc.k64bake.rgba5551(int(l * 255 + 0.5), int(l * 255 + 0.5), int(l * 255 + 0.5), 255) for l in LEVELS]
    rest = ~mask
    n = 16 - NPAINT
    if rest.any():
        px = (np.clip(col[rest], 0, 1) * 255 + 0.5).astype(np.uint8)
        im = Image.fromarray(px.reshape(1, -1, 3), 'RGB')
        cols = im.getcolors(n)
        if cols is not None:
            pal = [c for _, c in cols]
            q = np.array([[pal.index(tuple(p)) for p in px]])
        else:
            qi = im.quantize(colors=n, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
            pal = qi.getpalette()[:3 * n]
            pal = [tuple(pal[3 * i:3 * i + 3]) for i in range(n)]
            q = np.asarray(qi)
        idx[rest] = q.reshape(-1) + NPAINT
        tl += [cc.k64bake.rgba5551(*p, 255) for p in pal]
    tl += [0] * (16 - len(tl))
    return idx, tl


def ci4_blob(idx, tlut, src):
    """A .k64t CI4 texture (one level) from indices and its 16 entries."""
    h, w = idx.shape
    data, line = cc.k64bake.pack_rows([[int(v) for v in row] for row in idx], 4, w, 8)
    hdr = struct.pack('>4sHHBBBBHHI12x', b'K6T1', w, h, cc.k64bake.FMT['ci'], cc.k64bake.SIZ[4], 1, 0, line, 0, len(data))
    body = data + bytes((-len(data)) & 7)
    for c in tlut:
        body += struct.pack('>H', c)
    return hdr + body


def preview_pages(pages_rgb, path):
    W = sum(p.shape[1] for p in pages_rgb) + 8 * len(pages_rgb)
    H = max(p.shape[0] for p in pages_rgb)
    out = Image.new('RGB', (W * 4, H * 4), (40, 40, 60))
    x = 0
    for p in pages_rgb:
        im = Image.fromarray((np.clip(p, 0, 1) * 255).astype(np.uint8), 'RGB')
        out.paste(im.resize((p.shape[1] * 4, p.shape[0] * 4), Image.NEAREST), (x * 4, 0))
        x += p.shape[1] + 8
    out.save(path)


def textures(meta, img, wheel_atlas, pdir=None, paint_rgb=(200, 30, 30)):
    """The four CI4 page blobs."""
    pages = page_images(meta, img)
    blobs, show = [], []
    for k, (col, level, mask) in enumerate(pages):
        idx, tl = quantise(col, level, mask)
        blobs.append(ci4_blob(idx, tl, 'page%d' % k))
        if pdir:
            pal = np.array([[((c >> 11) & 31) / 31, ((c >> 6) & 31) / 31, ((c >> 1) & 31) / 31] for c in tl])
            pal[:NPAINT] *= np.array(paint_rgb) / 255.0
            show.append(pal[idx])
    wa = np.repeat(wheel_atlas[:, :, None], 3, axis=2)
    idx, tl = quantise(wa, wheel_atlas, np.zeros(wheel_atlas.shape, bool))
    blobs.append(ci4_blob(idx, tl, 'wheel'))
    if pdir:
        show.append(wa)
        preview_pages(show, os.path.join(pdir, meta['style'] + '_pages.png'))
    return blobs


def face_uv(meta, P):
    """Per triangle (n, 3, 3) our axes -> page per triangle, uv per corner (n, 3, 2)."""
    V = meta['views']
    n = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    Pm = P.copy()
    Pm[:, :, 2] = np.abs(Pm[:, :, 2])                       # the right half's texture
    a = np.abs(n)
    page = np.full(len(P), P_SIDE)
    uv = np.zeros((len(P), 3, 2))
    top = (a[:, 1] >= a[:, 0]) & (a[:, 1] >= a[:, 2])
    under = top & (n[:, 1] < 0)
    top &= n[:, 1] >= 0
    end = (a[:, 0] > a[:, 1]) & (a[:, 0] > a[:, 2])
    side = ~top & ~under & ~end
    u, v = view_uv(V['side'], Pm)
    uv[side] = np.stack((u, v), -1)[side]
    u, v = view_uv(V['top'], Pm)
    uv[top] = np.stack((u, (v - 0.5) * 2), -1)[top]
    page[top] = P_TOP
    front = end & (n[:, 0] > 0)
    rear = end & (n[:, 0] <= 0)
    u, v = view_uv(V['front'], Pm)
    uv[front] = np.stack((u, v), -1)[front]
    u, v = view_uv(V['rear'], Pm)
    uv[rear] = np.stack((u, v), -1)[rear]
    page[end] = P_FR
    uv[under] = UNDER_UV
    return page, np.clip(uv, 0.002, 0.998)


def body_mesh(meta, tris, S, cos_hard):
    """Low-poly triangles -> welded mesh with uv and a per-vertex (page, class) code in col."""
    P = np.array([t[:3] for t in tris], np.float64)
    cls = np.array([0 if t[3] == 'glass' else 2 if t[3] == 'paint' else 1 for t in tris])
    page, uv = face_uv(meta, P)
    Pn = (P * S).reshape(-1, 3)
    fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
    fn /= np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-12)
    fn /= S                                                 # normals under the non-uniform scale
    fn /= np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-12)
    N = np.repeat(fn, 3, axis=0)
    C = np.repeat(np.stack((page * 40, cls * 40, np.zeros(len(P))), -1), 3, axis=0).astype(np.float64)
    T = np.arange(len(Pn)).reshape(-1, 3)
    m = cc.mkmesh(*cc.weld(Pn, N, uv.reshape(-1, 2), C, T, cos_hard, key_uv=True))
    return m


def emit_paged(m, fixed_page=None):
    """Chunks per page (page in the top 4 bits of 'first vertex'), white unpainted vertices."""
    import k64model as km
    page_of_v = np.round(m.col[:, 0] / 40).astype(int) if fixed_page is None else np.full(len(m.pos), fixed_page)
    verts, chs, tris = [], [], []
    tp = page_of_v[m.tris[:, 0]]
    for pg in sorted(set(tp.tolist())):
        sub = cc.submesh(m, tp == pg) if len(set(tp.tolist())) > 1 else m
        for tl, vs in km.chunk(sub):
            vs = sorted(vs)
            slot = {v: i for i, v in enumerate(vs)}
            assert len(verts) < 4096
            chs.append((len(vs), len(tl), len(verts) | pg << 12))
            for v in vs:
                p = np.clip(np.round(sub.pos[v] * cc.Q), -32768, 32767).astype(int)
                uv = np.clip(np.round(sub.uv[v] * cc.Q), -32768, 32767).astype(int)
                n = np.clip(np.round(sub.nrm[v] * 127), -127, 127).astype(int)
                verts.append(struct.pack('>5h3bx4B', *p, *uv, *n, 255, 255, 255, 0))
            for t in tl:
                tris.append(bytes(slot[v] for v in sub.tris[t]))
    b = struct.pack('>4H', len(verts), len(chs), len(tris), 0) + b''.join(verts)
    b += b''.join(struct.pack('>BBH', *c) for c in chs) + b''.join(tris)
    return b + b'\0' * (-len(b) % 16)


def bake(name, wheel_mesh, wheel_atlas, pdir=None):
    """Model blob (head with 4 zero texture offsets for main() to patch) and the page blobs."""
    meta, img = load(name)
    ax = meta['axle']
    hwb, wr, hwt = (ax[0] - ax[1]) / 2, meta['wr'], meta['track']
    S = np.array([1 / hwb, 1 / wr, 1 / hwt])
    near = body_mesh(meta, meta['near'], S, math.cos(math.radians(35)))
    far = body_mesh(meta, meta['far'], S, math.cos(math.radians(50)))
    cls = np.round(near.col[near.tris[:, 0], 1] / 40).astype(int)
    out = emit_paged(cc.submesh(near, cls == 1)) + emit_paged(far) + emit_paged(wheel_mesh, P_WHEEL)
    out += emit_paged(cc.submesh(near, cls == 2)) + emit_paged(cc.submesh(near, cls == 0))
    head = struct.pack('>BBBBHH', 7, len(PAGES), NPAINT, 0, round(wr / hwb * 4096), round(hwt / hwb * 4096))
    head += b'\0' * (4 * len(PAGES))
    head += b'\0' * (-len(head) % 16)
    texs = textures(meta, img, wheel_atlas, pdir)
    print('car_pages: %-7s near %d (paint %d, glass %d), far %d, wheel %d; pages %s' %
          (name, len(near.tris), (cls == 2).sum(), (cls == 0).sum(), len(far.tris), len(wheel_mesh.tris),
           ' '.join(str(len(t)) for t in texs)))
    return head + out, texs
