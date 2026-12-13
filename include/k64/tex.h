// kestrel64-sdk — textures (baked .k64t blobs) + TMEM loading + 2D primitives.
//
// TMEM is 4 KB: 4 KB of texels for RGBA16/IA/I, 2 KB texels + 2 KB TLUT for CI; RGBA32
// is split in the two 2 KB halves (red/green at tmem, blue/alpha at tmem + 2 KB), and so
// is YUV16 (U/V pairs at tmem, Y at tmem + 2 KB).
// The baker (tools/k64bake.py) emits TMEM-ready data: lines padded to 8 bytes, formats the
// RDP samples natively, palettes pre-quadrupled where the hardware wants it.
#pragma once
#include "hw.h"
#include "rdp.h"

typedef struct {
  u16 width, height;
  u8  fmt, siz;          // K64_FMT_*, K64_SIZ_*
  u16 tlut_count;       // palette entries (0 = none, 16 = CI4, 256 = CI8)
  u8  flags;             // K64_TEX_TLUT_IA
  u16 line_bytes;        // bytes per row in RDRAM (8-byte multiple)
  u16 tmem_line;         // TMEM line stride in 64-bit words (RGBA32: of one half)
  const void *pixels;    // KSEG0, 8-byte aligned
  const u16 *tlut;       // KSEG0, 8-byte aligned
  u8  levels;            // mip levels, level 0 included (0 = 1); baker --mips, see below
} k64_tex_t;

#define K64_TEX_TLUT_IA 1   // palette entries are IA16 (intensity << 8 | alpha), not RGBA5551
// Odd rows stored with their 32-bit words swapped (TMEM order): one-level textures then load
// with a single LOAD_BLOCK (dxt 0) instead of LOAD_TILE, which costs ~2.5x the RDP clocks.
// Needs line_bytes x height <= 4096 bytes (CI: 2048).
#define K64_TEX_BLOCK   2
// Some texels are transparent (alpha < 128: CI palette entry 0, RGBA alpha bit clear). Set by
// the baker; models draw such textures with alpha compare (cutout).
#define K64_TEX_ALPHA   4

// Other-mode TLUT bits a texture needs (OR them into the other modes it is drawn with).
K64_INLINE u64 k64_tex_tlut_mode(const k64_tex_t *t) {
  return !t->tlut_count ? 0 : (t->flags & K64_TEX_TLUT_IA) ? K64_OM_TLUT | K64_OM_TLUT_IA : K64_OM_TLUT;
}
// RGBA32 and YUV16 occupy both TMEM halves.
K64_INLINE bool k64_tex_split(const k64_tex_t *t) { return t->siz == K64_SIZ_32 || t->fmt == K64_FMT_YUV; }

// YUV16 textures (baker format yuv16: full-range BT.601, U Y0 V Y1) come out of the texture
// filter as RGB when the cycle's BILERP bit is clear: r = Y + (k0' V + 128) >> 8,
// g = Y + (k1' U + k2' V + 128) >> 8, b = Y + (k3' U + 128) >> 8, with U, V centred on 0 and
// kN' = 2 kN + 1 (parallel-rdp, angrylion). Draw them with the other modes' K64_OM_BILERP0
// (1-cycle) cleared, point sampled, after k64_rdp_set_convert(K64_YUV_CONVERT): 359/256 =
// 1.402, -87/256 = -0.340, -183/256 = -0.715, 453/256 = 1.770. K4/K5 (combiner inputs) are 0.
#define K64_YUV_CONVERT 179, -44, -92, 226, 0, 0

// Mipmaps (baker `tex --mips`): the blob carries level 0, then each level halved (box filter,
// min side 1) down to 1x1 or the last one that still fits TMEM (4 KB, CI 2 KB), up to 8. Level i
// has its own padded lines (8 bytes, 16 split) and follows level i-1 in `pixels`; the TLUT, if
// any, follows the last level. k64_rdp_load_tex / k64_tex_load_cmds load every level into
// consecutive TMEM ranges from `tmem` and describe level i on tile `tile + i` (shift i, size
// and wrap of that level): `tile + levels` must be <= 8. Draw with K64_OM_2C_MIP and
// K64_CC_2C_MIP_SHADE (RDP trilinear: TEXEL0 = level, TEXEL1 = level + 1, LOD_FRAC between)
// and give kgfx tile | K64_KGFX_LEVELS(k64_tex_levels(t)) in k64_kgfx_geommode (the RDP
// triangle's `level` field); CPU triangles pass the same count as k64_rdp_tri's level.
K64_INLINE u32 k64_tex_levels(const k64_tex_t *t) { return t->levels ? t->levels : 1; }
#define K64_TEX_LOAD_CMDS_MIP 72  // k64_tex_load_cmds with 8 levels (K64_TEX_LOAD_CMDS: 1 level)
#define K64_OM_2C_MIP   (K64_OM_BASE | K64_OM_CYCLE_2 | K64_OM_PERSP_TEX | K64_OM_TEX_LOD | K64_OM_SAMPLE_BILINEAR |    K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA))
// (TEX1 - TEX0) * LOD_FRAC + TEX0, then * SHADE; alpha: the same lerp
#define K64_CC_2C_MIP_SHADE K64_CC(CC_TEX1,CC_TEX0,CC_LOD_FRAC,CC_TEX0, CA_TEX1,CA_TEX0,CA_LOD_FRAC,CA_TEX0,                                    CC_COMB,CC_ZERO,CC_SHADE,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_COMB)

