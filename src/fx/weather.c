// kestrel64-sdk — fx kit: weather (see k64/fx/weather.h).
#include <k64/fx/weather.h>
#include <k64/fx/glow.h>
#include <k64/mem.h>

const char *const k64_wx_names[K64_WX_COUNT] = { "CLEAR", "CLOUDY", "FOG", "RAIN", "STORM", "SNOW" };

//                                     overcast fog  rain snow wet  wind storm flash
static const k64_wx_params_t presets[K64_WX_COUNT] = {
  [K64_WX_CLEAR]  = { 0.00f, 0.00f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0 },
  [K64_WX_CLOUDY] = { 0.75f, 0.00f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0 },
  [K64_WX_FOG]    = { 0.50f, 1.00f, 0.0f, 0.0f, 0.2f, 0.0f, 0.0f, 0 },
  [K64_WX_RAIN]   = { 0.85f, 0.15f, 0.7f, 0.0f, 1.0f, 2.5f, 0.0f, 0 },
  [K64_WX_STORM]  = { 1.00f, 0.25f, 1.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0 },
  [K64_WX_SNOW]   = { 0.80f, 0.35f, 0.0f, 0.8f, 0.0f, 1.0f, 0.0f, 0 },
};

#define BOX 14.f   // half size of the precipitation box around the eye, metres

static u32 rng_next(u32 *r) { *r ^= *r << 13; *r ^= *r >> 17; *r ^= *r << 5; return *r; }
static float rnd(u32 *r) { return (float)(rng_next(r) & 0xFFFF) / 65536.f; }
static float approach(float v, float to, float step) {
  return v < to ? (v + step > to ? to : v + step) : (v - step < to ? to : v - step);
}
static float wrap(float v, float c) {
  float d = v - c;
  while (d > BOX) d -= 2.f * BOX;
  while (d < -BOX) d += 2.f * BOX;
  return c + d;
}
static s16 s16c(float v) { return v > 32767.f ? 32767 : v < -32768.f ? -32768 : (s16)v; }

void k64_weather_init(k64_weather_t *w, float unit, u32 max_drops, u32 seed) {
  *w = (k64_weather_t){ 0 };
  w->change_s = 6.f;
  w->rng = seed ? seed : 0x2545F491u;
  w->unit = unit;
  if (max_drops > 4096) max_drops = 4096;
  w->cap = max_drops;
  if (max_drops) {
    w->drop = k64_mem_alloc(K64_ZONE_HEAP, max_drops * sizeof(k64_vec3_t), 8);
    for (u32 i = 0; i < max_drops; i++)
      w->drop[i] = (k64_vec3_t){ (rnd(&w->rng) * 2.f - 1.f) * BOX, (rnd(&w->rng) * 2.f - 1.f) * BOX,
                                 (rnd(&w->rng) * 2.f - 1.f) * BOX };
    w->blk = k64_mem_alloc(K64_ZONE_TEX, sizeof(k64_particles_t) + max_drops * 16, 16);
    w->blk->count = 0;
    w->blk->tile = 0;
    w->blk->tex_shift = 5;
  }
  k64_weather_set(w, K64_WX_CLEAR, true);
}

void k64_weather_set(k64_weather_t *w, u32 type, bool now) {
  if (type >= K64_WX_COUNT) type = K64_WX_CLEAR;
  w->type = type;
  w->timer = 25.f + 35.f * rnd(&w->rng);
  if (now) {
    w->cur = presets[type];
    w->cur.flash = 0.f;
  }
}

