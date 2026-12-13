#!/usr/bin/env python3
"""Demo 70 — chapel scene baker: Blender level -> megatexture atlas + surface table.

  bake_chapel.py <n64brew2023 checkout> atlas.png surfs.h

Reads assets/world/test.blend of lambertjamesd/n64brew2023 (MIT, (c) 2023 James D. Lambert;
the N64 Megatextures Tech Demo, N64brew Game Jam 2023) with tools/k64blend.py: every
`@megatexture <name> sort_group <n>` object is one flat surface textured with its material's
image (assets/materials/megatextures/<material>.png). The images are packed into one square
atlas (power-of-two rectangles on a 32-texel grid, so pages never straddle two images above the
images' own top mip), written as atlas.png for the MEGATEX bake. surfs.h holds, per surface:
the k64_megatex_surf_t (world = o + s * ds + t * dt over atlas texels, front normal, texel
rectangle), its sort group, its world box and its convex polygons in atlas texels.

World: Blender (x, y, z) Z-up metres -> (x, z, -y) Y-up, times SCALE (centimetres).
"""
import json, math, os, re, sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools'))
import k64blend  # noqa: E402

SCALE = 100.0
GRID = 32


def to_world(v):
    return [v[0] * SCALE, v[2] * SCALE, -v[1] * SCALE]


def pack(sizes):
    """sizes: {name: (w, h)} -> (side, {name: (x, y)}); largest first, first fit on a 32 grid."""
    total = sum(w * h for w, h in sizes.values())
    side = 1 << max(1, math.ceil(math.log2(math.sqrt(total))))
    while True:
        n = side // GRID
        occ = np.zeros((n, n), bool)
        pos, ok = {}, True
        for name, (w, h) in sorted(sizes.items(), key=lambda kv: (-kv[1][0] * kv[1][1], kv[0])):
            gw, gh = w // GRID, h // GRID
            found = None
            for gy in range(0, n - gh + 1, gh):
                for gx in range(0, n - gw + 1, gw):
                    if not occ[gy:gy + gh, gx:gx + gw].any():
                        found = (gx, gy)
                        break
                if found:
                    break
            if not found:
                ok = False
                break
            occ[found[1]:found[1] + gh, found[0]:found[0] + gw] = True
            pos[name] = (found[0] * GRID, found[1] * GRID)
        if ok:
            return side, pos
        side *= 2


def affine(pts, uvs):
    """Least squares world = o + s * ds + t * dt; returns (o, ds, dt, max error)."""
    A = np.array([[1.0, s, t] for s, t in uvs])
    P = np.array(pts)
    sol, *_ = np.linalg.lstsq(A, P, rcond=None)
    err = float(np.abs(A @ sol - P).max())
    return sol[0], sol[1], sol[2], err


def area2(poly):
    return sum(poly[i][0] * poly[(i + 1) % len(poly)][1] - poly[(i + 1) % len(poly)][0] * poly[i][1]
               for i in range(len(poly)))


def convex(poly):
    sg = 0
    for i in range(len(poly)):
        a, b, c = poly[i], poly[(i + 1) % len(poly)], poly[(i + 2) % len(poly)]
        cr = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])
        if abs(cr) < 1e-9:
            continue
        if sg and (cr > 0) != (sg > 0):
            return False
        sg = cr
    return True


