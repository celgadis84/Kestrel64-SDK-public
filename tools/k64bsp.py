# k64bsp: bakes a Doom-format map (WAD with vanilla NODES) into a BSP level (.k64b, include/k64/bsp.h).
#
#   k64bake.py bsp freedoom2.wad MAP01 map01.k64b
#
# Geometry: every seg gives its wall pieces (middle of one-sided lines, upper / lower of two-sided
# ones, with Doom's pegging rules) in the subsector that owns it; every subsector gives its floor
# and ceiling polygon (the convex region of the node tree clipped by its segs). Sector light goes
# into the vertex colours (plus Doom's fake contrast on axis-aligned walls). Sky ceilings are
# left open.
#
# Subtrees of the node tree with few enough triangles become clusters: the sectors of an embedded
# world blob ('K6W1', k64world.write_blob), one kgfx sublist per material each. The map's REJECT
# table gives the cluster visibility (cluster A sees B when any sector of A sees any of B).
#
# Textures: composited from the patches (TEXTURE1/2 + PNAMES) with the PLAYPAL palette. One that
# fits TMEM as CI8 with power-of-two sides repeats in hardware; a flat (64x64) is CI4 with a
# 16-colour palette of its own (full size, hardware repeat); anything else is CI8 cut in tiles
# at full resolution (+split). Coordinates: world x = map x, world y = height, world z = -map y.
#
# Collision / game data after the world: vertices, lines, sectors, nodes, leaves, things and the
# map's BLOCKMAP, all big-endian (k64_bsp_* structs).
import math
import struct
import sys

import numpy as np

import k64model as km
import k64world

HDR = '>4sHHHHHHIIIIIIIIIIIIIIIIIIIIIII'   # k64_bsp_hdr_t
HDR_SIZE = struct.calcsize(HDR)
SKY = 'F_SKY1'
SKY_ROWS = 240   # baked sky height (screen rows)


class Wad:
    def __init__(self, path):
        self.d = open(path, 'rb').read()
        ident, n, off = struct.unpack_from('<4sii', self.d, 0)
        if ident not in (b'IWAD', b'PWAD'):
            sys.exit('k64bsp: %s is not a WAD' % path)
        self.lumps = []
        for i in range(n):
            o, s, nm = struct.unpack_from('<ii8s', self.d, off + 16 * i)
            self.lumps.append((nm.split(b'\0')[0].decode('latin-1').upper(), o, s))
        self.index = {}
        for i, (nm, _, _) in enumerate(self.lumps):
            self.index[nm] = i                   # last one wins (PWAD overrides)

    def data(self, i):
        _, o, s = self.lumps[i]
        return self.d[o:o + s]

    def get(self, name):
        i = self.index.get(name.upper())
        return None if i is None else self.data(i)

    def between(self, a, b):
        names = [x[0] for x in self.lumps]
        out = {}
        for s in [i for i, x in enumerate(names) if x in a]:
            e = s + 1
            while e < len(names) and names[e] not in b:
                if self.lumps[e][2]:
                    out[names[e]] = e
                e += 1
        return out


def name8(b):
    return b.split(b'\0')[0].decode('latin-1').upper()


def load_map(w, name):
    i = w.index.get(name.upper())
    if i is None:
        sys.exit('k64bsp: no map %s' % name)
    lump = {}
    for k in range(i + 1, min(i + 12, len(w.lumps))):
        nm = w.lumps[k][0]
        if nm in ('THINGS', 'LINEDEFS', 'SIDEDEFS', 'VERTEXES', 'SEGS', 'SSECTORS', 'NODES', 'SECTORS', 'REJECT', 'BLOCKMAP'):
            lump[nm] = w.data(k)
        elif nm.startswith('MAP') or (len(nm) == 4 and nm[0] == 'E' and nm[2] == 'M'):
            break
    for k in ('THINGS', 'LINEDEFS', 'SIDEDEFS', 'VERTEXES', 'SEGS', 'SSECTORS', 'NODES', 'SECTORS'):
        if not lump.get(k):
            sys.exit('k64bsp: map %s has no %s (build vanilla nodes first)' % (name, k))
    if lump['NODES'][:4] in (b'xNd4', b'XNOD', b'ZNOD'):
        sys.exit('k64bsp: extended nodes are not supported: rebuild with vanilla nodes')
    M = {}
    M['verts'] = [struct.unpack_from('<hh', lump['VERTEXES'], o) for o in range(0, len(lump['VERTEXES']), 4)]
    M['lines'] = [struct.unpack_from('<HHHHHHH', lump['LINEDEFS'], o) for o in range(0, len(lump['LINEDEFS']), 14)]
    M['sides'] = [(*struct.unpack_from('<hh', lump['SIDEDEFS'], o),
                   name8(lump['SIDEDEFS'][o + 4:o + 12]), name8(lump['SIDEDEFS'][o + 12:o + 20]),
                   name8(lump['SIDEDEFS'][o + 20:o + 28]), struct.unpack_from('<H', lump['SIDEDEFS'], o + 28)[0])
                  for o in range(0, len(lump['SIDEDEFS']), 30)]
    M['segs'] = [struct.unpack_from('<HHhHHh', lump['SEGS'], o) for o in range(0, len(lump['SEGS']), 12)]
    M['ssec'] = [struct.unpack_from('<HH', lump['SSECTORS'], o) for o in range(0, len(lump['SSECTORS']), 4)]
    M['nodes'] = [struct.unpack_from('<hhhh8hHH', lump['NODES'], o) for o in range(0, len(lump['NODES']), 28)]
    M['sectors'] = [(*struct.unpack_from('<hh', lump['SECTORS'], o), name8(lump['SECTORS'][o + 4:o + 12]),
                     name8(lump['SECTORS'][o + 12:o + 20]), *struct.unpack_from('<hhh', lump['SECTORS'], o + 20))
                    for o in range(0, len(lump['SECTORS']), 26)]
    M['things'] = [struct.unpack_from('<hhhhh', lump['THINGS'], o) for o in range(0, len(lump['THINGS']), 10)]
    M['reject'] = lump.get('REJECT') or b''
    M['blockmap'] = lump.get('BLOCKMAP') or b''
    return M


# ---- textures

def palette(w):
    p = w.get('PLAYPAL')
    if not p:
        sys.exit('k64bsp: no PLAYPAL')
    return np.frombuffer(p[:768], np.uint8).reshape(256, 3)


def picture(d):
    """Doom picture lump -> (index array h x w, mask h x w)."""
    pw, ph = struct.unpack_from('<hh', d, 0)
    idx = np.zeros((ph, pw), np.uint8)
    msk = np.zeros((ph, pw), bool)
    for x in range(pw):
        o = struct.unpack_from('<I', d, 8 + 4 * x)[0]
        top = -1
        while o < len(d) and d[o] != 0xFF:
            delta, n = d[o], d[o + 1]
            top = delta if delta > top else top + delta     # tall patches
            col = d[o + 3:o + 3 + n]
            y1 = min(ph, top + n)
            if y1 > top:
                idx[top:y1, x] = np.frombuffer(col[:y1 - top], np.uint8)
                msk[top:y1, x] = True
            o += n + 4
    return idx, msk


class Textures:
    def __init__(self, w):
        self.w, self.pal = w, palette(w)
        pn = w.get('PNAMES')
        np_ = struct.unpack_from('<i', pn, 0)[0]
        self.pnames = [name8(pn[4 + 8 * i:12 + 8 * i]) for i in range(np_)]
        self.defs = {}
        for lump in ('TEXTURE1', 'TEXTURE2'):
            t = w.get(lump)
            if not t:
                continue
            n = struct.unpack_from('<i', t, 0)[0]
            for i in range(n):
                o = struct.unpack_from('<i', t, 4 + 4 * i)[0]
                nm = name8(t[o:o + 8])
                tw, th = struct.unpack_from('<hh', t, o + 12)
                npatch = struct.unpack_from('<h', t, o + 20)[0]
                patches = [struct.unpack_from('<hhh', t, o + 22 + 10 * k) for k in range(npatch)]
                self.defs[nm] = (tw, th, patches)
        self.flats = w.between(('F_START', 'FF_START'), ('F_END', 'FF_END'))
        self.cache = {}
        self.hi = {}                    # nombre -> (PNG bytes, formato 0/4/8): lump HIRES opcional (ver hires())
        hl = w.get('HIRES')
        if hl and hl[:4] == b'KHI1':
            n, o = struct.unpack_from('<H', hl, 4)[0], 6
            for _ in range(n):
                fm, nm, pw, ph, ln = struct.unpack_from('<B8sHHI', hl, o)
                o += 17
                self.hi[name8(nm)] = (hl[o:o + ln], fm, (pw, ph))
                o += ln

    def size(self, name):
        return self.defs[name][:2] if name in self.defs else (64, 64)

    def hires(self, name):
        """Version de alta resolucion de una textura de pared (lump HIRES: PNG a color completo, normalmente el doble
        de texels por unidad que la textura Doom, con su propia paleta) -> (RGBA, 'ci4' | 'ci8', periodo) o None. Formato 0 =
        automatico: CI4 si 16 colores la representan bien (menos cargas de TMEM), si no CI8. Periodo (pw, ph) en unidades
        de mundo != 0: la imagen es solo un periodo de una textura que repite (cabe en una carga: se repite por hardware)."""
        if name not in self.hi or name not in self.defs:
            return None
        key = ('hi', name)
        if key not in self.cache:
            import io
            from PIL import Image
            png, fm, per = self.hi[name]
            im = Image.open(io.BytesIO(png)).convert('RGBA')
            if fm == 0 and per[0]:
                fm = 4                  # un periodo que repite: una sola carga (CI4 64x64), si no habria que trocear
            if fm == 0:
                rgb = im.convert('RGB')
                ref = np.asarray(rgb, np.float64)
                q = np.asarray(rgb.quantize(16, dither=Image.Dither.NONE).convert('RGB'), np.float64)
                rmse = float(np.sqrt(((ref - q) ** 2).mean()))
                fm = 4 if rmse <= 5.0 else 8
                print('k64bsp: hires %s %dx%d -> ci%d (rmse16 %.1f)' % (name, im.size[0], im.size[1], fm, rmse))
            self.cache[key] = (im, 'ci%d' % fm, per)
        return self.cache[key]

    def rgba(self, name, flat=False, mask=False):
        """Texture as RGBA. Holes between patches stay transparent only for masked middle
        textures (mask); everywhere else they are opaque, as Doom draws them."""
        from PIL import Image
        key = (name, flat, mask)
        if key in self.cache:
            return self.cache[key]
        if flat:
            i = self.flats.get(name)
            d = self.w.data(i) if i is not None else bytes(4096)
            idx = np.frombuffer(d[:4096], np.uint8).reshape(64, 64)
            msk = np.ones((64, 64), bool)
        else:
            tw, th, patches = self.defs[name]
            idx = np.zeros((th, tw), np.uint8)
            msk = np.zeros((th, tw), bool)
            for ox, oy, pi in patches:
                pd = self.w.get(self.pnames[pi])
                if pd is None:
                    continue
                pidx, pm = picture(pd)
                ph, pw = pidx.shape
                x0, y0 = max(0, ox), max(0, oy)
                x1, y1 = min(tw, ox + pw), min(th, oy + ph)
                if x1 <= x0 or y1 <= y0:
                    continue
                sub = pm[y0 - oy:y1 - oy, x0 - ox:x1 - ox]
                idx[y0:y1, x0:x1][sub] = pidx[y0 - oy:y1 - oy, x0 - ox:x1 - ox][sub]
                msk[y0:y1, x0:x1] |= sub
        rgb = self.pal[idx]
        a = np.where(msk | (not mask), 255, 0).astype(np.uint8)
        im = Image.fromarray(np.dstack([rgb, a]), 'RGBA')
        self.cache[key] = im
        return im


