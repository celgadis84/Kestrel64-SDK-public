// kestrel64-sdk — fx kit: particles (k64/fx/part.h).
#include <k64/fx/part.h>
#include <k64/debug.h>

static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }

void k64_part_init(k64_part_pool_t *s, k64_part_t *buf, u32 cap) {
  K64_ASSERT(buf && cap);
  s->p = buf;
  s->cap = cap;
  s->next = 0;
  s->gravity = 9.8f;
  s->drag = 1.5f;
  s->rise = 0.8f;
  s->grow = 1.5f;
  s->smoke_a = 0.45f;
  s->lit_a = 0.8f;
  k64_part_clear(s);
}

k64_part_t *k64_part_add(k64_part_pool_t *s, k64_vec3_t p, k64_vec3_t v, float life, float size, u32 rgba, u32 sprite,
                         u32 flags) {
  k64_part_t *q = &s->p[s->next];
  s->next = s->next + 1 == s->cap ? 0 : s->next + 1;
  q->p = p; q->v = v; q->age = 0.f; q->life = life; q->size = size; q->rgba = rgba;
  q->sprite = (u8)sprite; q->flags = (u8)flags;
  return q;
}

void k64_part_update(k64_part_pool_t *s, float dt) {
  float damp = 1.f - sat(dt * s->drag);
  for (u32 i = 0; i < s->cap; i++) {
    k64_part_t *q = &s->p[i];
    if (q->age >= q->life) continue;
    q->age += dt;
    if (q->sprite == K64_GLOW_STAR) q->v.y -= s->gravity * dt;
    else {
      q->v.x *= damp; q->v.y *= damp; q->v.z *= damp;
      q->v.y += s->rise * dt;
    }
    q->p.x += q->v.x * dt; q->p.y += q->v.y * dt; q->p.z += q->v.z * dt;
  }
}

u32 k64_part_glows(const k64_part_pool_t *s, k64_glow_batch_t *b, const k64_glow_t *g, float lum) {
  u32 n = 0;
  for (u32 i = 0; i < s->cap; i++) {
    const k64_part_t *q = &s->p[i];
    if (q->age >= q->life) continue;
    float f = 1.f - q->age / q->life;
    u32 c = q->rgba;
    if (q->sprite == K64_GLOW_STAR) {
      k64_glow_add(b, g, q->p, q->size, (c & 0xFFFFFF00u) | (u32)(f * (float)(c & 255)), K64_GLOW_STAR);
    } else {
      bool lit = q->flags & K64_PART_LIT;
      float k = lit ? 1.f : lum, a = f * (lit ? s->lit_a : s->smoke_a);
      float r = (float)(c >> 24) / 255.f * k, gg = (float)((c >> 16) & 255) / 255.f * k, bb = (float)((c >> 8) & 255) / 255.f * k;
      u32 col = (u32)(sat(r) * 255.f) << 24 | (u32)(sat(gg) * 255.f) << 16 | (u32)(sat(bb) * 255.f) << 8 | (u32)(sat(a) * 255.f);
      k64_glow_add(b, g, q->p, q->size * (1.f + q->age * s->grow), col, q->sprite);
    }
    n++;
  }
  return n;
}

u32 k64_part_live(const k64_part_pool_t *s) {
  u32 n = 0;
  for (u32 i = 0; i < s->cap; i++) n += s->p[i].age < s->p[i].life;
  return n;
}
