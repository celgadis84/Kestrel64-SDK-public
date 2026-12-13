#!/usr/bin/env python3
"""kestrel64-sdk — big-sprite sheet baker (k64bake.py sheet, include/k64/bsprite.h, docs/K2D.md).

  k64bake.py sheet manifest.json out.k64bs [--ids out.h]

Manifest (JSON, paths relative to the manifest):
  { "frames": ["a.png", "b.png", ...]            ordered list (index = frame id), or
    "frames": { "name": "file.png", ... },       ordered by file order (names -> ids in --ids)
    "colors": 255,                               palette size incl. nothing: index 0 is transparent
    "trim": true,                                crop every frame to its opaque bounding box
    "pitch": "auto" | "tight" | "pow2",          row pitch of the texels (auto: pow2 when <= 12 % bigger)
    "swaps": [ {"name": "red", "hue": 120, "sat": 1.0, "val": 1.0, "only_hue": [200, 260]}, ... ] }

Every frame is CI8: one 256-colour TLUT shared by the whole sheet (index 0 = transparent, colours
1..255 found by weighted k-means in a perceptual space, seeded by median cut), plus one extra TLUT
per swap (the NeoGeo-style palette swap: same texels, other colours: hue / saturation / value
shifts, optionally only for colours in a hue range). No dithering.

.k64bs layout (big-endian):
  0  'K6BS'   4 u16 version (1)   6 u16 frames   8 u16 palettes   10 u16 colours (256)
  12 u32 frame table offset   16 u32 palette offset   20 u32 blob size   24 u32 0 (relocated flag, set by the loader)
  28 u16 base frames, 30 u8 x4 mirror block of flip 0, H, V, HV (0 = none; block k = frames [k * base, (k + 1) * base)), 40 frame table: 24 bytes each
       u32 texels (offset from the blob start, 16-aligned; the loader turns it into the physical address)
       u16 w, h (trimmed size)   u16 pitch (bytes per row, multiple of 8)   u16 lg (log2 pitch, 0: not a power of two)
       s16 ox, oy (trimmed top-left inside the canvas)   u16 cw, ch (canvas size)   u32 0
  palettes: 512 bytes each (256 x RGBA5551, entry 0 alpha 0), 16-aligned
  texels: w x h bytes per frame at its pitch, 16-aligned.
"""
import json, os, struct, sys
import numpy as np


def rgb5(c):
    r, g, b = int(c[0]) >> 3, int(c[1]) >> 3, int(c[2]) >> 3
    return (r << 11) | (g << 6) | (b << 1) | 1


def to_lab(rgb):
    """sRGB (0..255, N x 3) -> CIE Lab (D65), vectorised."""
    c = rgb.astype(np.float64) / 255.0
    c = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    m = np.array([[0.4124564, 0.3575761, 0.1804375], [0.2126729, 0.7151522, 0.0721750], [0.0193339, 0.1191920, 0.9503041]])
    xyz = c @ m.T / np.array([0.95047, 1.0, 1.08883])
    f = np.where(xyz > 0.008856, np.cbrt(xyz), 7.787 * xyz + 16 / 116)
    return np.stack([116 * f[:, 1] - 16, 500 * (f[:, 0] - f[:, 1]), 200 * (f[:, 1] - f[:, 2])], 1)