# ---- geometry

def side_of(p, line):
    """< 0: front (right) side of the directed line (x, y, dx, dy), Doom's convention."""
    x, y, dx, dy = line
    return (p[1] - y) * dx - (p[0] - x) * dy


def clip(poly, line, keep_front):
    out = []
    n = len(poly)
    for i in range(n):
        a, b = poly[i], poly[(i + 1) % n]
        sa, sb = side_of(a, line), side_of(b, line)
        if not keep_front:
            sa, sb = -sa, -sb
        if sa <= 1e-9:
            out.append(a)
        if (sa < -1e-9 and sb > 1e-9) or (sa > 1e-9 and sb < -1e-9):
            t = sa / (sa - sb)
            out.append((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t))
    return out


def poly_area(p):
    return 0.5 * sum(p[i][0] * p[(i + 1) % len(p)][1] - p[(i + 1) % len(p)][0] * p[i][1] for i in range(len(p)))


def light_byte(level, delta=0):
    l = max(0, min(255, level + delta))
    return int(round(255 * (l / 255.0) ** 0.8))


# Line specials that move sectors (Doom): manual doors open the line's back sector; the others
# move every sector carrying the line's tag.
DOOR_MANUAL = {1, 26, 27, 28, 31, 32, 33, 34, 117, 118}
DOOR_TAGGED = {2, 3, 4, 16, 29, 42, 46, 50, 61, 63, 75, 76, 86, 90, 99, 103, 105, 106, 107, 108, 109, 110,
               111, 112, 113, 114, 115, 116, 133, 134, 135, 136, 137}
LIFT_TAGGED = {10, 21, 62, 88, 120, 121, 122, 123}


# Sector specials that change the light (Doom): 1 flicker at random, 2 / 4 strobe fast, 3 strobe
# slow, 8 glow, 12 / 13 strobe slow / fast in step, 17 fire flicker.
LIGHT_SPECIALS = {1, 2, 3, 4, 8, 12, 13, 17}


def find_lights(M, movers):
    """Sectors whose light changes (not movers: those keep theirs): sector -> (group index after
    the movers, special, lowest level, highest level)."""
    lines, sides, S = M['lines'], M['sides'], M['sectors']
    nb = [set() for _ in S]
    for ln in lines:
        if ln[5] != 0xFFFF and ln[6] != 0xFFFF:
            a, b = sides[ln[5]][5], sides[ln[6]][5]
            if a != b:
                nb[a].add(b)
                nb[b].add(a)
    out = {}
    for s, sec in enumerate(S):
        sp = sec[5]
        if sp not in LIGHT_SPECIALS or s in movers:
            continue
        hi = max(0, min(255, sec[4]))
        lo = min([hi] + [max(0, min(255, S[n][4])) for n in nb[s]])
        if sp in (2, 3, 4, 12, 13) and lo == hi:
            lo = 0
        if sp == 17:
            lo = min(hi, lo + 16)
        out[s] = (len(movers) + len(out), sp, lo, hi)
    return out


def find_movers(M):
    """Sectors whose ceiling (doors) or floor (lifts) some line special moves: sector ->
    (index, plane 0 floor / 1 ceiling, lowest height, highest height)."""
    lines, sides, S = M['lines'], M['sides'], M['sectors']
    nb = [set() for _ in S]
    for ln in lines:
        if ln[5] != 0xFFFF and ln[6] != 0xFFFF:
            a, b = sides[ln[5]][5], sides[ln[6]][5]
            if a != b:
                nb[a].add(b)
                nb[b].add(a)
    want = {}
    for ln in lines:
        sp, tag = ln[3], ln[4]
        if sp in DOOR_MANUAL:
            if ln[6] != 0xFFFF:
                want.setdefault(sides[ln[6]][5], 1)
        elif (sp in DOOR_TAGGED or sp in LIFT_TAGGED) and tag:
            for s, sec in enumerate(S):
                if sec[6] == tag:
                    want.setdefault(s, 1 if sp in DOOR_TAGGED else 0)
    out = {}
    for s in sorted(want):
        plane, (f, c) = want[s], S[s][:2]
        if plane:       # door: up to 4 under the lowest neighbouring ceiling
            lo, hi = f, max(c, min([S[n][1] for n in nb[s]] or [c]) - 4)
        else:           # lift: down to the lowest neighbouring floor
            lo, hi = min([f] + [S[n][0] for n in nb[s]]), f
        if hi > lo:
            out[s] = (len(out), plane, lo, hi)
    return out


class Builder:
    def __init__(self, tex, lod=False, shrink=()):
        self.tex = tex
        self.lod = lod          # far version: every wall texture shrunk to one TMEM load
        self.shrink = shrink    # wall textures shrunk like that in the near version too
        self.mats = {}          # (name, flat) -> batch index
        self.batches = []
        self.flat_batches = set()
        self.pos, self.uv, self.col, self.vmat, self.tris, self.leaf = [], [], [], [], [], []
        self.vmov = []          # per vertex: the mover it rides on (-1: static)
        self.cur = -1           # mover of the polygons being added

    def mat(self, name, flat, mask=False):
        key = (name, flat, mask)
        if key in self.mats:
            return self.mats[key]
        hi = None if (flat or mask or self.lod or name in self.shrink) else self.tex.hires(name)
        im = hi[0] if hi else self.tex.rgba(name, flat, mask)
        w, h = im.size
        pot = w & (w - 1) == 0 and h & (h - 1) == 0
        if hi:
            # alta resolucion: paleta propia (CI4 / CI8), UV de la textura Doom escaladas a los texels reales
            dw, dh = hi[2] if hi[2][0] else self.tex.size(name)
            fmt = hi[1]
            bt = dict(img=im, fmt=fmt, mips=False, size=(w, h), name=name, uvscale=(w / dw, h / dh))
            if pot and km.tex_fit(w, h, fmt) == (w, h):
                bt['flags'] = km.MAT_TEXTURED | km.MAT_WRAP
            elif w & (w - 1) == 0:
                bt['flags'], bt['split'] = km.MAT_TEXTURED, 'rows'
            else:
                bt['flags'], bt['split'] = km.MAT_TEXTURED, True
        elif flat:
            bt = dict(img=im, fmt='ci4', mips=False, flags=km.MAT_TEXTURED | km.MAT_WRAP, size=(w, h), name=name)
        elif self.lod or name in self.shrink:
            # powers of two (hardware repeat both ways), halving the longer side until it fits
            tw = 1 << max(1, round(math.log2(w)))
            th = 1 << max(1, round(math.log2(h)))
            while km.tex_fit(tw, th, 'ci8') != (tw, th):
                if tw >= th:
                    tw //= 2
                else:
                    th //= 2
            if (tw, th) != (w, h):
                from PIL import Image
                im = im.resize((tw, th), Image.BOX)
            bt = dict(img=im, fmt='ci8', mips=False, flags=km.MAT_TEXTURED | km.MAT_WRAP, size=(tw, th), name=name,
                      uvscale=(tw / w, th / h))
        elif pot and km.tex_fit(w, h, 'ci8') == (w, h):
            bt = dict(img=im, fmt='ci8', mips=False, flags=km.MAT_TEXTURED | km.MAT_WRAP, size=(w, h), name=name)
        elif w & (w - 1) == 0 and w <= 128:
            # whole-width row tiles: walls cut only every few rows, never along their length
            bt = dict(img=im, fmt='ci8', mips=False, flags=km.MAT_TEXTURED, size=(w, h), name=name, split='rows')
        else:
            bt = dict(img=im, fmt='ci8', mips=False, flags=km.MAT_TEXTURED, size=(w, h), name=name, split=True)
        self.mats[key] = len(self.batches)
        if flat:
            self.flat_batches.add(len(self.batches))
        self.batches.append(bt)
        return self.mats[key]

    def poly(self, leaf, pts, uvs, col, b):
        """Convex polygon (world xyz list, texel uv list) -> fan of triangles. UVs of repeating
        materials are moved by whole texture periods so they stay inside the s10.5 range."""
        bt = self.batches[b]
        uvs = np.array(uvs, np.float64) * bt.get('uvscale', (1.0, 1.0))
        if not bt.get('split'):
            w, h = bt['size']
            uvs -= np.floor(uvs.min(0) / [w, h]) * [w, h]
        base = len(self.pos)
        for p, t in zip(pts, uvs):
            self.pos.append(p)
            self.uv.append(t)
            self.col.append(col)
            self.vmat.append(b)
            self.vmov.append(self.cur)
        for k in range(1, len(pts) - 1):
            self.tris.append((base, base + k, base + k + 1))
            self.leaf.append(leaf)


