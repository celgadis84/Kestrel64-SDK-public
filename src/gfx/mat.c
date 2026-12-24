// kestrel64-sdk — materials for kgfx lists (see k64/mat.h).
#include <k64/mat.h>
#include <k64/tri.h>
#include <k64/rdpmode.h>
#include <k64/geo.h>
#include <k64/fx/fur.h>

void k64_mat_init(k64_mat_t *m, const k64_tex_t *tex, u32 flags) {
  u64 *c = m->rdp;
  u32 n = 0;
  bool xlu = (flags & (K64_MAT_ADD | K64_MAT_XLU)) != 0;
  bool fog = (flags & K64_MAT_FOG) && !xlu, mip = tex && k64_tex_levels(tex) > 1 && !xlu;
  u64 z = (flags & K64_MAT_NOZ) ? 0 : (flags & K64_MAT_ZREAD) || xlu ? K64_OM_Z_COMPARE
        : (flags & K64_MAT_ZFIRST) ? K64_OM_Z_UPDATE : K64_OM_ZBUF;
  u64 om, cc;
  m->ntex = 0;
  if (!tex) c[n++] = k64_rdpc_sync_pipe();    // earlier triangles may still be in the pipe (the texture load syncs itself)
  if (tex) {
    u32 wrap = (flags & K64_MAT_WRAP) ? K64_TEX_WRAP : K64_TEX_CLAMP;
    n += k64_tex_load_cmds(c + n, 0, 0, tex, wrap, wrap);
    m->ntex = (u8)n;                            // k64_mat_bind_tex: the load alone
    u64 sample = (flags & K64_MAT_POINT) ? 0 : K64_OM_SAMPLE_BILINEAR;
    if (mip) {
      // trilinear: both combiner cycles; the blender stays free for fog
      om = (fog ? K64_OM_2C_FOG_SHADE : K64_OM_2C_MIP) | K64_OM_TEX_LOD | K64_OM_PERSP_TEX | sample;
      cc = K64_CC_2C_MIP_SHADE;
    } else if (fog) {                           // one combiner cycle is enough: 1-cycle fog
      om = K64_OM_1C_FOG_SHADE | K64_OM_PERSP_TEX | sample;
      cc = K64_CC_FOG_TEX_SHADE;
    } else {
      om = K64_OM_1C_OPAQUE | K64_OM_PERSP_TEX | sample;
      cc = K64_CC_TEX_SHADE;
    }
    om |= k64_tex_tlut_mode(tex);
  } else {
    om = fog ? K64_OM_1C_FOG_SHADE : K64_OM_1C_OPAQUE;
    cc = fog ? K64_CC_FOG_SHADE : K64_CC_SHADE;
  }
  if (xlu) {
    // 1-cycle XLU: PIXEL x alpha + MEMORY x (1 - alpha), which cannot wrap. XLU: colour and alpha =
    // texture x shade. ADD ("screen"): colour = SHADE, alpha = texel intensity x shade alpha when the
    // texture is I / IA (or an IA palette): black is transparent, white = full shade colour; a colour
    // texture or none keeps its colour x shade with the shade alpha (alpha blend). Never above 255.
    om = K64_OM_1C_SCREEN;
    if (tex) om |= K64_OM_PERSP_TEX | ((flags & K64_MAT_POINT) ? 0 : K64_OM_SAMPLE_BILINEAR) | k64_tex_tlut_mode(tex);
    cc = tex ? K64_CC_TEX_SHADE : K64_CC_SHADE;
    if ((flags & K64_MAT_ADD) && tex &&
        (tex->fmt == K64_FMT_I || tex->fmt == K64_FMT_IA || (tex->fmt == K64_FMT_CI && (tex->flags & K64_TEX_TLUT_IA))))
      cc = K64_CC_SCREEN_SHADE;
  }
  if (flags & K64_MAT_CUTOUT) {
    om |= K64_OM_ALPHA_COMPARE;                 // against the blend colour's alpha
    c[n++] = k64_rdpc_blend_color(0x80);
  }
  c[n++] = k64_rdpc_other_modes(om | z);
  c[n++] = k64_rdpc_combine(cc);
  m->n = n;
  m->tex = tex;
  m->flags = flags;
  m->tri = K64_TRI_SHADE | ((flags & K64_MAT_NOZ) ? 0 : K64_TRI_Z) | (tex ? K64_TRI_TEX : 0);
  m->tile = mip ? K64_KGFX_LEVELS(k64_tex_levels(tex)) : 0;
  m->cull = ((flags & K64_MAT_TWO) ? 0 : K64_KGFX_CULL_BACK) | ((flags & K64_MAT_UNLIT) ? 0 : K64_KGFX_LIGHTING);
  m->gain = 0;
  m->bump_texels = 1.f;
  k64_dcache_writeback(m, sizeof *m);
}

