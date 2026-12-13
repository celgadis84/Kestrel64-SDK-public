#!/usr/bin/env python3
"""k64mat.py -- bake a material description (JSON) to a compact record blob for k64/material.h.

    k64mat.py materials.json out.k64mat [--header out.h]

A material is a technique plus parameters. The baker computes everything that does not depend
on the texture's pixels: the RDP mode words (other modes, combiner, blend / fog / prim / env
colours), the kgfx geometry mode (tri flags, mip levels, cull + lighting + texgen) and the
K64_MAT_* flags. What depends on the texture (TMEM load, tile words) is produced once when the
set is resolved at load time (k64_matset_init); nothing is translated per bind.

JSON:
  { "textures": ["checker", "brick_h", ...],        # ids = index in the table given to k64_matset_init
    "materials": [ { "name": "stone", "technique": "plain", "texture": "checker", ... }, ... ] }

Material fields (all optional but name / technique):
  technique  plain | cutout | xlu | add | decal | tint | emboss | shine | toon | ink | scroll
  texture    texture name (see "textures"); omitted = flat vertex colour (plain, xlu, add)
  wrap       true: repeat (power-of-two texture)         fog        true | [r,g,b]: fog blender
  unlit      vertex colours as given                       two_sided  no back-face culling
  noz        no depth test / write                         zread      depth test without write
  point      point sampling                                mips       levels of the texture (>1: trilinear)
  tlut       "rgba" | "ia": the texture is paletted       cutoff     cutout alpha threshold 0..255 (0x80)
  prim       tint / shine colour 0xRRGGBBAA or [r,g,b,a]   albedo     emboss surface colour (same forms)
  gain       emboss bump gain 0..255                       textured   emboss height is RGBA32 (colour in RGB)
  ia         shine env is IA16 (mixed variant)             scroll     [s, t] texels per second (needs wrap)
  blend      scroll: "xlu" (default) | "add"               pass2      name of the material drawn over this one (shine)

Blob (big endian): header 16 bytes: 'K6MT', u16 version (1), u16 count, u16 ntex, u16 recsize,
u32 0. Then `count` records of 96 bytes:
  u64 tail[8]      RDP words after the texture load (flat: starting with SYNC_PIPE)
  u32 hash         FNV-1a of the name              u32 flags      K64_MAT_* of the bound material
  u16 tri, tile, cull   k64_kgfx_geommode args     u16 tex        texture index (0xFFFF none)
  u16 pass2        record index (0xFFFF none)      s16 scroll_s, scroll_t   8.8 texels / second
  u8 ntail, gain, tech, pad    then 6 bytes pad
"""
import json
import struct
import sys

# ---- constants mirrored from include/k64/rdp.h, rdpmode.h, mat.h, kgfx.h ---------------------
CC_COMB, CC_TEX0, CC_TEX1, CC_PRIM, CC_SHADE, CC_ENV, CC_ONE = 0, 1, 2, 3, 4, 5, 6
CC_ZERO, CC_D_ZERO, CC_C_ZERO = 8, 7, 16
CC_COMB_A, CC_LOD_FRAC = 7, 13
CA_COMB, CA_TEX0, CA_TEX1, CA_PRIM, CA_SHADE, CA_ENV, CA_ONE, CA_ZERO = 0, 1, 2, 3, 4, 5, 6, 7


def K64_CC(a0, b0, c0, d0, aa0, ab0, ac0, ad0, a1, b1, c1, d1, aa1, ab1, ac1, ad1):
    return (((a0 & 15) << 52) | ((c0 & 31) << 47) | ((aa0 & 7) << 44) | ((ac0 & 7) << 41)
            | ((a1 & 15) << 37) | ((c1 & 31) << 32) | ((b0 & 15) << 28) | ((b1 & 15) << 24)
            | ((aa1 & 7) << 21) | ((ac1 & 7) << 18) | ((d0 & 7) << 15) | ((ab0 & 7) << 12)
            | ((ad0 & 7) << 9) | ((d1 & 7) << 6) | ((ab1 & 7) << 3) | (ad1 & 7))