def merge_segs(M, leaf_cl):
    """Collinear segs that continue each other (same sides, textures, pegging, U running on) and
    whose leaves share a cluster draw as one wall: seg -> last vertex of its chain, and the segs
    the chains swallow."""
    segs, lines, sides, verts, ssec = M['segs'], M['lines'], M['sides'], M['verts'], M['ssec']
    leaf_of = [0] * len(segs)
    for si, (n, first) in enumerate(ssec):
        for k in range(first, first + n):
            leaf_of[k] = si

    def side(k):
        ln = lines[segs[k][3]]
        return (ln[5], ln[6]) if segs[k][4] == 0 else (ln[6], ln[5])

    def key(k):
        fs, bs = side(k)
        if fs == 0xFFFF:
            return None
        xo, yo, tt, bt, mt, fsec = sides[fs]
        return (fsec, sides[bs][5] if bs != 0xFFFF else -1, tt, bt, mt, yo, lines[segs[k][3]][2] & (8 | 16))

    def u(k, end):
        v1, v2 = verts[segs[k][0]], verts[segs[k][1]]
        return sides[side(k)[0]][0] + segs[k][5] + (math.hypot(v2[0] - v1[0], v2[1] - v1[1]) if end else 0)

    start = {}
    for k, sg in enumerate(segs):
        start.setdefault(sg[0], []).append(k)
    nxt = {}
    for k, sg in enumerate(segs):
        kk = key(k)
        if kk is None:
            continue
        v1, v2 = verts[sg[0]], verts[sg[1]]
        for j in start.get(sg[1], []):
            w1, w2 = verts[segs[j][0]], verts[segs[j][1]]
            cr = (v2[0] - v1[0]) * (w2[1] - w1[1]) - (v2[1] - v1[1]) * (w2[0] - w1[0])
            dot = (v2[0] - v1[0]) * (w2[0] - w1[0]) + (v2[1] - v1[1]) * (w2[1] - w1[1])
            if (cr == 0 and dot > 0 and key(j) == kk and leaf_cl[leaf_of[k]] == leaf_cl[leaf_of[j]]
                    and abs(u(k, True) - u(j, False)) < 0.01 and j not in nxt.values()):
                nxt[k] = j
                break
    ext, skip = {}, set(nxt.values())
    for k in nxt:
        if k in skip:
            continue
        j = k
        while j in nxt:
            j = nxt[j]
        ext[k] = segs[j][1]
    return ext, skip


def build(M, tex, a, lod=False, leaf_cl=None, shrink=()):
    verts, lines, sides, segs, sectors = M['verts'], M['lines'], M['sides'], M['segs'], M['sectors']
    nodes, ssec = M['nodes'], M['ssec']
    B = Builder(tex, lod, shrink)
    mv = B.movers = find_movers(M)
    # sectors whose light changes: their floors, ceilings and walls make one cluster each (like a
    # mover's), whose vertex colours the runtime rewrites
    B.lights = find_lights(M, mv)
    lit = {s: v[0] for s, v in B.lights.items()}
    xs = [v[0] for v in verts]
    ys = [v[1] for v in verts]
    box = [(min(xs) - 64, min(ys) - 64), (max(xs) + 64, min(ys) - 64), (max(xs) + 64, max(ys) + 64), (min(xs) - 64, max(ys) + 64)]
    leaf_sector = [0] * len(ssec)
    for si, (n, first) in enumerate(ssec):
        sg = segs[first]
        ln = lines[sg[3]]
        sd = ln[5] if sg[4] == 0 else ln[6]
        leaf_sector[si] = sides[sd][5]
    # leaf polygons: walk the tree with the clipped region
    leaf_poly = [None] * len(ssec)
    stack = [(len(nodes) - 1, box)] if nodes else [(0x8000, box)]
    while stack:
        ch, poly = stack.pop()
        if ch & 0x8000:
            si = ch & 0x7FFF
            n, first = ssec[si]
            for k in range(first, first + n):
                v1, v2 = verts[segs[k][0]], verts[segs[k][1]]
                if len(poly) >= 3:
                    poly = clip(poly, (v1[0], v1[1], v2[0] - v1[0], v2[1] - v1[1]), True)
            leaf_poly[si] = poly
            continue
        nd = nodes[ch]
        line = nd[0:4]
        stack.append((nd[12], clip(poly, line, True)))
        stack.append((nd[13], clip(poly, line, False)))
    # floors and ceilings
    for si, poly in enumerate(leaf_poly):
        if not poly or len(poly) < 3 or abs(poly_area(poly)) < 0.5:
            continue
        fh, ch, fpic, cpic, light = sectors[leaf_sector[si]][:5]
        sm = mv.get(leaf_sector[si])
        if poly_area(poly) < 0:
            poly = poly[::-1]                    # counter-clockwise in map space (y up)
        c = light_byte(light)
        col = (c, c, c, 255)
        # floor: seen from above, the map keeps its orientation on screen (x right, y up), so
        # counter-clockwise in the map is counter-clockwise on screen: the front face.
        pts = [(x, fh, -y) for x, y in poly]
        uvs = [(x, -y) for x, y in poly]
        B.cur = sm[0] if sm and sm[1] == 0 else lit.get(leaf_sector[si], -1)
        B.poly(si, pts, uvs, col, B.mat(fpic, True))
        B.cur = -1
        if cpic != SKY:
            pts = [(x, ch, -y) for x, y in poly[::-1]]
            uvs = [(x, -y) for x, y in poly[::-1]]
            B.cur = sm[0] if sm and sm[1] == 1 else lit.get(leaf_sector[si], -1)
            B.poly(si, pts, uvs, col, B.mat(cpic, True))
            B.cur = -1
    # walls (with leaf_cl: chains of collinear segs in one cluster as one wall)
    ext, skip = merge_segs(M, leaf_cl) if leaf_cl is not None else ({}, set())
    for si, (n, first) in enumerate(ssec):
        for k in range(first, first + n):
            if k in skip:
                continue
            v1i, v2i, ang, li, side, off = segs[k]
            v2i = ext.get(k, v2i)
            ln = lines[li]
            flags = ln[2]
            fs = ln[5] if side == 0 else ln[6]
            bs = ln[6] if side == 0 else ln[5]
            if fs == 0xFFFF:
                continue
            xoff, yoff, top_t, bot_t, mid_t, fsec = sides[fs]
            f = sectors[fsec]
            back = sectors[sides[bs][5]] if bs != 0xFFFF else None
            # movers: this side's own walls span the whole travel (the moving plane hides what
            # is past it); the faces of a neighbouring mover ride on it, made longer by its
            # travel on the side the plane of this sector hides
            fm = mv.get(fsec)
            B.cur = lit.get(fsec, -1)
            bm = mv.get(sides[bs][5]) if bs != 0xFFFF else None
            f0, f1 = f[0], f[1]
            if fm:
                if fm[1] == 0:
                    f0 = fm[2]
                else:
                    f1 = fm[3]
            v1, v2 = verts[v1i], verts[v2i]
            dx, dy = v2[0] - v1[0], v2[1] - v1[1]
            length = math.hypot(dx, dy)
            if length < 1e-6:
                continue
            u0 = xoff + off
            delta = -16 if v1[1] == v2[1] else 16 if v1[0] == v2[0] else 0
            c = light_byte(f[4], delta)
            col = (c, c, c, 255)

            def quad(z0, z1, name, top, mask=False):
                if z1 <= z0 or name in ('-', ''):
                    return
                if name not in tex.defs:
                    return
                b = B.mat(name, False, mask)
                # seen from the front (right) side: v1 bottom, v2 bottom, v2 top, v1 top; long
                # walls in pieces of at most 512 so S stays inside the s10.5 range
                n = max(1, math.ceil(length / 512))
                for k in range(n):
                    t0, t1 = k / n, (k + 1) / n
                    xa, ya = v1[0] + dx * t0, v1[1] + dy * t0
                    xb, yb = v1[0] + dx * t1, v1[1] + dy * t1
                    ua, ub = u0 + length * t0, u0 + length * t1
                    pts = [(xa, z0, -ya), (xb, z0, -yb), (xb, z1, -yb), (xa, z1, -ya)]
                    uvs = [(ua, top - z0 + yoff), (ub, top - z0 + yoff), (ub, top - z1 + yoff), (ua, top - z1 + yoff)]
                    B.poly(si, pts, uvs, col, b)
            if back is None:
                th = tex.size(mid_t)[1] if mid_t in tex.defs else 0
                top = f[0] + th if flags & 16 else f[1]
                quad(f0, f1, mid_t, top)
                continue
            # upper
            sky2 = f[3] == SKY and back[3] == SKY
            th = tex.size(top_t)[1] if top_t in tex.defs else 0
            top = f[1] if flags & 8 else back[1] + th
            if bm and bm[1] == 1:
                if bm[2] < f1 and not sky2:
                    B.cur = bm[0]
                    quad(back[1], f1 + bm[3] - back[1], top_t, top)
                    B.cur = lit.get(fsec, -1)
            elif back[1] < f1 and not sky2:
                quad(max(back[1], f0), f1, top_t, top)
            # lower
            top = f[1] if flags & 16 else back[0]
            if bm and bm[1] == 0:
                if bm[3] > f0:
                    B.cur = bm[0]
                    quad(f0 - (back[0] - bm[2]), back[0], bot_t, top)
                    B.cur = lit.get(fsec, -1)
            elif back[0] > f0:
                quad(f0, min(back[0], f1), bot_t, top)
            # masked middle (grates, fences): one texture high, never repeated vertically,
            # hung from the lower ceiling or (lower unpegged) standing on the higher floor;
            # each side's seg draws its own face
            if mid_t in tex.defs:
                lo, hi = max(f[0], back[0]), min(f[1], back[1])
                th = tex.size(mid_t)[1]
                top = lo + th if flags & 16 else hi
                quad(max(lo, top + yoff - th), min(hi, top + yoff), mid_t, top, mask=True)
    B.cur = -1
    return B, leaf_sector


