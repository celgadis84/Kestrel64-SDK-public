#!/usr/bin/env python3
"""kestrel64-sdk asset baker.

  k64bake.py tex  in.png out.k64t --format rgba16|rgba32|yuv16|ci4|ci8|ci4ia|ci8ia|i4|i8|ia4|ia8|ia16
  k64bake.py tex  in.png out.k64h --hq sub|detail|ci4regions|lum [--lo 2x4] [--regions 4x4] [--cell 8]
                  [--lum-bits 4|8] [--chroma shade|prim]   high-res modes (tools/k64hq.py, docs/TEXTURE-HQ.md)
  k64bake.py tex  in.png out.k64st --format ci8 --strips 1024   wide raster layer, vertical strips (k64/raster.h)
  k64bake.py sheet manifest.json out.k64bs [--ids out.h]   big-sprite sheet, CI8 frames + swap palettes (tools/k64sheet.py)
  k64bake.py embed out.S --section rodata|rom name=file [name=file ...]
  k64bake.py model in.glb out.k64m [--tris N] [--tex 64x64:ci4] [--fps 30]   (tools/k64model.py)
  k64bake.py font in.ttf out.k64f --size 16 [--chars 32-126] [--mono]          (tools/k64font.py)
  k64bake.py sdf font|shapes|png ...  distance-field atlases .k64s (tools/k64sdf.py, docs/SDF.md)
  k64bake.py megatex in.png out.k64mt [--tile 32] [--fmt ci8|ci4|rgba16]
                  mip pyramid of TMEM-sized pages for k64/megatex.h (tools/k64megatex.py, docs/MEGATEX.md)

.k64t layout (big-endian, 32-byte header, data 8-byte aligned, TMEM-ready):
  0  'K6T1'    4 u16 width   6 u16 height
  8  u8 fmt    9 u8 siz      10 u8 tlut_count/16  11 u8 flags (bit 0: TLUT entries are IA16, bit 2: transparent texels)
  12 u16 line_bytes (row stride, multiple of 8 = one TMEM line unit; 16 for rgba32 and
     yuv16, which the RDP splits across the two TMEM halves)
  16 u32 pixel_bytes         20..31 reserved
  32 pixels  [pad to 8]  tlut (u16 RGBA5551 x tlut_count)
"""
import argparse, os, struct, sys


def _pixels(im):
    """Flat pixel sequence (Pillow >= 12.1 deprecates Image.getdata, removed in Pillow 14)."""
    return im.get_flattened_data() if hasattr(im, 'get_flattened_data') else im.getdata()

FMT = {'rgba': 0, 'yuv': 1, 'ci': 2, 'ia': 3, 'i': 4}
SIZ = {4: 0, 8: 1, 16: 2, 32: 3}