void k64_weather_update(k64_weather_t *w, float dt, k64_vec3_t eye) {
  if (dt > 0.1f) dt = 0.1f;
  // random changes
  if (w->random) {
    w->timer -= dt;
    if (w->timer <= 0.f) {
      u32 t = w->type;
      while (t == w->type) t = rng_next(&w->rng) % K64_WX_COUNT;
      k64_weather_set(w, t, false);
    }
  }
  // glide towards the preset; wetness follows slower (dries over ~4 transitions)
  const k64_wx_params_t *p = &presets[w->type];
  float st = dt / (w->change_s > 0.01f ? w->change_s : 0.01f);
  k64_wx_params_t *c = &w->cur;
  c->overcast = approach(c->overcast, p->overcast, st);
  c->fog = approach(c->fog, p->fog, st);
  c->rain = approach(c->rain, p->rain, st);
  c->snow = approach(c->snow, p->snow, st);
  c->wind = approach(c->wind, p->wind, st * 6.f);
  c->storm = approach(c->storm, p->storm, st);
  float wet_to = p->wet > c->rain ? p->wet : c->rain;
  c->wet = approach(c->wet, wet_to, wet_to > c->wet ? st * 0.5f : st * 0.25f);
  // lightning: random strikes at the storm rate, each a double flicker over ~0.5 s
  if (w->bolt_t > 0.f) {
    w->bolt_age += dt;
    float a = w->bolt_age;
    float f = a < 0.06f ? 1.f : a < 0.14f ? 0.25f : a < 0.22f ? 0.85f : 0.85f * (1.f - (a - 0.22f) / 0.35f);
    c->flash = f < 0.f ? 0.f : f * w->bolt_t;
    if (a > 0.6f) { w->bolt_t = 0.f; c->flash = 0.f; }
  } else if (c->storm > 0.05f && rnd(&w->rng) < dt * 0.25f * c->storm) {
    w->bolt_t = 0.6f + 0.4f * rnd(&w->rng);
    w->bolt_age = 0.f;
  } else {
    c->flash = 0.f;
  }
  // precipitation: fall + wind drift, wrapped into the box around the eye
  w->drawn = 0;
  if (!w->cap) return;
  float amt = c->rain > c->snow ? c->rain : c->snow;
  bool snow = c->snow > c->rain;
  u32 n = (u32)(amt * (float)w->cap);
  if (n > w->cap) n = w->cap;
  float fall = snow ? 1.2f : 9.f, wind = c->wind * (snow ? 0.6f : 0.25f);
  float u = w->unit;
  float size = snow ? 0.06f : 0.22f;
  u8 lum = snow ? 230 : 150;
  s16 s = (s16)((snow ? 0 : 0) << 5), t = (s16)((snow ? 0 : 32) << 5);   // SOFT (0,0) or STREAK (0,32)
  k64_particle_t *pp = w->blk ? w->blk->p : 0;
  for (u32 i = 0; i < n; i++) {
    k64_vec3_t *d = &w->drop[i];
    float sway = snow ? 0.4f * k64_sinf((float)i + d->y * 0.7f) : 0.f;
    d->x += (wind + sway) * dt;
    d->y -= fall * dt;
    d->z += wind * 0.3f * dt;
    d->x = wrap(d->x, eye.x);
    d->y = wrap(d->y, eye.y);
    d->z = wrap(d->z, eye.z);
    k64_particle_t *q = &pp[i];
    q->x = s16c(d->x * u); q->y = s16c(d->y * u); q->z = s16c(d->z * u);
    q->size = (u16)(size * u);
    q->r = q->g = lum; q->b = (u8)(lum + (snow ? 10 : 30));
    q->a = 255;
    q->s = s; q->t = t;
  }
  w->drawn = n;
}

void k64_weather_follow(k64_weather_t *w, k64_vec3_t eye) {
  if (!w->blk) return;
  k64_particle_t *pp = w->blk->p;
  float u = w->unit;
  for (u32 i = 0; i < w->drawn; i++) {
    k64_vec3_t *d = &w->drop[i];
    d->x = wrap(d->x, eye.x);
    d->y = wrap(d->y, eye.y);
    d->z = wrap(d->z, eye.z);
    pp[i].x = s16c(d->x * u); pp[i].y = s16c(d->y * u); pp[i].z = s16c(d->z * u);
  }
}

void k64_weather_fog(const k64_weather_t *w, float clear0, float clear1, int *start, int *end) {
  const k64_wx_params_t *c = &w->cur;
  float k = c->fog;
  float pr = (c->rain > c->snow ? c->rain : c->snow) * 0.35f;
  if (pr > k) k = pr;
  *start = (int)(clear0 + (2.f - clear0) * k);
  *end = (int)(clear1 + (45.f - clear1) * k);
}

void k64_weather_draw(k64_kgfx_list_t *l, k64_weather_t *w, const k64_glow_t *g, const k64_mat4_t *mvp,
                      const k64_viewport_t *vp) {
  if (!w->drawn || !w->blk) return;
  k64_particles_t *b = w->blk;
  b->count = (u16)w->drawn;
  b->flags = K64_PART_TEX | K64_PART_COLOR | K64_PART_Z;
  s32 sc = k64_kgfx_particles_scale(mvp, vp);
  k64_particles_set_scale(b, sc, sc);
  k64_dcache_writeback(b, sizeof(k64_particles_t) + w->drawn * 16);
  k64_kgfx_rdp(l, g->rdp[1], g->nrdp[1] * sizeof(u64));
  k64_kgfx_particles(l, b);
}
