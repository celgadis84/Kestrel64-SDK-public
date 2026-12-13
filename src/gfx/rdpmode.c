// kestrel64-sdk — RDP cycle types per object (include/k64/rdpmode.h).
#include <k64/rdpmode.h>

static const char *const names[K64_RM_COUNT] = { "1CYC FLAT", "1CYC GOURAUD", "1CYC TEXTURE", "2CYC FOG", "2CYC TRILINEAR" };
const char *k64_rmode_name(k64_rmode_t m) { return m < K64_RM_COUNT ? names[m] : "?"; }

static const k64_rmode_cfg_t cfgs[K64_RM_COUNT] = {
  [K64_RM_FLAT] = { K64_OM_1C_OPAQUE, K64_CC_PRIM, 0, false, false },
  [K64_RM_GOURAUD] = { K64_OM_1C_OPAQUE | K64_OM_ZBUF, K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, true, false },
  [K64_RM_TEX] = { K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR, K64_CC_TEX_SHADE,
                   K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX, true, false },
  [K64_RM_2C] = { K64_OM_2C_FOG_SHADE | K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR,
                  K64_CC_2C_TEX_SHADE, K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX, true, true },
  [K64_RM_MIP] = { K64_OM_2C_MIP | K64_OM_ZBUF, K64_CC_2C_MIP_SHADE, K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX, true, false },
};
const k64_rmode_cfg_t *k64_rmode_cfg(k64_rmode_t m) { return &cfgs[m]; }

u32 k64_rmode_cmds(u64 *out, k64_rmode_t m, u32 fog_rgba) {
  const k64_rmode_cfg_t *c = &cfgs[m];
  u32 n = 0;
  out[n++] = k64_rdpc_sync_pipe();
  out[n++] = k64_rdpc_other_modes(c->om);
  if (c->cc) out[n++] = k64_rdpc_combine(c->cc);
  if (c->fog) out[n++] = k64_rdpc_fog_color(fog_rgba);
  return n;
}

void k64_rmode_kgfx(k64_kgfx_list_t *l, u64 *cmds, k64_rmode_t m, u32 tile, u32 cull, u32 fog_rgba,
                    s32 fog_start, s32 fog_end) {
  u32 n = k64_rmode_cmds(cmds, m, fog_rgba);
  k64_dcache_writeback(cmds, n * 8);
  k64_kgfx_rdp(l, cmds, n * 8);
  k64_kgfx_geommode(l, cfgs[m].tri_flags, tile, cull);
  if (cfgs[m].fog) k64_kgfx_fog(l, fog_start, fog_end);
  else k64_kgfx_fog_off(l);
}

// ---- high-resolution texture modes ---------------------------------------------------------
k64_hq_cfg_t k64_hq_cfg(const k64_hq_t *h) {
  switch (h->mode) {
    case K64_HQ_SUB:    return (k64_hq_cfg_t){ K64_OM_2C_TEX, K64_CC_HQ_SUB_SHADE, K64_TRI_SHADE | K64_TRI_TEX, 1 };
    case K64_HQ_DETAIL: return (k64_hq_cfg_t){ K64_OM_2C_TEX | K64_OM_TEX_LOD | K64_OM_DETAIL_TEX, K64_CC_HQ_DETAIL_SHADE,
                                               K64_TRI_SHADE | K64_TRI_TEX, 2 };
    case K64_HQ_CI4R:   return (k64_hq_cfg_t){ K64_OM_1C_OPAQUE | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR | K64_OM_TLUT,
                                               K64_CC_TEX_SHADE, K64_TRI_SHADE | K64_TRI_TEX, 1 };
    default:            return (k64_hq_cfg_t){ K64_OM_1C_OPAQUE | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR,
                                               h->param ? K64_CC_HQ_LUM_SHADE : K64_CC_HQ_LUM_PRIM,
                                               (h->param ? K64_TRI_SHADE : 0) | K64_TRI_TEX, 1 };
  }
}