void k64_mat_init_emboss(k64_mat_t *m, const k64_tex_t *h, u32 flags, u32 albedo, u8 gain) {
  K64_ASSERT(h && k64_tex_levels(h) == 1 && (h->fmt == K64_FMT_I || (h->fmt == K64_FMT_RGBA && h->siz == K64_SIZ_32)));
  flags = (flags & (K64_MAT_FOG | K64_MAT_TWO | K64_MAT_NOZ | K64_MAT_ZREAD | K64_MAT_ZFIRST)) | K64_MAT_EMBOSS | K64_MAT_WRAP;
  u64 z = (flags & K64_MAT_NOZ) ? 0 : (flags & K64_MAT_ZREAD) ? K64_OM_Z_COMPARE
        : (flags & K64_MAT_ZFIRST) ? K64_OM_Z_UPDATE : K64_OM_ZBUF;
  u64 *c = m->rdp;
  u32 n = 0;
  n += k64_tex_load_cmds(c + n, 0, 0, h, K64_TEX_WRAP, K64_TEX_WRAP);
  u32 om = n + 2;                                   // k64_emboss_cmds: SYNC_PIPE, SYNC_TILE, SET_OTHER_MODES
  n += k64_emboss_cmds(c + n, h, 0, 0, z, albedo);
  if (flags & K64_MAT_FOG)                          // fog in blender cycle 0, the bump keeps both combiner cycles
    c[om] = k64_rdpc_other_modes(K64_OM_2C_FOG_SHADE | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR | z);
  m->n = n;
  m->tex = h;
  m->flags = flags;
  m->tri = K64_TRI_SHADE | K64_TRI_TEX | ((flags & K64_MAT_NOZ) ? 0 : K64_TRI_Z);
  m->tile = 0;
  m->cull = ((flags & K64_MAT_TWO) ? 0 : K64_KGFX_CULL_BACK) | K64_KGFX_LIGHTING;
  m->gain = gain;
  m->ntex = 0;                                      // the bump redraws per face: no load-only bind
  m->bump_texels = 1.f;
  k64_dcache_writeback(m, sizeof *m);
}

void k64_mat_init_shine(k64_mat_t *m, const k64_tex_t *env, u32 flags, u32 rgba) {
  K64_ASSERT(env && k64_tex_levels(env) == 1);
  flags = (flags & K64_MAT_TWO) | K64_MAT_SHINE | K64_MAT_WRAP;
  m->n = k64_shine_tg_cmds(m->rdp, env, 0, rgba);
  m->tex = env;
  m->flags = flags;
  m->tri = K64_TRI_TEX | K64_TRI_Z;
  m->tile = 0;
  m->cull = ((flags & K64_MAT_TWO) ? 0 : K64_KGFX_CULL_BACK) | K64_KGFX_TEXGEN;
  m->gain = 0;
  m->ntex = 0;                                      // modes differ from any base material
  m->bump_texels = 1.f;
  k64_dcache_writeback(m, sizeof *m);
}

