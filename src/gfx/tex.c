// kestrel64-sdk — texture blobs, TMEM loads, textured rectangles, HUD text.
#include <k64/tex.h>
#include <k64/cpu.h>
#include <k64/mem.h>
#include <k64/debug.h>
#include "glyphs.h"
#include <stdarg.h>

#define LOAD_TILE 7
#define TLUT_TILE 6

// TMEM residency: skip re-uploading a texture that is already there (sprites/text batches).
// One entry per tile slot (tile & 3): the source pointer, TMEM address and TMEM byte range last loaded there.
static struct { const void *pixels; u32 tmem, bytes; } tmem_cache[4];
// The palette (TLUT address and entry count) the CI loads left in TMEM: it is shared by every slot, so a resident
// CI texture is only skipped while its own palette is the one there (same texels, other palette: reload).
static const void *tlut_loaded;
static u32 tlut_loaded_n;
// Last SET_TILE / SET_TILE_SIZE the CPU stream gave each render tile (0 = unknown). A resident
// texture whose tile words are all unchanged costs nothing: no SYNC_TILE, no tile commands.
static u64 tile_cache[8][2];
static void tile_cache_forget(void) { __builtin_memset(tile_cache, 0, sizeof tile_cache); }

// Big-endian readers for the blob header.
static u32 rd32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static u16 rd16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }

bool k64_tex_from_blob(k64_tex_t *t, const void *blob) {
  const u8 *b = blob;
  if (rd32(b) != 0x4B365431) return false;              // 'K6T1'
  t->width = rd16(b + 4); t->height = rd16(b + 6);
  t->fmt = b[8]; t->siz = b[9]; t->tlut_count = (u16)(b[10] * 16); t->flags = b[11];
  t->line_bytes = rd16(b + 12);
  t->levels = (u8)(rd16(b + 14) ? rd16(b + 14) : 1);   // 0 in blobs baked without --mips
  // RGBA32 and YUV16 are split across the two TMEM halves (red/green or UV low, blue/alpha
  // or Y high, n64brew "TMEM"): the tile line counts 64-bit words of one half.
  t->tmem_line = (u16)(t->line_bytes / (k64_tex_split(t) ? 16 : 8));
  u32 pix_size = rd32(b + 16);
  t->pixels = b + 32;
  // The TLUT follows the pixel data, 8-byte aligned.
  t->tlut = t->tlut_count ? (const u16*)(b + 32 + ((pix_size + 7) & ~7u)) : 0;
  return true;
}

// Geometry of mip level i: size, RDRAM line (bytes, padded like the baker: 8, or 16 split),
// TMEM line (64-bit words, per half when split), byte offset of the level in RDRAM and in
// TMEM (within one half when split). Level 0 is the texture's own fields.
typedef struct { u32 w, h, line, tline, roff, toff; } level_t;
static level_t level_geom(const k64_tex_t *t, u32 i) {
  u32 bits = t->siz == K64_SIZ_4 ? 4 : t->siz == K64_SIZ_8 ? 8 : t->siz == K64_SIZ_16 ? 16 : 32;
  u32 al = k64_tex_split(t) ? 16 : 8;
  level_t l = { t->width, t->height, t->line_bytes, t->tmem_line, 0, 0 };
  for (u32 k = 0; k < i; k++) {
    l.roff += l.line * l.h;
    l.toff += l.tline * 8 * l.h;
    l.w = l.w > 1 ? l.w >> 1 : 1;
    l.h = l.h > 1 ? l.h >> 1 : 1;
    l.line = (l.w * bits / 8 + (l.w * bits % 8 != 0) + al - 1) & ~(al - 1);
    l.tline = l.line / al;
  }
  return l;
}

u32 k64_tex_tmem_bytes(const k64_tex_t *t) {
  u32 n = k64_tex_levels(t);
  level_t l = level_geom(t, n - 1);                       // last level: toff + its size
  return (l.toff + l.tline * 8 * l.h) * (k64_tex_split(t) ? 2 : 1);
}

// Smallest n with 2^n >= v: the tile mask field for a power-of-two repeat size.
static u32 log2_ceil(u32 v) { u32 n = 0; while ((1u << n) < v) n++; return n; }