def K64_CC_1CYC(a, b, c, d, aa, ab, ac, ad):
    return K64_CC(a, b, c, d, aa, ab, ac, ad, a, b, c, d, aa, ab, ac, ad)


OM_CYCLE_1, OM_CYCLE_2 = 0, 1 << 52
OM_PERSP, OM_TEX_LOD, OM_TLUT, OM_TLUT_IA = 1 << 51, 1 << 48, 1 << 47, 1 << 46
OM_BILINEAR, OM_BILERP0, OM_BILERP1 = 1 << 45, 1 << 43, 1 << 42
OM_FORCE_BLEND, OM_IMAGE_READ = 1 << 14, 1 << 6
OM_Z_UPDATE, OM_Z_COMPARE, OM_ALPHA_COMPARE = 1 << 5, 1 << 4, 1
OM_BASE = (3 << 38) | (3 << 36) | OM_BILERP0 | OM_BILERP1
OM_ZBUF = OM_Z_COMPARE | OM_Z_UPDATE
BL_IN, BL_MEM, BL_BLEND, BL_FOG = 0, 1, 2, 3
BL_A_IN, BL_A_FOG, BL_A_SHADE, BL_A_ZERO = 0, 1, 2, 3
BL_B_1MA, BL_B_MEM, BL_B_ONE, BL_B_ZERO = 0, 1, 2, 3


def Z_MODE(n):
    return n << 10


def BLEND(m1a0, m1b0, m2a0, m2b0, m1a1, m1b1, m2a1, m2b1):
    return ((m1a0 << 30) | (m1a1 << 28) | (m1b0 << 26) | (m1b1 << 24)
            | (m2a0 << 22) | (m2a1 << 20) | (m2b0 << 18) | (m2b1 << 16))


OM_1C_OPAQUE = OM_BASE | OM_CYCLE_1 | BLEND(BL_IN, BL_A_IN, BL_IN, BL_B_1MA, 0, 0, 0, 0)
OM_2C_FOG_SHADE = OM_BASE | OM_CYCLE_2 | BLEND(BL_FOG, BL_A_SHADE, BL_IN, BL_B_1MA, BL_IN, BL_A_IN, BL_IN, BL_B_1MA)
OM_1C_FOG_SHADE = (OM_BASE | OM_CYCLE_1 | OM_FORCE_BLEND
                   | BLEND(BL_FOG, BL_A_SHADE, BL_IN, BL_B_1MA, BL_FOG, BL_A_SHADE, BL_IN, BL_B_1MA))
OM_2C_MIP = (OM_BASE | OM_CYCLE_2 | OM_PERSP | OM_TEX_LOD | OM_BILINEAR
             | BLEND(BL_IN, BL_A_IN, BL_IN, BL_B_1MA, BL_IN, BL_A_IN, BL_IN, BL_B_1MA))
OM_2C_TEX = (OM_BASE | OM_CYCLE_2 | OM_PERSP | OM_BILINEAR
             | BLEND(BL_IN, BL_A_IN, BL_IN, BL_B_1MA, BL_IN, BL_A_IN, BL_IN, BL_B_1MA))
OM_1C_SHINE_TG = (OM_BASE | OM_FORCE_BLEND | OM_IMAGE_READ | OM_PERSP | OM_BILINEAR | OM_Z_COMPARE | Z_MODE(3)
                  | BLEND(BL_IN, BL_A_IN, BL_MEM, BL_B_ONE, BL_IN, BL_A_IN, BL_MEM, BL_B_ONE))
OM_1C_SHINE_MIX = (OM_BASE | OM_FORCE_BLEND | OM_IMAGE_READ | OM_PERSP | OM_BILINEAR | OM_Z_COMPARE | Z_MODE(3)
                   | BLEND(BL_IN, BL_A_IN, BL_MEM, BL_B_1MA, BL_IN, BL_A_IN, BL_MEM, BL_B_1MA))

