// kestrel64-sdk — cel shading and ink outlines (see k64/fx/toon.h).
#include <k64/fx/toon.h>
#include <k64/mem.h>

#define N K64_TOON_TEX

static u16 rgba16(const float c[3]) {
  u16 r = k64_f2u8_sat(c[0] * 255.f) >> 3, g = k64_f2u8_sat(c[1] * 255.f) >> 3, b = k64_f2u8_sat(c[2] * 255.f) >> 3;
  return (u16)((r << 11) | (g << 6) | (b << 1) | 1);
}

void k64_toon_init(k64_toon_t *t, u32 mat_flags) {
  static const k64_toon_style_t def = {
    .lit = { 0.93f, 0.91f, 0.86f }, .mid = { 0.75f, 0.74f, 0.78f }, .shadow = { 0.50f, 0.54f, 0.72f },
    .spec = { 1.f, 1.f, 1.f }, .rim = { 1.f, 0.98f, 0.94f },
    .lit_at = 0.08f, .mid_at = 0.08f, .spec_size = 0.035f, .rim_size = 0.22f,
  };
  t->style = t->base = def;
  for (int i = 0; i < 2; i++) {
    t->pix[i] = k64_mem_alloc(K64_ZONE_TEX, N * N * 2, 64);
    for (u32 k = 0; k < N * N; k++) t->pix[i][k] = 0xFFFF;
    k64_dcache_writeback(t->pix[i], N * N * 2);
    t->tex[i] = (k64_tex_t){ .width = N, .height = N, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16, .line_bytes = N * 2,
                             .tmem_line = N * 2 / 8, .pixels = t->pix[i] };
    k64_mat_init(&t->mat[i], &t->tex[i], (mat_flags & ~K64_MAT_WRAP) | K64_MAT_UNLIT);
    t->mat[i].cull |= K64_KGFX_TEXGEN;
    t->mat[i].flags |= K64_MAT_TOON;
  }
  k64_mat_init(&t->ink, 0, (mat_flags & ~K64_MAT_WRAP) | K64_MAT_UNLIT);
  t->ink.cull = K64_KGFX_CULL_FRONT;
  t->ink.flags |= K64_MAT_INK;
  t->cur = 0;
  t->valid = false;
}

void k64_toon_tint(k64_toon_t *t, const u8 key[3], const u8 amb[3]) {
  const k64_toon_style_t *b = &t->base;
  k64_toon_style_t *s = &t->style;
  float moved = 0.f;
  for (int i = 0; i < 3; i++) {
    float lit = ((float)key[i] + (float)amb[i]) * (1.f / 338.f), sh = (float)amb[i] * (1.f / 86.f);
    if (lit > 1.1f) lit = 1.1f;
    if (sh > 1.1f) sh = 1.1f;
    float v[5] = { b->lit[i] * lit, b->mid[i] * (lit + sh) * 0.5f, b->shadow[i] * sh, b->spec[i] * lit, b->rim[i] * lit };
    float *d[5] = { &s->lit[i], &s->mid[i], &s->shadow[i], &s->spec[i], &s->rim[i] };
    for (int k = 0; k < 5; k++) {
      float e = v[k] - *d[k];
      if (e < 0.f) e = -e;
      if (e > moved) moved = e;
      *d[k] = v[k];
    }
  }
  if (moved > 3.f / 255.f) t->valid = false;   // one RGBA16 step is 8 / 255
}

