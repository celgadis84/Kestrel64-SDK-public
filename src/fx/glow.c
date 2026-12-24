// kestrel64-sdk — fx kit: glows and light pools (see k64/fx/glow.h).
#include <k64/fx/glow.h>
#include <k64/mem.h>
#include <k64/rdp.h>
#include <k64/rdpmode.h>

static u8 to8(float v) { return v <= 0.f ? 0 : v >= 1.f ? 255 : (u8)(v * 255.f + 0.5f); }
static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }

// One 32x32 sprite into an I8 image of row stride `line`; dx, dy in -1..1 from the centre.
static float sprite(u32 kind, float dx, float dy) {
  float r = k64_sqrtf(dx * dx + dy * dy);
  float s = sat(1.f - r);
  switch (kind) {
    case K64_GLOW_SOFT: return s * s * (0.6f + 0.4f * s) + (r < 0.12f ? 0.25f : 0.f) * s;
    case K64_GLOW_RING: {
      float d = (r - 0.72f) / 0.12f;             // bell around r = 0.72, faint fill inside
      return (0.85f / (1.f + d * d * d * d) + 0.12f * s) * sat((1.f - r) * 6.f);
    }
    case K64_GLOW_STREAK: {
      float ax = dx / 0.14f, ey = sat(1.f - dy * dy);
      return sat(1.f - ax * ax) * ey;
    }
    default: {                                  // star: two thin spikes + a soft core
      float sx = sat(1.f - (dy / 0.07f) * (dy / 0.07f)) * sat(1.f - (dx < 0 ? -dx : dx));
      float sy = sat(1.f - (dx / 0.07f) * (dx / 0.07f)) * sat(1.f - (dy < 0 ? -dy : dy));
      float core = s * s * s;
      float v = sx > sy ? sx : sy;
      return v > core ? v : core;
    }
  }
}

static void tex_i8(k64_tex_t *t, u8 *pix, u32 w, u32 h) {
  *t = (k64_tex_t){ .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_I, .siz = K64_SIZ_8,
                    .line_bytes = (u16)w, .tmem_line = (u16)(w / 8), .pixels = pix };
}

void k64_glow_init(k64_glow_t *g, float unit) {
  g->unit = unit;
  u8 *a = k64_mem_alloc(K64_ZONE_TEX, 64 * 64, 64);
  for (u32 k = 0; k < 4; k++)
    for (u32 y = 0; y < 32; y++)
      for (u32 x = 0; x < 32; x++) {
        float dx = ((float)x + 0.5f - 16.f) / 15.f, dy = ((float)y + 0.5f - 16.f) / 15.f;
        float v = (x == 0 || y == 0 || x == 31 || y == 31) ? 0.f : sprite(k, dx, dy);   // dark border: no bleed
        a[((k >> 1) * 32 + y) * 64 + (k & 1) * 32 + x] = to8(v);
      }
  k64_dcache_writeback(a, 64 * 64);
  tex_i8(&g->atlas, a, 64, 64);
  u8 *p = k64_mem_alloc(K64_ZONE_TEX, 32 * 32, 64);
  for (u32 y = 0; y < 32; y++)
    for (u32 x = 0; x < 32; x++) {
      float dx = ((float)x + 0.5f - 16.f) / 16.f, dy = ((float)y + 0.5f - 16.f) / 16.f;
      float s = sat(1.f - k64_sqrtf(dx * dx + dy * dy));
      p[y * 32 + x] = to8(s * (0.5f + 0.5f * s) * 0.9f);
    }
  k64_dcache_writeback(p, 32 * 32);
  tex_i8(&g->pool, p, 32, 32);
  k64_glow_set_alpha(g, false);
}

void k64_glow_set_alpha(k64_glow_t *g, bool alpha) {
  // particle modes: bounded "screen" (PRIM x A + MEM x (1 - A), A = texel x PRIM alpha: black is
  // transparent, never wraps over bright pixels, see K64_OM_1C_SCREEN); or plain alpha blend
  // (colour = texel x PRIM, alpha = texel x PRIM alpha)
  for (u32 d = 0; d < 2; d++) {
    u64 *c = g->rdp[d];
    u32 n = 0;
    n += k64_tex_load_cmds(c + n, 0, 0, &g->atlas, K64_TEX_CLAMP, K64_TEX_CLAMP);   // starts with SYNC_PIPE
    u64 om = K64_OM_BASE | K64_OM_CYCLE_1 | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ | K64_OM_SAMPLE_BILINEAR |
             K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA, 0, 0, 0, 0);
    if (d) om |= K64_OM_Z_COMPARE | K64_OM_Z_SOURCE_PRIM;
    c[n++] = k64_rdpc_other_modes(om);
    c[n++] = k64_rdpc_combine(alpha ? K64_CC_TEX_PRIM : K64_CC_SCREEN_PRIM);
    g->nrdp[d] = n;
  }
  k64_dcache_writeback(g->rdp, sizeof g->rdp);
}

void k64_glow_batch_init(k64_glow_batch_t *b, u32 cap) {
  if (cap > 4096) cap = 4096;
  b->blk = k64_mem_alloc(K64_ZONE_TEX, sizeof(k64_particles_t) + cap * 16, 16);
  b->cap = cap;
  b->blk->count = 0;
  b->blk->tile = 0;
  b->blk->tex_shift = 5;
}

static s16 s16c(float v) { return v > 32767.f ? 32767 : v < -32768.f ? -32768 : (s16)v; }

void k64_glow_add(k64_glow_batch_t *b, const k64_glow_t *g, k64_vec3_t pos, float size, u32 rgba, u32 sprite_id) {
  if (b->blk->count >= b->cap) return;
  k64_particle_t *p = &b->blk->p[b->blk->count++];
  float u = g->unit;
  p->x = s16c(pos.x * u); p->y = s16c(pos.y * u); p->z = s16c(pos.z * u);
  float sz = size * u;
  p->size = (u16)(sz < 1.f ? 1.f : sz > 32767.f ? 32767.f : sz);
  p->r = (u8)(rgba >> 24); p->g = (u8)(rgba >> 16); p->b = (u8)(rgba >> 8); p->a = (u8)rgba;
  p->s = (s16)(((sprite_id & 1) * 32) << 5);
  p->t = (s16)(((sprite_id >> 1) * 32) << 5);
}

void k64_glow_draw(k64_kgfx_list_t *l, const k64_glow_t *g, k64_glow_batch_t *b, const k64_mat4_t *mvp,
                   const k64_viewport_t *vp, bool depth) {
  k64_particles_t *blk = b->blk;
  if (!blk->count) return;
  s32 sc = k64_kgfx_particles_scale(mvp, vp);
  k64_particles_set_scale(blk, sc, sc);
  blk->flags = (u8)(K64_PART_TEX | K64_PART_COLOR | (depth ? K64_PART_Z : 0));
  k64_dcache_writeback(blk, sizeof(k64_particles_t) + blk->count * 16);
  k64_kgfx_rdp(l, g->rdp[depth], g->nrdp[depth] * sizeof(u64));
  k64_kgfx_particles(l, blk);
}

u32 k64_glow_scale(u32 rgba, float k) {
  u32 out = rgba & 0xFF;
  for (int sh = 8; sh <= 24; sh += 8) {
    float v = (float)((rgba >> sh) & 0xFF) * k;
    out |= (u32)(v > 255.f ? 255.f : v < 0.f ? 0.f : v) << sh;
  }
  return out;
}
