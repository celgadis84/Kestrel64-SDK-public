# k64lightmap: lightmap atlas packer for k64world (docs/LIGHTMAPS.md).
#
# Input: a glTF scene where every primitive that carries a lightmap is one PATCH (a flat chart):
#   - TEXCOORD_0 = base texture coordinates (as for any world), TEXCOORD_1 = coordinates in the
#     patch's own lightmap image (0..1 over the image, v down like glTF), and
#   - primitive extras {"k64_lm": <glTF image index>} naming that image (any size, any density).
# The patch's lightmap is an affine function of the base coordinates (c = A s + b, fitted on the
# vertices). The hardware reads the page at (base s >> shift) - offset, a power-of-two scale, so each
# chart is RESAMPLED into the page at 2^-shift lightmap texels per base texel (shift per patch), with a
# 1 texel gutter of clamped edge light, and packed (shelf packing) into pages of one size. Patches are
# ordered by sector so the patches of one place share pages and a view loads few of them.
# Each page is quantised to a 16-colour palette (CI4, one TLUT per page): colour is kept (tinted lights
# and the base x light product go through RGBA), unlike I4 whose 16 grey levels cost the same texels.
import hashlib
import math
import pickle
import sys

import numpy as np


def prim_order(g):
    """Primitives in the order k64model.load_mats merges them (triangle lists only)."""
    j = g.j
    out = []
    for node in j['nodes']:
        if 'mesh' in node:
            for p in j['meshes'][node['mesh']]['primitives']:
                if p.get('mode', 4) == 4:
                    out.append(p)
    return out


def read_glb(g, m):
    """-> (uv1 per vertex of m, patch id per triangle (-1 = none), chart images per patch)."""
    from PIL import Image
    prims = prim_order(g)
    uv1 = np.zeros((len(m.pos), 2))
    tp = np.full(len(m.tris), -1, np.int64)
    imgs = []
    v0 = t0 = 0
    for p in prims:
        a = p['attributes']
        n = len(g.acc(a['POSITION']))
        nt = (len(g.acc(p['indices'])) if 'indices' in p else n) // 3
        k = p.get('extras', {}).get('k64_lm')
        if k is not None and 'TEXCOORD_1' in a:
            uv1[v0:v0 + n] = g.acc(a['TEXCOORD_1'])
            tp[t0:t0 + nt] = len(imgs)
            imgs.append(np.asarray(g.image(int(k)).convert('RGB'), np.float64))
        v0 += n
        t0 += nt
    if v0 != len(m.pos):
        sys.exit('k64lightmap: %d vertices read, the mesh has %d (+split materials cannot carry lightmaps)' % (v0, len(m.pos)))
    return uv1, tp, imgs


def bilinear(img, x, y):
    """img (H, W, 3); x, y continuous texel coordinates (centre of texel i = i + 0.5), clamped."""
    h, w = img.shape[:2]
    x = np.clip(x - 0.5, 0, w - 1)
    y = np.clip(y - 0.5, 0, h - 1)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    x1, y1 = np.minimum(x0 + 1, w - 1), np.minimum(y0 + 1, h - 1)
    fx, fy = (x - x0)[..., None], (y - y0)[..., None]
    return (img[y0, x0] * (1 - fx) + img[y0, x1] * fx) * (1 - fy) + (img[y1, x0] * (1 - fx) + img[y1, x1] * fx) * fy


def fit_patches(m, uv1, tp, imgs, pw, ph, bias=0):
    """Per patch: chart resampled at a power-of-two density. -> list of dicts
    {pix (h, w, 3), ss, st, smin, tmin, tris}."""
    out = []
    for p, img in enumerate(imgs):
        tris = np.nonzero(tp == p)[0]
        V = np.unique(m.tris[tris])
        s = m.uv[V]
        ih, iw = img.shape[:2]
        c = uv1[V] * [iw, ih]
        M = np.c_[s, np.ones(len(s))]
        sol = np.linalg.lstsq(M, c, rcond=None)[0]          # (3, 2): c = [s, 1] @ sol
        A, b = sol[:2].T, sol[2]                            # c = A s + b
        dens = np.maximum(np.linalg.norm(A, axis=0), 1e-6)  # chart texels per base texel, per base axis
        sh = [int(np.clip(round(-math.log2(d)) + bias, -5, 10)) for d in dens]
        smin, tmin = float(s[:, 0].min()), float(s[:, 1].min())
        ext = (float(s[:, 0].max()) - smin, float(s[:, 1].max()) - tmin)
        while True:
            rw = int(math.ceil(ext[0] * 2.0 ** -sh[0])) + 3
            rh = int(math.ceil(ext[1] * 2.0 ** -sh[1])) + 3
            if (rw <= pw and rh <= ph) or (sh[0] >= 10 and sh[1] >= 10):
                break
            if rw > pw and sh[0] < 10:
                sh[0] += 1
            if rh > ph and sh[1] < 10:
                sh[1] += 1
        rw, rh = min(rw, pw), min(rh, ph)
        ii, jj = np.meshgrid(np.arange(rw), np.arange(rh))
        ss_ = smin + (ii + 0.5 - 1) * 2.0 ** sh[0]           # base coordinates of region texel centres
        tt_ = tmin + (jj + 0.5 - 1) * 2.0 ** sh[1]
        cx = A[0, 0] * ss_ + A[0, 1] * tt_ + b[0]
        cy = A[1, 0] * ss_ + A[1, 1] * tt_ + b[1]
        out.append(dict(pix=bilinear(img, cx, cy), ss=sh[0], st=sh[1], smin=smin, tmin=tmin, tris=tris))
    return out