def clusters(M, ntri_leaf, maxt):
    """Cuts the node tree into subtrees of at most maxt triangles: leaf -> cluster."""
    nodes, nleaf = M['nodes'], len(M['ssec'])
    count = {}

    def cnt(ch):
        if ch & 0x8000:
            return ntri_leaf[ch & 0x7FFF]
        if ch not in count:
            count[ch] = cnt(nodes[ch][12]) + cnt(nodes[ch][13])
        return count[ch]
    sys.setrecursionlimit(10000)
    leaf_cl = [0] * nleaf
    ncl = 0

    def leaves(ch, out):
        if ch & 0x8000:
            out.append(ch & 0x7FFF)
        else:
            leaves(nodes[ch][12], out)
            leaves(nodes[ch][13], out)
        return out
    stack = [len(nodes) - 1 if nodes else 0x8000]
    while stack:
        ch = stack.pop()
        if ch & 0x8000 or cnt(ch) <= maxt:
            for l in leaves(ch, []):
                leaf_cl[l] = ncl
            ncl += 1
        else:
            stack += [nodes[ch][13], nodes[ch][12]]
    return leaf_cl, ncl


def to_mesh(B):
    m = km.Mesh()
    m.pos = np.array(B.pos, np.float64)
    m.uv = np.array(B.uv, np.float64)
    m.col = np.array(B.col, np.uint8)
    m.vmat = np.array(B.vmat, np.int64)
    m.tris = np.array(B.tris, np.int64)
    m.nrm = np.zeros_like(m.pos)
    fn = np.cross(m.pos[m.tris[:, 1]] - m.pos[m.tris[:, 0]], m.pos[m.tris[:, 2]] - m.pos[m.tris[:, 0]])
    for c in range(3):
        np.add.at(m.nrm, m.tris[:, c], fn)
    m.nrm /= np.maximum(np.linalg.norm(m.nrm, axis=1, keepdims=True), 1e-12)
    m.joints = np.zeros((len(m.pos), 4), np.int64)
    m.joints[:, 0] = np.array(B.vmov, np.int64) + 1
    m.weights = np.zeros((len(m.pos), 4))
    m.weights[:, 0] = 1
    m.texel = True
    return m


MAT_MAX = 512           # K64_MODEL_MAT_MAX: batches of one world, a cut texture one per tile


def pick_shrink(B):
    """Wall textures to shrink to one TMEM load when cutting every big one into tiles would
    pass MAT_MAX batches: the least used first. Counts every tile of a cut texture (the used
    ones are fewer), so what is left surely fits."""
    per = {}
    for t in B.tris:
        b = B.vmat[t[0]]
        per[b] = per.get(b, 0) + 1
    need, cut = 0, []
    for b, bt in enumerate(B.batches):
        if bt.get('split'):
            w, h = bt['size']
            # ci8 tiles of at most 2 KB (TLUT in the other half), one row / column shared
            th = 2048 // w if bt['split'] == 'rows' else 0
            if th >= 2:
                n = max(1, math.ceil((h - 1) / (th - 1)))
            else:
                n = max(1, math.ceil(w * h / 2048 * 1.15))
            need += n
            cut.append((per.get(b, 0), n, bt['name']))
        else:
            need += 1
    shrink = set()
    for uses, n, name in sorted(cut):
        if need <= MAT_MAX:
            break
        shrink.add(name)
        need -= n - 1
    if shrink:
        print('k64bsp: %d textures shrunk to one load (batches over %d): %s'
              % (len(shrink), MAT_MAX, ' '.join(sorted(shrink))))
    return shrink


NEAR_BYTES_PER_TRI = 64     # near world bytes per triangle (MAP10-12 with shrunk textures: 57-67)


def tiles_of(bt):
    """TMEM loads a cut texture is split into (its strips), as pick_shrink counts them."""
    w, h = bt['size']
    th = 2048 // w if bt['split'] == 'rows' else 0
    if th >= 2:
        return max(1, math.ceil((h - 1) / (th - 1)))
    return max(1, math.ceil(w * h / 2048 * 1.15))


def pick_budget(B, budget):
    """Cut wall textures to shrink to one load so that the near world fits about `budget`
    bytes: the ones whose cutting adds the most triangles first (each of their triangles
    becomes about one per strip)."""
    per = {}
    for t in B.tris:
        b = B.vmat[t[0]]
        per[b] = per.get(b, 0) + 1
    extra = []
    for b, bt in enumerate(B.batches):
        if bt.get('split'):
            extra.append((per.get(b, 0) * (tiles_of(bt) - 1), bt['name']))
    total = len(B.tris) + sum(e for e, _ in extra)
    limit = budget // NEAR_BYTES_PER_TRI
    shrink = set()
    for e, name in sorted(extra, reverse=True):
        if total <= limit:
            break
        shrink.add(name)
        total -= e
    if shrink:
        print('k64bsp: %d textures shrunk to one load (near world budget %d bytes, ~%d tris)'
              % (len(shrink), budget, total))
    return shrink


