#!/usr/bin/env python3
# Demo 80 — generates every asset of the racer (all original, procedural; no input files):
#   track0..3.png  1024 x 1024 indexed: the four courses seen from above (tools/k64plane.py bakes them)
#                  0 asphalt circuit, 1 hill circuit (heights in track.h), 2 sky lanes over clouds, 3 sea
#   veh<cat>_<racer>.png   128 x 32: five views of the racer's vehicle (back .. front, 24 x 24) + shadow
#                  (cat 0 cars, 1 aircraft, 2 boats), port0..3.png: rider portraits (make_vehicles.py)
#   objs.png       128 x 32: tree, bush, cone, tyre stack, flag   (courses 0 and 1)
#   objs2.png      sky scenery, objs3.png sea scenery (same slots; objs3 also has a wave crest)
#   glyphs.png     128 x 32: sixteen 16 x 16 big letters for the zoom texts
#   mount.png / hills.png   far mountains / near hills (wrap horizontally)
#   clouds.png     512 x 64 CI8 cloud layer, coast.png 512 x 40 islands (raster layers)
#   road.png       1024 x 176 CI8: the pseudo-3D road strip (row r: road half width 2.2 r)
#   track.h        waypoints, objects, surface maps, heights, palette ranges
#
#   make_assets.py OUTDIR
import math
import os
import random
import sys

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage

import make_vehicles
import make_items

N = 1024            # map size, texels
ROAD = 40           # half width of the lane
KERB = 6
RUNOFF = 22
PAL_WATER = 240     # 8 entries cycled (water)
PAL_BOOST = 248     # 8 entries cycled (boost pads)
ROAD_ROWS = 176     # pseudo-3D strip rows
ROAD_K = 2.2        # strip: road half width in pixels per row

# surface kinds (track.h, the game reads them)
S_ROAD, S_KERB, S_DIRT, S_GRASS, S_WATER, S_BOOST = range(6)

CTRL = [
    # 0: asphalt circuit
    [(160, 780), (150, 420), (210, 200), (400, 140), (540, 240), (500, 400), (600, 500), (760, 420),
     (800, 220), (935, 300), (900, 690), (720, 870), (420, 890), (210, 880)],
    # 1: hills, a twisty loop
    [(180, 820), (150, 560), (250, 400), (170, 230), (360, 150), (540, 230), (470, 400), (620, 500),
     (800, 400), (880, 220), (960, 420), (900, 650), (780, 730), (860, 900), (620, 940), (470, 800),
     (330, 920)],
    # 2: sky lanes
    [(200, 780), (170, 480), (330, 230), (560, 320), (720, 190), (900, 330), (840, 580), (640, 650),
     (780, 820), (600, 930), (380, 840)],
    # 3: sea
    [(170, 720), (190, 360), (420, 170), (640, 280), (860, 180), (940, 430), (770, 560), (880, 800),
     (620, 920), (400, 770), (260, 890)],
]
LAKE = (700, 655, 95, 62)
NAMES = ['CIRCUIT', 'HILLS', 'SKY', 'SEA', 'ARENA']