CC_SHADE_ONLY = K64_CC_1CYC(CC_ZERO, CC_ZERO, CC_C_ZERO, CC_SHADE, CA_ZERO, CA_ZERO, CA_ZERO, CA_SHADE)
CC_TEX_ONLY = K64_CC_1CYC(CC_ZERO, CC_ZERO, CC_C_ZERO, CC_TEX0, CA_ZERO, CA_ZERO, CA_ZERO, CA_TEX0)
CC_TEX_SHADE = K64_CC_1CYC(CC_TEX0, CC_ZERO, CC_SHADE, CC_D_ZERO, CA_TEX0, CA_ZERO, CA_SHADE, CA_ZERO)
CC_TEX_PRIM = K64_CC_1CYC(CC_TEX0, CC_ZERO, CC_PRIM, CC_D_ZERO, CA_TEX0, CA_ZERO, CA_PRIM, CA_ZERO)
CC_FOG_SHADE = K64_CC_1CYC(CC_ZERO, CC_ZERO, CC_C_ZERO, CC_SHADE, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE)
CC_FOG_TEX_SHADE = K64_CC_1CYC(CC_TEX0, CC_ZERO, CC_SHADE, CC_D_ZERO, CA_ZERO, CA_ZERO, CA_ZERO, CA_TEX0)
CC_2C_MIP_SHADE = K64_CC(CC_TEX1, CC_TEX0, CC_LOD_FRAC, CC_TEX0, CA_TEX1, CA_TEX0, 0, CA_TEX0,
                         CC_COMB, CC_ZERO, CC_SHADE, CC_D_ZERO, CA_ZERO, CA_ZERO, CA_ZERO, CA_COMB)
CC_EMBOSS = K64_CC(CC_TEX0, CC_TEX1, CC_PRIM, CC_SHADE, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE,
                   CC_COMB, CC_ZERO, CC_ENV, CC_D_ZERO, CA_ZERO, CA_ZERO, CA_ZERO, CA_COMB)
CC_EMBOSS_TEX = K64_CC(CC_TEX0, CC_ZERO, CC_SHADE, CC_D_ZERO, CA_TEX0, CA_TEX1, CA_PRIM, CA_ENV,
                       CC_COMB, CC_ZERO, CC_COMB_A, CC_COMB, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE)
CC_SHINE_TG = K64_CC(CC_TEX0, CC_ZERO, CC_PRIM, CC_D_ZERO, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE,
                     CC_TEX0, CC_ZERO, CC_PRIM, CC_D_ZERO, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE)
CC_SHINE_MIX = K64_CC(CC_ZERO, CC_ZERO, CC_C_ZERO, CC_PRIM, CA_TEX0, CA_ZERO, CA_PRIM, CA_ZERO,
                      CC_ZERO, CC_ZERO, CC_C_ZERO, CC_PRIM, CA_TEX0, CA_ZERO, CA_PRIM, CA_ZERO)
EMBOSS_BIAS = 128

M = dict(WRAP=1, FOG=2, UNLIT=4, TWO=8, CUTOUT=16, NOZ=32, ZREAD=64, POINT=128, ADD=256, XLU=512,
         EMBOSS=1024, SHINE=2048, FUR=4096, TOON=8192, INK=16384, WATER=32768)
TRI_Z, TRI_TEX, TRI_SHADE = 1, 2, 4
CULL_BACK, CULL_FRONT, LIGHTING, TEXGEN = 0x100, 0x200, 0x400, 0x800
MAX_WORDS = 60            # K64_MAT_WORDS, tex load words included

TECHS = ["plain", "cutout", "xlu", "add", "decal", "tint", "emboss", "shine", "toon", "ink", "scroll"]
NO_TEX = 0xFFFF
TAIL_MAX = 8
REC = 96


def op(o, v=0):
    return (o << 56) | v