u32 k64_hq_cmds(u64 *out, const k64_hq_t *h) {
  k64_hq_cfg_t c = k64_hq_cfg(h);
  u32 n = 0;
  out[n++] = k64_rdpc_sync_pipe();
  out[n++] = k64_rdpc_other_modes(c.om);
  out[n++] = k64_rdpc_combine(c.cc);
  if (h->mode == K64_HQ_SUB) out[n++] = k64_rdpc_set_convert(0, 0, 0, 0, 0, 255);
  if (h->mode == K64_HQ_DETAIL) out[n++] = k64_rdpc_prim_color(0xFFFFFFFFu, 0, h->param);
  if (h->mode == K64_HQ_LUM && !h->param) out[n++] = k64_rdpc_prim_color(h->prim_rgba, 0, 0);
  return n;
}

static u32 log2_pow2(u32 v) { return 31 - (u32)__builtin_clz(v); }

static u32 emboss_cmds(u64 *out, const k64_tex_t *h, u32 tile, u32 tmem, u64 om_extra, u32 albedo, bool va) {
  K64_ASSERT((h->width & (h->width - 1)) == 0 && (h->height & (h->height - 1)) == 0 && tile < 7);
  bool col = h->siz == K64_SIZ_32;
  K64_ASSERT(col ? h->fmt == K64_FMT_RGBA : h->fmt == K64_FMT_I);
  u32 n = 0;
  out[n++] = k64_rdpc_sync_pipe();
  out[n++] = k64_rdpc_sync_tile();
  out[n++] = k64_rdpc_other_modes(K64_OM_2C_TEX | om_extra);
  out[n++] = k64_rdpc_combine(va ? (col ? K64_CC_EMBOSS_TEX_VA : K64_CC_EMBOSS_VA)
                                 : (col ? K64_CC_EMBOSS_TEX : K64_CC_EMBOSS));
  out[n++] = k64_rdpc_env_color(col ? K64_EMBOSS_BIAS : albedo);
  // Same TMEM and format as `tile`, always wrapping so the shifted copy repeats.
  out[n++] = k64_rdpc_set_tile(h->fmt, h->siz, h->tmem_line, tmem / 8, tile + 1, 0, 0, 0, log2_pow2(h->height), 0, 0, 0,
                               log2_pow2(h->width), 0);
  return n;
}

u32 k64_emboss_cmds(u64 *out, const k64_tex_t *h, u32 tile, u32 tmem, u64 om_extra, u32 albedo) {
  return emboss_cmds(out, h, tile, tmem, om_extra, albedo, false);
}

u32 k64_emboss_va_cmds(u64 *out, const k64_tex_t *h, u32 tile, u32 tmem, u64 om_extra, u32 albedo) {
  return emboss_cmds(out, h, tile, tmem, om_extra, albedo, true);
}

u32 k64_shine_cmds(u64 *out, const k64_tex_t *gloss, const k64_tex_t *env, u32 tile, u32 env_tmem, u32 env_shift) {
  K64_ASSERT(tile < 7 && env_shift < 10 && (env->width & (env->width - 1)) == 0 &&
             (env->height & (env->height - 1)) == 0);
  u32 n = k64_tex_load_cmds(out, tile, 0, gloss, K64_TEX_WRAP, K64_TEX_WRAP);
  u32 e = n;
  n += k64_tex_load_cmds(out + n, tile + 1, env_tmem, env, K64_TEX_WRAP, K64_TEX_WRAP);
  for (u32 i = e; i < n; i++)                       // SET_TILE of the env tile: shift s and t
    if ((u32)(out[i] >> 56 & 0x3F) == 0x35 && (u32)(out[i] >> 24 & 7) == tile + 1)
      out[i] |= (u64)(env_shift << 10 | env_shift);
  out[n++] = k64_rdpc_sync_pipe();
  out[n++] = k64_rdpc_other_modes(K64_OM_2C_SHINE);
  out[n++] = k64_rdpc_combine(K64_CC_SHINE);
  return n;
}