void k64_toon_update(k64_toon_t *t, const k64_mat4_t *view, k64_vec3_t light_dir) {
  const float (*m)[4] = view->m;
  k64_vec3_t L = k64_vec3_normalize(light_dir);
  k64_vec3_t lv = { m[0][0] * L.x + m[1][0] * L.y + m[2][0] * L.z, m[0][1] * L.x + m[1][1] * L.y + m[2][1] * L.z,
                    m[0][2] * L.x + m[1][2] * L.y + m[2][2] * L.z };
  if (t->valid && lv.x * t->lv.x + lv.y * t->lv.y + lv.z * t->lv.z > 0.9998f) return;
  t->lv = lv;
  t->valid = true;
  t->cur ^= 1;
  const k64_toon_style_t *s = &t->style;
  u16 c_lit = rgba16(s->lit), c_mid = rgba16(s->mid), c_sh = rgba16(s->shadow), c_sp = rgba16(s->spec),
      c_rim = rgba16(s->rim);
  // half vector between the light and the eye (the eye looks down -z: towards it is +z)
  k64_vec3_t h = k64_vec3_normalize((k64_vec3_t){ lv.x, lv.y, lv.z + 1.f });
  float spec_at = 1.f - s->spec_size;
  bool mid = s->mid_at < s->lit_at;
  u16 *p = t->pix[t->cur];
  const float step = 2.f / (float)N;
  for (u32 y = 0; y < N; y++) {
    float ny = 1.f - ((float)y + 0.5f) * step;   // texgen: t follows -y
    for (u32 x = 0; x < N; x++, p++) {
      float nx = ((float)x + 0.5f) * step - 1.f, r2 = nx * nx + ny * ny, nz = 0.f, ux = nx, uy = ny;
      if (r2 < 1.f) nz = k64_sqrtf(1.f - r2);
      else { float r = k64_rsqrtf(r2); ux *= r; uy *= r; }   // outside the disc: the silhouette normal
      float d = ux * lv.x + uy * lv.y + nz * lv.z;
      u16 c;
      if (d > s->lit_at) {
        c = c_lit;
        if (s->spec_size > 0.f && ux * h.x + uy * h.y + nz * h.z > spec_at) c = c_sp;
        else if (nz < s->rim_size) c = c_rim;
      } else c = (mid && d > s->mid_at) ? c_mid : c_sh;
      *p = c;
    }
  }
  k64_dcache_writeback(t->pix[t->cur], N * N * 2);
}

void k64_toon_bind(k64_kgfx_list_t *l, const k64_toon_t *t, k64_kgfx_texgen_t *tg, const k64_mat4_t *modelview) {
  k64_kgfx_texgen_set(tg, modelview, N, N);
  k64_dcache_writeback(tg, sizeof *tg);
  k64_kgfx_texgen(l, tg);
  k64_mat_bind(l, &t->mat[t->cur]);
}

void k64_toon_rebind(k64_kgfx_list_t *l, const k64_toon_t *t, k64_kgfx_texgen_t *tg, const k64_mat4_t *modelview) {
  k64_kgfx_texgen_set(tg, modelview, N, N);
  k64_dcache_writeback(tg, sizeof *tg);
  k64_kgfx_texgen(l, tg);
  k64_mat_bind_modes(l, &t->mat[t->cur]);
}

k64_vec3_t k64_kgfx_unpack_normal(u16 n) {
  s32 x = (s32)(n >> 11) & 31, y = (s32)(n >> 5) & 63, z = (s32)n & 31;
  if (x > 15) x -= 32;
  if (y > 31) y -= 64;
  if (z > 15) z -= 32;
  // the packer truncates towards zero: decode to the middle of each step
  float fx = x ? (float)x + (x > 0 ? 0.5f : -0.5f) : 0.f, fy = y ? (float)y + (y > 0 ? 0.5f : -0.5f) : 0.f,
        fz = z ? (float)z + (z > 0 ? 0.5f : -0.5f) : 0.f;
  return (k64_vec3_t){ fx / 15.5f, fy / 31.5f, fz / 15.5f };
}

void k64_toon_hull(k64_vtx_t *dst, const k64_vtx_t *src, u32 nv, float thick, u8 r, u8 g, u8 b) {
  for (u32 i = 0; i < nv; i++) {
    const k64_vtx_t *a = &src[i];
    k64_vec3_t n = { 0.f, 0.f, 0.f };
    for (u32 j = 0; j < nv; j++) {
      const k64_vtx_t *o = &src[j];
      if (o->x != a->x || o->y != a->y || o->z != a->z) continue;
      k64_vec3_t m = k64_kgfx_unpack_normal(o->norm);
      n.x += m.x; n.y += m.y; n.z += m.z;
    }
    float l2 = n.x * n.x + n.y * n.y + n.z * n.z;
    float k = l2 > 1e-6f ? thick * k64_rsqrtf(l2) : 0.f;
    dst[i] = *a;
    dst[i].x = (s16)k64_floorf((float)a->x + n.x * k + 0.5f);
    dst[i].y = (s16)k64_floorf((float)a->y + n.y * k + 0.5f);
    dst[i].z = (s16)k64_floorf((float)a->z + n.z * k + 0.5f);
    dst[i].r = r; dst[i].g = g; dst[i].b = b; dst[i].a = 255;
  }
}