def sync_pipe(): return op(0x27)
def sync_tile(): return op(0x28)
def other_modes(om): return op(0x2F, om & 0x00FFFFFFFFFFFFFF)
def combine(cc): return op(0x3C, cc & 0x00FFFFFFFFFFFFFF)
def fog_color(c): return op(0x38, c)
def blend_color(c): return op(0x39, c)
def prim_color(c): return op(0x3A, c)
def env_color(c): return op(0x3B, c)


def fnv1a(name):
    h = 0x811C9DC5
    for b in name.encode():
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def rgba(v, default=0xFFFFFFFF):
    if v is None:
        return default
    if isinstance(v, (list, tuple)):
        r, g, b = v[0], v[1], v[2]
        a = v[3] if len(v) > 3 else 255
        return (r << 24) | (g << 16) | (b << 8) | a
    return int(v) & 0xFFFFFFFF if isinstance(v, int) else int(v, 0) & 0xFFFFFFFF


def levels_tile(n):
    return ((n - 1) & 7) << 3


class Rec:
    pass


def bake_material(m, tex_ids, names):
    """Returns a Rec with tail / flags / tri / tile / cull / tex / ... (mirrors k64_mat_init & co)."""
    name, tech = m["name"], m.get("technique", "plain")
    if tech not in TECHS:
        raise SystemExit("%s: unknown technique %r (%s)" % (name, tech, ", ".join(TECHS)))
    r = Rec()
    r.name, r.tech = name, TECHS.index(tech)
    tname = m.get("texture")
    if tname is not None and tname not in tex_ids:
        raise SystemExit("%s: texture %r not in \"textures\"" % (name, tname))
    hastex = tname is not None
    r.tex = tex_ids[tname] if hastex else NO_TEX
    f = 0
    for key, bit in (("wrap", "WRAP"), ("unlit", "UNLIT"), ("two_sided", "TWO"), ("noz", "NOZ"),
                     ("zread", "ZREAD"), ("point", "POINT")):
        if m.get(key):
            f |= M[bit]
    fog = m.get("fog")
    if fog:
        f |= M["FOG"]
    tlut = m.get("tlut")
    tlut_bits = {None: 0, False: 0, "rgba": OM_TLUT, "ia": OM_TLUT | OM_TLUT_IA}.get(tlut)
    if tlut_bits is None:
        raise SystemExit("%s: tlut must be \"rgba\" or \"ia\"" % name)
    if tlut_bits and not hastex:
        raise SystemExit("%s: tlut without texture" % name)
    mips = int(m.get("mips", 1))
    r.scroll = (0, 0)
    r.gain = 0
    r.pass2 = m.get("pass2")
    tail = []
    fogw = [fog_color(rgba(fog, 0xFFFFFFFF))] if isinstance(fog, (list, str, int)) and fog is not True else []

    if tech in ("plain", "cutout", "xlu", "add", "decal", "tint", "scroll", "toon", "ink"):
        if tech == "cutout": f |= M["CUTOUT"]
        if tech == "xlu": f |= M["XLU"]
        if tech == "add": f |= M["ADD"]
        if tech == "decal": f |= M["ZREAD"]
        if tech == "scroll":
            f |= M["WRAP"] | (M["ADD"] if m.get("blend", "xlu") == "add" else M["XLU"])
            sc = m.get("scroll", [0, 0])
            r.scroll = tuple(int(round(v * 256)) for v in sc)
            if not hastex:
                raise SystemExit("%s: scroll needs a texture" % name)
        if tech == "toon":
            if not hastex:
                raise SystemExit("%s: toon needs a band texture" % name)
            f = (f & ~M["WRAP"]) | M["UNLIT"]
        if tech == "ink":
            hastex, r.tex, tlut_bits, mips = False, NO_TEX, 0, 1
            f = M["UNLIT"]
        if tech == "tint":
            f |= M["UNLIT"]
            if not hastex:
                raise SystemExit("%s: tint needs a texture" % name)
        xlu = bool(f & (M["ADD"] | M["XLU"]))
        fogon = bool(f & M["FOG"]) and not xlu
        mip = hastex and mips > 1 and not xlu
        z = 0 if f & M["NOZ"] else (OM_Z_COMPARE if (f & M["ZREAD"]) or xlu else OM_ZBUF)
        sample = 0 if f & M["POINT"] else OM_BILINEAR
        if not hastex:
            tail.append(sync_pipe())
        if hastex:
            if mip:
                om = (OM_2C_FOG_SHADE if fogon else OM_2C_MIP) | OM_TEX_LOD | OM_PERSP | sample
                cc = CC_2C_MIP_SHADE
            elif fogon:
                om, cc = OM_1C_FOG_SHADE | OM_PERSP | sample, CC_FOG_TEX_SHADE
            else:
                om, cc = OM_1C_OPAQUE | OM_PERSP | sample, CC_TEX_SHADE
            om |= tlut_bits
        else:
            om, cc = (OM_1C_FOG_SHADE, CC_FOG_SHADE) if fogon else (OM_1C_OPAQUE, CC_SHADE_ONLY)
        if xlu:
            blend = (BLEND(BL_IN, BL_A_IN, BL_MEM, BL_B_ONE, 0, 0, 0, 0) if f & M["ADD"]
                     else BLEND(BL_IN, BL_A_IN, BL_MEM, BL_B_1MA, 0, 0, 0, 0))
            om = OM_BASE | OM_CYCLE_1 | OM_FORCE_BLEND | OM_IMAGE_READ | blend
            if hastex:
                om |= OM_PERSP | sample | tlut_bits
            cc = CC_TEX_SHADE if hastex else CC_SHADE_ONLY
        if tech == "tint":
            om = OM_1C_OPAQUE | OM_PERSP | sample | tlut_bits
            cc = CC_TEX_PRIM
        if f & M["CUTOUT"]:
            om |= OM_ALPHA_COMPARE
            tail.append(blend_color(int(m.get("cutoff", 0x80)) & 0xFF))
        if fogon and fogw:
            tail.append(fogw[0])
        if tech == "tint":
            tail.append(prim_color(rgba(m.get("prim"))))
        if tech == "decal":
            om |= Z_MODE(3)
        tail.append(other_modes(om | z))
        tail.append(combine(cc))
        r.tri = TRI_SHADE | (0 if f & M["NOZ"] else TRI_Z) | (TRI_TEX if hastex else 0)
        if tech == "tint":
            r.tri &= ~TRI_SHADE
        r.tile = levels_tile(mips) if mip else 0
        r.cull = (0 if f & M["TWO"] else CULL_BACK) | (0 if f & M["UNLIT"] else LIGHTING)
        if tech == "toon":
            r.cull |= TEXGEN
            f |= M["TOON"]
        if tech == "ink":
            r.cull = CULL_FRONT
            f |= M["INK"]
        r.flags = f
    elif tech == "emboss":
        if not hastex:
            raise SystemExit("%s: emboss needs a height texture" % name)
        if mips > 1:
            raise SystemExit("%s: emboss textures have one level" % name)
        f = (f & (M["FOG"] | M["TWO"] | M["NOZ"] | M["ZREAD"])) | M["EMBOSS"] | M["WRAP"]
        z = 0 if f & M["NOZ"] else (OM_Z_COMPARE if f & M["ZREAD"] else OM_ZBUF)
        col = bool(m.get("textured"))
        om = OM_2C_TEX | z
        if f & M["FOG"]:
            om = OM_2C_FOG_SHADE | OM_PERSP | OM_BILINEAR | z
        tail = [sync_pipe(), sync_tile(), other_modes(om), combine(CC_EMBOSS_TEX if col else CC_EMBOSS),
                env_color(EMBOSS_BIAS if col else rgba(m.get("albedo"), 0xFFFFFFFF)),
                0]                                   # SET_TILE(tile + 1): patched at resolve (texture size)
        r.tri = TRI_SHADE | TRI_TEX | (0 if f & M["NOZ"] else TRI_Z)
        r.tile = 0
        r.cull = (0 if f & M["TWO"] else CULL_BACK) | LIGHTING
        r.gain = int(m.get("gain", 64)) & 0xFF
        r.flags = f
    else:  # shine
        if not hastex:
            raise SystemExit("%s: shine needs an env texture" % name)
        f = (f & M["TWO"]) | M["SHINE"] | M["WRAP"]
        mix = bool(m.get("ia"))
        tail = [sync_pipe(), other_modes(OM_1C_SHINE_MIX if mix else OM_1C_SHINE_TG),
                combine(CC_SHINE_MIX if mix else CC_SHINE_TG), prim_color(rgba(m.get("prim"), 0x808080FF))]
        r.tri = TRI_TEX | TRI_Z
        r.tile = 0
        r.cull = (0 if f & M["TWO"] else CULL_BACK) | TEXGEN
        r.flags = f
    if len(tail) > TAIL_MAX:
        raise SystemExit("%s: tail too long" % name)
    r.tail = tail
    return r