def pack(patches, order, pw, ph):
    """Shelf packing, in `order`, trying the newest pages first. -> (page index, x, y) per patch, npages."""
    pages = []                                  # each: dict(shelves=[[y, h, x]], top=y of the next shelf)
    place = [None] * len(patches)
    for i in order:
        h, w = patches[i]['pix'].shape[:2]
        for pi in range(len(pages) - 1, max(len(pages) - 4, -1), -1):
            pg = pages[pi]
            hit = None
            for sh in pg['shelves']:
                if h <= sh[1] and sh[2] + w <= pw:
                    hit = (sh[2], sh[0])
                    sh[2] += w
                    break
            if hit is None and pg['top'] + h <= ph:
                pg['shelves'].append([pg['top'], h, w])
                hit = (0, pg['top'])
                pg['top'] += h
            if hit:
                place[i] = (pi, hit[0], hit[1])
                break
        if place[i] is None:
            pages.append(dict(shelves=[[0, h, w]], top=h))
            place[i] = (len(pages) - 1, 0, 0)
    return place, len(pages)


def quantise(page, used):
    """float RGB page + mask of used texels -> RGB image with <= 16 colours (median cut on the used texels)."""
    from PIL import Image
    pix = np.clip(np.round(page), 0, 255).astype(np.uint8)
    flat = pix[used]
    if len(flat) == 0:
        return Image.fromarray(pix)
    strip = Image.fromarray(flat.reshape(1, -1, 3))
    q = strip.quantize(colors=16, method=Image.MEDIANCUT, dither=Image.NONE)
    pal = q.getpalette()[:48]
    pimg = Image.new('P', (1, 1))
    pimg.putpalette(pal + [0] * (768 - len(pal)))
    full = Image.fromarray(pix).quantize(palette=pimg, dither=Image.NONE)
    return full.convert('RGB')


def build(m, uv1, tp, imgs, tri_sector, pw=64, ph=32, bias=0, lm_tmem=0, base_tmem=None, rgba=False):
    """-> lm dict for k64world.write_blob (pages, tri_patch, patches, patch_page, patch_shift)."""
    key = hashlib.sha1(b'k64lm2')
    for arr in (m.uv[m.tris].astype(np.float64), uv1, tp, tri_sector):
        key.update(np.ascontiguousarray(arr).tobytes())
    for im in imgs:
        key.update(np.ascontiguousarray(im).tobytes())
    key.update(repr((pw, ph, bias, lm_tmem, base_tmem) + (('rgba16',) if rgba else ())).encode())
    return key.hexdigest(), lambda: _build(m, uv1, tp, imgs, tri_sector, pw, ph, bias, lm_tmem, base_tmem, rgba)


def _build(m, uv1, tp, imgs, tri_sector, pw, ph, bias, lm_tmem, base_tmem, rgba=False):
    from PIL import Image
    patches = fit_patches(m, uv1, tp, imgs, pw, ph, bias)
    # near patches share pages: sector of the patch's first triangle, then tallest first (shelves)
    secs = [int(tri_sector[p['tris'][0]]) for p in patches]
    order = sorted(range(len(patches)), key=lambda i: (secs[i], -patches[i]['pix'].shape[0], i))
    place, npages = pack(patches, order, pw, ph)
    pg = [np.zeros((ph, pw, 3)) for _ in range(npages)]
    used = [np.zeros((ph, pw), bool) for _ in range(npages)]
    offs, ppage, shifts = [], [], []
    for i, p in enumerate(patches):
        pi, x, y = place[i]
        h, w = p['pix'].shape[:2]
        pg[pi][y:y + h, x:x + w] = p['pix']
        used[pi][y:y + h, x:x + w] = True
        offs.append((x + 1, y + 1))
        ppage.append(pi)
        shifts.append((p['ss'], p['st']))
    # rgba: the pages are RGBA16 textures (k64world --lm-duo), no palette to fit
    full = lambda i: Image.fromarray(np.clip(np.round(pg[i]), 0, 255).astype(np.uint8))
    return dict(pages=[full(i) if rgba else quantise(pg[i], used[i]) for i in range(npages)], size=(pw, ph), tri_patch=tp.tolist(), patches=offs, patch_page=ppage, patch_shift=shifts,
                lm_tmem=lm_tmem, base_tmem=base_tmem if base_tmem is not None else pw * ph // 2,
                smin=[(p['smin'], p['tmin']) for p in patches])


def cached(path, key, make):
    try:
        with open(path, 'rb') as f:
            k, val = pickle.load(f)
        if k == key:
            print('k64lightmap: atlas from cache %s' % path)
            return val
    except Exception:
        pass
    val = make()
    try:
        with open(path, 'wb') as f:
            pickle.dump((key, val), f, protocol=4)
    except OSError:
        pass
    return val