u32 k64_shine_face_cmds(u64 *out, const k64_tex_t *env, u32 tile, s32 es4, s32 et4, u32 rgba) {
  u32 sl = (u32)-es4 & (env->width * 4u - 1), tl = (u32)-et4 & (env->height * 4u - 1);
  out[0] = k64_rdpc_sync_tile();
  out[1] = k64_rdpc_tile_size(tile + 1, sl, tl, sl + (env->width - 1) * 4u, tl + (env->height - 1) * 4u);
  out[2] = k64_rdpc_prim_color(rgba, 0, 0);
  return 3;
}

u32 k64_shine_tg_cmds(u64 *out, const k64_tex_t *env, u32 tile, u32 rgba) {
  u32 n = k64_tex_load_cmds(out, tile, 0, env, K64_TEX_WRAP, K64_TEX_WRAP);
  out[n++] = k64_rdpc_sync_pipe();
  bool mix = env->fmt == K64_FMT_IA;
  out[n++] = k64_rdpc_other_modes(mix ? K64_OM_1C_SHINE_MIX : K64_OM_1C_SHINE_TG);
  out[n++] = k64_rdpc_combine(mix ? K64_CC_SHINE_MIX : K64_CC_SHINE_TG);
  out[n++] = k64_rdpc_prim_color(rgba, 0, 0);
  return n;
}

void k64_shine_env(u16 *out, k64_tex_t *tex, bool studio) {
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 32; x++) {
      float r, g, b;
      float fy = (y + 0.5f) / 32.f, fx = (x + 0.5f) / 32.f;
      if (studio) {
        r = g = b = 0.05f + 0.10f * fy;                         // dark room, a little lighter low
        for (int k = 0; k < 2; k++) {                           // two soft boxes
          float cx = k ? 0.72f : 0.22f, cy = k ? 0.30f : 0.22f, rr = k ? 0.13f : 0.10f;
          float dx = fx - cx, dy = fy - cy, d = (dx * dx + dy * dy) / (rr * rr);
          float l = d < 1.f ? 1.f - d * d * 0.6f : d < 2.f ? 0.4f * (2.f - d) : 0.f;
          r += l; g += l; b += l * 0.95f;
        }
        if (y >= 18 && y <= 19) { r += 0.7f; g += 0.75f; b += 0.8f; }   // a bright strip
      } else if (fy < 0.5f) {                                   // sky down to a bright horizon
        float h = fy * 2.f;
        r = 0.25f + 0.65f * h * h; g = 0.45f + 0.5f * h * h; b = 0.85f + 0.15f * h;
      } else {                                                  // dark ground
        float h = (fy - 0.5f) * 2.f;
        r = 0.22f - 0.15f * h; g = 0.20f - 0.14f * h; b = 0.18f - 0.12f * h;
      }
      int R = (int)(r * 255.f), G = (int)(g * 255.f), B = (int)(b * 255.f);
      out[y * 32 + x] = k64_rgba16((u8)(R > 255 ? 255 : R), (u8)(G > 255 ? 255 : G), (u8)(B > 255 ? 255 : B), 255);
    }
  *tex = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16, .line_bytes = 64,
                      .tmem_line = 8, .pixels = out };
}

void k64_shine_env_ia(u16 *out, k64_tex_t *tex, bool studio) {
  k64_shine_env(out, tex, studio);
  for (int i = 0; i < 32 * 32; i++) {
    u16 c = out[i];
    int r = (c >> 11) & 31, g = (c >> 6) & 31, b = (c >> 1) & 31;
    int m = r > g ? (r > b ? r : b) : (g > b ? g : b);           // brightest channel, 0..31
    int v = (m - 6) * 255 / 25;                                  // the dark room / ground floor -> 0
    v = v < 0 ? 0 : v > 255 ? 255 : v;
    out[i] = (u16)(v << 8 | v);
  }
  tex->fmt = K64_FMT_IA;
}