// ---- high-resolution texture modes (baker `tex --hq`, docs/TEXTURE-HQ.md) ------------------
// A 4 KB TMEM holds a 64x64 texture only as I4 (2 KB) or CI4 (2 KB + palette), so a high-res
// image is split in a cheap high-frequency part and a cheap colour part that the RDP recombines.
// The baker writes one 'K6HQ' blob per image: logical size, quality (PSNR vs the source), TMEM
// use, mode parameters and one or two ordinary textures. The RDP setup of each mode (other
// modes, combiner, SET_CONVERT, PRIM_LOD_FRAC) is in rdpmode.h (k64_hq_kgfx / k64_hq_cmds).
//   SUB     2 textures: tex[0] = full-res I4 (tile), tex[1] = half-res RGBA16 "offset" (tile + 1,
//           shifted down 1). 2 cycles: (TEX0 - TEX1) * K5 (K5 = 255 via SET_CONVERT), then * SHADE.
//   DETAIL  2 textures: tex[0] = full-res I4, tex[1] = low-res RGBA16 (shifted down per axis).
//           2 cycles with TEXTURE_LOD + TEXTURE_DETAIL: lerp(colour, intensity, PRIM_LOD_FRAC).
//   CI4R    1 texture: CI4 whose palette holds cols x rows palettes of 16; region r = (rx, ry)
//           uses palette r (tile palette field) and a clamp window: draw one batch per region
//           (k64_hq_region_cmds before it). 1 cycle.
//   LUM     1 texture: I8 or I4 (the max of R, G, B) x vertex colours (param 1: `extra` holds the
//           (w/cell + 1) x (h/cell + 1) RGBA vertex grid) or x PRIM (param 0: prim_rgba). 1 cycle.
// Tiles: texture i is on `tile + i`; TMEM: texture 0 at `tmem`, texture 1 right after it, a
// CI palette in the upper half.
typedef enum { K64_HQ_SUB = 1, K64_HQ_DETAIL = 2, K64_HQ_CI4R = 3, K64_HQ_LUM = 4 } k64_hq_mode_t;
typedef struct {
  u8  mode, ntex;        // k64_hq_mode_t; textures in tex[]
  u8  param;             // DETAIL: PRIM_LOD_FRAC (0..255); LUM: 1 = vertex colours, 0 = PRIM tint
  u8  cols, rows, cell;  // CI4R: region grid; LUM: vertex grid cell, in texels
  u16 width, height;     // logical (full-res) size: what s, t of the geometry count in
  u16 psnr_x100;         // PSNR of the baked result against the source, dB * 100
  u16 tmem_bytes;        // TMEM the mode needs (textures + TLUT)
  u32 prim_rgba;         // LUM with param 0: the tint
  u32 extra_len;
  const u8 *extra;       // LUM with param 1: RGBA bytes, row major
  k64_tex_t tex[2];
  u8  shift_s[2], shift_t[2];   // tile shifts (log2 of logical size / texture size)
} k64_hq_t;
// Parses a resident 'K6HQ' blob (header, optional extra data, one or two .k64t textures) into *h;
// the pixels are not copied (the blob must stay in memory). false on a bad header or texture.
bool k64_hq_from_blob(k64_hq_t *h, const void *blob);
// Raw RDP commands for a kgfx list (k64_kgfx_rdp), led by SYNC_PIPE/LOAD/TILE: load every
// texture (and palette) into TMEM and describe tile + i. `wrap` = K64_TEX_*. At most
// K64_HQ_LOAD_CMDS words. Leaves k64_rdp_load_tex's residency tracking stale: call
// k64_tex_tmem_forget() after the list's k64_kgfx_wait().
#define K64_HQ_LOAD_CMDS 20
// Writes the loads above into `out` (K64_HQ_LOAD_CMDS words max); returns the count.
u32 k64_hq_load_cmds(u64 *out, u32 tile, u32 tmem, const k64_hq_t *h, u32 wrap);
// CI4R: select region r (0 .. cols * rows - 1): SYNC_TILE + SET_TILE with palette r and a clamp
// window of the region's texels + TILE_SIZE (3 words). Texture coordinates stay in the full image.
#define K64_HQ_REGION_CMDS 3
// Writes the region switch above into `out` (K64_HQ_REGION_CMDS words); returns the count.
u32 k64_hq_region_cmds(u64 *out, u32 tile, u32 tmem, const k64_hq_t *h, u32 r);