def ear_clip(poly):
    """Simple polygon (consistent winding) -> triangles, same winding."""
    pts = list(poly)
    wind = 1 if area2(pts) > 0 else -1
    tris = []
    guard = 0
    while len(pts) > 3 and guard < 10000:
        guard += 1
        for i in range(len(pts)):
            a, b, c = pts[i - 1], pts[i], pts[(i + 1) % len(pts)]
            cr = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])
            if cr * wind <= 1e-12:
                continue
            inside = False
            for p in pts:
                if p in (a, b, c):
                    continue
                d1 = (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])
                d2 = (c[0] - b[0]) * (p[1] - b[1]) - (c[1] - b[1]) * (p[0] - b[0])
                d3 = (a[0] - c[0]) * (p[1] - c[1]) - (a[1] - c[1]) * (p[0] - c[0])
                if d1 * wind >= 0 and d2 * wind >= 0 and d3 * wind >= 0:
                    inside = True
                    break
            if inside:
                continue
            tris.append([a, b, c])
            del pts[i]
            break
        else:
            break
    tris.append(pts)
    return tris


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    ref, atlas_png, out_h = sys.argv[1:]
    bl = k64blend.Blend(os.path.join(ref, 'assets', 'world', 'test.blend'))
    obs = [o for o in k64blend.objects(bl) if 'verts' in o and o['name'].startswith('@megatexture')]
    mdir = os.path.join(ref, 'assets', 'materials', 'megatextures')
    imgs, sizes = {}, {}
    for o in obs:
        for m in o['materials']:
            if m and m not in imgs:
                im = Image.open(os.path.join(mdir, m + '.png')).convert('RGB')
                if im.width % GRID or im.height % GRID or im.width & (im.width - 1) or im.height & (im.height - 1):
                    sys.exit(f'{m}: {im.size} not power-of-two multiples of {GRID}')
                imgs[m] = im
                sizes[m] = im.size
    side, pos = pack(sizes)
    atlas = Image.new('RGB', (side, side))
    for m, (x, y) in pos.items():
        atlas.paste(imgs[m], (x, y))
    atlas.save(atlas_png)

    surfs, worst, mirrored = [], 0.0, 0
    for o in obs:
        args = o['name'].split()
        group = 0
        if 'sort_group' in args:
            group = int(args[args.index('sort_group') + 1])
        polys = {}
        for p in o['polys']:
            m = o['materials'][p['mat']]
            polys.setdefault(m, []).append(p)
        for m, plist in polys.items():
            ax, ay = pos[m]
            w, h = sizes[m]
            pts, uvs, upolys = [], [], []
            for p in plist:
                up = []
                for lp in p['loops']:
                    u, v = lp['uv']
                    # a hair outside is kept (the rectangle below is clamped to the image, the
                    # drawer does not clip polygons at the rectangle's sides): no wrap
                    if u < -0.01 or u > 1.01 or v < -0.01 or v > 1.01:
                        sys.exit(f'{o["name"]}: uv {u, v} outside the image (wrap not supported)')
                    st = (ax + u * w, ay + (1.0 - v) * h)
                    pts.append(to_world(o['verts'][lp['v']]))
                    uvs.append(st)
                    up.append(st)
                # drop repeated points
                clean = [q for i, q in enumerate(up) if abs(q[0] - up[i - 1][0]) + abs(q[1] - up[i - 1][1]) > 1e-6]
                if len(clean) >= 3 and abs(area2(clean)) > 1e-6:
                    upolys.append(clean)
            org, ds, dt, err = affine(pts, uvs)
            worst = max(worst, err)
            if err > 0.5:
                sys.exit(f'{o["name"]}: texture mapping not affine (error {err:.2f} cm)')
            # front normal: Blender's vertex normals (what the original culls with; the polygon
            # winding does not always agree), averaged over the surface, else the first polygon's
            if o.get('vnorms'):
                vn = np.mean([o['vnorms'][lp['v']] for p in plist for lp in p['loops']], axis=0)
                nrm = np.array([vn[0], vn[2], -vn[1]])
            else:
                p0 = plist[0]['loops']
                a, b, c = (np.array(to_world(o['verts'][p0[k]['v']])) for k in (0, 1, 2))
                nrm = np.cross(b - a, c - a)
            # flat surface: keep the normal perpendicular to the texture plane, on the same side
            pn = np.cross(ds, dt)
            pn = pn / (np.linalg.norm(pn) or 1.0)
            if abs(float(np.dot(pn, nrm))) < 0.5 * (np.linalg.norm(nrm) or 1.0):
                mirrored += 1
            nrm = pn if np.dot(pn, nrm) >= 0 else -pn
            out = []
            for up in upolys:
                out += [up] if convex(up) else ear_clip(up)
            allp = [q for up in out for q in up]
            s0, s1 = max(min(q[0] for q in allp), ax), min(max(q[0] for q in allp), ax + w)
            t0, t1 = max(min(q[1] for q in allp), ay), min(max(q[1] for q in allp), ay + h)
            wp = np.array(pts)
            surfs.append(dict(name=o['name'].split()[1] + '/' + m, group=group, o=org, ds=ds, dt=dt, n=nrm,
                              rect=(s0, t0, s1, t1), lo=wp.min(0), hi=wp.max(0), polys=out))
    # draw order: by sort group (stable: file order within a group)
    surfs.sort(key=lambda s: s['group'])
    def f(x):
        s = '%.6g' % float(x)
        return s + ('f' if '.' in s or 'e' in s else '.f')
    v3 = lambda v: '{ %s, %s, %s }' % (f(v[0]), f(v[1]), f(v[2]))
    L = ['// Generated by bake_chapel.py from lambertjamesd/n64brew2023 assets/world/test.blend (MIT).',
         f'#define CHAPEL_ATLAS {side}', f'#define CHAPEL_SURFS {len(surfs)}', '']
    L.append('static const k64_megatex_surf_t chapel_mt[CHAPEL_SURFS] = {')
    for s in surfs:
        L.append('  { %s, %s, %s, %s, %s, %s, %s, %s },  // %s' % (v3(s['o']), v3(s['ds']), v3(s['dt']), v3(s['n']),
                                                         *(f(x) for x in s['rect']), s['name']))
    L.append('};')
    L.append('static const chapel_surf_t chapel_surf[CHAPEL_SURFS] = {')
    first = 0
    for s in surfs:
        L.append('  { %d, %d, %d, %s, %s },' % (s['group'], first, len(s['polys']), v3(s['lo']), v3(s['hi'])))
        first += len(s['polys'])
    L.append('};')
    L.append(f'#define CHAPEL_POLYS {first}')
    L.append('static const chapel_poly_t chapel_poly[CHAPEL_POLYS] = {')
    vfirst = 0
    verts = []
    for s in surfs:
        for p in s['polys']:
            L.append('  { %d, %d, %s, %s, %s, %s },' % (vfirst, len(p), f(min(q[0] for q in p)), f(min(q[1] for q in p)),
                                                     f(max(q[0] for q in p)), f(max(q[1] for q in p))))
            vfirst += len(p)
            verts += p
    L.append('};')
    L.append(f'#define CHAPEL_VERTS {vfirst}')
    L.append('static const float chapel_uv[CHAPEL_VERTS][2] = {')
    for q in verts:
        L.append('  { %s, %s },' % (f(q[0]), f(q[1])))
    L.append('};')
    open(out_h, 'w', newline='\n').write('\n'.join(L) + '\n')
    nmax = max(len(p) for s in surfs for p in s['polys'])
    print(f'chapel: {len(imgs)} images -> atlas {side}^2, {len(surfs)} surfaces, {first} polygons '
          f'(max {nmax} sides), {vfirst} vertices, affine error {worst:.3f} cm, {mirrored} normals off-plane')


if __name__ == '__main__':
    main()