void k64_shine_gloss_i4(u8 *out, k64_tex_t *tex, const u8 *src, u32 w, u32 h, u8 lo, u8 hi) {
  K64_ASSERT(hi > lo && (w & 15) == 0);
  for (u32 i = 0; i < w * h; i += 2) {
    u32 q[2];
    for (u32 k = 0; k < 2; k++) {
      int v = ((int)src[i + k] - lo) * 15 / (hi - lo);
      q[k] = (u32)(v < 0 ? 0 : v > 15 ? 15 : v);
    }
    out[i / 2] = (u8)(q[0] << 4 | q[1]);
  }
  *tex = (k64_tex_t){ .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_I, .siz = K64_SIZ_4, .line_bytes = (u16)(w / 2),
                      .tmem_line = (u16)(w / 16), .pixels = out };
}

void k64_emboss_vertex_gain(k64_vtx_t *v, u32 n, k64_vec3_t light, u8 gain) {
  // packed 5.6.5 normal (k64_kgfx_pack_normal): signed fields, x and z / 15.5, y / 31.5
  float lx = light.x * (float)gain / 15.5f, ly = light.y * (float)gain / 31.5f, lz = light.z * (float)gain / 15.5f;
  for (u32 i = 0; i < n; i++) {
    u32 p = v[i].norm;
    s32 nx = (s32)(p << 16) >> 27, ny = (s32)(p << 21) >> 26, nz = (s32)(p << 27) >> 27;
    float d = (float)nx * lx + (float)ny * ly + (float)nz * lz;
    v[i].a = d <= 0.f ? 0 : d >= 255.f ? 255 : (u8)(d + 0.5f);
  }
}