// Lightmap page (docs/LIGHTMAPS.md): a CI4 texture on render tile `tile`, read at the base texture's
// coordinates scaled by 2^-shift (shift_s/shift_t: log2 of base texels per lightmap texel, -5..10;
// negative = lightmap finer than the base). Repeats (power-of-two size) so a per-surface
// SET_TILE_SIZE offset (k64_lm_offset_cmd) can be negative. Its 16-entry palette goes to TMEM
// 0x800 + 0x80 * pal (the CI4 palette bank): keep it apart from the base texture's palette.
#define K64_LM_LOAD_CMDS 20
// Writes the load (SYNC_TILE, palette, texels, render tile + size) into `out` (K64_LM_LOAD_CMDS
// words max) and returns the count. `t` must be CI4 with a power-of-two width and height.
u32 k64_lm_load_cmds(u64 *out, u32 tile, u32 tmem, u32 pal, const k64_tex_t *t, int shift_s, int shift_t);
// SET_TILE_SIZE word that puts lightmap texel (0, 0) of tile `tile` at -(sl, tl) texels (10.2
// fixed, taken modulo the page): lightmap coordinate = (base s >> shift) - sl.
u64 k64_lm_offset_cmd(u32 tile, u32 sl4, u32 tl4);

// Parse a resident .k64t blob ('K6T1' header). Returns false on a bad header.
bool k64_tex_from_blob(k64_tex_t *t, const void *blob);
u32  k64_tex_tmem_bytes(const k64_tex_t *t);

enum { K64_TEX_CLAMP = 0, K64_TEX_WRAP = 1, K64_TEX_MIRROR = 2 };

// Load a whole texture into TMEM at `tmem` (bytes) and describe it on render tile `tile`.
// Emits SYNC_LOAD/SYNC_TILE only when the previous primitive could still be using TMEM.
void k64_rdp_load_tex(u32 tile, u32 tmem, const k64_tex_t *t, u32 wrap_s, u32 wrap_t);
// The same load as raw RDP commands for a kgfx list (k64_kgfx_rdp), led by SYNC_PIPE,
// SYNC_LOAD and SYNC_TILE: writes at most K64_TEX_LOAD_CMDS words to `out`, returns the
// count. A list that loads TMEM this way leaves k64_rdp_load_tex's residency tracking stale:
// call k64_tex_tmem_forget() after its k64_kgfx_wait().
#define K64_TEX_LOAD_CMDS 16
// Writes the load described above into `out`; returns the word count.
u32  k64_tex_load_cmds(u64 *out, u32 tile, u32 tmem, const k64_tex_t *t, u32 wrap_s, u32 wrap_t);
// Like k64_tex_load_cmds, but loads only mip level `level` of the chain and describes it on `tile`
// with the S/T shift = level: the tile then takes the coordinates of level 0 (a mesh baked for the
// full-size texture draws unchanged with a smaller level). For a draw that picks its level itself
// (no RDP LOD), e.g. because TEXEL1 is taken by a second texture on tile + 1. Writes at most
// K64_TEX_LOAD_CMDS words.
u32  k64_tex_load_cmds_level(u64 *out, u32 tile, u32 tmem, const k64_tex_t *t, u32 level, u32 wrap_s, u32 wrap_t);
// Forgets which textures k64_rdp_load_tex thinks are in TMEM, so the next load really loads.
void k64_tex_tmem_forget(void);

// Load the w x h texel chunk at (x0, y0) of a texture (level 0) into TMEM at `tmem` and describe
// it on render tile `tile`, clamped, with the chunk's top-left texel as (0, 0): for textures
// bigger than TMEM (k64_2d_blit chunks them). x0 must be a multiple of 16; k64_tex_sub_fits
// tells whether w x h fits (4 KB, CI 2 KB, RGBA32/YUV16 2 KB per half). Always emits the load.
bool k64_tex_sub_fits(const k64_tex_t *t, u32 w, u32 h);
void k64_rdp_load_tex_sub(u32 tile, u32 tmem, const k64_tex_t *t, u32 x0, u32 y0, u32 w, u32 h);
#define K64_TEX_SUB_CMDS 15
// The same chunk load as raw RDP commands for a kgfx list (k64_kgfx_rdp), led by SYNC_LOAD and
// SYNC_TILE: writes at most K64_TEX_SUB_CMDS words to `out`, returns the count. Call
// k64_tex_tmem_forget() after the list's k64_kgfx_wait().
u32 k64_tex_sub_cmds(u64 *out, u32 tile, u32 tmem, const k64_tex_t *t, u32 x0, u32 y0, u32 w, u32 h);

// Rectangles drawn with the texture on `tile`. Pixel coordinates; works in copy mode
// (4 px/clk, no filtering/blending) and 1/2-cycle modes (scaled, filtered, combined).
void k64_rdp_tex_rect(u32 tile, int x, int y, int w, int h, int s, int t, int scale_q10x, int scale_q10y);
K64_INLINE void k64_rdp_sprite(u32 tile, int x, int y, int w, int h) {
  k64_rdp_tex_rect(tile, x, y, w, h, 0, 0, 1 << 10, 1 << 10);
}

// ---- debug/HUD text (font8x8 as an I4 texture, drawn with tex rects) -----------------
void k64_text_init(void);
// Draws in 1-cycle mode: color = prim, alpha = font texel. Changes other-modes/combine.
void k64_text_draw(int x, int y, u32 rgba, const char *s);
void k64_text_printf(int x, int y, u32 rgba, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