def kmeans_palette(cols, counts, k, iters=12):
    """cols: U x 3 uint8 unique colours, counts: U weights -> k x 3 uint8 palette (weighted Lloyd in Lab)."""
    from PIL import Image
    u = len(cols)
    if u <= k:
        return cols.copy()
    # median-cut seed over the unique colours (weights = pixel counts, by repeating capped)
    rep = np.repeat(np.arange(u), np.minimum(counts, 8))
    n = len(rep)
    side = int(np.ceil(np.sqrt(n)))
    img = np.zeros((side * side, 3), np.uint8)
    img[:n] = cols[rep]
    img[n:] = cols[rep[-1]]
    q = Image.fromarray(img.reshape(side, side, 3)).quantize(colors=k, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = np.array(q.getpalette()[:3 * k], np.uint8).reshape(-1, 3)
    if len(pal) < k:
        pal = np.vstack([pal, np.repeat(pal[-1:], k - len(pal), 0)])
    lab = to_lab(cols)
    w = counts.astype(np.float64)
    cent = to_lab(pal)
    for _ in range(iters):
        idx = nearest(lab, cent)
        for j in range(k):
            m = idx == j
            if m.any():
                cent[j] = (lab[m] * w[m, None]).sum(0) / w[m].sum()
            else:                         # dead centre: respawn on the worst-served colour
                d = ((lab - cent[nearest(lab, cent)]) ** 2).sum(1) * w
                cent[j] = lab[int(np.argmax(d))]
    idx = nearest(lab, cent)
    out = np.zeros((k, 3), np.uint8)
    for j in range(k):                    # snap each centre to the weighted mean RGB of its members
        m = idx == j
        out[j] = np.rint((cols[m] * w[m, None]).sum(0) / w[m].sum()) if m.any() else pal[j]
    return out


def nearest(lab, cent):
    out = np.empty(len(lab), np.int32)
    for i in range(0, len(lab), 8192):
        d = ((lab[i:i + 8192, None, :] - cent[None, :, :]) ** 2).sum(2)
        out[i:i + 8192] = d.argmin(1)
    return out


def hsv_shift(pal, sw):
    import colorsys
    out = pal.copy()
    lo, hi = sw.get('only_hue', (0, 360))
    for i, (r, g, b) in enumerate(pal):
        h, s, v = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
        hd = h * 360
        inside = (lo <= hd <= hi) if lo <= hi else (hd >= lo or hd <= hi)
        if s < sw.get('min_sat', 0.12) or not inside:
            continue
        h = ((hd + sw.get('hue', 0)) % 360) / 360
        s = min(1.0, s * sw.get('sat', 1.0))
        v = min(1.0, v * sw.get('val', 1.0))
        out[i] = [int(round(c * 255)) for c in colorsys.hsv_to_rgb(h, s, v)]
    return out


def sheet_blob(manifest_path, ids_path=None):
    from PIL import Image
    base = os.path.dirname(os.path.abspath(manifest_path))
    man = json.load(open(manifest_path))
    fr = man['frames']
    names = list(fr.keys()) if isinstance(fr, dict) else [os.path.splitext(os.path.basename(f))[0] for f in fr]
    files = list(fr.values()) if isinstance(fr, dict) else list(fr)
    ncol = int(man.get('colors', 255))
    if ncol > 255:
        sys.exit('k64sheet: at most 255 colours (index 0 is transparent)')
    trim = man.get('trim', True)
    imgs = []
    for f in files:
        im = Image.open(os.path.join(base, f)).convert('RGBA')
        a = np.array(im)
        imgs.append(a)
    # unique colours over all opaque pixels
    allpx = np.concatenate([a[a[..., 3] >= 128][:, :3] for a in imgs]) if imgs else np.zeros((0, 3), np.uint8)
    key = allpx[:, 0].astype(np.uint32) << 16 | allpx[:, 1].astype(np.uint32) << 8 | allpx[:, 2]
    uk, counts = np.unique(key, return_counts=True)
    cols = np.stack([(uk >> 16) & 255, (uk >> 8) & 255, uk & 255], 1).astype(np.uint8)
    pal = kmeans_palette(cols, counts, ncol) if len(cols) else np.zeros((1, 3), np.uint8)
    palq = np.zeros((256, 3), np.uint8)
    palq[1:1 + len(pal)] = pal
    cent = to_lab(pal)
    cache = {}
    frames, texdata, idxs = [], [], []
    for a, name in zip(imgs, names):
        h, w = a.shape[:2]
        op = a[..., 3] >= 128
        if trim and op.any():
            ys, xs = np.where(op)
            x0, x1, y0, y1 = xs.min(), xs.max() + 1, ys.min(), ys.max() + 1
        elif op.any():
            x0, x1, y0, y1 = 0, w, 0, h
        else:
            x0, x1, y0, y1 = 0, 1, 0, 1
        sub = a[y0:y1, x0:x1]
        sop = sub[..., 3] >= 128
        rgb = sub[..., :3].reshape(-1, 3)
        k = rgb[:, 0].astype(np.uint32) << 16 | rgb[:, 1].astype(np.uint32) << 8 | rgb[:, 2]
        need = [v for v in np.unique(k) if v not in cache]
        if need:
            nv = np.array(need, np.uint32)
            nl = to_lab(np.stack([(nv >> 16) & 255, (nv >> 8) & 255, nv & 255], 1).astype(np.uint8))
            ni = nearest(nl, cent)
            for v, i in zip(need, ni):
                cache[v] = int(i) + 1
        lut = np.vectorize(cache.get)(k).reshape(sub.shape[:2]) if len(k) else np.zeros(sub.shape[:2], int)
        idx = np.where(sop, lut, 0).astype(np.uint8)
        fh, fw = idx.shape
        pitch = (fw + 7) & ~7
        pw = 16
        while pw < fw:
            pw <<= 1
        mode = man.get('pitch', 'auto')
        if mode == 'pow2' or (mode == 'auto' and pw <= max(pitch * 1.12, pitch + 8)):
            pitch = pw
        if pitch > 1024:
            sys.exit('k64sheet: %s: width %d too large (max 1024)' % (name, fw))
        if pitch < 8 or pitch % 8:
            sys.exit('k64sheet: %s: pitch %d invalid (must be 8..1024, multiple of 8; empty frame?)' % (name, pitch))
        lg = pitch.bit_length() - 1 if pitch & (pitch - 1) == 0 else 0
        buf = np.zeros((fh, pitch), np.uint8)
        buf[:, :fw] = idx
        data = buf.tobytes()
        data += bytes((-len(data)) & 15)
        frames.append((fw, fh, pitch, lg, int(x0), int(y0), w, h))
        texdata.append(data)
        idxs.append(idx)
    # mirrored copies, baked (RSP COPY mode cannot draw flipped): blocks of the base frames, H = 1,
    # V = 2, HV = 3 (manifest "mirror": "h" | "v" | "hv" (all three)); blk[flip] = block number
    mir = man.get('mirror', '')
    blk = [0, 0, 0, 0]
    want = [1] if mir == 'h' else [2] if mir == 'v' else [1, 2, 3] if mir == 'hv' else []
    nbase = len(frames)
    for bi, fl in enumerate(want):
        blk[fl] = bi + 1
        for i in range(nbase):
            fw, fh, pitch, lg, x0, y0, w, h = frames[i]
            m = idxs[i]
            if fl & 1:
                m = m[:, ::-1]
            if fl & 2:
                m = m[::-1, :]
            buf = np.zeros((fh, pitch), np.uint8)
            buf[:, :fw] = m
            data = buf.tobytes()
            data += bytes((-len(data)) & 15)
            nx = (w - x0 - fw) if fl & 1 else x0       # trimmed box mirrored inside the canvas
            ny = (h - y0 - fh) if fl & 2 else y0
            frames.append((fw, fh, pitch, lg, nx, ny, w, h))
            texdata.append(data)
    pals = [palq]
    pal_names = ['base']
    for sw in man.get('swaps', []):
        p2 = palq.copy()
        p2[1:1 + len(pal)] = hsv_shift(pal, sw)
        pals.append(p2)
        pal_names.append(sw.get('name', 'swap%d' % len(pals)))
    npal = len(pals)
    ftab = 40
    poff = (ftab + 24 * len(frames) + 15) & ~15
    toff = poff + 512 * npal
    offs, o = [], toff
    for d in texdata:
        offs.append(o)
        o += len(d)
    blob = bytearray(struct.pack('>4sHHHHIII', b'K6BS', 1, len(frames), npal, 256, ftab, poff, o) + b'\0' * 4 + struct.pack('>HBBBB', nbase, *blk) + b'\0' * 6)
    for (fw, fh, pitch, lg, ox, oy, cw, ch), off in zip(frames, offs):
        blob += struct.pack('>IHHHHhhHHI', off, fw, fh, pitch, lg, ox, oy, cw, ch, 0)
    blob += b'\0' * (poff - len(blob))
    for p in pals:
        ent = [0] + [rgb5(c) for c in p[1:]]
        blob += struct.pack('>256H', *ent)
    for d in texdata:
        blob += d
    assert len(blob) == o
    if ids_path:
        with open(ids_path, 'w', newline='\n') as f:
            f.write('// generated by k64sheet.py — frame ids\n#pragma once\n')
            for i, n in enumerate(names):
                f.write('#define SHEET_%s %d\n' % (''.join(ch if ch.isalnum() else '_' for ch in n).upper(), i))
            for i, n in enumerate(pal_names):
                f.write('#define SHEET_PAL_%s %d\n' % (n.upper(), i))
    return bytes(blob), names, frames, len(cols), pal_names


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    ids = None
    if '--ids' in argv:
        i = argv.index('--ids')
        ids = argv[i + 1]
        argv = argv[:i] + argv[i + 2:]
    blob, names, frames, ncols, _ = sheet_blob(argv[0], ids)
    os.makedirs(os.path.dirname(os.path.abspath(argv[1])), exist_ok=True)
    open(argv[1], 'wb').write(blob)
    print('k64sheet: %d frames, %d source colours -> 256, %d bytes' % (len(frames), ncols, len(blob)))


if __name__ == '__main__':
    main(sys.argv[1:])