void k64_emboss_bricks(u8 *out, k64_tex_t *tex, u32 w, u32 h, u32 bw, u32 bh, u32 bevel, bool stagger, u32 seed) {
  for (u32 y = 0; y < h; y++)
    for (u32 x = 0; x < w; x++) {
      u32 row = y / bh, bx = (x + (stagger && (row & 1) ? bw / 2 : 0)) % bw, by = y % bh;
      u32 dx = bx < bw - 1 - bx ? bx : bw - 1 - bx, dy = by < bh - 1 - by ? by : bh - 1 - by;
      u32 d = dx < dy ? dx : dy;                    // texels to the course edge
      int v = d >= bevel ? 210 : 40 + (int)(d * 170 / (bevel ? bevel : 1));
      seed = seed * 1103515245u + 12345u;
      v += (int)((seed >> 16) & 15) - 8;
      out[y * w + x] = (u8)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
  *tex = (k64_tex_t){ .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = (u16)w,
                      .tmem_line = (u16)(w / 8), .pixels = out };
}

void k64_emboss_rgba32(u32 *out, k64_tex_t *tex, const k64_tex_t *src, const u8 *height, bool invert) {
  K64_ASSERT(src->fmt == K64_FMT_RGBA && src->siz == K64_SIZ_16);
  u32 w = src->width, h = src->height, lo = 255, hi = 0;
  for (int pass = 0; pass < 2; pass++)
    for (u32 y = 0; y < h; y++) {
      const u16 *row = (const u16 *)((const u8 *)src->pixels + y * src->line_bytes);
      for (u32 x = 0; x < w; x++) {
        u32 c = row[x], r = (c >> 11 & 31) * 255 / 31, g = (c >> 6 & 31) * 255 / 31, b = (c >> 1 & 31) * 255 / 31;
        u32 lum = (r * 77 + g * 150 + b * 29) >> 8;
        if (pass == 0) { lo = lum < lo ? lum : lo; hi = lum > hi ? lum : hi; continue; }
        u32 a = height ? height[y * w + x] : (lum - lo) * 255 / (hi > lo ? hi - lo : 1);
        if (!height && invert) a = 255 - a;
        const u32 k = 256 * 256 / (256 + K64_EMBOSS_BIAS);
        out[y * w + x] = (r * k >> 8) << 24 | (g * k >> 8) << 16 | (b * k >> 8) << 8 | a;
      }
    }
  *tex = (k64_tex_t){ .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_32,
                      .line_bytes = (u16)(w * 4), .tmem_line = (u16)(w / 4), .pixels = out };
}

u32 k64_emboss_face_cmds(u64 *out, const k64_tex_t *h, u32 tile, s32 ds4, s32 dt4, u8 gain) {
  // TEX1 samples s - SL: SL = -ds (mod the wrap size) moves it by +ds.
  u32 sl = (u32)-ds4 & (h->width * 4u - 1), tl = (u32)-dt4 & (h->height * 4u - 1);
  out[0] = k64_rdpc_sync_tile();
  out[1] = k64_rdpc_tile_size(tile + 1, sl, tl, sl + (h->width - 1) * 4u, tl + (h->height - 1) * 4u);
  out[2] = k64_rdpc_prim_color((u32)gain * 0x01010101u, 0, 0);
  return 3;
}

void k64_hq_kgfx(k64_kgfx_list_t *l, u64 *cmds, const k64_hq_t *h, u32 tile, u32 tmem, u32 wrap, u32 cull) {
  u32 n = k64_hq_load_cmds(cmds, tile, tmem, h, wrap);
  n += k64_hq_cmds(cmds + n, h);
  k64_dcache_writeback(cmds, n * 8);
  k64_kgfx_rdp(l, cmds, n * 8);
  k64_hq_cfg_t c = k64_hq_cfg(h);
  k64_kgfx_geommode(l, c.tri_flags, tile | (c.levels > 1 ? K64_KGFX_LEVELS(c.levels) : 0), cull);
  k64_kgfx_fog_off(l);
}

// LSD radix sort of (key16, index), two 8-bit passes, stable.
void k64_sort_depth(u16 *order, const float *depth, u32 n) {
  static u16 key[K64_RMODE_MAX_OBJECTS], tmp[K64_RMODE_MAX_OBJECTS];
  K64_ASSERT(n <= K64_RMODE_MAX_OBJECTS);
  for (u32 i = 0; i < n; i++) {
    float d = depth[i] > 0.f ? depth[i] : 0.f;
    union { float f; u32 u; } v = { d };
    key[i] = (u16)(v.u >> 16);
    order[i] = (u16)i;
  }
  for (u32 pass = 0; pass < 2; pass++) {
    u32 sh = pass * 8, cnt[257] = { 0 };
    for (u32 i = 0; i < n; i++) cnt[((key[order[i]] >> sh) & 255) + 1]++;
    for (u32 i = 0; i < 256; i++) cnt[i + 1] += cnt[i];
    for (u32 i = 0; i < n; i++) tmp[cnt[(key[order[i]] >> sh) & 255]++] = order[i];
    for (u32 i = 0; i < n; i++) order[i] = tmp[i];
  }
}

void k64_rmode_batch(k64_rmode_batches_t *b, u16 *order, const float *depth, const u8 *mode, u32 n) {
  static u16 sorted[K64_RMODE_MAX_OBJECTS];
  k64_sort_depth(sorted, depth, n);                     // nearest first
  for (u32 m = 0; m < K64_RM_COUNT; m++) b->count[m] = 0;
  for (u32 i = 0; i < n; i++) b->count[mode[i]]++;
  u32 at = 0;
  for (u32 m = 0; m < K64_RM_COUNT; m++) { b->first[m] = (u16)at; at += b->count[m]; }
  u16 fill[K64_RM_COUNT];
  for (u32 m = 0; m < K64_RM_COUNT; m++) fill[m] = 0;
  for (u32 i = 0; i < n; i++) {
    u32 o = sorted[i], m = mode[o];
    // FLAT is drawn far to near: store it reversed
    u32 slot = m == K64_RM_FLAT ? b->count[m] - 1 - fill[m] : fill[m];
    order[b->first[m] + slot] = (u16)o;
    fill[m]++;
  }
}
