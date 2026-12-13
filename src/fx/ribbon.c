// kestrel64-sdk — fx kit: ribbons (see k64/fx/ribbon.h).
#include <k64/fx/ribbon.h>
#include <k64/fx/decal.h>
#include <k64/mem.h>
#include <k64/cpu.h>

void k64_ribbon_init(k64_ribbon_t *r, float life, float step) {
  r->head = r->n = 0;
  r->life = life;
  r->step = step;
}

void k64_ribbon_age(k64_ribbon_t *r, float dt) {
  for (u32 i = 0; i < r->n; i++) r->age[(r->head + K64_RIBBON_N - i) % K64_RIBBON_N] += dt;
  // the oldest points are at the end of the walk: drop the expired ones
  while (r->n && r->age[(r->head + K64_RIBBON_N - (r->n - 1)) % K64_RIBBON_N] > r->life) r->n--;
}

void k64_ribbon_push(k64_ribbon_t *r, k64_vec3_t p, float dt) {
  k64_ribbon_age(r, dt);
  if (r->n < 2) {                                    // (re)start: an anchor + the moving tip
    if (r->n == 0) { r->head = 0; r->p[0] = p; r->age[0] = 0.f; r->n = 1; }
    r->head = (r->head + 1) % K64_RIBBON_N;
    r->p[r->head] = p; r->age[r->head] = 0.f; r->n = 2;
    return;
  }
  // the tip follows the emitter; once it is `step` past the last kept point it is kept and a new
  // tip starts
  u32 prev = (r->head + K64_RIBBON_N - 1) % K64_RIBBON_N;
  k64_vec3_t d = k64_vec3_sub(p, r->p[prev]);
  r->p[r->head] = p;
  r->age[r->head] = 0.f;
  if (k64_vec3_dot(d, d) >= r->step * r->step) {
    r->head = (r->head + 1) % K64_RIBBON_N;
    r->p[r->head] = p;
    r->age[r->head] = 0.f;
    if (r->n < K64_RIBBON_N) r->n++;
  }
}

void k64_ribbon_batch_init(k64_ribbon_batch_t *b, u32 cap, float unit, bool add) {
  if (cap > 4096) cap = 4096;
  k64_vtx_t *v = k64_mem_alloc(K64_ZONE_HEAP, cap * 4 * sizeof(k64_vtx_t), 16);
  k64_geo_init(&b->g, v, cap, unit);
  const k64_tex_t *t = k64_decal_blob_tex();
  k64_geo_tex(&b->g, t->width, t->height);
  k64_mat_init(&b->mat, t, (add ? K64_MAT_ADD : K64_MAT_XLU) | K64_MAT_ZREAD | K64_MAT_UNLIT | K64_MAT_TWO);
  b->eye = (k64_vec3_t){ 0.f, 0.f, 0.f };
}

// Half-width offset at point i (index along the walk, 0 = tip) facing the eye.
static k64_vec3_t side_at(const k64_ribbon_batch_t *b, const k64_ribbon_t *r, u32 i, float hw) {
  u32 a = (r->head + K64_RIBBON_N - (i ? i - 1 : 0)) % K64_RIBBON_N;
  u32 c = (r->head + K64_RIBBON_N - (i + 1 < r->n ? i + 1 : i)) % K64_RIBBON_N;
  u32 m = (r->head + K64_RIBBON_N - i) % K64_RIBBON_N;
  k64_vec3_t t = k64_vec3_sub(r->p[a], r->p[c]);
  k64_vec3_t s = k64_vec3_cross(t, k64_vec3_sub(b->eye, r->p[m]));
  float l = k64_vec3_len(s);
  return l > 1e-6f ? k64_vec3_scale(s, hw / l) : (k64_vec3_t){ 0.f, hw, 0.f };
}

void k64_ribbon_batch_add(k64_ribbon_batch_t *b, const k64_ribbon_t *r, float w, u32 rgba) {
  if (r->n < 2) return;
  float inv = 1.f / (r->life > 1e-6f ? r->life : 1e-6f);
  static const float uv[4][2] = { { 0.f, 0.5f }, { 1.f, 0.5f }, { 1.f, 0.5f }, { 0.f, 0.5f } };
  u8 c[4][4];
  float a0 = (float)(rgba & 255);
  float k = 1.f;                                     // tip
  k64_vec3_t s = side_at(b, r, 0, w * 0.5f);
  k64_vec3_t p = r->p[r->head];
  for (u32 i = 1; i < r->n; i++) {
    u32 j = (r->head + K64_RIBBON_N - i) % K64_RIBBON_N;
    float k1 = 1.f - r->age[j] * inv;
    if (k1 < 0.f) k1 = 0.f;
    k64_vec3_t s1 = side_at(b, r, i, w * 0.5f * (0.3f + 0.7f * k1));
    k64_vec3_t q[4] = { k64_vec3_sub(r->p[j], s1), k64_vec3_add(r->p[j], s1), k64_vec3_add(p, s), k64_vec3_sub(p, s) };
    for (u32 v = 0; v < 4; v++) {
      c[v][0] = (u8)(rgba >> 24); c[v][1] = (u8)(rgba >> 16); c[v][2] = (u8)(rgba >> 8);
      c[v][3] = (u8)(a0 * (v < 2 ? k1 : k));
    }
    k64_geo_quad_ex(&b->g, q, uv, (const u8 (*)[4])c, 0);
    p = r->p[j]; s = s1; k = k1;
  }
}

void k64_ribbon_batch_draw(k64_kgfx_list_t *l, k64_ribbon_batch_t *b) {
  if (!b->g.nq) return;
  k64_dcache_writeback(b->g.v, b->g.nq * 4 * sizeof(k64_vtx_t));
  k64_mat_bind(l, &b->mat);
  k64_geo_draw(l, b->g.v, b->g.nq);
}