// Fence before a TMEM load: a pending load is closed with SYNC_LOAD first. No-op if none is pending.
static void sync_for_load(void) {
  k64_rdp_pipe_guard();
  if (k64_rdps.load_pending) {
    k64_rdp_put(k64_rdpc_sync_load());
    k64_rdps.load_pending = false;
    k64_rdps.stat_syncs_load++;
  }
}
// Fence before a tile descriptor changes under queued primitives (SYNC_TILE), when one is pending.
static void sync_for_tile(void) {
  if (k64_rdps.tile_pending) {
    k64_rdp_put(k64_rdpc_sync_tile());
    k64_rdps.tile_pending = false;
    k64_rdps.stat_syncs_tile++;
  }
}

// Tile the palette goes through: not LOAD_TILE, so the texels can describe LOAD_TILE right after
// the TLUT load with no SYNC_TILE. Only when the render tiles (rt, one per level) leave it free.
static u32 tlut_tile(u32 rt, u32 levels) { return rt + levels <= TLUT_TILE ? TLUT_TILE : LOAD_TILE; }

// TMEM load of the whole texture (TLUT first for CI) through LOAD_TILE; rt = its first render tile.
static u32 cmds_load(u64 *o, u32 rt, u32 tmem, const k64_tex_t *t) {
  u32 n = 0;
  u32 tt = tlut_tile(rt, k64_tex_levels(t));
  bool held = t->tlut_count && tt == LOAD_TILE;          // the TLUT load still holds LOAD_TILE
  // CI palette first, before the texels.
  if (t->tlut_count) {
    tlut_loaded = t->tlut; tlut_loaded_n = t->tlut_count;
    o[n++] = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(t->tlut));
    o[n++] = k64_rdpc_set_tile(0, 0, 0, 0x100, tt, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    o[n++] = k64_rdpc_sync_load();                       // libultra: LoadSync between SetTile and the load
    o[n++] = k64_rdpc_load_tlut(tt, 0, t->tlut_count - 1);
    // The palette load (256 words, replicated 4x in TMEM) is still in flight when the next
    // SET_TEX_IMAGE arrives: on hardware it then reads the texels' address (garbage colours);
    // emulators finish a load at once. libultra closes every load with a PipeSync.
    o[n++] = k64_rdpc_sync_pipe();
  }
  // Pre-swapped single level: the bytes go to TMEM as they are, loaded as 16-bit texels.
  if ((t->flags & K64_TEX_BLOCK) && k64_tex_levels(t) == 1) {
    if (held) o[n++] = k64_rdpc_sync_tile();
    o[n++] = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(t->pixels));
    o[n++] = k64_rdpc_set_tile(K64_FMT_RGBA, K64_SIZ_16, 0, tmem / 8, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    o[n++] = k64_rdpc_sync_load();
    o[n++] = k64_rdpc_load_block(LOAD_TILE, 0, 0, (u32)t->line_bytes * t->height / 2, 0);
    o[n++] = k64_rdpc_sync_pipe();                       // libultra: PipeSync before the render SetTile
    return n;
  }
  // 4-bit textures load as 8-bit rows of half the width (the RDP can't load 4b directly).
  u32 ldsiz = t->siz == K64_SIZ_4 ? K64_SIZ_8 : t->siz;
  u32 bpt = ldsiz == K64_SIZ_8 ? 1 : ldsiz == K64_SIZ_16 ? 2 : 4;
  for (u32 i = 0; i < k64_tex_levels(t); i++) {          // each mip level, back to back in TMEM
    level_t l = level_geom(t, i);
    u32 ldw = l.line / bpt;                              // texels per RDRAM row (padded)
    // The previous load (TLUT or mip level) may still be in the pipeline reading the load
    // tile: on hardware re-describing it without SYNC_TILE corrupts that load (emulators
    // ignore syncs, so only the console showed the garbage in the far mip levels).
    if (i > 0 || held) o[n++] = k64_rdpc_sync_tile();
    // Contiguous level (RDRAM rows padded exactly like the TMEM lines): one LOAD_BLOCK, which
    // costs ~1/2.5 of LOAD_TILE. The RDP word-swaps the odd rows itself when dxt is set
    // (dxt = 2048 / words per row, rounded up): exact when each row start lands on its word,
    // i.e. (rows - 1) * (words * dxt - 2048) < dxt (always for power-of-two rows). 4 / 8-bit
    // load as 16-bit texels; RGBA32 as 32-bit (the RDP splits it); YUV stays on LOAD_TILE.
    u32 split = k64_tex_split(t) ? 2 : 1, wpl = l.line / 8;
    u32 bsiz = t->siz == K64_SIZ_32 ? K64_SIZ_32 : K64_SIZ_16, bbpt = bsiz == K64_SIZ_32 ? 4 : 2;
    u32 texels = l.line * l.h / bbpt, dxt = wpl ? (2048 + wpl - 1) / wpl : 0;
    if (t->fmt != K64_FMT_YUV && wpl && l.line == l.tline * 8 * split && texels <= 2048 &&
        (l.h - 1) * (wpl * dxt - 2048) < dxt) {
      o[n++] = k64_rdpc_tex_image(t->fmt == K64_FMT_CI ? K64_FMT_CI : t->fmt, bsiz, 1,
                                  K64_PHYS((const u8 *)t->pixels + l.roff));
      o[n++] = k64_rdpc_set_tile(t->fmt, bsiz, 0, (tmem + l.toff) / 8, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0);
      o[n++] = k64_rdpc_sync_load();
      o[n++] = k64_rdpc_load_block(LOAD_TILE, 0, 0, texels, dxt);
      o[n++] = k64_rdpc_sync_pipe();
      continue;
    }
    o[n++] = k64_rdpc_tex_image(t->fmt == K64_FMT_CI ? K64_FMT_CI : t->fmt, ldsiz, ldw,
                                K64_PHYS((const u8 *)t->pixels + l.roff));
    o[n++] = k64_rdpc_set_tile(t->fmt, ldsiz, l.tline, (tmem + l.toff) / 8, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    // Whole-level load: the lower-right corner in 10.2 fixed (texel and row counts times 4).
    o[n++] = k64_rdpc_sync_load();
    o[n++] = k64_rdpc_load_tile(LOAD_TILE, 0, 0, (ldw - 1) * 4, (l.h - 1) * 4);
    o[n++] = k64_rdpc_sync_pipe();
  }
  return n;
}

// Render tile description: the tile's format, TMEM address, wrap and size. No TMEM traffic.
static u32 cmds_tile(u64 *o, u32 tile, u32 tmem, const k64_tex_t *t, u32 wrap_s, u32 wrap_t) {
  u32 ms = wrap_s == K64_TEX_MIRROR, mt = wrap_t == K64_TEX_MIRROR;
  u32 cs = wrap_s == K64_TEX_CLAMP,  ct = wrap_t == K64_TEX_CLAMP;
  u32 n = 0;
  for (u32 i = 0; i < k64_tex_levels(t); i++) {          // level i on tile + i, shifted down by i
    level_t l = level_geom(t, i);
    // Masks are log2 of the repeat size; a clamped axis uses mask 0 (no repeat).
    u32 masks = cs ? 0 : log2_ceil(l.w), maskt = ct ? 0 : log2_ceil(l.h);
    o[n++] = k64_rdpc_set_tile(t->fmt, t->siz, l.tline, (tmem + l.toff) / 8, tile + i, 0, ct, mt, maskt, i, cs, ms, masks, i);
    o[n++] = k64_rdpc_tile_size(tile + i, 0, 0, (l.w - 1) * 4, (l.h - 1) * 4);
  }
  return n;
}

u32 k64_tex_load_cmds_level(u64 *out, u32 tile, u32 tmem, const k64_tex_t *t, u32 level, u32 wrap_s, u32 wrap_t) {
  level_t l = level_geom(t, level);
  k64_tex_t v = *t;                                      // the level alone, as a one-level texture
  v.width = (u16)l.w; v.height = (u16)l.h; v.line_bytes = (u16)l.line; v.tmem_line = (u16)l.tline;
  v.pixels = (const u8 *)t->pixels + l.roff; v.levels = 1; v.flags &= ~K64_TEX_BLOCK;
  u32 n = 0;
  out[n++] = k64_rdpc_sync_pipe();
  out[n++] = k64_rdpc_sync_load();
  out[n++] = k64_rdpc_sync_tile();
  n += cmds_load(out + n, tile, tmem, &v);
  u32 cs = wrap_s == K64_TEX_CLAMP, ct = wrap_t == K64_TEX_CLAMP;
  u32 ms = wrap_s == K64_TEX_MIRROR, mt = wrap_t == K64_TEX_MIRROR;
  out[n++] = k64_rdpc_set_tile(v.fmt, v.siz, l.tline, tmem / 8, tile, 0, ct, mt, ct ? 0 : log2_ceil(l.h), level,
                               cs, ms, cs ? 0 : log2_ceil(l.w), level);
  out[n++] = k64_rdpc_tile_size(tile, 0, 0, (l.w - 1) * 4, (l.h - 1) * 4);
  return n;
}

void k64_rdp_load_tex(u32 tile, u32 tmem, const k64_tex_t *t, u32 wrap_s, u32 wrap_t) {
  u64 c[K64_TEX_LOAD_CMDS_MIP];
  u32 n = 0;
  u32 slot = tile & 3;
  // Resident: this slot already holds the same source at the same TMEM address.
  bool resident = tmem_cache[slot].pixels == t->pixels && tmem_cache[slot].tmem == tmem &&
                  (!t->tlut_count || (tlut_loaded == t->tlut && tlut_loaded_n == t->tlut_count));
  if (!resident) {
    // Any cached entry overlapping this TMEM range is now stale.
    // (RGBA32/YUV16 also fill the same range of the high half: count everything up to the end.)
    u32 bytes = k64_tex_split(t) ? 4096 - tmem : k64_tex_tmem_bytes(t);
    for (int i = 0; i < 4; i++)
      if (tmem_cache[i].pixels && tmem_cache[i].tmem < tmem + bytes && tmem < tmem_cache[i].tmem + tmem_cache[i].bytes)
        tmem_cache[i].pixels = 0;
    sync_for_load();
    sync_for_tile();
    n = cmds_load(c, tile, tmem, t);
    tile_cache[LOAD_TILE][0] = 0;                        // the load re-describes LOAD_TILE
    tile_cache[TLUT_TILE][0] = 0;                        // and the palette's
    tmem_cache[slot].pixels = t->pixels; tmem_cache[slot].tmem = tmem; tmem_cache[slot].bytes = bytes;
    n += cmds_tile(c + n, tile, tmem, t, wrap_s, wrap_t);
  } else {
    // Already resident: only the tile descriptors that differ change (pairs: SET_TILE, SIZE).
    u32 nt = cmds_tile(c, tile, tmem, t, wrap_s, wrap_t);
    bool same = true;
    for (u32 i = 0; i + 1 < nt; i += 2) {
      u32 ti = (u32)(c[i] >> 24) & 7;
      same &= tile_cache[ti][0] == c[i] && tile_cache[ti][1] == c[i + 1];
    }
    if (same) return;
    sync_for_tile();
    n = nt;
  }
  for (u32 i = 0; i + 1 < n; i++)                       // remember what each render tile holds
    if ((c[i] >> 56 & 0x3F) == 0x35 && (c[i + 1] >> 56 & 0x3F) == 0x32 && ((c[i] >> 24) & 7) != LOAD_TILE) {
      tile_cache[(c[i] >> 24) & 7][0] = c[i]; tile_cache[(c[i] >> 24) & 7][1] = c[i + 1];
    }
  for (u32 i = 0; i < n; i++) k64_rdp_put(c[i]);
}

bool k64_tex_sub_fits(const k64_tex_t *t, u32 w, u32 h) {
  u32 bits = t->siz == K64_SIZ_4 ? 4 : t->siz == K64_SIZ_8 ? 8 : t->siz == K64_SIZ_16 ? 16 : 32;
  u32 al = k64_tex_split(t) ? 16 : 8;
  u32 line = (w * bits / 8 + (w * bits % 8 != 0) + al - 1) & ~(al - 1);
  u32 budget = k64_tex_split(t) ? 2048 : t->tlut_count ? 2048 : 4096;   // per half when split
  return line / (al == 16 ? 2 : 1) * h <= budget;
}

// The commands of a chunk load, without the leading syncs: TLUT, load, render tile and its size.
static u32 sub_cmds(u64 *c, u32 tile, u32 tmem, const k64_tex_t *t, u32 x0, u32 y0, u32 w, u32 h) {
  u32 n = 0;
  u32 bits = t->siz == K64_SIZ_4 ? 4 : t->siz == K64_SIZ_8 ? 8 : t->siz == K64_SIZ_16 ? 16 : 32;
  u32 al = k64_tex_split(t) ? 16 : 8;
  u32 line = (w * bits / 8 + (w * bits % 8 != 0) + al - 1) & ~(al - 1);   // chunk row, bytes
  u32 tline = line / al;
  u32 ldsiz = t->siz == K64_SIZ_4 ? K64_SIZ_8 : t->siz;
  u32 bpt = ldsiz == K64_SIZ_8 ? 1 : ldsiz == K64_SIZ_16 ? 2 : 4;
  K64_ASSERT((x0 & 15) == 0 && w && h);
  if (t->tlut_count) {
    tlut_loaded = t->tlut; tlut_loaded_n = t->tlut_count;
    c[n++] = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(t->tlut));
    u32 tt = tlut_tile(tile, 1);
    c[n++] = k64_rdpc_set_tile(0, 0, 0, 0x100, tt, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    c[n++] = k64_rdpc_sync_load();
    c[n++] = k64_rdpc_load_tlut(tt, 0, t->tlut_count - 1);
    c[n++] = k64_rdpc_sync_pipe();
    if (tt == LOAD_TILE) c[n++] = k64_rdpc_sync_tile();  // the TLUT load still holds the load tile
  }
  // The texture's RDRAM row stride, the image base moved to the chunk's corner: the chunk's
  // texel (0, 0) lands at `tmem`, so the render tile needs no origin offset.
  c[n++] = k64_rdpc_tex_image(t->fmt, ldsiz, t->line_bytes / bpt,
                              K64_PHYS((const u8 *)t->pixels + y0 * t->line_bytes + x0 * bits / 8));
  c[n++] = k64_rdpc_set_tile(t->fmt, ldsiz, tline, tmem / 8, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  c[n++] = k64_rdpc_sync_load();
  c[n++] = k64_rdpc_load_tile(LOAD_TILE, 0, 0, (line / bpt - 1) * 4, (h - 1) * 4);
  c[n++] = k64_rdpc_sync_pipe();
  // Render tile: clamped on both axes to the chunk.
  c[n++] = k64_rdpc_set_tile(t->fmt, t->siz, tline, tmem / 8, tile, 0, 1, 0, 0, 0, 1, 0, 0, 0);
  c[n++] = k64_rdpc_tile_size(tile, 0, 0, (w - 1) * 4, (h - 1) * 4);
  return n;
}

void k64_rdp_load_tex_sub(u32 tile, u32 tmem, const k64_tex_t *t, u32 x0, u32 y0, u32 w, u32 h) {
  u64 c[K64_TEX_SUB_CMDS];
  for (int i = 0; i < 4; i++) tmem_cache[i].pixels = 0;                   // TMEM no longer matches
  tile_cache_forget();
  sync_for_load();
  sync_for_tile();
  u32 n = sub_cmds(c, tile, tmem, t, x0, y0, w, h);
  for (u32 i = 0; i < n; i++) k64_rdp_put(c[i]);
}

u32 k64_tex_sub_cmds(u64 *out, u32 tile, u32 tmem, const k64_tex_t *t, u32 x0, u32 y0, u32 w, u32 h) {
  out[0] = k64_rdpc_sync_load();
  out[1] = k64_rdpc_sync_tile();
  return 2 + sub_cmds(out + 2, tile, tmem, t, x0, y0, w, h);
}

u32 k64_tex_load_cmds(u64 *out, u32 tile, u32 tmem, const k64_tex_t *t, u32 wrap_s, u32 wrap_t) {
  u32 n = 0;
  out[n++] = k64_rdpc_sync_pipe();
  out[n++] = k64_rdpc_sync_load();
  out[n++] = k64_rdpc_sync_tile();
  n += cmds_load(out + n, tile, tmem, t);
  n += cmds_tile(out + n, tile, tmem, t, wrap_s, wrap_t);
  return n;
}

// ---- high-resolution modes (tex.h k64_hq_t) -----------------------------------------------
bool k64_hq_from_blob(k64_hq_t *h, const void *blob) {
  const u8 *b = blob;
  if (rd32(b) != 0x4B364851) return false;               // 'K6HQ'
  h->mode = b[4]; h->ntex = b[5]; h->param = b[6];
  h->width = rd16(b + 8); h->height = rd16(b + 10);
  h->psnr_x100 = rd16(b + 12); h->tmem_bytes = rd16(b + 14);
  h->cols = b[16]; h->rows = b[17]; h->cell = b[18];
  h->prim_rgba = rd32(b + 20);
  h->extra_len = rd32(b + 24);
  h->extra = b + 32;
  if (h->ntex < 1 || h->ntex > 2) return false;
  const u8 *p = b + 32 + ((h->extra_len + 7) & ~7u);     // each texture: u32 size, pad, K6T1 blob
  for (u32 i = 0; i < h->ntex; i++) {
    u32 len = rd32(p);
    if (!k64_tex_from_blob(&h->tex[i], p + 8)) return false;
    p += 8 + ((len + 7) & ~7u);
    u32 sx = 0, sy = 0;
    while (((u32)h->tex[i].width << sx) < h->width) sx++;
    while (((u32)h->tex[i].height << sy) < h->height) sy++;
    h->shift_s[i] = (u8)sx; h->shift_t[i] = (u8)sy;
  }
  return true;
}

// Bytes of TMEM a texture's texels take (8-byte lines, no TLUT).
static u32 hq_texel_bytes(const k64_tex_t *t) { return (t->line_bytes * t->height + 7) & ~7u; }

u32 k64_hq_load_cmds(u64 *out, u32 tile, u32 tmem, const k64_hq_t *h, u32 wrap) {
  u32 n = 0, at[2];
  out[n++] = k64_rdpc_sync_pipe();
  out[n++] = k64_rdpc_sync_load();
  out[n++] = k64_rdpc_sync_tile();
  at[0] = tmem;
  at[1] = tmem + hq_texel_bytes(&h->tex[0]);
  for (u32 i = 0; i < h->ntex; i++) {                    // the second load re-describes the same tiles
    if (i) out[n++] = k64_rdpc_sync_tile();
    n += cmds_load(out + n, tile + i, at[i], &h->tex[i]);
  }
  u32 ms = wrap == K64_TEX_MIRROR, cl = wrap == K64_TEX_CLAMP;
  for (u32 i = 0; i < h->ntex; i++) {
    const k64_tex_t *t = &h->tex[i];
    u32 masks = cl ? 0 : log2_ceil(t->width), maskt = cl ? 0 : log2_ceil(t->height);
    out[n++] = k64_rdpc_set_tile(t->fmt, t->siz, t->tmem_line, at[i] / 8, tile + i, 0, cl, ms, maskt, h->shift_t[i],
                                 cl, ms, masks, h->shift_s[i]);
    out[n++] = k64_rdpc_tile_size(tile + i, 0, 0, (t->width - 1) * 4, (t->height - 1) * 4);
  }
  return n;
}

u32 k64_hq_region_cmds(u64 *out, u32 tile, u32 tmem, const k64_hq_t *h, u32 r) {
  const k64_tex_t *t = &h->tex[0];
  u32 rw = t->width / h->cols, rh = t->height / h->rows;
  u32 x0 = (r % h->cols) * rw, y0 = (r / h->cols) * rh;
  out[0] = k64_rdpc_sync_tile();
  // The RDP subtracts the tile's SL/TL from s/t before addressing TMEM, so the tile starts at the
  // region's first texel: shift its TMEM address by the same amount (CI4: 2 texels per byte).
  u32 org = tmem + y0 * t->tmem_line * 8 + x0 / 2;
  out[1] = k64_rdpc_set_tile(t->fmt, t->siz, t->tmem_line, org / 8, tile, r, 1, 0, 0, 0, 1, 0, 0, 0);
  out[2] = k64_rdpc_tile_size(tile, x0 * 4, y0 * 4, (x0 + rw - 1) * 4, (y0 + rh - 1) * 4);
  return 3;
}

// Right shift field of a tile: 0..10 shifts down, 11..15 shifts up by 16 - n.
static u32 shift_field(int s) { return s >= 0 ? (u32)s : (u32)(16 + s); }

u32 k64_lm_load_cmds(u64 *o, u32 tile, u32 tmem, u32 pal, const k64_tex_t *t, int shift_s, int shift_t) {
  u32 n = 0;
  if (!t->tlut_count) {                                // RGBA16 page (k64world --lm-duo): no palette
    u32 ln = t->line_bytes / 8;
    o[n++] = k64_rdpc_sync_tile();
    o[n++] = k64_rdpc_tex_image(t->fmt, t->siz, t->width, K64_PHYS(t->pixels));
    o[n++] = k64_rdpc_set_tile(t->fmt, t->siz, ln, tmem / 8, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    o[n++] = k64_rdpc_sync_load();
    o[n++] = k64_rdpc_load_tile(LOAD_TILE, 0, 0, (t->width - 1) * 4, (t->height - 1) * 4);
    o[n++] = k64_rdpc_sync_pipe();
    o[n++] = k64_rdpc_set_tile(t->fmt, t->siz, ln, tmem / 8, tile, 0, 0, 0, log2_ceil(t->height),
                               shift_field(shift_t), 0, 0, log2_ceil(t->width), shift_field(shift_s));
    o[n++] = k64_rdpc_tile_size(tile, 0, 0, (t->width - 1) * 4, (t->height - 1) * 4);
    return n;
  }
  o[n++] = k64_rdpc_sync_tile();
  tlut_loaded = 0;                                     // bank `pal` may be the one a resident CI4 texture uses
  // palette: 16 entries, quadrupled by the load, in bank `pal` of the CI4 palette area
  o[n++] = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(t->tlut));
  o[n++] = k64_rdpc_set_tile(0, 0, 0, 0x100 + 0x10 * pal, TLUT_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  o[n++] = k64_rdpc_sync_load();
  o[n++] = k64_rdpc_load_tlut(TLUT_TILE, 0, 15);
  o[n++] = k64_rdpc_sync_pipe();
  // texels: CI4 rows load as 8-bit rows of half the width
  u32 ldw = t->line_bytes, tline = t->line_bytes / 8;
  o[n++] = k64_rdpc_tex_image(K64_FMT_CI, K64_SIZ_8, ldw, K64_PHYS(t->pixels));
  o[n++] = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_8, tline, tmem / 8, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  o[n++] = k64_rdpc_sync_load();
  o[n++] = k64_rdpc_load_tile(LOAD_TILE, 0, 0, (ldw - 1) * 4, (t->height - 1) * 4);
  o[n++] = k64_rdpc_sync_pipe();
  o[n++] = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_4, tline, tmem / 8, tile, pal, 0, 0, log2_ceil(t->height),
                             shift_field(shift_t), 0, 0, log2_ceil(t->width), shift_field(shift_s));
  o[n++] = k64_rdpc_tile_size(tile, 0, 0, (t->width - 1) * 4, (t->height - 1) * 4);
  return n;
}

u64 k64_lm_offset_cmd(u32 tile, u32 sl4, u32 tl4) {
  return k64_rdpc_tile_size(tile, sl4, tl4, sl4 + 4, tl4 + 4);
}

void k64_tex_tmem_forget(void) {
  tlut_loaded = 0;
  for (int i = 0; i < 4; i++) tmem_cache[i].pixels = 0;
  tile_cache_forget();
}

void k64_rdp_tex_rect(u32 tile, int x, int y, int w, int h, int s, int t, int dsdx, int dtdy) {
  bool copy = k64_rdp_mode_is_copyfill();
  int s5 = s << 5, t5 = t << 5;                          // s10.5
  if (x < 0) { s5 += (-x * dsdx) >> 5; w += x; x = 0; }
  if (y < 0) { t5 += (-y * dtdy) >> 5; h += y; y = 0; }
  if (w <= 0 || h <= 0) return;
  int x1 = (x + w) * 4, y1 = (y + h) * 4;
  if (copy) { x1 -= 4; y1 -= 4; dsdx *= 4; }            // copy: inclusive end, 4 texels/clk
  k64_rdp_put2(k64_rdpc_tex_rect0(tile, x * 4, y * 4, x1, y1), k64_rdpc_tex_rect1(s5, t5, dsdx, dtdy));
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  k64_rdps.stat_prims++;
}

// ---- text ---------------------------------------------------------------------------
extern const u8 k64_font8x8[96][8];
// Built by k64_text_init: the 128x48 I4 font sheet and its descriptor.
static k64_tex_t font_tex;
static u8 *font_pixels;

void k64_text_init(void) {
  // 16x6 glyphs of 8x8 -> 128x48 I4 = 3 KB (fits TMEM with room for nothing else: fine,
  // text is drawn as a batch).
  const u32 W = 128, H = 48, line = W / 2;
  font_pixels = k64_mem_alloc(K64_ZONE_TEX, line * H, 64);
  for (u32 c = 0; c < 96; c++) {
    u32 gx = (c % 16) * 8, gy = (c / 16) * 8;
    for (u32 r = 0; r < 8; r++) for (u32 b = 0; b < 8; b += 2) {
      u8 g = k64_font8x8[c][r];
      u8 hi = (g >> b) & 1 ? 0xF : 0, lo = (g >> (b + 1)) & 1 ? 0xF : 0;
      font_pixels[(gy + r) * line + (gx + b) / 2] = (u8)((hi << 4) | lo);
    }
  }
  k64_dcache_writeback(font_pixels, line * H);
  font_tex = (k64_tex_t){ .width = W, .height = H, .fmt = K64_FMT_I, .siz = K64_SIZ_4,
                          .line_bytes = line, .tmem_line = line / 8, .pixels = font_pixels };
}

#define TEXT_OM (K64_OM_BASE | K64_OM_CYCLE_1 | K64_OM_ALPHA_COMPARE | \
                 K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, 0,0,0,0))