def pack(recs, ntex, index):
    out = bytearray(b"K6MT" + struct.pack(">HHHHI", 1, len(recs), ntex, REC, 0))
    for r in recs:
        tail = r.tail + [0] * (TAIL_MAX - len(r.tail))
        p2 = index[r.pass2] if r.pass2 else 0xFFFF
        if r.pass2 and r.pass2 not in index:
            raise SystemExit("%s: pass2 %r unknown" % (r.name, r.pass2))
        rec = struct.pack(">8QIIHHHHHhhBBBB6x", *tail, fnv1a(r.name), r.flags, r.tri, r.tile, r.cull, r.tex,
                          p2, r.scroll[0], r.scroll[1], len(r.tail), r.gain, r.tech, 0)
        assert len(rec) == REC, len(rec)
        out += rec
    return bytes(out)


def ident(s):
    return "".join(c if c.isalnum() else "_" for c in s).upper()


def main(argv):
    hdr = None
    args = []
    i = 1
    while i < len(argv):
        if argv[i] == "--header":
            hdr = argv[i + 1]
            i += 2
        else:
            args.append(argv[i])
            i += 1
    if len(args) != 2:
        print(__doc__)
        return 2
    with open(args[0], encoding="utf-8") as fh:
        spec = json.load(fh)
    texs = spec.get("textures", [])
    tex_ids = {n: k for k, n in enumerate(texs)}
    mats = spec["materials"]
    index = {}
    for k, m in enumerate(mats):
        if m["name"] in index:
            raise SystemExit("duplicate material %s" % m["name"])
        index[m["name"]] = k
    hashes = {}
    recs = []
    for m in mats:
        r = bake_material(m, tex_ids, index)
        h = fnv1a(r.name)
        if h in hashes:
            raise SystemExit("hash clash %s / %s" % (r.name, hashes[h]))
        hashes[h] = r.name
        recs.append(r)
    with open(args[1], "wb") as fh:
        fh.write(pack(recs, len(texs), index))
    if hdr:
        lines = ["// generated by tools/k64mat.py: do not edit", "#pragma once", "enum {"]
        lines += ["  K64MAT_TEX_%s = %d," % (ident(n), k) for k, n in enumerate(texs)]
        lines += ["  K64MAT_NTEX = %d," % len(texs)]
        lines += ["  K64MAT_%s = %d," % (ident(m["name"]), k) for k, m in enumerate(mats)]
        lines += ["  K64MAT_COUNT = %d," % len(mats), "};", ""]
        with open(hdr, "w", newline="\n") as fh:
            fh.write("\n".join(lines))
    print("k64mat: %d materials, %d textures -> %s (%d bytes)" % (len(recs), len(texs), args[1], 16 + REC * len(recs)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