void k64_mat_init_fur(k64_mat_t *m, const k64_tex_t *strands, u32 flags, u32 shells, u32 root, u32 tip) {
  K64_ASSERT(strands && shells <= 255);
  flags = (flags & (K64_MAT_TWO | K64_MAT_UNLIT)) | K64_MAT_FUR | K64_MAT_WRAP;
  m->n = k64_fur_cmds(m->rdp, strands, 0);
  m->tex = strands;
  m->flags = flags;
  m->tri = K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z;
  m->tile = 0;
  m->cull = ((flags & K64_MAT_TWO) ? 0 : K64_KGFX_CULL_BACK) | ((flags & K64_MAT_UNLIT) ? 0 : K64_KGFX_LIGHTING);
  m->gain = 0;
  m->ntex = 0;                                      // the modes come per shell
  m->bump_texels = 1.f;
  m->root = root;
  m->tip = tip;
  m->shells = (u8)shells;
  k64_dcache_writeback(m, sizeof *m);
}

u32 k64_mat_fur_shell(k64_kgfx_list_t *l, const k64_mat_t *m, u32 k, u32 shells, u64 *cmds) {
  u32 n = k64_fur_shell_cmds(cmds, k, shells, m->root, m->tip, 0);
  k64_kgfx_rdp(l, cmds, n * 8);
  return n;
}

u32 k64_mat_fur_lod(const k64_mat_t *m, float dist, float near, float far) {
  if (dist <= near) return m->shells;
  if (dist >= far) return 0;
  return (u32)(m->shells * (far - dist) / (far - near) + 0.5f);
}

// Tangent (+s), bitangent (+t) and normal of a planar quad from vertices 0, 1, 3.
static void quad_frame(const k64_vtx_t *v, k64_vec3_t *t, k64_vec3_t *b, k64_vec3_t *nrm) {
  k64_vec3_t e1 = { (float)(v[1].x - v[0].x), (float)(v[1].y - v[0].y), (float)(v[1].z - v[0].z) };
  k64_vec3_t e2 = { (float)(v[3].x - v[0].x), (float)(v[3].y - v[0].y), (float)(v[3].z - v[0].z) };
  float s1 = (float)(v[1].s - v[0].s), t1 = (float)(v[1].t - v[0].t);
  float s2 = (float)(v[3].s - v[0].s), t2 = (float)(v[3].t - v[0].t);
  *nrm = k64_vec3_normalize(k64_vec3_cross(e1, e2));
  float d = s1 * t2 - s2 * t1;
  if (d == 0.f) { *t = *b = (k64_vec3_t){ 0, 0, 0 }; return; }
  *t = k64_vec3_normalize(k64_vec3_scale(k64_vec3_sub(k64_vec3_scale(e1, t2), k64_vec3_scale(e2, t1)), 1.f / d));
  *b = k64_vec3_normalize(k64_vec3_scale(k64_vec3_sub(k64_vec3_scale(e2, s1), k64_vec3_scale(e1, s2)), 1.f / d));
}

u32 k64_mat_emboss_draw(k64_kgfx_list_t *l, const k64_mat_t *m, const k64_vtx_t *v, u32 nq, k64_vec3_t light,
                        u64 *cmds, u32 cap) {
  k64_mat_bind(l, m);
  if (!(m->flags & K64_MAT_EMBOSS)) { k64_geo_draw(l, v, nq); return 0; }
  u32 n = 0, a = 0;
  s32 pds = 0, pdt = 0;
  int pg = -1;
  for (u32 q = 0; q <= nq; q++) {
    s32 ds = 0, dt = 0;
    int g = pg;
    if (q < nq && n + K64_EMBOSS_FACE_CMDS <= cap) {
      k64_vec3_t t, b, nrm;
      quad_frame(v + q * 4, &t, &b, &nrm);
      float nl = k64_vec3_dot(nrm, light);
      g = nl > 0.f ? (int)((float)m->gain * nl + 0.5f) : 0;
      if (g) k64_emboss_offset(light, t, b, m->bump_texels, &ds, &dt);
    } else if (q < nq) {
      continue;                                     // out of words: keep the last block
    }
    if (q < nq && q > a && g == pg && ds == pds && dt == pdt) continue;
    if (q > a) k64_geo_draw(l, v + a * 4, q - a);
    if (q == nq) break;
    a = q;
    u64 *c = cmds + n;
    n += k64_emboss_face_cmds(c, m->tex, 0, ds, dt, (u8)g);
    k64_dcache_writeback(c, K64_EMBOSS_FACE_CMDS * 8);
    k64_kgfx_rdp(l, c, K64_EMBOSS_FACE_CMDS * 8);
    pg = g; pds = ds; pdt = dt;
  }
  return n;
}