// Colour is the primitive colour; alpha is the font texel (I4 intensity), i.e. the glyph coverage.
#define TEXT_CC K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_ZERO,CA_ZERO,CA_ZERO,CA_TEX0)
#define TEXT_THRESHOLD 0x00000080                        // alpha-compare threshold

// k64_text_draw into the kgfx list of k64_font_target.
static void text_list(int x, int y, u32 rgba, const char *s) {
  k64__glyphs_open(&font_tex, TEXT_OM, TEXT_CC, TEXT_THRESHOLD);
  int x0 = x;
  for (; *s; s++) {
    u8 c = (u8)*s;
    if (c == '\n') { y += 9; x = x0; continue; }
    if (c > 32 && c < 128) k64__glyphs_add(x, y, 8, 8, ((c - 32u) % 16) * 8, ((c - 32u) / 16) * 8, rgba);
    x += 8;
  }
  k64__glyphs_flush();
}

void k64_text_draw(int x, int y, u32 rgba, const char *s) {
  if (k64__glyphs_active()) { text_list(x, y, rgba, s); return; }
  k64_rdp_set_other_modes(TEXT_OM);
  k64_rdp_set_combine(TEXT_CC);
  k64_rdp_set_blend_color(TEXT_THRESHOLD);
  k64_rdp_set_prim_color(rgba);
  // Tile 3 holds the font for the whole batch; load_tex skips the upload while it is resident.
  k64_rdp_load_tex(3, 0, &font_tex, K64_TEX_CLAMP, K64_TEX_CLAMP);
  int x0 = x;
  for (; *s; s++) {
    u8 c = (u8)*s;
    if (c == '\n') { y += 9; x = x0; continue; }
    // Glyph g = c - 32 in the 16-column sheet; the space (32) and controls draw nothing.
    if (c > 32 && c < 128) {
      u32 g = c - 32;
      k64_rdp_tex_rect(3, x, y, 8, 8, (g % 16) * 8, (g / 16) * 8, 1 << 10, 1 << 10);
    }
    x += 8;
  }
}

void k64_text_printf(int x, int y, u32 rgba, const char *fmt, ...) {
  char buf[128];
  va_list ap; va_start(ap, fmt); k64_vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
  k64_text_draw(x, y, rgba, buf);
}
