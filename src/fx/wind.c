// kestrel64-sdk — fx kit: wind (see k64/fx/wind.h).
#include <k64/fx/wind.h>
#include <k64/mem.h>

#define SEGS 8          // quads per wind line
#define TWO_PI (2.f * K64_PI)

static u32 rng_next(u32 *r) { *r ^= *r << 13; *r ^= *r >> 17; *r ^= *r << 5; return *r; }
static float rnd(u32 *r) { return (float)(rng_next(r) & 0xFFFF) / 65536.f; }
static s16 s16c(float v) { return v > 32767.f ? 32767 : v < -32768.f ? -32768 : (s16)v; }
static k64_vec3_t cross(k64_vec3_t a, k64_vec3_t b) {
  return (k64_vec3_t){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

void k64_wind_init(k64_wind_t *w, float unit, u32 max_lines, u32 seed) {
  *w = (k64_wind_t){ 0 };
  w->dir = (k64_vec3_t){ 1.f, 0.f, 0.f };
  w->speed = 4.f;
  w->gust_amp = 0.5f;
  w->gust = 1.f;
  w->rng = seed ? seed : 0x9E3779B9u;
  w->unit = unit;
  w->box = 18.f;
  w->alpha = 0.55f;
  if (max_lines > 128) max_lines = 128;
  w->cap = max_lines;
  if (max_lines) {
    w->line = k64_mem_alloc(K64_ZONE_HEAP, max_lines * sizeof(k64_wind_line_t), 16);
    w->vtx = k64_mem_alloc(K64_ZONE_TEX, max_lines * SEGS * 4 * sizeof(k64_vtx_t), 16);
    for (u32 i = 0; i < max_lines; i++) w->line[i].life = -1.f;   // spawn on the first update
  }
  k64_mat_init(&w->mat, 0, K64_MAT_XLU | K64_MAT_UNLIT | K64_MAT_TWO);
}

static void spawn(k64_wind_t *w, k64_wind_line_t *ln, k64_vec3_t eye, bool scatter) {
  u32 *r = &w->rng;
  ln->spd = w->speed * w->gust * (0.8f + 0.4f * rnd(r));
  ln->life = 1.6f + 1.4f * rnd(r);
  ln->len = 0.30f + 0.25f * rnd(r);
  ln->curl_at = rnd(r) < 0.4f ? ln->life * (0.3f + 0.3f * rnd(r)) : -1.f;
  ln->curl_r = 0.35f + 0.5f * rnd(r);
  ln->wob = rnd(r) * TWO_PI;
  // upwind of a random point of the box, so the lines cross it during their life
  float back = ln->spd * ln->life * 0.5f;
  ln->o = (k64_vec3_t){ eye.x + (rnd(r) * 2.f - 1.f) * w->box - w->dir.x * back, 0.3f + 3.f * rnd(r),
                        eye.z + (rnd(r) * 2.f - 1.f) * w->box - w->dir.z * back };
  // a new field starts with lines at every stage of their life
  ln->age = scatter ? rnd(r) * (ln->life + ln->len) : 0.f;
}

// Point of the path at path time `tau`: straight along the wind, a slow wobble, and an
// optional loop in the (wind, up) plane during which forward travel pauses.
static k64_vec3_t path(const k64_wind_t *w, const k64_wind_line_t *ln, float tau) {
  k64_vec3_t d = w->dir, side = { -d.z, 0.f, d.x };
  float fwd = ln->spd * tau, up = 0.f;
  if (ln->curl_at >= 0.f) {
    float loop_t = TWO_PI * ln->curl_r / (ln->spd > 0.5f ? ln->spd : 0.5f);
    float s = k64_saturatef((tau - ln->curl_at) / loop_t), sn, cs;
    k64_sincosf(s * TWO_PI, &sn, &cs);
    fwd = ln->spd * (tau - loop_t * s) + ln->curl_r * sn;
    up = ln->curl_r * (1.f - cs);
  }
  up += 0.18f * k64_sinf(1.3f * tau + ln->wob);
  float sd = 0.30f * k64_sinf(0.9f * tau + ln->wob * 1.7f);
  return (k64_vec3_t){ ln->o.x + d.x * fwd + side.x * sd, ln->o.y + up, ln->o.z + d.z * fwd + side.z * sd };
}

void k64_wind_update(k64_wind_t *w, float dt, k64_vec3_t eye) {
  w->t += dt;
  float t = w->t;
  float l2 = w->dir.x * w->dir.x + w->dir.z * w->dir.z;
  w->dir = l2 > 1e-6f ? (k64_vec3_t){ w->dir.x * k64_rsqrtf(l2), 0.f, w->dir.z * k64_rsqrtf(l2) }
                      : (k64_vec3_t){ 1.f, 0.f, 0.f };
  float g = 1.f + w->gust_amp * (0.55f * k64_sinf(0.63f * t) + 0.30f * k64_sinf(1.71f * t + 1.3f) +
                                 0.15f * k64_sinf(3.1f * t + 0.4f));
  w->gust = g < 0.2f ? 0.2f : g;
  w->nq = 0;
  float bright = w->alpha * k64_saturatef(w->speed * 0.5f - 0.5f);   // no lines in still air
  if (!w->cap) return;
  k64_vtx_t *v = w->vtx;
  for (u32 i = 0; i < w->cap; i++) {
    k64_wind_line_t *ln = &w->line[i];
    if (ln->life < 0.f) spawn(w, ln, eye, true);
    ln->age += dt;
    if (ln->age > ln->life + ln->len) spawn(w, ln, eye, false);
    float fade = bright * k64_saturatef(ln->age * 2.5f) * k64_saturatef((ln->life + ln->len - ln->age) * 2.f);
    if (fade < 0.02f) continue;
    float head = ln->age < ln->life ? ln->age : ln->life, tail = ln->age - ln->len;
    if (tail < 0.f) tail = 0.f;
    if (head - tail < 0.02f) continue;
    k64_vec3_t p[SEGS + 1], s[SEGS + 1];
    for (u32 k = 0; k <= SEGS; k++) p[k] = path(w, ln, tail + (head - tail) * (float)k / SEGS);
    for (u32 k = 0; k <= SEGS; k++) {
      k64_vec3_t tg = k64_vec3_sub(p[k < SEGS ? k + 1 : k], p[k ? k - 1 : k]), to = k64_vec3_sub(p[k], eye);
      k64_vec3_t c = cross(tg, to);
      float cl = c.x * c.x + c.y * c.y + c.z * c.z, dist2 = to.x * to.x + to.y * to.y + to.z * to.z;
      // half width: thin up close, a little wider far away so it stays about a pixel
      float hw = (0.012f + 0.0035f * dist2 * k64_rsqrtf(dist2 + 1e-4f)) * w->unit;
      float sc = cl > 1e-8f ? hw * k64_rsqrtf(cl) : 0.f;
      s[k] = (k64_vec3_t){ c.x * sc, c.y * sc, c.z * sc };
    }
    for (u32 k = 0; k < SEGS; k++) {
      u8 a0 = k64_f2u8_sat(255.f * fade * (float)k / SEGS), a1 = k64_f2u8_sat(255.f * fade * (float)(k + 1) / SEGS);
      const k64_vec3_t *q[4] = { &p[k], &p[k], &p[k + 1], &p[k + 1] };
      const float sg[4] = { -1.f, 1.f, 1.f, -1.f };
      const k64_vec3_t *sv[4] = { &s[k], &s[k], &s[k + 1], &s[k + 1] };
      for (u32 j = 0; j < 4; j++, v++) {
        v->x = s16c(q[j]->x * w->unit + sg[j] * sv[j]->x);
        v->y = s16c(q[j]->y * w->unit + sg[j] * sv[j]->y);
        v->z = s16c(q[j]->z * w->unit + sg[j] * sv[j]->z);
        v->norm = 0;
        v->r = 235; v->g = 245; v->b = 255;
        v->a = j < 2 ? a0 : a1;
        v->s = v->t = 0;
      }
      w->nq++;
    }
  }
  if (w->nq) k64_dcache_writeback(w->vtx, w->nq * 4 * sizeof(k64_vtx_t));
}

void k64_wind_draw(k64_kgfx_list_t *l, const k64_wind_t *w) {
  if (!w->nq) return;
  k64_mat_bind(l, &w->mat);
  for (u32 q = 0; q < w->nq; q += 8) {
    u32 n = w->nq - q < 8 ? w->nq - q : 8;
    k64_kgfx_vtx(l, w->vtx + q * 4, n * 4, 0);
    for (u32 i = 0; i < n; i++) {
      u32 b = i * 4;
      k64_kgfx_tri2(l, b, b + 1, b + 2, b, b + 2, b + 3);
    }
  }
}

k64_vec3_t k64_wind_push(const k64_wind_t *w, k64_vec3_t p) {
  // gusts roll along the wind as a travelling wave; a quick flutter on top
  float along = p.x * w->dir.x + p.z * w->dir.z;
  float wave = k64_sinf((0.3f * w->speed + 1.f) * w->t - 0.35f * along);
  float flut = k64_sinf(5.3f * w->t + 1.3f * p.x + 0.7f * p.z);
  float lean = w->speed * (1.f / 25.f) * w->gust * (0.75f + 0.25f * wave) + 0.02f * flut * k64_saturatef(w->speed * 0.25f);
  if (lean > 0.6f) lean = 0.6f;
  return (k64_vec3_t){ w->dir.x * lean, 0.f, w->dir.z * lean };
}

void k64_wind_bend(k64_vtx_t *dst, const k64_vtx_t *src, u32 nv, k64_vec3_t push, s16 root_y, float height) {
  float ih = height > 1.f ? 1.f / height : 1.f;
  for (u32 i = 0; i < nv; i++) {
    dst[i] = src[i];
    float h = (float)(src[i].y - root_y);
    if (h <= 0.f) continue;
    float f = h * h * ih, ox = push.x * f, oz = push.z * f;
    dst[i].x = s16c((float)src[i].x + ox);
    dst[i].z = s16c((float)src[i].z + oz);
    dst[i].y = s16c((float)src[i].y - 0.5f * (ox * ox + oz * oz) / h);   // keep the stalk length
  }
}

void k64_wind_flag(k64_vtx_t *dst, const k64_vtx_t *src, u32 nv, const k64_wind_t *w, float len, float amp,
                   float phase) {
  float il = len > 1.f ? 1.f / len : 1.f;
  float a = amp * (0.15f + 0.85f * k64_saturatef(w->speed * w->gust * 0.125f));
  float om = 3.f + 0.5f * w->speed;
  for (u32 i = 0; i < nv; i++) {
    dst[i] = src[i];
    float u = k64_saturatef((float)src[i].x * il), sn, cs;
    k64_sincosf(7.f * u - om * w->t + phase, &sn, &cs);
    dst[i].z = s16c((float)src[i].z + a * u * sn);
    float dz = a * il * (sn + 7.f * u * cs);       // slope of the ripple along x
    float back = k64_kgfx_unpack_normal(src[i].norm).z < 0.f ? -1.f : 1.f;
    float nl = k64_rsqrtf(dz * dz + 1.f);
    dst[i].norm = k64_kgfx_pack_normal(-dz * nl * back, 0.f, nl * back);
  }
}