def catmull(pts, step):
    """Closed Catmull-Rom spline through pts, resampled every `step` texels."""
    dense = []
    n = len(pts)
    for i in range(n):
        p0, p1, p2, p3 = (np.array(pts[(i + k) % n], dtype=float) for k in (-1, 0, 1, 2))
        for j in range(64):
            t = j / 64
            t2, t3 = t * t, t * t * t
            dense.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 +
                                (-p0 + 3 * p1 - 3 * p2 + p3) * t3))
    dense = np.array(dense)
    seg = np.linalg.norm(np.roll(dense, -1, axis=0) - dense, axis=1)
    cum = np.concatenate([[0], np.cumsum(seg)])
    total = cum[-1]
    m = int(total // step)
    out = []
    for k in range(m):
        s = k * total / m
        i = np.searchsorted(cum, s, side='right') - 1
        a, b = dense[i], dense[(i + 1) % len(dense)]
        f = (s - cum[i]) / max(seg[i], 1e-9)
        out.append(a + (b - a) * f)
    return np.array(out), total


def noise_tile(seed, levels):
    """32 x 32 periodic soft noise, quantised to 0 .. levels - 1."""
    rng = np.random.default_rng(seed)
    a = rng.random((32, 32))
    a = ndimage.uniform_filter(a, 3, mode='wrap')
    a = (a - a.min()) / (a.max() - a.min() + 1e-9)
    return np.minimum((a * levels).astype(int), levels - 1)


def ramp(c0, c1, n):
    return [tuple(int(c0[k] + (c1[k] - c0[k]) * i / max(n - 1, 1)) for k in range(3)) for i in range(n)]


def check_course(idx, wp, total):
    """Prints the tightest corner radius and the closest approach of far-apart parts of the lane."""
    n = len(wp)
    step = total / n
    rmin = 1e9
    for i in range(n):
        a, b, c = wp[i - 1], wp[i], wp[(i + 1) % n]
        v1, v2 = b - a, c - b
        cr = abs(v1[0] * v2[1] - v1[1] * v2[0])
        ang = math.atan2(cr, float(np.dot(v1, v2)))
        if ang > 1e-4:
            rmin = min(rmin, step / ang)
    dmin = 1e9
    for i in range(n):
        for j in range(i + 1, n):
            arc = min(j - i, n - (j - i)) * step
            if arc > 250:
                dmin = min(dmin, float(np.linalg.norm(wp[i] - wp[j])))
    print(f'  course {idx}: length {total:.0f}, min radius {rmin:.0f} (road {ROAD + KERB}), '
          f'min gap {dmin:.0f} (needs > {2 * (ROAD + KERB)})')


def sky_pattern():
    """128 x 128 periodic cloud pattern: values 0 (clear) .. 1 (thick); the cell (0, 0) is clear."""
    rng = np.random.default_rng(23)
    a = ndimage.gaussian_filter(rng.random((128, 128)), 7, mode='wrap')
    b = ndimage.gaussian_filter(rng.random((128, 128)), 3, mode='wrap')
    a = (a - a.min()) / (a.max() - a.min())
    b = (b - b.min()) / (b.max() - b.min())
    v = np.clip((a * 0.8 + b * 0.2 - 0.52) * 4.0, 0, 1)
    v[0:32, 0:32] = 0
    return v


# course colours: the same palette slots in every course
G_A, G_B, ASP, K_R, K_W, DIRT, LINE_W, LINE_B, SAND = 0, 8, 16, 24, 28, 32, 40, 41, 44
THEME = [
    dict(ga=((70, 150, 52), (104, 190, 74)), gb=((56, 128, 44), (86, 164, 60)), asp=((84, 84, 96), (124, 124, 136)),
         kr=((196, 30, 30), (236, 64, 52)), kw=((216, 216, 216), (250, 250, 250)),
         dirt=((150, 112, 66), (196, 156, 100)), sand=((214, 196, 140), (238, 222, 170)),
         water=[(40, 80, 180), (48, 96, 196), (60, 116, 210), (84, 144, 226), (120, 176, 238), (84, 144, 226),
                (60, 116, 210), (48, 96, 196)]),
    dict(ga=((150, 130, 58), (196, 176, 88)), gb=((132, 112, 48), (172, 150, 74)), asp=((104, 70, 68), (168, 126, 112)),
         kr=((196, 30, 30), (236, 64, 52)), kw=((216, 216, 216), (250, 250, 250)),
         dirt=((178, 110, 66), (226, 160, 98)), sand=((214, 196, 140), (238, 222, 170)),
         water=[(40, 80, 180), (48, 96, 196), (60, 116, 210), (84, 144, 226), (120, 176, 238), (84, 144, 226),
                (60, 116, 210), (48, 96, 196)]),
    dict(ga=((64, 124, 228), (128, 190, 250)), gb=((206, 214, 242), (255, 255, 255)), asp=((60, 190, 226), (196, 250, 255)),
         kr=((255, 130, 30), (255, 190, 60)), kw=((255, 244, 220), (255, 255, 255)),
         dirt=((226, 232, 252), (250, 252, 255)), sand=((214, 196, 140), (238, 222, 170)),
         water=[(60, 120, 220), (70, 130, 230), (84, 144, 236), (100, 158, 240), (120, 176, 244), (100, 158, 240),
                (84, 144, 236), (70, 130, 230)]),
    dict(ga=((18, 60, 140), (34, 96, 176)), gb=((56, 140, 58), (100, 184, 80)), asp=((40, 130, 204), (96, 196, 238)),
         kr=((250, 250, 250), (255, 255, 255)), kw=((176, 222, 240), (214, 240, 250)),
         dirt=((70, 190, 196), (150, 236, 216)), sand=((214, 196, 140), (238, 222, 170)),
         water=[(16, 52, 128), (22, 66, 146), (30, 82, 164), (44, 104, 184), (70, 134, 204), (44, 104, 184),
                (30, 82, 164), (22, 66, 146)]),
]


THEME_ARENA = dict(ga=((56, 120, 70), (84, 156, 90)), gb=((48, 104, 60), (70, 138, 78)),
                   asp=((96, 100, 124), (156, 162, 190)), kr=((230, 60, 40), (255, 110, 60)),
                   kw=((236, 236, 244), (255, 255, 255)), dirt=((150, 112, 66), (196, 156, 100)),
                   sand=((214, 196, 140), (238, 222, 170)), water=THEME[0]['water'])


def build_pal(th):
    pal = [(0, 0, 0)] * 256
    pal[G_A:G_A + 8] = ramp(*th['ga'], 8)
    pal[G_B:G_B + 8] = ramp(*th['gb'], 8)
    pal[ASP:ASP + 8] = ramp(*th['asp'], 8)
    pal[K_R:K_R + 4] = ramp(*th['kr'], 4)
    pal[K_W:K_W + 4] = ramp(*th['kw'], 4)
    pal[DIRT:DIRT + 8] = ramp(*th['dirt'], 8)
    pal[LINE_W] = (248, 248, 248)
    pal[LINE_B] = (24, 24, 32)
    pal[SAND:SAND + 4] = ramp(*th['sand'], 4)
    pal[PAL_WATER:PAL_WATER + 8] = th['water']
    pal[PAL_BOOST:PAL_BOOST + 8] = [(250, 240, 80), (250, 210, 40), (244, 160, 20), (220, 100, 10),
                                    (180, 60, 10), (220, 100, 10), (244, 160, 20), (250, 210, 40)]
    return pal


def make_course(idx, out):
    th = THEME[idx]
    pal = build_pal(th)

    wp_dense, total = catmull(CTRL[idx], 2.0)
    wp, wtotal = catmull(CTRL[idx], 16.0)
    check_course(idx, wp, wtotal)

    centre = np.zeros((N, N), dtype=bool)
    ci = np.clip(np.round(wp_dense).astype(int), 0, N - 1)
    centre[ci[:, 1], ci[:, 0]] = True
    dist, (iy, ix) = ndimage.distance_transform_edt(~centre, return_indices=True)
    lut = -np.ones((N, N), dtype=np.int32)
    lut[ci[:, 1], ci[:, 0]] = np.arange(len(ci))
    near = lut[iy, ix]

    yy, xx = np.mgrid[0:N, 0:N]
    tx = xx & 31
    ty = yy & 31
    img = np.zeros((N, N), dtype=np.uint8)
    surf = np.full((N, N), S_GRASS, dtype=np.uint8)
    lx, ly, rx, ry = LAKE
    e = ((xx - lx) / rx) ** 2 + ((yy - ly) / ry) ** 2
    shore = np.zeros((N, N), dtype=bool)

    # heights (course 1): along the lane, per dense centre point
    hd = np.zeros(len(wp_dense))
    hw = np.zeros(len(wp))
    if idx == 1:
        def hfun(s):
            return 15 * np.sin(2 * math.pi * 3 * s / total + 0.7) + 8 * np.sin(2 * math.pi * 7 * s / total + 2.0)
        hd = hfun(np.arange(len(wp_dense)) * total / len(wp_dense))
        hw = hfun(np.arange(len(wp)) * total / len(wp))

    # ---- base ----
    if idx in (0, 1):
        gn = noise_tile(1, 8)[ty, tx]
        chk = ((xx >> 4) + (yy >> 4)) & 1
        img[:] = np.where(chk == 0, G_A, G_B) + gn
        if idx == 0:
            shore = e < (1 + 14 / ry) ** 2
            sn = noise_tile(2, 4)[ty, tx]
            img[shore] = (SAND + sn)[shore]
            surf[shore] = S_DIRT
            water = e < 1
            wv = PAL_WATER + ((((xx + yy) >> 2) + ((xx >> 3) & 1)) & 7)
            img[water] = wv[water]
            surf[water] = S_WATER
    elif idx == 2:
        cl = sky_pattern()[yy & 127, xx & 127]
        sky = G_A + np.minimum((noise_tile(6, 8)[ty, tx] // 2 + (yy >> 7)) , 7)
        cloud = G_B + np.minimum((cl * 7.99).astype(int), 7)
        img[:] = np.where(cl > 0.08, cloud, sky)
    else:
        gn = noise_tile(7, 4)[ty, tx]
        img[:] = PAL_WATER + ((((xx + yy) >> 2) + gn) & 7)

    # ---- run-off, kerbs, lane ----
    dn = noise_tile(3, 8)[ty, tx]
    run = dist <= ROAD + KERB + RUNOFF
    img[run] = (DIRT + dn)[run]
    surf[run] = S_DIRT
    kerb = dist <= ROAD + KERB
    stripe = (near // 5) & 1
    kn = noise_tile(4, 4)[ty, tx]
    img[kerb] = np.where(stripe == 0, K_R, K_W)[kerb] + kn[kerb]
    surf[kerb] = S_KERB
    road = dist <= ROAD
    an = noise_tile(5, 8)[ty, tx]
    nidx = np.maximum(near, 0)
    if idx == 1:
        hshade = np.clip(((hd[nidx] + 23) / 46 * 7.99).astype(int), 0, 7)   # lighter = higher
        img[road] = (ASP + np.clip(hshade + (an - 4) // 3, 0, 7))[road]
    else:
        img[road] = (ASP + an)[road]
    surf[road] = S_ROAD

    tang = np.roll(wp_dense, -1, axis=0) - np.roll(wp_dense, 1, axis=0)
    tang /= np.linalg.norm(tang, axis=1)[:, None]
    px = xx - wp_dense[nidx, 0]
    py = yy - wp_dense[nidx, 1]
    lat = px * tang[nidx, 1] - py * tang[nidx, 0]
    arc = nidx * (total / len(wp_dense))

    sl = road & (np.abs(((arc + total / 2) % total) - total / 2) < 8)
    sq = (((arc.astype(int) >> 2) + ((lat + 64).astype(int) >> 2)) & 1)
    img[sl] = np.where(sq == 0, LINE_W, LINE_B)[sl]

    pads = []
    for frac, side in ((0.18, -1), (0.47, 1), (0.80, 0)):
        a0 = frac * total
        d = ((arc - a0 + total / 2) % total) - total / 2
        m = road & (np.abs(d) < 22) & (np.abs(lat - side * 16) < 13)
        v = PAL_BOOST + (((d - np.abs(lat - side * 16)).astype(int) >> 2) & 7)
        img[m] = v[m]
        surf[m] = S_BOOST
        pads.append(a0)

    if idx == 2:
        img[0:32, 0:32] = G_A + 3       # the cell drawn outside the map: clear sky
    if idx == 3:
        img[0:32, 0:32] = PAL_WATER + ((((xx + yy) >> 2) + noise_tile(7, 4)[ty, tx]) & 7)[0:32, 0:32]

    im = Image.fromarray(img, 'P')
    im.putpalette([c for rgb in pal for c in rgb])
    im.save(os.path.join(out, f'track{idx}.png'))
    im.convert('RGB').resize((256, 256), Image.NEAREST).save(os.path.join(out, f'track{idx}_preview.png'))
    s8 = surf[4::8, 4::8]

    # ---- objects ----
    rnd = random.Random(80 + idx)
    objs = []
    tries = 0
    want = {0: 150, 1: 130, 2: 70, 3: 60}[idx]
    while len(objs) < want and tries < 20000:
        tries += 1
        x, y = rnd.randrange(24, N - 24), rnd.randrange(24, N - 24)
        if dist[y, x] < ROAD + KERB + RUNOFF + 18 or shore[y, x] or (idx == 0 and e[y, x] < 1.6):
            continue
        gap = 28 if idx < 2 else 60
        if any((x - o[0]) ** 2 + (y - o[1]) ** 2 < gap ** 2 for o in objs):
            continue
        objs.append((x, y, 0 if rnd.random() < 0.65 else 1))
    for i in range(0, len(wp), 3):
        p0, p1, p2 = wp[i - 2], wp[i], wp[(i + 2) % len(wp)]
        t0, t1 = p1 - p0, p2 - p1
        cross = t0[0] * t1[1] - t0[1] * t1[0]
        turn = cross / (np.linalg.norm(t0) * np.linalg.norm(t1) + 1e-9)
        nrm = np.array([t1[1], -t1[0]]) / (np.linalg.norm(t1) + 1e-9)
        if abs(turn) > 0.18:
            side = -1 if turn > 0 else 1
            q = p1 + nrm * side * (ROAD + KERB + RUNOFF + 6)
            objs.append((int(q[0]), int(q[1]), 3))
    for i in range(4, len(wp), 9):
        p, q = wp[i], wp[(i + 1) % len(wp)]
        t = (q - p) / (np.linalg.norm(q - p) + 1e-9)
        nrm = np.array([t[1], -t[0]])
        side = 1 if (i // 9) & 1 else -1
        c = p + nrm * side * (ROAD - 4)
        objs.append((int(c[0]), int(c[1]), 2))
    p, q = wp[0], wp[1]
    t = (q - p) / np.linalg.norm(q - p)
    nrm = np.array([t[1], -t[0]])
    for side in (-1, 1):
        f = p + nrm * side * (ROAD + KERB + 8)
        objs.append((int(f[0]), int(f[1]), 4))
    return wp, total, s8, objs, pads, hw


# ---------------------------------------------------------------------- sprites

def outline(im):
    """1-pixel dark outline around the opaque pixels (the 16-bit look)."""
    a = np.asarray(im).copy()
    op = a[..., 3] > 0
    grow = ndimage.binary_dilation(op, structure=np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]]))
    edge = grow & ~op
    a[edge] = (20, 20, 28, 255)
    return Image.fromarray(a, 'RGBA')



def ell(d, cx, cy, r, c):
    d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=c + (255,))


def make_objs(out):
    at = Image.new('RGBA', (128, 32), (0, 0, 0, 0))
    d = ImageDraw.Draw(at)
    d.rectangle((10, 22, 13, 31), fill=(110, 70, 36, 255))
    d.rectangle((12, 22, 13, 31), fill=(80, 50, 26, 255))
    for (cx, cy, r, c) in ((12, 14, 10, (34, 110, 40)), (9, 11, 6, (52, 140, 52)), (15, 8, 5, (78, 170, 66))):
        ell(d, cx, cy, r, c)
    for (cx, cy, r, c) in ((32, 10, 7, (34, 110, 40)), (29, 8, 4, (52, 140, 52)), (35, 7, 3, (78, 170, 66))):
        ell(d, cx, cy, r, c)
    d.polygon([(43, 0), (44, 0), (47, 10), (40, 10)], fill=(240, 120, 20, 255))
    d.rectangle((41, 5, 46, 6), fill=(250, 250, 250, 255))
    d.rectangle((40, 10, 47, 11), fill=(110, 70, 36, 255))
    for k in range(3):
        y = 11 - k * 5
        d.ellipse((48, y, 63, y + 5), fill=(40, 40, 44, 255))
        d.ellipse((52, y + 1, 59, y + 3), fill=(56, 56, 60, 255))
    d.rectangle((49, 2, 62, 3), fill=(250, 250, 250, 255))
    d.rectangle((64, 0, 65, 31), fill=(214, 214, 214, 255))
    for y in range(0, 12, 3):
        for x in range(66, 80, 3):
            c = (250, 250, 250) if ((x - 66) // 3 + y // 3) & 1 else (24, 24, 32)
            d.rectangle((x, y, x + 2, y + 2), fill=c + (255,))
    outline(at).save(os.path.join(out, 'objs.png'))


def make_objs_sky(out):
    """Cloud tower, small puff, balloon (soft), pylon with a ring, pennant."""
    at = Image.new('RGBA', (128, 32), (0, 0, 0, 0))
    d = ImageDraw.Draw(at)
    for (cx, cy, r, c) in ((12, 22, 9, (190, 200, 232)), (6, 18, 6, (206, 214, 240)), (18, 17, 7, (206, 214, 240)),
                           (11, 12, 8, (232, 236, 252)), (14, 7, 6, (250, 250, 255)), (8, 8, 4, (255, 255, 255))):
        ell(d, cx, cy, r, c)
    for (cx, cy, r, c) in ((32, 10, 7, (206, 214, 240)), (29, 8, 5, (236, 240, 252)), (35, 7, 4, (255, 255, 255))):
        ell(d, cx, cy, r, c)
    # balloon 8 x 12 at (40, 0)
    d.ellipse((40, 0, 47, 8), fill=(250, 70, 90, 255))
    d.rectangle((42, 1, 43, 3), fill=(255, 170, 180, 255))
    d.polygon([(43, 9), (44, 9), (44, 11), (43, 11)], fill=(110, 70, 36, 255))
    # pylon 16 x 16 at (48, 0): post with a glowing ring
    d.rectangle((55, 6, 56, 15), fill=(214, 214, 224, 255))
    d.ellipse((50, 0, 61, 9), outline=(255, 190, 60, 255), width=2)
    d.rectangle((52, 14, 59, 15), fill=(120, 120, 140, 255))
    # pennant 16 x 32 at (64, 0)
    d.rectangle((64, 0, 65, 31), fill=(214, 214, 224, 255))
    d.polygon([(66, 1), (79, 5), (66, 10)], fill=(255, 150, 40, 255))
    outline(at).save(os.path.join(out, 'objs2.png'))


def make_objs_sea(out):
    """Palm islet, rock, buoy (soft), marker barrel, flag pole; wave crest at (80, 0) 32 x 16."""
    at = Image.new('RGBA', (128, 32), (0, 0, 0, 0))
    d = ImageDraw.Draw(at)
    d.ellipse((1, 24, 22, 31), fill=(226, 208, 150, 255))
    d.polygon([(11, 24), (13, 24), (13, 10), (11, 10)], fill=(120, 84, 44, 255))
    for (x0, y0, x1, y1) in ((2, 5, 12, 13), (11, 4, 22, 12), (5, 1, 18, 9)):
        d.ellipse((x0, y0, x1, y1), fill=(40, 140, 60, 255))
    # rock 16 x 16 at (24, 0)
    d.polygon([(25, 15), (27, 6), (32, 2), (37, 5), (39, 15)], fill=(120, 124, 140, 255))
    d.polygon([(32, 2), (37, 5), (39, 15), (33, 15)], fill=(92, 96, 112, 255))
    # buoy 8 x 12 at (40, 0)
    d.polygon([(41, 11), (42, 3), (45, 3), (46, 11)], fill=(250, 70, 40, 255))
    d.rectangle((42, 6, 45, 7), fill=(250, 250, 250, 255))
    d.ellipse((42, 0, 45, 3), fill=(255, 230, 80, 255))
    # marker barrel 16 x 16 at (48, 0)
    d.rectangle((51, 3, 59, 13), fill=(250, 200, 40, 255))
    d.rectangle((51, 6, 59, 7), fill=(60, 60, 70, 255))
    d.rectangle((51, 10, 59, 11), fill=(60, 60, 70, 255))
    d.ellipse((51, 1, 59, 5), fill=(250, 220, 90, 255))
    # flag pole 16 x 32 at (64, 0)
    d.rectangle((64, 0, 65, 31), fill=(214, 214, 214, 255))
    d.polygon([(66, 1), (78, 5), (66, 10)], fill=(250, 250, 250, 255))
    d.polygon([(66, 4), (73, 6), (66, 8)], fill=(230, 40, 40, 255))
    at = outline(at)
    d = ImageDraw.Draw(at)
    # wave crest: a foamy swell, 32 x 16 at (80, 0)
    for x in range(32):
        top = 8 - int(7 * math.sin(math.pi * x / 31) ** 0.8)
        for y in range(top, 15):
            c = (250, 252, 255) if y < top + 3 else ((150, 204, 236) if y < top + 7 else (84, 150, 210))
            at.putpixel((80 + x, y), c + (255,))
    for x in range(2, 30, 4):
        at.putpixel((80 + x, 15), (30, 70, 140, 255))
    at.save(os.path.join(out, 'objs3.png'))


FONT = {   # 5 x 7, own design
    '1': ['..#..', '.##..', '..#..', '..#..', '..#..', '..#..', '.###.'],
    '2': ['.###.', '#...#', '....#', '...#.', '..#..', '.#...', '#####'],
    '3': ['####.', '....#', '....#', '.###.', '....#', '....#', '####.'],
    'G': ['.###.', '#...#', '#....', '#.###', '#...#', '#...#', '.###.'],
    'O': ['.###.', '#...#', '#...#', '#...#', '#...#', '#...#', '.###.'],
    '!': ['..#..', '..#..', '..#..', '..#..', '..#..', '.....', '..#..'],
    'F': ['#####', '#....', '#....', '####.', '#....', '#....', '#....'],
    'I': ['.###.', '..#..', '..#..', '..#..', '..#..', '..#..', '.###.'],
    'N': ['#...#', '##..#', '#.#.#', '#..##', '#...#', '#...#', '#...#'],
    'A': ['.###.', '#...#', '#...#', '#####', '#...#', '#...#', '#...#'],
    'L': ['#....', '#....', '#....', '#....', '#....', '#....', '#####'],
    'P': ['####.', '#...#', '#...#', '####.', '#....', '#....', '#....'],
    'S': ['.####', '#....', '#....', '.###.', '....#', '....#', '####.'],
    'H': ['#...#', '#...#', '#...#', '#####', '#...#', '#...#', '#...#'],
    'T': ['#####', '..#..', '..#..', '..#..', '..#..', '..#..', '..#..'],
    'R': ['####.', '#...#', '#...#', '####.', '#.#..', '#..#.', '#...#'],
}
GLYPHS = '123GO!FINALPSHTR'


def make_glyphs(out):
    at = Image.new('RGBA', (128, 32), (0, 0, 0, 0))
    px = at.load()
    for k, ch in enumerate(GLYPHS):
        ox, oy = (k % 8) * 16 + 3, (k // 8) * 16 + 1
        rows = FONT[ch]
        for y in range(7):
            for x in range(5):
                if rows[y][x] == '#':
                    for dy in range(2):
                        for dx in range(2):
                            px[ox + x * 2 + dx, oy + y * 2 + dy] = (255, 255, 255, 255) if dy == 0 else (200, 200, 200, 255)
    outline(at).save(os.path.join(out, 'glyphs.png'))


def ridge(w, h, seed, base, amp, harm):
    rng = random.Random(seed)
    ph = [(k, rng.random() * 6.283, amp / k ** 0.9) for k in harm]
    return [base + sum(a * math.sin(2 * math.pi * k * x / w + p) for k, p, a in ph) for x in range(w)]


def make_sky(out):
    w, h = 256, 48
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    px = im.load()
    top = ridge(w, h, 7, 22, 9, (1, 2, 3, 5, 8))
    for x in range(w):
        for y in range(h):
            if y >= top[x]:
                snow = y < top[x] + 4 and top[x] < 18
                c = (236, 240, 250) if snow else ((112, 120, 168) if (x + int(y * 0.7)) % 37 > 9 else (96, 104, 150))
                px[x, y] = c + (255,)
    im.save(os.path.join(out, 'mount.png'))
    w, h = 256, 32
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    px = im.load()
    top = ridge(w, h, 11, 16, 6, (2, 3, 4, 7, 11))
    for x in range(w):
        for y in range(h):
            if y >= top[x]:
                c = (60, 132, 60) if y < top[x] + 2 else ((44, 108, 50) if (x // 4 + y // 4) & 1 else (40, 100, 46))
                px[x, y] = c + (255,)
    im.save(os.path.join(out, 'hills.png'))


def make_clouds(out):
    """512 x 64 cloud layer (wraps horizontally): flat-bottomed cumulus in three tones."""
    w, h = 512, 64
    big = Image.new('RGBA', (w * 2, h * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    rnd = random.Random(5)
    for k in range(9):
        cx = k * 57 + rnd.randrange(0, 30)
        base = rnd.randrange(96, 120)
        wd = rnd.randrange(30, 56)
        for t in range(6):
            r = rnd.randrange(8, 22)
            x = cx + rnd.randrange(-wd, wd)
            for dxw in (0, w):
                xx = (x + dxw) * 2 % (w * 2)
                shade = (226, 232, 250) if t % 3 == 0 else ((248, 250, 255) if t % 3 == 1 else (206, 214, 242))
                d.ellipse((xx - r * 2, base * 2 - r * 3, xx + r * 2, base * 2 + r), fill=shade + (255,))
        d.rectangle((0, base * 2 + 2, w * 2, base * 2 + 40), fill=(0, 0, 0, 0))
    im = big.resize((w, h), Image.BILINEAR)
    a = np.asarray(im).copy()
    a[..., 3] = np.where(a[..., 3] > 128, 255, 0)
    Image.fromarray(a, 'RGBA').save(os.path.join(out, 'clouds.png'))


def make_coast(out):
    """512 x 40 distant islands with palms (wraps): the sea horizon."""
    w, h = 512, 40
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rnd = random.Random(9)
    for k in range(7):
        cx = k * 73 + rnd.randrange(0, 30)
        wd = rnd.randrange(24, 52)
        ht = rnd.randrange(8, 20)
        for dxw in (-w, 0, w):
            x = cx + dxw
            d.ellipse((x - wd, h - ht, x + wd, h + ht), fill=(54, 120, 96, 255))
            d.ellipse((x - wd // 2, h - ht - 3, x + wd // 2, h + ht // 2), fill=(70, 150, 108, 255))
            for p in range(2):
                px_ = x + (p * 2 - 1) * wd // 3
                d.line((px_, h - ht, px_ + 1, h - ht - 9), fill=(80, 60, 36, 255), width=1)
                d.ellipse((px_ - 5, h - ht - 13, px_ + 5, h - ht - 7), fill=(40, 120, 64, 255))
    d.rectangle((0, h - 3, w, h), fill=(40, 96, 150, 255))
    a = np.asarray(im).copy()
    Image.fromarray(a, 'RGBA').save(os.path.join(out, 'coast.png'))


def make_roadstrip(out):
    """Pseudo-3D road strip: row r (0 = horizon), the road centred at x = 512 with half width
    ROAD_K * r; kerb, run-off and grass in the same proportions as the plane (ROAD : KERB : RUNOFF).
    Index 0 grass, 1 road, 2 kerb, 3 centre dash, 4 run-off; the game gives each index its colours
    (and a second palette for the stripes of alternate segments)."""
    w = 1024
    a = np.zeros((ROAD_ROWS, w), dtype=np.uint8)
    xs = np.arange(w) - 512
    for r in range(ROAD_ROWS):
        u = ROAD_K * r / ROAD                 # pixels per texel at this row
        ax = np.abs(xs)
        row = np.zeros(w, dtype=np.uint8)
        row[ax <= (ROAD + KERB + RUNOFF) * u] = 4
        row[ax <= (ROAD + KERB) * u] = 2
        row[ax <= ROAD * u] = 1
        row[ax <= 1.6 * u] = 3 if (r >> 3) & 1 else 1
        a[r] = row
    flat = {0: (62, 140, 52), 1: (96, 96, 108), 2: (216, 40, 40), 3: (240, 240, 240), 4: (178, 136, 86)}
    rgb = np.zeros((ROAD_ROWS, w, 3), dtype=np.uint8)
    for k, c in flat.items():
        rgb[a == k] = c
    Image.fromarray(rgb, 'RGB').save(os.path.join(out, 'road.png'))


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    courses = []
    for i in range(4):
        courses.append(make_course(i, out))
    courses.append(make_items.make_arena(out, (G_A, G_B, ASP, K_R, K_W, DIRT, LINE_W, LINE_B, SAND, PAL_BOOST, build_pal,
                                               noise_tile, THEME_ARENA)))
    print(f'  items sheet: {make_items.make_items(out)} colours')
    make_vehicles.make_all(out)
    make_objs(out)
    make_objs_sky(out)
    make_objs_sea(out)
    for nm in ('objs.png', 'objs2.png', 'objs3.png'):   # the vehicles' shadow lives in the scenery sheets: 24 x 8 at (96, 24)
        p = os.path.join(out, nm)
        im = Image.open(p).convert('RGBA')
        sh = Image.new('RGBA', (24, 8), (0, 0, 0, 0))
        ImageDraw.Draw(sh).ellipse((1, 0, 22, 7), fill=(20, 20, 28, 255))
        im.paste(sh, (96, 24), sh)
        im.save(p)
    make_glyphs(out)
    make_sky(out)
    make_clouds(out)
    make_coast(out)
    make_roadstrip(out)
    with open(os.path.join(out, 'track.h'), 'w', newline='\n') as f:
        f.write('// Generated by demos/80_kart/make_assets.py: do not edit.\n#pragma once\n')
        f.write(f'#define TRACK_ROAD {ROAD}\n#define ROAD_ROWS {ROAD_ROWS}\n#define ROAD_K {ROAD_K}f\n')
        f.write(f'#define PAL_WATER {PAL_WATER}\n#define PAL_BOOST {PAL_BOOST}\n')
        f.write('enum { S_ROAD, S_KERB, S_DIRT, S_GRASS, S_WATER, S_BOOST };\n')
        f.write('enum { O_TREE, O_BUSH, O_CONE, O_TYRES, O_FLAG, O_WAVE };\n')
        f.write(f'#define GLYPHS "{GLYPHS}"\n')
        make_vehicles.header(f)
        for i, (wp, total, s8, objs, pads, hw) in enumerate(courses):
            f.write(f'#define T{i}_LEN {total:.1f}f\n')
            f.write(f'#define T{i}_NWP {len(wp)}\nstatic const s16 t{i}_wp[T{i}_NWP][2] = {{\n')
            for k in range(0, len(wp), 8):
                f.write('  ' + ' '.join(f'{{{int(round(p[0]))},{int(round(p[1]))}}},' for p in wp[k:k + 8]) + '\n')
            f.write('};\n')
            f.write(f'static const s8 t{i}_h[T{i}_NWP] = {{\n')
            for k in range(0, len(wp), 16):
                f.write('  ' + ','.join(str(int(round(v))) for v in hw[k:k + 16]) + ',\n')
            f.write('};\n')
            f.write(f'#define T{i}_NOBJ {len(objs)}\nstatic const s16 t{i}_obj[T{i}_NOBJ][3] = {{\n')
            for k in range(0, len(objs), 8):
                f.write('  ' + ' '.join(f'{{{o[0]},{o[1]},{o[2]}}},' for o in objs[k:k + 8]) + '\n')
            f.write('};\n')
            f.write(f'static const u8 t{i}_surf[128 * 128] = {{\n')
            flat = s8.flatten()
            for k in range(0, len(flat), 64):
                f.write('  ' + ','.join(str(int(v)) for v in flat[k:k + 64]) + ',\n')
            f.write('};\n')
    print('make_assets: ' + ', '.join(f'{NAMES[i]} {c[1]:.0f} texels {len(c[0])} wp {len(c[3])} obj' for i, c in enumerate(courses)))


if __name__ == '__main__':
    main()