def bake(a):
    wad = Wad(a.wad)
    M = load_map(wad, a.map)
    tex = Textures(wad)
    B, leaf_sector = build(M, tex, a)
    if not B.tris:
        sys.exit('k64bsp: no geometry')
    # clusters from the triangles as built (and cut) seg by seg; then again with the collinear
    # segs of each cluster merged (fewer, longer walls: fewer triangles and RDP lines)
    shrink = set()
    if a.near_budget:
        shrink = pick_budget(B, a.near_budget)
        if shrink:
            B, leaf_sector = build(M, tex, a, shrink=shrink)
    m = to_mesh(B)
    t_leaf = np.array(B.leaf, np.int64)
    if any(bt.get('split') for bt in B.batches):
        try:
            km.apply_splits(m, B.batches)
        except SystemExit:      # past MAT_MAX batches: shrink the least used cut textures
            shrink = set(shrink) | pick_shrink(B)
            B, leaf_sector = build(M, tex, a, shrink=shrink)
            m = to_mesh(B)
            km.apply_splits(m, B.batches)
        fn = np.cross(m.pos[m.tris[:, 1]] - m.pos[m.tris[:, 0]], m.pos[m.tris[:, 2]] - m.pos[m.tris[:, 0]])
        fn /= np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-12)
        t_leaf = leaf_by_point(M, m.pos[m.tris].mean(1) + fn * 0.5)
    t_mv = m.joints[m.tris[:, 0], 0] - 1
    leaf_cl, ncl = clusters(M, np.bincount(t_leaf[t_mv < 0], minlength=len(M['ssec'])), a.cluster_tris)
    n0 = len(m.tris)
    B, leaf_sector = build(M, tex, a, leaf_cl=None if a.no_merge else leaf_cl, shrink=shrink)
    m = to_mesh(B)
    tri_leaf = np.array(B.leaf, np.int64)
    batches = B.batches
    flat_tris = sum(1 for t in B.tris if B.vmat[t[0]] in B.flat_batches)
    print('k64bsp: before cutting: %d tris (%d floors / ceilings, %d walls)'
          % (len(B.tris), flat_tris, len(B.tris) - flat_tris))
    if any(bt.get('split') for bt in batches):
        # apply_splits re-creates the cut triangles; find each one's leaf again by its centroid,
        # pushed half a unit to the front (a wall's centroid lies on the leaf's boundary)
        try:
            batches = km.apply_splits(m, batches)
        except SystemExit:      # the merged walls use other tiles: shrink (more) here too
            shrink = set(shrink) | pick_shrink(B)
            B, leaf_sector = build(M, tex, a, leaf_cl=None if a.no_merge else leaf_cl, shrink=shrink)
            m = to_mesh(B)
            tri_leaf = np.array(B.leaf, np.int64)
            batches = km.apply_splits(m, B.batches)
        fn = np.cross(m.pos[m.tris[:, 1]] - m.pos[m.tris[:, 0]], m.pos[m.tris[:, 2]] - m.pos[m.tris[:, 0]])
        fn /= np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-12)
        tri_leaf = leaf_by_point(M, m.pos[m.tris].mean(1) + fn * 0.5)
    tri_mv = m.joints[m.tris[:, 0], 0] - 1
    nm = len(B.movers)
    ng = nm + len(B.lights)
    flat_cut = int(np.isin(m.vmat[m.tris[:, 0]], list(B.flat_batches)).sum())
    print('k64bsp: collinear segs merged: %d -> %d tris (%d floors / ceilings, %d walls)'
          % (n0, len(m.tris), flat_cut, len(m.tris) - flat_cut))
    leaf_cl = np.array(leaf_cl, np.int64)
    # every mover is one more cluster, after the tree's: its sublist moves as a whole; then one
    # per sector whose light changes
    tri_cl = np.where(tri_mv >= 0, ncl + tri_mv, leaf_cl[tri_leaf])
    secs = []
    remap = {}
    for c in range(ncl + ng):
        t = np.nonzero(tri_cl == c)[0]
        if not len(t):
            continue
        p = m.pos[m.tris[t]].reshape(-1, 3)
        remap[c] = len(secs)
        secs.append(dict(tris=m.tris[t], tid=t, lo=p.min(0), hi=p.max(0)))
    # clusters with no triangles (void leaves) borrow sector 0: they never draw anything
    leaf_sec = [remap.get(int(c), 0xFFFF) for c in leaf_cl]
    for l, s_ in enumerate(leaf_sector):        # the leaves of a lit sector are its cluster's
        g = B.lights.get(s_)
        if g is not None and ncl + g[0] in remap:
            leaf_sec[l] = remap[ncl + g[0]]
    # visibility from REJECT
    ns = len(M['sectors'])
    rej = M['reject']
    sec_cl = [set() for _ in range(ns)]
    for l, s in enumerate(leaf_sector):
        if leaf_sec[l] != 0xFFFF:
            sec_cl[s].add(leaf_sec[l])
    # a mover cluster sees what the clusters of its triangles' leaves see
    parents = []
    for k in range(nm):
        t = np.nonzero(tri_mv == k)[0]
        ps = sorted({leaf_sec[int(l)] for l in tri_leaf[t]} - {0xFFFF})
        parents.append(ps)
    vis = np.zeros((len(secs), len(secs)), bool)
    full = len(rej) * 8 >= ns * ns and not a.no_pvs
    for s in range(ns):
        for t in range(ns):
            bit = s * ns + t
            blocked = full and (rej[bit >> 3] >> (bit & 7)) & 1
            if not blocked:
                for c1 in sec_cl[s]:
                    for c2 in sec_cl[t]:
                        vis[c1, c2] = True
    for i in range(len(secs)):
        vis[i, i] = True
    vis |= vis.T
    if nm:
        stat = [[i] for i in range(len(secs))]
        msecs = {remap[ncl + k] for k in range(nm)}
        for k in range(nm):
            stat[remap[ncl + k]] = parents[k] or [i for i in range(len(secs)) if i not in msecs]
        full_vis = np.zeros_like(vis)
        for i in range(len(secs)):
            row = vis[stat[i]].any(0)
            for j in range(len(secs)):
                full_vis[i, j] = row[stat[j]].any()
        vis = full_vis
    world, info = k64world.write_blob(m, batches, secs, a.flip, src=a.wad, vis=vis if full else None)
    # far version: same clusters, wall textures shrunk to one TMEM load each, nothing cut
    lod = b''
    if not a.no_lod:
        L, _ = build(M, tex, a, lod=True, leaf_cl=None if a.no_merge else list(leaf_cl))
        ml = to_mesh(L)
        lmv = np.array(L.vmov, np.int64)[np.array(L.tris, np.int64)[:, 0]]
        tl_cl = np.where(lmv >= 0, ncl + lmv, leaf_cl[np.array(L.leaf, np.int64)])
        lsecs = []
        for c in remap:
            t = np.nonzero(tl_cl == c)[0]
            if not len(t):
                sys.exit('k64bsp: cluster %d has no far triangles' % c)
            p = ml.pos[ml.tris[t]].reshape(-1, 3)
            lsecs.append(dict(tris=ml.tris[t], tid=t, lo=p.min(0), hi=p.max(0)))
        lod, linfo = k64world.write_blob(ml, L.batches, lsecs, a.flip, src=a.wad)
        print('k64bsp: far version: %d tris, %d materials, %d draws, %d bytes'
              % (len(ml.tris), len(L.batches), linfo['draws'], len(lod)))
    # ---- game / collision data
    body = bytearray()

    def put(data, align=4):
        body.extend(bytes((-(len(body) + HDR_SIZE)) & (align - 1)))
        off = len(body) + HDR_SIZE
        body.extend(data)
        return off
    off_verts = put(b''.join(struct.pack('>hh', *v) for v in M['verts']))
    lines = []
    for v1, v2, fl, sp, tag, r, l in M['lines']:
        fsec = M['sides'][r][5] if r != 0xFFFF else -1
        bsec = M['sides'][l][5] if l != 0xFFFF else -1
        lines.append(struct.pack('>HHHHHhhH', v1, v2, fl, sp, tag, fsec, bsec, 0))
    off_lines = put(b''.join(lines))
    off_sectors = put(b''.join(struct.pack('>hhBBHHH', s[0], s[1], max(0, min(255, s[4])), 1 if s[3] == SKY else 0,
                                            s[5] & 0xFFFF, s[6] & 0xFFFF, 0) for s in M['sectors']))
    off_nodes = put(b''.join(struct.pack('>hhhh8hHH', *nd) for nd in M['nodes']))
    off_leaves = put(b''.join(struct.pack('>HHHH', leaf_sector[i], leaf_sec[i], M['ssec'][i][0], M['ssec'][i][1])
                              for i in range(len(M['ssec']))))
    # segs (the occlusion walk): vertices, line, side
    off_segs = put(b''.join(struct.pack('>HHHBB', sg[0], sg[1], sg[3], sg[4] & 1, 0) for sg in M['segs']))
    off_things = put(b''.join(struct.pack('>hhhhh', *t) for t in M['things']))
    recs, plist = [], []
    for s, (k, plane, lo, hi) in sorted(B.movers.items(), key=lambda x: x[1][0]):
        base = M['sectors'][s][plane]
        recs.append(struct.pack('>HHBBhhhHH', s, remap[ncl + k], plane, 0, lo, hi, base, len(parents[k]), len(plist)))
        plist += parents[k]
    off_movers = put(b''.join(recs))
    off_mpar = put(struct.pack('>%dH' % len(plist), *plist))
    bm = M['blockmap']
    nbm = len(bm) // 2
    off_bmap = put(struct.pack('>%dh' % nbm, *struct.unpack('<%dh' % nbm, bm[:nbm * 2])))
    off_nav = put(bake_nav(M, leaf_sector, B.movers), 4)
    off_world = put(world, 16)
    off_lod = put(lod, 16) if lod else 0
    # sky: the map's sky texture as one CI8 image (the runtime scrolls it as a raster layer)
    sky = sky_name(a)
    off_sky, sky_size = 0, 0
    if sky:
        if sky not in tex.defs:
            sys.exit('k64bsp: no sky texture ' + sky)
        import k64bake
        sim = tex.rgba(sky)
        if sim.size[1] < SKY_ROWS:
            # padded to the screen height (last row replicated): the raster layer then merges the
            # rows into a few big loads instead of one per row below the texture
            from PIL import Image
            pad = Image.new('RGBA', (sim.size[0], SKY_ROWS))
            pad.paste(sim, (0, 0))
            pad.paste(sim.crop((0, sim.size[1] - 1, sim.size[0], sim.size[1])).resize((sim.size[0], SKY_ROWS - sim.size[1])), (0, sim.size[1]))
            sim = pad
        sb = k64bake.tex_blob(sim, 'ci8', sky)
        off_sky, sky_size = put(sb, 16), len(sb)
    # sectors whose light changes: light curve, then per sector its cluster and levels
    lrec = b''.join(struct.pack('>HHBBBB', s_, remap[ncl + g], sp, lo, hi, 0)
                    for s_, (g, sp, lo, hi) in sorted(B.lights.items(), key=lambda x: x[1][0]) if ncl + g in remap)
    off_lights = put(struct.pack('>HH', len(lrec) // 8, 0) + bytes(light_byte(l) for l in range(256)) + lrec, 4) if lrec else 0
    # animated textures: every frame of every material showing one, per version
    body.extend(bytes((-(len(body) + HDR_SIZE)) & 15))
    ab, nanim = bake_anims(tex, [(0, batches), (1, L.batches if not a.no_lod else [])], a.wad, len(body) + HDR_SIZE)
    off_anims = put(ab, 16) if nanim else 0
    print('k64bsp: %d light sectors, %d animated materials' % (len(lrec) // 8, nanim))
    # things: sprites drawn as billboards
    body.extend(bytes((-(len(body) + HDR_SIZE)) & 15))
    off_spr = put(bake_sprites(wad, M, tex.pal, {1: 1, 2: 1, 3: 2, 4: 4, 5: 4}[a.skill], len(body) + HDR_SIZE,
                               read_actors(a.actors, a.actors_h)), 16)
    hdr = struct.pack(HDR, b'K6B1', len(M['verts']), len(M['lines']), len(M['sectors']), len(M['nodes']),
                      len(M['ssec']), len(M['things']), nbm,
                      off_verts, off_lines, off_sectors, off_nodes, off_leaves, off_things, off_bmap, off_world, len(world),
                      off_lod, len(lod), len(M['segs']), off_segs, off_sky, sky_size, nm, off_movers, off_mpar, off_spr,
                      off_lights, off_anims, off_nav)
    with open(a.dst, 'wb') as fo:
        fo.write(hdr + bytes(body))
    print('k64bsp: %d movers (%d doors, %d lifts)' % (nm, sum(1 for v in B.movers.values() if v[1]),
                                                     sum(1 for v in B.movers.values() if not v[1])))
    print('k64bsp: %s %s: %d tris, %d leaves, %d clusters, %d materials, %d draws, %s, %d bytes (world %d)'
          % (a.dst, a.map, len(m.tris), len(M['ssec']), len(secs), len(batches), info['draws'],
             'PVS %.1f clusters seen on average' % info['npvs'] if full else 'no PVS', HDR_SIZE + len(body), len(world)))
    if a.preview:
        preview(m, tri_cl, a.preview)


# ---- animated textures

# Doom's animations: (flat, first, last); the frames are the lumps / textures between, in WAD
# order, each shown ANIM_TICS tics.
ANIM_TICS = 8
ANIMS = [(True, 'NUKAGE1', 'NUKAGE3'), (True, 'FWATER1', 'FWATER4'), (True, 'SWATER1', 'SWATER4'),
         (True, 'LAVA1', 'LAVA4'), (True, 'BLOOD1', 'BLOOD3'), (True, 'RROCK05', 'RROCK08'),
         (True, 'SLIME01', 'SLIME04'), (True, 'SLIME05', 'SLIME08'), (True, 'SLIME09', 'SLIME12'),
         (False, 'BLODGR1', 'BLODGR4'), (False, 'SLADRIP1', 'SLADRIP3'), (False, 'BLODRIP1', 'BLODRIP4'),
         (False, 'FIREWALA', 'FIREWALL'), (False, 'GSTFONT1', 'GSTFONT3'), (False, 'FIRELAV3', 'FIRELAVA'),
         (False, 'FIREMAG1', 'FIREMAG3'), (False, 'FIREBLU1', 'FIREBLU2'), (False, 'ROCKRED1', 'ROCKRED3'),
         (False, 'BFALL1', 'BFALL4'), (False, 'SFALL1', 'SFALL4'), (False, 'WFALL1', 'WFALL4'),
         (False, 'DBRAIN1', 'DBRAIN4')]


def anim_frames(tex):
    """(name, flat) -> (frame names, index of the name among them)."""
    out = {}
    walls, flats = list(tex.defs), list(tex.flats)
    for flat, first, last in ANIMS:
        order = flats if flat else walls
        if first not in order or last not in order:
            continue
        i, j = order.index(first), order.index(last)
        if j <= i:
            continue
        names = order[i:j + 1]
        for k, nm in enumerate(names):
            out[(nm, flat)] = (names, k)
    return out


def frame_image(tex, bt, name, flat):
    """Frame `name` laid out as material `bt` holds its texture: the same tile of a texture cut
    into tiles (k64model.apply_splits), the same downscale of a far version."""
    from PIL import Image
    im = tex.rgba(name, flat)
    if not flat and name in tex.hi and bt['size'][0] > tex.size(name)[0]:
        hi = tex.hires(name)
        im = hi[0] if hi else im
    full = bt['name'].split('#')
    if len(full) == 2:
        cx, cy = (int(v) for v in full[1].split(','))
        iw, ih = bt['size']
        W, H = im.size
        rows = iw == W and bt['flags'] & km.MAT_WRAP
        px, py = (0 if rows else iw - 1), ih - 1
        arr = np.asarray(im)
        xs = (np.arange(iw) + cx * px) % W
        ys = (np.arange(ih) + cy * py) % H
        return Image.fromarray(arr[ys][:, xs], 'RGBA')
    if tuple(bt['size']) != im.size:
        im = im.resize(tuple(bt['size']), Image.BOX)
    return im


def bake_anims(tex, worlds, src, base):
    """Animation section at blob offset `base`: header (count), records (k64_bsp_anim_t), frame
    offset tables, textures (16-aligned). worlds: (0 near / 1 far, batches)."""
    import k64bake
    fr = anim_frames(tex)
    recs, tabs, blobs = [], [], []
    for wi, batches in worlds:
        for mi, bt in enumerate(batches):
            if bt.get('img') is None:
                continue
            nm = bt['name'].split('#')[0]
            flat = bt['fmt'] == 'ci4'
            if (nm, flat) not in fr:
                continue
            names, k = fr[(nm, flat)]
            if len(names) > 255:
                continue
            first = len(blobs)
            for f in names:
                blobs.append(k64bake.tex_blob(frame_image(tex, bt, f, flat), bt['fmt'], src, bt['mips']))
            recs.append((wi, len(names), ANIM_TICS, k, mi, first))
    if not recs:
        return b'', 0
    head = 4 + 12 * len(recs)
    tab_off = head
    tex_off = (head + 4 * len(blobs) + 15) & ~15
    offs, o = [], tex_off
    for bl in blobs:
        offs.append(base + o)
        o = (o + len(bl) + 15) & ~15
    out = bytearray(struct.pack('>HH', len(recs), 0))
    for wi, n, t, k, mi, first in recs:
        out += struct.pack('>BBBBHHI', wi, n, t, k, mi, 0, base + tab_off + 4 * first)
    out += struct.pack('>%dI' % len(offs), *offs)
    for bl in blobs:
        out.extend(bytes((-len(out)) & 15))
        out += bl
    return bytes(out), len(recs)


# ---- things (sprites)

# Doom thing type -> (sprite, frames, rotations, flags): frames are looped at THING_TICS tics
# each (Doom's 35 Hz); rotations 8 = monsters (picked by the angle they are seen from); flags
# HANG = hangs from the ceiling. Types without a sprite (starts, teleport targets) are left out.
HANG = 1
THING_TICS = 10
THING_KINDS = {
    # monsters
    3004: ('POSS', 'AB', 8, 0), 9: ('SPOS', 'AB', 8, 0), 65: ('CPOS', 'AB', 8, 0), 3001: ('TROO', 'AB', 8, 0),
    3002: ('SARG', 'AB', 8, 0), 58: ('SARG', 'AB', 8, 0), 3006: ('SKUL', 'AB', 8, 0), 3005: ('HEAD', 'A', 8, 0),
    69: ('BOS2', 'AB', 8, 0), 3003: ('BOSS', 'AB', 8, 0), 68: ('BSPI', 'AB', 8, 0), 71: ('PAIN', 'A', 8, 0),
    66: ('SKEL', 'AB', 8, 0), 67: ('FATT', 'AB', 8, 0), 64: ('VILE', 'AB', 8, 0), 16: ('CYBR', 'AB', 8, 0),
    7: ('SPID', 'AB', 8, 0), 84: ('SSWV', 'AB', 8, 0), 72: ('KEEN', 'A', 1, HANG),
    # weapons, ammo, items
    2001: ('SHOT', 'A', 1, 0), 82: ('SGN2', 'A', 1, 0), 2002: ('MGUN', 'A', 1, 0), 2003: ('LAUN', 'A', 1, 0),
    2004: ('PLAS', 'A', 1, 0), 2005: ('CSAW', 'A', 1, 0), 2006: ('BFUG', 'A', 1, 0), 2007: ('CLIP', 'A', 1, 0),
    2008: ('SHEL', 'A', 1, 0), 2010: ('ROCK', 'A', 1, 0), 2047: ('CELL', 'A', 1, 0), 2048: ('AMMO', 'A', 1, 0),
    2049: ('SBOX', 'A', 1, 0), 2046: ('BROK', 'A', 1, 0), 17: ('CELP', 'A', 1, 0), 8: ('BPAK', 'A', 1, 0),
    2011: ('STIM', 'A', 1, 0), 2012: ('MEDI', 'A', 1, 0), 2014: ('BON1', 'ABCDCB', 1, 0),
    2015: ('BON2', 'ABCDCB', 1, 0), 2018: ('ARM1', 'AB', 1, 0), 2019: ('ARM2', 'AB', 1, 0),
    83: ('MEGA', 'ABCD', 1, 0), 2013: ('SOUL', 'ABCDCB', 1, 0), 2022: ('PINV', 'ABCD', 1, 0),
    2023: ('PSTR', 'A', 1, 0), 2024: ('PINS', 'ABCD', 1, 0), 2025: ('SUIT', 'A', 1, 0),
    2026: ('PMAP', 'ABCDCB', 1, 0), 2045: ('PVIS', 'AB', 1, 0), 5: ('BKEY', 'AB', 1, 0), 13: ('RKEY', 'AB', 1, 0),
    6: ('YKEY', 'AB', 1, 0), 40: ('BSKU', 'AB', 1, 0), 38: ('RSKU', 'AB', 1, 0), 39: ('YSKU', 'AB', 1, 0),
    # decorations
    2028: ('COLU', 'A', 1, 0), 30: ('COL1', 'A', 1, 0), 31: ('COL2', 'A', 1, 0), 32: ('COL3', 'A', 1, 0),
    33: ('COL4', 'A', 1, 0), 36: ('COL5', 'AB', 1, 0), 37: ('COL6', 'A', 1, 0), 41: ('CEYE', 'ABCB', 1, 0),
    42: ('FSKU', 'ABC', 1, 0), 43: ('TRE1', 'A', 1, 0), 44: ('TBLU', 'ABCD', 1, 0), 45: ('TGRN', 'ABCD', 1, 0),
    46: ('TRED', 'ABCD', 1, 0), 55: ('SMBT', 'ABCD', 1, 0), 56: ('SMGT', 'ABCD', 1, 0), 57: ('SMRT', 'ABCD', 1, 0),
    47: ('SMIT', 'A', 1, 0), 48: ('ELEC', 'A', 1, 0), 34: ('CAND', 'A', 1, 0), 35: ('CBRA', 'A', 1, 0),
    54: ('TRE2', 'A', 1, 0), 70: ('FCAN', 'ABC', 1, 0), 85: ('TLMP', 'ABCD', 1, 0), 86: ('TLP2', 'ABCD', 1, 0),
    2035: ('BAR1', 'AB', 1, 0),
    49: ('GOR1', 'ABCB', 1, HANG), 50: ('GOR2', 'A', 1, HANG), 51: ('GOR3', 'A', 1, HANG), 52: ('GOR4', 'A', 1, HANG),
    53: ('GOR5', 'A', 1, HANG), 59: ('GOR2', 'A', 1, HANG), 60: ('GOR4', 'A', 1, HANG), 61: ('GOR3', 'A', 1, HANG),
    62: ('GOR5', 'A', 1, HANG), 63: ('GOR1', 'ABCB', 1, HANG), 73: ('HDB1', 'A', 1, HANG), 74: ('HDB2', 'A', 1, HANG),
    75: ('HDB3', 'A', 1, HANG), 76: ('HDB4', 'A', 1, HANG), 77: ('HDB5', 'A', 1, HANG), 78: ('HDB6', 'A', 1, HANG),
    # dead things, gore on the floor
    15: ('PLAY', 'N', 1, 0), 18: ('POSS', 'L', 1, 0), 19: ('SPOS', 'L', 1, 0), 20: ('TROO', 'M', 1, 0),
    21: ('SARG', 'N', 1, 0), 22: ('HEAD', 'L', 1, 0), 10: ('PLAY', 'W', 1, 0), 12: ('PLAY', 'W', 1, 0),
    24: ('POL5', 'A', 1, 0), 25: ('POL1', 'A', 1, 0), 26: ('POL6', 'AB', 1, 0), 27: ('POL4', 'A', 1, 0),
    28: ('POL2', 'A', 1, 0), 29: ('POL3', 'AB', 1, 0), 79: ('POB1', 'A', 1, 0), 80: ('POB2', 'A', 1, 0),
    81: ('BRS1', 'A', 1, 0),
}
SPRITE_HDR = '>HHHHIIIIII'


def sprite_lumps(w):
    """{(sprite, frame, rotation): (lump index, mirrored)} from the sprite lumps: NAMEfr, plus
    NAMEfrFR for a second frame / rotation drawn mirrored."""
    out = {}
    for nm, i in w.between(('S_START', 'SS_START'), ('S_END', 'SS_END')).items():
        if len(nm) >= 6:
            out[(nm[:4], nm[4], nm[5])] = (i, False)
        if len(nm) == 8:
            out.setdefault((nm[:4], nm[6], nm[7]), (i, True))
    return out


def read_actors(path, header):
    """Actor list: lines `NAME SPRITE FRAMES ROT [TYPE,TYPE...]` (ROT 8: seen from 8 sides,
    1: one picture; the map's things of the listed types are left to the game). Kinds 0.. in
    this order; `header` (optional) gets `#define K64_ACT_NAME index` for each."""
    out = []
    if not path:
        return out
    for ln in open(path, encoding='utf-8'):
        ln = ln.split('#')[0].split()
        if not ln:
            continue
        types = [int(t) for t in ln[4].split(',')] if len(ln) > 4 else []
        out.append((ln[0], ln[1], ln[2], int(ln[3]), types))
    if header:
        with open(header, 'w', newline='\n') as f:
            f.write('// Generated by k64bake.py bsp --actors: actor kinds (k64_bsp_actor_t.kind).\n#pragma once\n')
            for i, (nm, spr, fr, rot, _) in enumerate(out):
                f.write('#define K64_ACT_%s %d  // %s %s\n' % (nm.upper(), i, spr, fr))
            f.write('#define K64_ACT_COUNT %d\n' % len(out))
    return out


def bake_sprites(w, M, pal, skill_bit, base, actors=()):
    """Things section (k64_bsp_sprites_t ...) at blob offset `base`: the drawn things, their
    kinds (frames x rotations -> image), images cut in CI8 bands that fit TMEM, the light curve.
    The actor kinds come first, in their list's order."""
    import k64bake
    from PIL import Image
    lumps = sprite_lumps(w)
    hi_spr = {}                          # lump HIRES: PNG RGBA de sprites (mismo tamano que el lump)
    hl = w.get('HIRES')
    if hl and hl[:4] == b'KHI1':
        n, o = struct.unpack_from('<H', hl, 4)[0], 6
        for _ in range(n):
            fm, nm, pw_, ph_, ln = struct.unpack_from('<B8sHHI', hl, o)
            hi_spr[name8(nm)] = hl[o + 17:o + 17 + ln]
            o += 17 + ln
    kinds, kind_of, views, images, image_of, bands, texs = [], {}, [], [], {}, [], []
    things = []
    missing = set()

    def image(key):
        if key in image_of:
            return image_of[key]
        li, flip = lumps[key]
        d = w.data(li)
        pw, ph, left, top = struct.unpack_from('<hhhh', d, 0)
        idx, msk = picture(d)
        rgba = np.dstack([pal[idx], np.where(msk, 255, 0).astype(np.uint8)])
        im = Image.fromarray(rgba, 'RGBA')
        hp = hi_spr.get(w.lumps[li][0])     # version a color completo (lump HIRES): sin pasar por PLAYPAL
        if hp:
            import io
            hi = Image.open(io.BytesIO(hp)).convert('RGBA')
            if hi.size == (pw, ph):
                a = np.asarray(hi).copy()
                a[..., 3] = np.where(a[..., 3] >= 128, 255, 0)
                im = Image.fromarray(a, 'RGBA')
        if flip:   # mirrored here, so no view needs flipping at run time (rectangles cannot)
            im = im.transpose(Image.FLIP_LEFT_RIGHT)
        rowb = (pw + 7) // 8 * 8
        bh = max(1, 2048 // rowb)
        first = len(bands)
        for y0 in range(0, ph, bh):
            h = min(bh, ph - y0)
            texs.append(k64bake.tex_blob(im.crop((0, y0, pw, y0 + h)), 'ci8', '%s band %d' % (key[0], y0)))
            bands.append([y0, h, 0])
        image_of[key] = len(images)
        images.append((pw, ph, left, top, len(bands) - first, first))
        return image_of[key]

    taken = set()
    for nm, spr, frames, rot, types in actors:
        taken.update(types)
        keys = []
        for f in frames:
            for r in range(rot):
                # frames drawn the same from every side (deaths) have only rotation 0
                key = (spr, f, str(r + 1)) if rot == 8 and (spr, f, '1') in lumps else (spr, f, '0')
                if key not in lumps:
                    raise SystemExit('k64bsp: actor %s: no sprite %s%s%s' % ((nm,) + key))
                keys.append(key)
        first = len(views)
        for key in keys:
            views.append(image(key))
        kinds.append((first, len(frames), rot, THING_TICS, 0))
    for t in M['things']:
        x, y, ang, typ, fl = t
        if fl & 0x10 or not fl & skill_bit or typ in taken:   # multiplayer only / not on this skill / the game's
            continue
        k = THING_KINDS.get(typ)
        if not k:
            continue
        spr, frames, rot, flags = k
        if typ not in kind_of:
            keys = []
            nrot = rot
            for f in frames:
                if nrot == 8 and (spr, f, '1') not in lumps:
                    nrot = 1
            for f in frames:
                for r in range(nrot):
                    key = (spr, f, str(r + 1)) if nrot == 8 else (spr, f, '0')
                    keys.append(key)
            if any(key not in lumps for key in keys):
                missing.add(spr)
                continue
            kind_of[typ] = len(kinds)
            first = len(views)
            for key in keys:
                views.append(image(key))
            kinds.append((first, len(frames), nrot, THING_TICS, flags))
        leaf = int(leaf_by_point(M, [(x, 0, -y)])[0])
        things.append(struct.pack('>hhHHHH', x, y, ang % 360, kind_of[typ], leaf, kinds[kind_of[typ]][4]))
    if missing:
        print('k64bsp: no sprites for', ' '.join(sorted(missing)))
    # layout: header, things, kinds, views, images, bands, light curve, textures (16-aligned)
    out = bytearray(struct.calcsize(SPRITE_HDR))
    offs = []
    for blk in (b''.join(things),
                b''.join(struct.pack('>HHBBH', f, n, r, tc, fl) for f, n, r, tc, fl in kinds),
                struct.pack('>%dH' % len(views), *views),
                b''.join(struct.pack('>HHhhHH', *im) for im in images)):
        out.extend(bytes(-len(out) & 3))
        offs.append(base + len(out))
        out.extend(blk)
    out.extend(bytes(-len(out) & 3))
    off_bands = base + len(out)
    out.extend(bytes(8 * len(bands)))
    off_light = base + len(out)
    out.extend(bytes(light_byte(l) for l in range(256)))
    for i, tb in enumerate(texs):
        out.extend(bytes(-(base + len(out)) & 15))
        bands[i][2] = base + len(out)
        out.extend(tb)
    for i, (y0, h, o) in enumerate(bands):
        struct.pack_into('>HHI', out, off_bands - base + 8 * i, y0, h, o)
    struct.pack_into(SPRITE_HDR, out, 0, len(things), len(kinds), len(images), len(bands),
                     offs[0], offs[1], offs[2], offs[3], off_bands, off_light)
    print('k64bsp: %d things drawn, %d kinds, %d images, %d bands, %d bytes'
          % (len(things), len(kinds), len(images), len(bands), len(out)))
    return bytes(out)


def sky_name(a):
    """The sky texture: --sky, else Doom's rule (ExMy: SKYx; MAPnn: SKY1 up to 11, SKY2 up to
    20, SKY3 after)."""
    if a.sky is not None:
        return a.sky.upper()
    m = a.map.upper()
    if len(m) == 4 and m[0] == 'E' and m[2] == 'M':
        return 'SKY' + m[1]
    if m.startswith('MAP') and m[3:].isdigit():
        n = int(m[3:])
        return 'SKY1' if n < 12 else 'SKY2' if n < 21 else 'SKY3'
    return ''


def leaf_by_point(M, pts):
    """Subsector of each map point (world xyz: map y = -z), walking the node tree."""
    nodes = M['nodes']
    out = np.zeros(len(pts), np.int64)
    for i, p in enumerate(pts):
        x, y = p[0], -p[2]
        ch = len(nodes) - 1
        while not ch & 0x8000:
            nd = nodes[ch]
            ch = nd[12] if side_of((x, y), nd[0:4]) <= 0 else nd[13]
        out[i] = ch & 0x7FFF
    return out


NAV_CELL = 32      # map units per navigation cell
NAV_STEP, NAV_HEIGHT = 24, 56   # Doom's player: highest step, height


def bake_nav(M, leaf_sector, movers):
    """Navigation grid (k64_bsp_nav_t): cells of NAV_CELL units over the map; per cell one byte,
    bit 7 a body can stand at its centre, bits 0-3 it can walk to the cell east / north / west /
    south of it, bits 4-6 the kind of door on or next to it (see K64_BSP_NAV_DOOR). Edges are
    baked with every door open; lifts join whatever is around them."""
    V, S, sides = M['verts'], M['sectors'], M['sides']
    C = NAV_CELL
    xs, ys = [v[0] for v in V], [v[1] for v in V]
    x0, y0 = (min(xs) // C) * C, (min(ys) // C) * C
    w, h = (max(xs) - x0) // C + 1, (max(ys) - y0) // C + 1
    # heights with every door open; lifts: sectors that join anything around them
    fl = [s[0] for s in S]
    ce = [s[1] for s in S]
    lift = [False] * len(S)
    for s, (_, plane, lo, hi) in movers.items():
        if plane:
            ce[s] = hi
        else:
            fl[s], lift[s] = lo, True
    nodes = M['nodes']
    sec = np.full((h, w), -1, np.int32)
    for j in range(h):
        cy = y0 + j * C + C / 2
        for i in range(w):
            cx = x0 + i * C + C / 2
            ch = len(nodes) - 1
            while not ch & 0x8000:
                nd = nodes[ch]
                ch = nd[12] if side_of((cx, cy), nd[0:4]) <= 0 else nd[13]
            s = leaf_sector[ch & 0x7FFF]
            if ce[s] - fl[s] >= NAV_HEIGHT:
                sec[j, i] = s

    def can(a, b):      # from sector a to sector b
        if a < 0 or b < 0:
            return False
        if min(ce[a], ce[b]) - max(fl[a], fl[b]) < NAV_HEIGHT:
            return False
        return lift[a] or lift[b] or fl[b] - fl[a] <= NAV_STEP
    # doors, per sector (bits 4-6): 1 opens by hand, 2-4 by hand with the blue / yellow / red
    # key, 5 only from elsewhere (switch, walk-over line): the runtime asks while it is shut
    keyk = {26: 2, 32: 2, 27: 3, 34: 3, 28: 4, 33: 4}
    kind = [0] * len(S)
    for s, (_, plane, lo, hi) in movers.items():
        if plane:
            kind[s] = 5
    for ln in M['lines']:
        if ln[3] in DOOR_MANUAL and ln[6] != 0xFFFF:
            s = sides[ln[6]][5]
            if kind[s]:
                k = keyk.get(ln[3], 1)
                kind[s] = k if kind[s] == 5 else min(kind[s], k)
    cells = np.zeros((h, w), np.uint8)
    cells[sec >= 0] = 0x80
    kinds = np.array(kind + [0], np.uint8)
    cells |= (kinds[sec] << 4) * (sec >= 0)
    DIRS = ((1, 0, 1, 4), (0, 1, 2, 8))     # (di, dj, bit there, bit back)
    for j in range(h):
        for i in range(w):
            a = sec[j, i]
            if a < 0:
                continue
            for di, dj, bf, bb in DIRS:
                if i + di < w and j + dj < h:
                    b = sec[j + dj, i + di]
                    if can(a, b):
                        cells[j, i] |= bf
                    if can(b, a):
                        cells[j + dj, i + di] |= bb
    # lines crossed by the step between two cell centres: walls cut it, two-sided lines cut
    # the side that would climb or squeeze too much
    for v1, v2, flags, sp, tag, r, l in M['lines']:
        (ax, ay), (bx, by) = V[v1], V[v2]
        fs = sides[r][5] if r != 0xFFFF else -1
        bs = sides[l][5] if l != 0xFFFF else -1
        wall = bs < 0 or fs < 0 or (flags & 1)
        for horiz in (True, False):
            # horiz: the steps along x (row j, cells i -> i + 1) crossing the line
            p0, p1, q0, q1 = (ay, by, ax, bx) if horiz else (ax, bx, ay, by)
            org_p, org_q = (y0, x0) if horiz else (x0, y0)
            if p0 == p1:
                continue
            lo, hi = min(p0, p1), max(p0, p1)
            k0 = int(math.ceil((lo - org_p - C / 2) / C))
            k1 = int(math.floor((hi - org_p - C / 2) / C))
            for k in range(max(k0, 0), min(k1, (h if horiz else w) - 1) + 1):
                cp = org_p + k * C + C / 2
                q = q0 + (cp - p0) * (q1 - q0) / (p1 - p0)
                m = int(math.floor((q - org_q - C / 2) / C))
                if m < 0 or m + 1 >= (w if horiz else h):
                    continue
                ja, ia, jb, ib = (k, m, k, m + 1) if horiz else (m, k, m + 1, k)
                bit_ab, bit_ba = (1, 4) if horiz else (2, 8)
                if wall:
                    cells[ja, ia] &= ~bit_ab & 0xFF
                    cells[jb, ib] &= ~bit_ba & 0xFF
                    continue
                # which side of the line cell a lies on: < 0 front
                ca = (x0 + ia * C + C / 2, y0 + ja * C + C / 2)
                sa, sb = (fs, bs) if side_of(ca, (ax, ay, bx - ax, by - ay)) <= 0 else (bs, fs)
                if not can(sa, sb):
                    cells[ja, ia] &= ~bit_ab & 0xFF
                if not can(sb, sa):
                    cells[jb, ib] &= ~bit_ba & 0xFF
                # a door between the two centres: both cells carry its kind
                kd = max(kind[fs], kind[bs])
                for jj, ii in ((ja, ia), (jb, ib)):
                    if kd > (cells[jj, ii] >> 4) & 7:
                        cells[jj, ii] = (cells[jj, ii] & 0x8F) | (kd << 4)
    n = int((cells & 0x80 != 0).sum())
    print('k64bsp: nav grid %dx%d of %d units, %d cells to stand on' % (w, h, C, n))
    return struct.pack('>hhHHHH', x0, y0, w, h, C, 0) + cells.tobytes()


def preview(m, tri_cl, path, size=900):
    from PIL import Image, ImageDraw
    P = m.pos
    lo, hi = P[:, [0, 2]].min(0), P[:, [0, 2]].max(0)
    s = (size - 20) / max(hi - lo)
    im = Image.new('RGB', (size, size), (0, 0, 0))
    d = ImageDraw.Draw(im)
    rng = np.random.default_rng(1)
    pal = rng.integers(60, 255, (int(tri_cl.max()) + 1, 3))
    for t, c in zip(m.tris, tri_cl):
        if abs(m.nrm[t[0]][1]) < 0.5:
            continue
        pts = [(10 + (P[v][0] - lo[0]) * s, 10 + (P[v][2] - lo[1]) * s) for v in t]
        d.polygon(pts, fill=tuple(int(x) for x in pal[c]))
    im.save(path)


def add_args(sp):
    b = sp.add_parser('bsp', help='Doom-format map (vanilla nodes) -> BSP level (k64/bsp.h)')
    b.add_argument('wad'); b.add_argument('map'); b.add_argument('dst')
    b.add_argument('--cluster-tris', type=int, default=400, help='most triangles per cluster (subtree of the node tree)')
    b.add_argument('--no-merge', action='store_true', help='keep every seg its own wall (no collinear merging; A/B checks)')
    b.add_argument('--no-pvs', action='store_true', help='ignore REJECT: every cluster may see every other')
    b.add_argument('--flip', action='store_true', help='reverse the winding')
    b.add_argument('--no-lod', action='store_true', help='no far version (shrunk wall textures, nothing cut)')
    b.add_argument('--near-budget', type=int, default=0,
                   help='near world bytes to aim at: the cut wall textures adding the most triangles '
                        'are shrunk to one load until it fits (it is one heap block at load time)')
    b.add_argument('--skill', type=int, default=4, choices=range(1, 6), help='things of this skill (1-5, default 4)')
    b.add_argument('--sky', default=None, help="sky texture (default: Doom's rule for the map name; '' = none)")
    b.add_argument('--preview', default='', help='PNG: top view of the floors coloured by cluster')
    b.add_argument('--actors', default='', help='actor list (NAME SPRITE FRAMES ROT [TYPES]): kinds the game draws itself')
    b.add_argument('--actors-h', default='', help='C header with the actor kinds (K64_ACT_NAME)')
