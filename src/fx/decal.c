// kestrel64-sdk — fx kit: marks on surfaces (see k64/fx/decal.h).
#include <k64/fx/decal.h>
#include <k64/mem.h>
#include <k64/cpu.h>

static k64_tex_t blob;
static bool blob_ok;

static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }

const k64_tex_t *k64_decal_blob_tex(void) {
  if (blob_ok) return &blob;
  u8 *p = k64_mem_alloc(K64_ZONE_TEX, 32 * 32, 64);
  for (u32 y = 0; y < 32; y++)
    for (u32 x = 0; x < 32; x++) {
      float dx = ((float)x + 0.5f - 16.f) / 15.f, dy = ((float)y + 0.5f - 16.f) / 15.f;
      float s = sat((1.f - k64_sqrtf(dx * dx + dy * dy)) * 1.6f);   // flat core, soft rim
      float v = (x == 0 || y == 0 || x == 31 || y == 31) ? 0.f : s * s * (3.f - 2.f * s);
      p[y * 32 + x] = (u8)(v * 255.f + 0.5f);
    }
  k64_dcache_writeback(p, 32 * 32);
  blob = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_I, .siz = K64_SIZ_8,
                      .line_bytes = 32, .tmem_line = 4, .pixels = p };
  blob_ok = true;
  return &blob;
}

void k64_decal_init(k64_decal_t *d, u32 cap, float unit, float life, const k64_tex_t *tex) {
  if (cap > 4096) cap = 4096;
  k64_vtx_t *v = k64_mem_alloc(K64_ZONE_HEAP, cap * 4 * sizeof(k64_vtx_t), 16);
  k64_geo_init(&d->g, v, cap, unit);
  if (!tex) tex = k64_decal_blob_tex();
  k64_geo_tex(&d->g, tex->width, tex->height);
  k64_mat_init(&d->mat, tex, K64_MAT_XLU | K64_MAT_ZREAD | K64_MAT_UNLIT | K64_MAT_TWO);
  d->age = k64_mem_alloc(K64_ZONE_HEAP, cap * sizeof(float), 8);
  d->alpha = k64_mem_alloc(K64_ZONE_HEAP, cap, 8);
  d->next = d->count = 0;
  d->life = life;
  d->fade = 0.3f;
  d->lift = 0.03f;
  d->seg = 0.5f;
}

// Quad p[4] into the ring slot `next` (overwrites the oldest when full).
static void put(k64_decal_t *d, const k64_vec3_t p[4], const float uv[4][2], u32 rgba) {
  u32 cap = d->g.cap;
  u8 c[4][4];
  for (u32 k = 0; k < 4; k++) {
    c[k][0] = (u8)(rgba >> 24); c[k][1] = (u8)(rgba >> 16); c[k][2] = (u8)(rgba >> 8); c[k][3] = (u8)rgba;
  }
  d->g.nq = d->next;
  k64_geo_quad_ex(&d->g, p, uv, (const u8 (*)[4])c, 0);
  d->g.full = false;
  d->age[d->next] = 0.f;
  d->alpha[d->next] = (u8)rgba;
  d->next = d->next + 1 >= cap ? 0 : d->next + 1;
  if (d->count < cap) d->count++;
  d->g.nq = d->count;
}

static k64_vec3_t lifted(const k64_decal_t *d, k64_vec3_t p, k64_vec3_t n) {
  return k64_vec3_add(p, k64_vec3_scale(n, d->lift));
}

void k64_decal_add(k64_decal_t *d, k64_vec3_t pos, k64_vec3_t n, k64_vec3_t fwd, float hw, float hl, u32 rgba) {
  k64_vec3_t f = k64_vec3_sub(fwd, k64_vec3_scale(n, k64_vec3_dot(fwd, n)));
  float fl = k64_vec3_len(f);
  if (fl < 1e-4f) {                                  // fwd along the normal: any tangent
    f = k64_vec3_cross(n, (k64_vec3_t){ 1.f, 0.f, 0.f });
    fl = k64_vec3_len(f);
    if (fl < 1e-4f) { f = k64_vec3_cross(n, (k64_vec3_t){ 0.f, 0.f, 1.f }); fl = k64_vec3_len(f); }
  }
  f = k64_vec3_scale(f, 1.f / fl);
  k64_vec3_t s = k64_vec3_scale(k64_vec3_cross(f, n), hw);
  f = k64_vec3_scale(f, hl);
  k64_vec3_t c = lifted(d, pos, n);
  k64_vec3_t p[4] = { k64_vec3_sub(k64_vec3_sub(c, s), f), k64_vec3_sub(k64_vec3_add(c, s), f),
                      k64_vec3_add(k64_vec3_add(c, s), f), k64_vec3_add(k64_vec3_sub(c, s), f) };
  static const float uv[4][2] = { { 0.f, 1.f }, { 1.f, 1.f }, { 1.f, 0.f }, { 0.f, 0.f } };
  put(d, p, uv, rgba);
}

void k64_decal_trail(k64_decal_t *d, k64_decal_trail_t *t, k64_vec3_t pos, k64_vec3_t n, float hw, u32 rgba, bool on) {
  if (!on) { t->on = false; return; }
  k64_vec3_t c = lifted(d, pos, n);
  if (!t->on) {                                      // start of a strip
    t->p = c;
    t->side = (k64_vec3_t){ 0.f, 0.f, 0.f };
    t->on = true;
    return;
  }
  k64_vec3_t f = k64_vec3_sub(c, t->p);
  float l = k64_vec3_len(f);
  if (l < d->seg) return;
  if (l > d->seg * 8.f) { t->p = c; t->side = (k64_vec3_t){ 0.f, 0.f, 0.f }; return; }   // jumped
  k64_vec3_t s = k64_vec3_cross(k64_vec3_scale(f, 1.f / l), n);
  float sl = k64_vec3_len(s);
  if (sl < 1e-4f) { t->p = c; return; }
  s = k64_vec3_scale(s, hw / sl);
  // joint: the previous segment's end edge, so the strip stays closed through turns
  k64_vec3_t s0 = (t->side.x == 0.f && t->side.y == 0.f && t->side.z == 0.f) ? s : t->side;
  k64_vec3_t p[4] = { k64_vec3_sub(t->p, s0), k64_vec3_add(t->p, s0), k64_vec3_add(c, s), k64_vec3_sub(c, s) };
  static const float uv[4][2] = { { 0.f, 0.5f }, { 1.f, 0.5f }, { 1.f, 0.5f }, { 0.f, 0.5f } };
  put(d, p, uv, rgba);
  t->p = c;
  t->side = s;
}

void k64_decal_update(k64_decal_t *d, float dt) {
  if (d->life <= 0.f) return;
  float f0 = d->life * (1.f - d->fade), inv = 1.f / (d->life - f0 + 1e-6f);
  for (u32 i = 0; i < d->count; i++) {
    float a = d->age[i] += dt;
    if (a <= f0) continue;
    float k = 1.f - (a - f0) * inv;
    u8 al = k <= 0.f ? 0 : (u8)(d->alpha[i] * k);
    k64_vtx_t *v = d->g.v + i * 4;
    v[0].a = v[1].a = v[2].a = v[3].a = al;
  }
}

void k64_decal_draw(k64_kgfx_list_t *l, k64_decal_t *d) {
  if (!d->count) return;
  k64_dcache_writeback(d->g.v, d->count * 4 * sizeof(k64_vtx_t));
  k64_mat_bind(l, &d->mat);
  k64_geo_draw(l, d->g.v, d->count);
}