def rgba5551(r, g, b, a):
    return ((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (1 if a >= 128 else 0)


def pack_rows(rows, bits, width, align=8):
    """rows: list of lists of ints (texel values); returns bytes padded per row to align."""
    out = bytearray()
    row_bytes = (width * bits + 7) // 8
    line = (row_bytes + align - 1) & ~(align - 1)
    for row in rows:
        b = bytearray()
        if bits == 4:
            for x in range(0, width, 2):
                hi = row[x] & 15
                lo = (row[x + 1] & 15) if x + 1 < width else 0
                b.append((hi << 4) | lo)
        elif bits == 8:
            b.extend(v & 0xFF for v in row)
        elif bits == 16:
            for v in row:
                b += struct.pack('>H', v & 0xFFFF)
        elif bits == 32:
            for v in row:
                b += struct.pack('>I', v & 0xFFFFFFFF)
        b += bytes(line - len(b))
        out += b
    return bytes(out), line


def bake_tex(src, dst, fmt, mips=False, raster=False):
    from PIL import Image
    blob = tex_blob(Image.open(src), fmt, None if raster else src, mips)   # raster: drawn by rows, the TMEM-fit warning does not apply
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    with open(dst, 'wb') as fo:
        fo.write(blob)


def strips_blob(im, strip_w, src='texture'):
    """PIL image -> .k64st bytes: a CI8 image cut into vertical strips of strip_w texels (the RDP
    texture image / tile width fields hold at most 1024 texels), for k64_raster_wide_t.

      0  'K6SP'  4 u16 width  6 u16 height  8 u16 strip_w  10 u16 strips  12 u32 reserved
      16 u32 offset[strips] (from the blob start, 16-aligned), then the strips: each an ordinary
         .k64t CI8 blob (width = strip texels, line_bytes a multiple of 16) with the SAME palette.
    The palette is quantised once over the whole image, so the strips agree."""
    if strip_w < 16 or strip_w > 1024 or strip_w % 16:
        sys.exit('k64bake: --strips must be a multiple of 16 in 16..1024 (%s)' % src)
    full = tex_blob(im, 'ci8', None)    # (no TMEM-size warning: the strips are what gets loaded)
    w, h, line = struct.unpack('>HH', full[4:8]) + (struct.unpack('>H', full[12:14])[0],)
    pix_bytes = struct.unpack('>I', full[16:20])[0]
    pix = full[32:32 + pix_bytes]
    tlut = full[32 + ((pix_bytes + 7) & ~7):]
    n = (w + strip_w - 1) // strip_w
    parts = []
    for k in range(n):
        x0 = k * strip_w
        sw = min(strip_w, w - x0)
        sl = (sw + 15) & ~15
        data = b''.join(pix[y * line + x0:y * line + x0 + sw] + bytes(sl - sw) for y in range(h))
        hdr = struct.pack('>4sHHBBBBHHI12x', b'K6T1', sw, h, FMT['ci'], SIZ[8], full[10], full[11], sl, 0, len(data))
        parts.append(hdr + data + bytes((-len(data)) & 7) + tlut)
    head = 16 + 4 * n
    offs, pos = [], (head + 15) & ~15
    for p in parts:
        offs.append(pos)
        pos = (pos + len(p) + 15) & ~15
    out = struct.pack('>4sHHHHI', b'K6SP', w, h, strip_w, n, 0) + b''.join(struct.pack('>I', o) for o in offs)
    for o, p in zip(offs, parts):
        out += bytes(o - len(out)) + p
    return out


def bake_strips(src, dst, strip_w):
    from PIL import Image
    blob = strips_blob(Image.open(src), strip_w, src)
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    with open(dst, 'wb') as fo:
        fo.write(blob)


def _box_linear(im):
    """Half-size box filter in linear light (gamma 2.2), colour weighted by alpha."""
    import numpy as np
    a = np.asarray(im.convert('RGBA'), dtype=np.float64) / 255.0
    if a.shape[0] == 1:
        a = np.repeat(a, 2, axis=0)
    if a.shape[1] == 1:
        a = np.repeat(a, 2, axis=1)
    h, w = a.shape[0] // 2, a.shape[1] // 2
    a = a[:h * 2, :w * 2]
    lin = a[..., :3] ** 2.2
    al = a[..., 3:]
    q = lambda x: x.reshape(h, 2, w, 2, -1).sum(axis=(1, 3))
    wsum = q(al)
    rgb = np.where(wsum > 1e-6, q(lin * al) / np.maximum(wsum, 1e-6), q(lin) / 4.0)
    out = np.concatenate([np.clip(rgb, 0, 1) ** (1 / 2.2), q(al) / 4.0], axis=-1)
    from PIL import Image
    return Image.fromarray((out * 255.0 + 0.5).astype(np.uint8), 'RGBA')


def mip_blob(im, fmt, src, min_side=1, max_levels=8):
    """Level 0 plus a box-filtered chain, concatenated (header word at +14 = level count).
    Each level keeps its own 8-byte (16 for RGBA32/YUV16) padded lines; the chain stops at
    1x1 (or a side under min_side), 8 levels (the RDP's maximum) or when the next level no
    longer fits TMEM (4 KB, CI 2 KB). CI levels reuse the level-0 palette (nearest entry)."""
    from PIL import Image
    im = im.convert('RGBA')
    ci = {}
    b0 = tex_blob(im, fmt, src, _ci=ci)
    limit = 2048 if b0[8] == FMT['ci'] else 4096
    line0 = struct.unpack('>H', b0[12:14])[0]
    n0 = struct.unpack('>I', b0[16:20])[0]
    datas = [b0[32:32 + n0]]
    total = line0 * im.size[1]
    cur = im
    while len(datas) < max_levels and cur.size != (1, 1):
        nw, nh = max(1, cur.size[0] // 2), max(1, cur.size[1] // 2)
        if min(nw, nh) < min_side or fmt == 'yuv16' and nw & 1:
            break
        cur = _box_linear(cur)
        assert cur.size == (nw, nh)
        b = tex_blob(cur, fmt, src, _ci=ci, _level=True)
        line = struct.unpack('>H', b[12:14])[0]
        if total + line * nh > limit:
            break
        total += line * nh
        datas.append(b[32:32 + struct.unpack('>I', b[16:20])[0]])
    data = b''.join(datas)
    tlut = b0[32 + ((n0 + 7) & ~7):]
    hdr = b0[:14] + struct.pack('>HI', len(datas), len(data)) + b0[20:32]
    return hdr + data + bytes((-len(data)) & 7) + tlut


def tex_blob(im, fmt, src='texture', mips=False, _ci=None, _level=False):
    """PIL image -> .k64t bytes. mips: append a mip chain (mip_blob)."""
    from PIL import Image
    if mips and _ci is None:
        return mip_blob(im, fmt, src, max_levels=mips if mips > 1 else 8)   # an int > 1 caps the levels
    im = im.convert('RGBA')
    w, h = im.size
    px = im.load()
    tlut = []
    flags, align = 0, 8
    if fmt == 'rgba16':
        rows = [[rgba5551(*px[x, y]) for x in range(w)] for y in range(h)]
        f, bits = 'rgba', 16
    elif fmt == 'rgba32':
        rows = [[(px[x, y][0] << 24) | (px[x, y][1] << 16) | (px[x, y][2] << 8) | px[x, y][3] for x in range(w)] for y in range(h)]
        f, bits, align = 'rgba', 32, 16
    elif fmt == 'yuv16':
        # Full-range BT.601, chroma averaged over each horizontal pixel pair; RDRAM words are
        # U Y0 V Y1 (n64brew "Texture formats"). Alpha is dropped. The RDP converts back with
        # the SET_CONVERT factors of K64_YUV_CONVERT (k64/tex.h).
        if w & 1:
            sys.exit('k64bake: yuv16 needs an even width (%s)' % src)
        def yuv(p):
            r, g, b = p[0], p[1], p[2]
            return (0.299 * r + 0.587 * g + 0.114 * b,
                    -0.168736 * r - 0.331264 * g + 0.5 * b + 128,
                    0.5 * r - 0.418688 * g - 0.081312 * b + 128)
        c8 = lambda v: max(0, min(255, int(round(v))))
        rows = []
        for y in range(h):
            row = []
            for x in range(0, w, 2):
                a, b = yuv(px[x, y]), yuv(px[x + 1, y])
                u, v = c8((a[1] + b[1]) / 2), c8((a[2] + b[2]) / 2)
                row += [(u << 8) | c8(a[0]), (v << 8) | c8(b[0])]
            rows.append(row)
        f, bits, align = 'yuv', 16, 16
    elif fmt in ('ci4', 'ci8', 'ci4ia', 'ci8ia'):
        bits = 4 if fmt.startswith('ci4') else 8
        ia_tlut = fmt.endswith('ia')
        ncol = 16 if bits == 4 else 256
        has_alpha = not ia_tlut and any(px[x, y][3] < 128 for y in range(h) for x in range(w))
        if ia_tlut:
            # IA16 palette (other mode TLUT_IA): entries are intensity << 8 | alpha, so the
            # indices quantise (intensity, alpha) pairs: carried as an RGB image (i, a, 0).
            im = Image.merge('RGBA', (im.convert('L'), im.getchannel('A'), Image.new('L', (w, h)), Image.new('L', (w, h), 255)))
            px = im.load()
            flags = 1
        rgb = Image.new('RGB', (w, h))
        rgb.paste(im.convert('RGB'))
        if _level:
            # mip level: indices into the level-0 palette (nearest entry, same alpha slot)
            has_alpha, pal3, tlut = _ci['alpha'], _ci['pal'], _ci['tlut']
            base = 1 if has_alpha else 0
            rp, cache = rgb.load(), {}
            def near(c):
                if c not in cache:
                    cache[c] = min(range(len(pal3)), key=lambda i: sum((c[k] - pal3[i][k]) ** 2 for k in range(3)))
                return cache[c]
            rows = [[0 if has_alpha and px[x, y][3] < 128 else near(rp[x, y]) + base for x in range(w)] for y in range(h)]
            f = 'ci'
        elif rgb.getcolors(ncol - (1 if has_alpha else 0)) is not None:
            # few enough colours already: exact palette (median cut could merge some)
            cols = sorted(c for _, c in rgb.getcolors(ncol))
            q = Image.new('P', (w, h))
            q.putpalette([v for c in cols for v in c])
            idx = {c: i for i, c in enumerate(cols)}
            q.putdata([idx[c] for c in _pixels(rgb)])
        else:
            q = rgb.quantize(colors=ncol - (1 if has_alpha else 0), method=Image.Quantize.MEDIANCUT, kmeans=3, dither=Image.Dither.NONE)
        if not _level:
            pal = q.getpalette()[: 3 * (ncol - (1 if has_alpha else 0))]
            qi = q.load()
            base = 1 if has_alpha else 0
            if ia_tlut:
                tlut = [(pal[3 * i] << 8) | pal[3 * i + 1] for i in range(len(pal) // 3)]
            else:
                tlut = ([0] if has_alpha else []) + [rgba5551(pal[3 * i], pal[3 * i + 1], pal[3 * i + 2], 255) for i in range(len(pal) // 3)]
            tlut += [0] * (ncol - len(tlut))
            rows = [[0 if has_alpha and px[x, y][3] < 128 else qi[x, y] + base for x in range(w)] for y in range(h)]
            if _ci is not None:
                _ci.update(alpha=has_alpha, tlut=tlut, pal=[tuple(pal[3 * i:3 * i + 3]) for i in range(len(pal) // 3)])
            f = 'ci'
    elif fmt in ('i4', 'i8'):
        bits = 4 if fmt == 'i4' else 8
        sh = 8 - bits
        rows = [[((px[x, y][0] * 299 + px[x, y][1] * 587 + px[x, y][2] * 114) // 1000) >> sh for x in range(w)] for y in range(h)]
        f = 'i'
    elif fmt in ('ia4', 'ia8', 'ia16'):
        bits = int(fmt[2:])
        def ia(p):
            i = (p[0] * 299 + p[1] * 587 + p[2] * 114) // 1000
            a = p[3]
            if bits == 4: return ((i >> 5) << 1) | (1 if a >= 128 else 0)
            if bits == 8: return ((i >> 4) << 4) | (a >> 4)
            return (i << 8) | a
        rows = [[ia(px[x, y]) for x in range(w)] for y in range(h)]
        f = 'ia'
    else:
        sys.exit('k64bake: unknown format ' + fmt)

    if (f == 'ci' and has_alpha) or (f == 'rgba' and any(p[3] < 128 for p in _pixels(im))):
        flags |= 4     # K64_TEX_ALPHA: some texels are transparent (cutout)
    data, line = pack_rows(rows, bits, w, align)
    tmem_bytes = line * h      # RGBA32, YUV16: line / 2 in each TMEM half
    limit = 2048 if f == 'ci' else 4096
    if tmem_bytes > limit and src is not None:
        print('k64bake: warning: %s needs %d bytes of TMEM (limit %d) — split it' % (src, tmem_bytes, limit), file=sys.stderr)
    hdr = struct.pack('>4sHHBBBBHHI12x', b'K6T1', w, h, FMT[f], SIZ[bits], len(tlut) // 16, flags, line, 0, len(data))
    body = data + bytes((-len(data)) & 7)
    for c in tlut:
        body += struct.pack('>H', c)
    return hdr + body


def embed(out, section, pairs):
    sec = {'rodata': '.rodata.k64asset', 'romtail': '.romtail'}.get(section, '.rom')
    flags = '"a"'
    lines = ['# generated by k64bake.py embed — do not edit']
    for p in pairs:
        name, path = p.split('=', 1)
        path = os.path.abspath(path).replace('\\', '/')
        lines += ['    .section %s.%s, %s' % (sec, name, flags) if sec != '.rom' else '    .section .rom.%s, "a"' % name,
                  '    .balign 16', '    .global %s' % name, '    .global %s_end' % name,
                  '%s:' % name, '    .incbin "%s"' % path, '%s_end:' % name, '    .balign 8']
    with open(out, 'w') as f:
        f.write('\n'.join(lines) + '\n')


def main():
    ap = argparse.ArgumentParser()
    sp = ap.add_subparsers(dest='cmd', required=True)
    t = sp.add_parser('tex'); t.add_argument('src'); t.add_argument('dst'); t.add_argument('--format', default='rgba16')
    t.add_argument('--mips', action='store_true', help='append a box-filtered mip chain (levels fit TMEM)')
    t.add_argument('--raster', action='store_true', help='image drawn row by row (k64_raster*, parallax / sky layers): no "needs N bytes of TMEM" warning')
    t.add_argument('--strips', type=int, default=0, metavar='W',
                   help='ci8 only: cut into vertical strips of W texels (multiple of 16, <= 1024) -> .k64st for k64_raster_wide_t; needed for layers wider than 1024')
    import k64hq
    k64hq.add_args(t)
    e =sp.add_parser('embed'); e.add_argument('out'); e.add_argument('--section', default='rodata'); e.add_argument('pairs', nargs='+')
    import k64world
    k64world.add_args(sp)
    import k64bsp
    k64bsp.add_args(sp)
    m = sp.add_parser('model'); m.add_argument('src'); m.add_argument('dst')
    m.add_argument('--tris', type=int, default=0, help='decimate to about this many triangles (0 = keep)')
    m.add_argument('--lods', type=lambda s: [x.strip() if x.strip()[-1:] in ('%', 'w') else int(x) for x in s.split(',') if x.strip()], default=[],
                   help='extra levels of detail: triangle counts, decreasing (e.g. 1200,500), or percent of LOD 0 '
                   '(e.g. 60%%,35%%: a level that would not drop triangles, or under 12, is left out instead of failing); '
                   'Nw = N triangles with the UV / colour seams welded first (far LOD: goes past the seam floor)')
    m.add_argument('--tex', default='64x64:ci4', help='atlas size and format, WxH:fmt')
    m.add_argument('--materials', action='store_true',
                   help='one texture per glTF material (batches with a texture switch, blob K6M2 -> K6M3) instead of one atlas')
    m.add_argument('--mat-fmt', default='', help='with --materials: format per material, '
                   'e.g. default=ci8,Brick=rgba16+mips,Road=ci8+split,2=ia8 (key = glTF material name or index; '
                   '+mips = mip chain; +split = a texture over TMEM is cut in tiles instead of downscaled)')
    m.add_argument('--ext-tex', action='store_true', help='with --materials: leave the textures out of the blob; '
                   'the program binds textures baked apart (same size and format) by material name (k64_model_bind_tex)')
    m.add_argument('--fps', type=int, default=30, help='animation sample rate')
    m.add_argument('--preview', help='write preview PNGs (atlas, posed frames) with this path prefix')
    m.add_argument('--flip', action='store_true', help='reverse the winding (glTF and kgfx: counter-clockwise = front)')
    m.add_argument('--quads', action='store_true', help='keep the quads of the input (consecutive triangles p q r, p r s, planar and convex) together as one TRI flagged for the QUADDIAG kgfx piece')
    m.add_argument('--painter', default=None, metavar='OX,OY,OZ,RY/...',
                   help="painter's order for drawing without Z (first-person weapons): camera poses "
                   '(camera = T(o) Ry(ry) model, metres / radians, looking down -z); one triangle order right for all '
                   'of them, batches = runs of one material in it. Needs a single LOD (--tris)')
    s = sp.add_parser('adpcm'); s.add_argument('src'); s.add_argument('dst')
    s.add_argument('--loop', type=int, help='loop start sample (default: one-shot)')
    s.add_argument('--npred', type=int, default=4, help='predictors in the codebook (1..8)')
    st = sp.add_parser('stream'); st.add_argument('src'); st.add_argument('dst')
    st.add_argument('--format', default='pcm', help='pcm (s16) or adpcm (VADPCM)')
    st.add_argument('--loop', type=int, help='loop start sample (default: one-shot)')
    st.add_argument('--npred', type=int, default=4, help='adpcm: predictors in the codebook (1..8)')
    st.add_argument('--stereo', action='store_true', help='2-channel WAV -> stereo stream (K6S2: two mono blobs)')
    st.add_argument('--seek-every', type=int, default=8192,
                    help='adpcm: samples between decoder state snapshots for k64_stream_seek (multiple of 16; 0 = none)')
    st.add_argument('--no-compress', action='store_true',
                    help='adpcm: skip the lossless Huffman pass (k64vhuf.py; default on, kept if >= 3 %% smaller)')
    f =sp.add_parser('font'); f.add_argument('src'); f.add_argument('dst')
    f.add_argument('--size', type=int, default=16, help='pixel size (TrueType em)')
    f.add_argument('--chars', default='32-126', help='codepoints: ranges, e.g. 32-126,160-255')
    f.add_argument('--mono', action='store_true', help='1-bit glyphs (no antialiasing)')
    f.add_argument('--line-gap', type=int, default=0, help='extra pixels between lines')
    f.add_argument('--preview', help='write the glyph sheets as PNGs with this path prefix')
    import k64sdf
    k64sdf.add_args(sp.add_parser('sdf'))
    q = sp.add_parser('music'); q.add_argument('src'); q.add_argument('dst')
    q.add_argument('--loop', action='store_true', help='loop the whole song (without loop markers)')
    q.add_argument('--loop-end', type=int, help='with --loop: loop end tick (default: end of the last bar)')
    b = sp.add_parser('bank', help='instrument bank: JSON + WAVs -> .k64k (tools/k64bank.py)')
    b.add_argument('src'); b.add_argument('dst')
    dl = sp.add_parser('dlg', help='dialogue graph: JSON -> .k64d (tools/k64dlg.py)')
    dl.add_argument('src'); dl.add_argument('dst')
    dl.add_argument('--font', default=None, help='.k64f: store the text as glyph-index strings of this font (no UTF-8 decoding at run time)')
    ft = sp.add_parser('fight', help='fighting-game character: JSON -> .k64ft (tools/k64fight.py)')
    ft.add_argument('src'); ft.add_argument('dst')
    i = sp.add_parser('impostor'); i.add_argument('src'); i.add_argument('dst')
    import k64impostor
    k64impostor.add_args(i)
    import k64megatex
    k64megatex.add_args(sp.add_parser('megatex'))
    sh = sp.add_parser('sheet', help='big-sprite sheet: JSON manifest of PNG frames -> .k64bs (tools/k64sheet.py)')
    sh.add_argument('manifest'); sh.add_argument('dst'); sh.add_argument('--ids', default=None)
    a = ap.parse_args()
    if a.cmd == 'sheet':
        import k64sheet
        blob, names, frames, ncols, _ = k64sheet.sheet_blob(a.manifest, a.ids)
        os.makedirs(os.path.dirname(os.path.abspath(a.dst)), exist_ok=True)
        open(a.dst, 'wb').write(blob)
        print('k64bake: sheet %s: %d frames, %d source colours -> 256, %d bytes' % (a.dst, len(frames), ncols, len(blob)))
    elif a.cmd == 'megatex':
        k64megatex.bake(a)
    elif a.cmd == 'impostor':
        k64impostor.bake(a)
    elif a.cmd == 'adpcm':
        import k64adpcm
        k64adpcm.bake(a.src, a.dst, a.loop, a.npred)
    elif a.cmd == 'stream':
        import k64stream
        k64stream.bake(a.src, a.dst, a.format, a.loop, a.npred, a.stereo, a.seek_every, not a.no_compress)
    elif a.cmd == 'font':
        import k64font
        k64font.bake(a.src, a.dst, a.size, a.chars, a.mono, a.preview, a.line_gap)
    elif a.cmd == 'sdf':
        k64sdf.bake(a)
    elif a.cmd == 'bank':
        import k64bank
        k64bank.bake(a.src, a.dst)
    elif a.cmd == 'dlg':
        import k64dlg
        k64dlg.bake(a.src, a.dst, a.font)
    elif a.cmd == 'fight':
        import k64fight
        k64fight.bake(a.src, a.dst)
    elif a.cmd == 'music':
        import k64music
        k64music.bake(a.src, a.dst, a.loop, a.loop_end)
    elif a.cmd == 'tex' and a.hq:
        k64hq.bake(a)
    elif a.cmd == 'tex' and a.strips:
        if a.format != 'ci8':
            sys.exit('k64bake: --strips needs --format ci8')
        bake_strips(a.src, a.dst, a.strips)
    elif a.cmd == 'tex':
        bake_tex(a.src, a.dst, a.format, a.mips, a.raster)
    elif a.cmd == 'bsp':
        import k64bsp
        k64bsp.bake(a)
    elif a.cmd == 'world':
        import k64world
        k64world.bake(a)
    elif a.cmd == 'model':
        import k64model
        k64model.bake(a)
    else:
        embed(a.out, a.section, a.pairs)


if __name__ == '__main__':
    main()