void k64_mat_scroll(k64_mat_t *m, float s, float t) {
  // SET_TILE_SIZE (0x32): SL [55:44], TL [43:32], tile [26:24], SH [23:12], TH [11:0], 10.2 texels;
  // the RDP addresses texels at S - SL, so SL = -offset (wrapped into 0..size) moves the image by +s
  s32 s4 = (s32)(s * 4.f), t4 = (s32)(t * 4.f);
  for (u32 i = 0; i < m->n; i++) {
    u64 w = m->rdp[i];
    if ((u32)(w >> 56) != 0x32) continue;
    u32 tile = (u32)(w >> 24) & 7;
    if (tile == 7) continue;                          // the load tile
    u32 sl = (u32)(w >> 44) & 0xFFF, tl = (u32)(w >> 32) & 0xFFF, sh = (u32)(w >> 12) & 0xFFF, th = (u32)w & 0xFFF;
    s32 ws = (s32)(sh - sl) + 4, wt = (s32)(th - tl) + 4;   // tile size, 10.2
    s32 ns = -(s4 >> tile) % ws, nt = -(t4 >> tile) % wt;
    if (ns < 0) ns += ws;
    if (nt < 0) nt += wt;
    w &= ~((0xFFFull << 44) | (0xFFFull << 32) | (0xFFFull << 12) | 0xFFFull);
    w |= ((u64)ns << 44) | ((u64)nt << 32) | ((u64)(ns + ws - 4) << 12) | (u64)(nt + wt - 4);
    m->rdp[i] = w;
  }
  k64_dcache_writeback(m->rdp, m->n * sizeof(u64));
}

static bool words_eq(const u64 *a, const u64 *b, u32 n) {
  for (u32 i = 0; i < n; i++) if (a[i] != b[i]) return false;
  return true;
}
static const u64 sync_pipe_word K64_ALIGN(8) = 0x2700000000000000ull;   // SYNC_PIPE

void k64_mat_bind_delta(k64_kgfx_list_t *l, const k64_mat_t *m, const k64_mat_t *prev) {
  if (!prev || !prev->ntex || !m->ntex || m->n > 32) { k64_mat_bind(l, m); return; }
  // texture part: the words after the three leading syncs (loads + render tiles)
  bool same_tex = prev->ntex == m->ntex && words_eq(prev->rdp + 3, m->rdp + 3, m->ntex - 3u);
  // mode part ([blend colour] other modes, combiner): only the run of words that differ, so a
  // bucket keeps one SET_COMBINE while its other modes change (opaque -> fog -> cutout)
  const u64 *pm = prev->rdp + prev->ntex, *mm = m->rdp + m->ntex;
  u32 nm = m->n - m->ntex, lo = 0, hi = nm;
  if (prev->n - prev->ntex == nm) {
    while (lo < nm && pm[lo] == mm[lo]) lo++;
    while (hi > lo && pm[hi - 1] == mm[hi - 1]) hi--;
  }
  if (!same_tex) k64_mat_bind_tex(l, m);      // its leading SYNC_PIPE covers the modes too
  else if (lo < hi) k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | 7, K64_PHYS(&sync_pipe_word));
  if (lo < hi) k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | ((hi - lo) * 8 - 1), K64_PHYS(mm + lo));
  if (prev->tri != m->tri || prev->tile != m->tile || prev->cull != m->cull)
    k64_kgfx_geommode(l, m->tri, m->tile, m->cull);
}

void k64_mat_bind_modes(k64_kgfx_list_t *l, const k64_mat_t *m) {
  if (!m->ntex || m->n > 32) { k64_mat_bind(l, m); return; }
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | 7, K64_PHYS(&sync_pipe_word));
  if (m->n > m->ntex) k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | ((m->n - m->ntex) * 8 - 1), K64_PHYS(m->rdp + m->ntex));
  k64_kgfx_geommode(l, m->tri, m->tile, m->cull);
}
