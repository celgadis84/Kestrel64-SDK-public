// kestrel64-sdk — fx kit: sky and time of day (see k64/fx/sky.h).
#include <k64/fx/sky.h>
#include <k64/fx/weather.h>
#include <k64/mem.h>
#include <k64/rdp.h>
#include <k64/frustum.h>
#include <k64/debug.h>

#define RINGS 5
#define SEGS  16
#define CRINGS 5   // cloud cap rings x segments
#define CSEGS  16
#define CTEX   64  // cloud texture size (IA8: 4 KB, all of TMEM)

// Keyframes over the day: horizon, zenith, key light (sun, or moon at night), ambient, sun halo.
typedef struct { float h; u8 hor[3], zen[3], key[3], amb[3], halo[3]; } key_t;
static const key_t keys[] = {
  { 0.0f,  { 14, 18, 34 },   { 4, 6, 16 },     { 46, 56, 90 },    { 20, 22, 36 }, { 0, 0, 0 } },
  { 4.8f,  { 20, 24, 44 },   { 6, 8, 22 },     { 46, 56, 90 },    { 22, 24, 38 }, { 0, 0, 0 } },
  { 5.9f,  { 120, 80, 92 },  { 40, 50, 100 },  { 120, 72, 52 },   { 50, 46, 62 }, { 200, 90, 40 } },
  { 6.7f,  { 236, 152, 92 }, { 92, 122, 182 }, { 232, 150, 92 },  { 80, 72, 82 }, { 255, 140, 60 } },
  { 8.0f,  { 184, 204, 228 },{ 88, 140, 210 }, { 242, 226, 200 }, { 82, 84, 96 }, { 130, 110, 70 } },
  { 12.0f, { 172, 198, 230 },{ 60, 116, 206 }, { 252, 242, 222 }, { 86, 88, 100 },{ 100, 90, 60 } },
  { 16.5f, { 192, 202, 220 },{ 80, 126, 202 }, { 246, 226, 196 }, { 84, 82, 96 }, { 130, 110, 70 } },
  { 18.2f, { 240, 140, 80 }, { 80, 100, 170 }, { 236, 140, 80 },  { 76, 62, 70 }, { 255, 120, 50 } },
  { 19.1f, { 110, 70, 92 },  { 35, 40, 92 },   { 110, 62, 60 },   { 46, 40, 56 }, { 180, 70, 40 } },
  { 20.2f, { 22, 26, 48 },   { 6, 8, 24 },     { 46, 56, 90 },    { 22, 24, 38 }, { 0, 0, 0 } },
  { 24.0f, { 14, 18, 34 },   { 4, 6, 16 },     { 46, 56, 90 },    { 20, 22, 36 }, { 0, 0, 0 } },
};

static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
static float smooth(float a, float b, float x) { float t = sat((x - a) / (b - a)); return t * t * (3.f - 2.f * t); }
static u8 u8c(float v) { return v <= 0.f ? 0 : v >= 255.f ? 255 : (u8)v; }
static void lerp3(u8 out[3], const u8 a[3], const u8 b[3], float t) {
  for (int i = 0; i < 3; i++) out[i] = u8c((float)a[i] + ((float)b[i] - (float)a[i]) * t + 0.5f);
}

static u32 rng_next(u32 *r) { *r ^= *r << 13; *r ^= *r >> 17; *r ^= *r << 5; return *r; }
static float rnd(u32 *r) { return (float)(rng_next(r) & 0xFFFF) / 65536.f; }

// Tiling value noise: lattice of `p` x `p` cells over the texture, smooth interpolation.
static float lattice(u32 x, u32 y, u32 oct) {
  u32 h = x * 374761393u + y * 668265263u + oct * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return (float)((h ^ (h >> 16)) & 0xFFFF) / 65535.f;
}
static float vnoise(float x, float y, u32 p, u32 oct) {
  u32 x0 = (u32)x, y0 = (u32)y;
  float fx = x - (float)x0, fy = y - (float)y0;
  fx = fx * fx * (3.f - 2.f * fx); fy = fy * fy * (3.f - 2.f * fy);
  u32 x1 = (x0 + 1) % p, y1 = (y0 + 1) % p;
  x0 %= p; y0 %= p;
  float a = lattice(x0, y0, oct), b = lattice(x1, y0, oct), c = lattice(x0, y1, oct), d = lattice(x1, y1, oct);
  return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

// Cloud texture (IA8: intensity = the darker cores, alpha = density) and the cap they are on:
// rings from overhead out to near the horizon, sagging towards it, faded out at the rim.
static void clouds_init(k64_sky_t *s) {
  u8 *px = k64_mem_alloc(K64_ZONE_TEX, CTEX * CTEX, 16);
  for (u32 y = 0; y < CTEX; y++)
    for (u32 x = 0; x < CTEX; x++) {
      float n = 0.f, amp = 0.5f;
      for (u32 o = 0, p = 4; o < 4; o++, p *= 2, amp *= 0.5f)
        n += amp * vnoise((float)x * p / CTEX, (float)y * p / CTEX, p, o);
      float d = sat((n - 0.36f) * 3.4f);                 // 0 clear .. 1 thick
      u32 a = (u32)(d * 15.f + 0.5f), i = (u32)(15.f * (1.f - 0.4f * d * d) + 0.5f);
      px[y * CTEX + x] = (u8)(i << 4 | a);
    }
  k64_dcache_writeback(px, CTEX * CTEX);
  s->cloud_tex = (k64_tex_t){ .width = CTEX, .height = CTEX, .fmt = K64_FMT_IA, .siz = K64_SIZ_8,
                              .line_bytes = CTEX, .tmem_line = CTEX / 8, .pixels = px, .levels = 1 };
  k64_mat_init(&s->cloud_mat, &s->cloud_tex, K64_MAT_XLU | K64_MAT_NOZ | K64_MAT_UNLIT | K64_MAT_TWO | K64_MAT_WRAP);
  s->cloud_nq = CRINGS * CSEGS;
  s->cloud_v = k64_mem_alloc(K64_ZONE_TEX, s->cloud_nq * 4 * sizeof(k64_vtx_t), 16);
  s->cloud_fade = k64_mem_alloc(K64_ZONE_HEAP, s->cloud_nq * 4, 4);
  float R = s->radius, tpm = (float)CTEX / (0.3f * R);   // texels per metre: a tile every 0.3 R
  k64_vtx_t *v = s->cloud_v;
  u32 n = 0;
  for (u32 j = 0; j < CSEGS; j++)      // sector-major: one azimuth sector's rings are consecutive
    for (u32 i = 0; i < CRINGS; i++) {
      static const u8 ci[4] = { 0, 1, 1, 0 }, cj[4] = { 0, 0, 1, 1 };
      for (u32 k = 0; k < 4; k++, n++) {
        float r = (float)(i + ci[k]) / CRINGS, a = 2.f * K64_PI * (float)(j + cj[k]) / CSEGS;
        float d = 0.95f * R * r, x = d * k64_cosf(a), z = d * k64_sinf(a), y = R * (0.2f - 0.16f * r * r);
        v[n] = (k64_vtx_t){ .x = (s16)(x * s->unit), .y = (s16)(y * s->unit), .z = (s16)(z * s->unit),
                            .s = (s16)(x * tpm * 32.f), .t = (s16)(z * tpm * 32.f) };
        s->cloud_fade[n] = u8c(255.f * sat((1.f - r) * 2.2f));
      }
    }
  k64_geo_cells_init(&s->cloud_cells, v, s->cloud_nq, CRINGS);
}

void k64_sky_wind(k64_sky_t *s, float dt) {
  float k = (1.f + 1.5f * s->cover) * dt;
  s->cloud_s += 1.6f * k;
  s->cloud_t += 0.7f * k;
  if (s->cloud_s >= CTEX) s->cloud_s -= CTEX;
  if (s->cloud_t >= CTEX) s->cloud_t -= CTEX;
  k64_mat_scroll(&s->cloud_mat, s->cloud_s, s->cloud_t);
}

void k64_sky_init(k64_sky_t *s, float unit, float radius, u32 nstars) {
  *s = (k64_sky_t){ 0 };
  s->unit = unit;
  s->radius = radius;
  u32 nq = (RINGS + 1) * SEGS;
  k64_vtx_t *v = k64_mem_alloc(K64_ZONE_TEX, nq * 4 * sizeof(k64_vtx_t), 16);
  k64_geo_init(&s->dome, v, nq, unit);
  static const u8 black[3] = { 0, 0, 0 }, white[3] = { 255, 255, 255 };
  k64_geo_dome(&s->dome, (k64_vec3_t){ 0, 0, 0 }, radius, radius * 0.3f, RINGS, SEGS, black, white);
  u32 nv = s->dome.nq * 4;
  {   // ring-major -> sector-major (the quads do not overlap: draw order is free), then the cells
    k64_vtx_t t[(RINGS + 1) * SEGS * 4];     // 6 KB of stack, once
    for (u32 j = 0; j < RINGS + 1; j++)
      for (u32 i = 0; i < SEGS; i++)
        for (u32 k = 0; k < 4; k++) t[(i * (RINGS + 1) + j) * 4 + k] = v[(j * SEGS + i) * 4 + k];
    for (u32 i = 0; i < nv; i++) v[i] = t[i];
    k64_geo_cells_init(&s->dome_cells, v, s->dome.nq, RINGS + 1);
  }
  // The quads repeat their shared corners: the colour is computed once per distinct point (same
  // position and gradient: same inputs, same colour) and copied to its vertices.
  s->dome_pt = k64_mem_alloc(K64_ZONE_HEAP, nv, 4);
  u16 first[256];                                         // a vertex of each distinct point
  u32 np = 0;
  for (u32 i = 0; i < nv; i++) {
    u32 p = 0;
    while (p < np && !(v[first[p]].x == v[i].x && v[first[p]].y == v[i].y && v[first[p]].z == v[i].z &&
                       v[first[p]].r == v[i].r))
      p++;
    K64_ASSERT(p < 256);
    if (p == np) first[np++] = (u16)i;
    s->dome_pt[i] = (u8)p;
  }
  s->dome_npt = np;
  s->grad = k64_mem_alloc(K64_ZONE_HEAP, np, 4);
  s->vdir = k64_mem_alloc(K64_ZONE_HEAP, np * sizeof(k64_vec3_t), 8);
  for (u32 p = 0; p < np; p++) {
    const k64_vtx_t *q = &v[first[p]];
    s->grad[p] = q->r;                                    // the gradient position, 0 horizon .. 255 zenith
    s->vdir[p] = k64_vec3_normalize((k64_vec3_t){ (float)q->x, (float)q->y, (float)q->z });
  }
  k64_mat_init(&s->dome_mat, 0, K64_MAT_UNLIT | K64_MAT_NOZ);
  // stars: random directions above the horizon, fill rectangles in the PRIM colour
  if (nstars > 1024) nstars = 1024;
  s->nstars = nstars;
  if (nstars) {
    s->star_blk = k64_mem_alloc(K64_ZONE_TEX, sizeof(k64_particles_t) + nstars * 16, 16);
    s->star_lum = k64_mem_alloc(K64_ZONE_HEAP, nstars, 4);
    s->star_blk->count = (u16)nstars;
    s->star_blk->flags = K64_PART_COLOR;
    u32 r = 0x9E3779B9u;
    float rr = radius * 0.92f * unit;
    for (u32 i = 0; i < nstars; i++) {
      float y = 0.06f + 0.94f * k64_sqrtf(rnd(&r)), a = 2.f * K64_PI * rnd(&r), q = k64_sqrtf(1.f - y * y);
      k64_particle_t *p = &s->star_blk->p[i];
      p->x = (s16)(q * k64_cosf(a) * rr); p->y = (s16)(y * rr); p->z = (s16)(q * k64_sinf(a) * rr);
      float b = rnd(&r);
      p->size = (u16)(radius * unit * (b > 0.9f ? 0.0045f : 0.003f));
      s->star_lum[i] = (u8)(110 + 145 * b * b);
      p->r = p->g = p->b = 0; p->a = 255; p->s = p->t = 0;
    }
    s->star_rdp = k64_mem_alloc(K64_ZONE_TEX, 4 * sizeof(u64), 16);
    s->star_rdp[0] = k64_rdpc_sync_pipe();
    s->star_rdp[1] = k64_rdpc_other_modes(K64_OM_1C_OPAQUE);
    s->star_rdp[2] = k64_rdpc_combine(K64_CC_PRIM);
    k64_dcache_writeback(s->star_rdp, 4 * sizeof(u64));
  }
  clouds_init(s);
  k64_sky_update(s, 12.f, 0);
}

static void grey(u8 c[3], float k, float dark) {
  float l = 0.3f * c[0] + 0.55f * c[1] + 0.15f * c[2];
  for (int i = 0; i < 3; i++) c[i] = u8c(((float)c[i] + (l - (float)c[i]) * k) * dark);
}

// Star twinkle: every update, also when the colours are unchanged.
static void stars_update(k64_sky_t *s) {
  if (s->nstars && s->stars > 0.01f) {
    static u32 tw = 0x1234567u;
    for (u32 i = 0; i < s->nstars; i++) {
      float l = s->star_lum[i] * s->stars;
      if ((rng_next(&tw) & 15) == 0) l *= 0.6f;           // twinkle
      k64_particle_t *p = &s->star_blk->p[i];
      p->r = u8c(l * 0.92f); p->g = u8c(l * 0.95f); p->b = u8c(l);
    }
    k64_dcache_writeback(s->star_blk, sizeof(k64_particles_t) + s->nstars * 16);
  }
}

void k64_sky_update(k64_sky_t *s, float hours, const k64_wx_params_t *wx) {
  while (hours >= 24.f) hours -= 24.f;
  while (hours < 0.f) hours += 24.f;
  float in_o = wx ? wx->overcast : 0.f, in_fog = wx ? wx->fog : 0.f, in_flash = wx ? wx->flash : 0.f;
  // Same inputs as the last update: every colour below comes out the same, skip to the stars.
  if (s->in_valid && hours == s->hours && in_o == s->in_overcast && in_fog == s->in_fog &&
      in_flash == s->flash) {
    stars_update(s);
    return;
  }
  s->in_valid = true;
  s->in_overcast = in_o;
  s->in_fog = in_fog;
  s->hours = hours;
  u32 k = 0;
  while (k + 2 < K64_ARRAY_LEN(keys) && hours >= keys[k + 1].h) k++;
  const key_t *a = &keys[k], *b = &keys[k + 1];
  float t = (hours - a->h) / (b->h - a->h);
  u8 key[3];
  lerp3(s->horizon, a->hor, b->hor, t);
  lerp3(s->zenith, a->zen, b->zen, t);
  lerp3(key, a->key, b->key, t);
  lerp3(s->amb, a->amb, b->amb, t);
  lerp3(s->halo, a->halo, b->halo, t);
  // sun path: rises in the east (+x) at 6:24, sets in the west at 18:24, tilted to the south (-z)
  float ang = (hours - 6.4f) / 12.f * K64_PI, tilt = 0.45f;
  float ca = k64_cosf(ang), sa = k64_sinf(ang);
  s->sun = (k64_vec3_t){ ca, sa * k64_cosf(tilt), -sa * k64_sinf(tilt) };
  s->moon = (k64_vec3_t){ -s->sun.x * 0.9f, -s->sun.y, -s->sun.z * 0.9f + 0.3f };
  s->moon = k64_vec3_normalize(s->moon);
  s->day = smooth(-0.1f, 0.25f, s->sun.y);
  // the key light follows whichever is up, faded out near the horizon to hide the switch
  bool by_sun = s->sun.y > 0.f;
  s->key_dir = by_sun ? s->sun : s->moon;
  float fade = sat((by_sun ? s->sun.y : s->moon.y) / 0.08f);
  for (int i = 0; i < 3; i++) s->key[i] = u8c(key[i] * fade);
  float o = wx ? wx->overcast : 0.f, fog = wx ? wx->fog : 0.f;
  s->flash = wx ? wx->flash : 0.f;
  s->stars = sat((0.1f - s->sun.y) / 0.25f) * (1.f - o);
  if (o > 0.f) {
    grey(s->horizon, o * 0.85f, 1.f - 0.3f * o);
    grey(s->zenith, o * 0.9f, 1.f - 0.25f * o);
    float lost = 0.75f * o;
    for (int i = 0; i < 3; i++) {
      s->amb[i] = u8c(s->amb[i] * (1.f - 0.15f * o) + s->key[i] * lost * 0.3f);
      s->key[i] = u8c(s->key[i] * (1.f - lost));
      s->halo[i] = u8c(s->halo[i] * (1.f - o));
    }
  }
  for (int i = 0; i < 3; i++) s->fog[i] = s->horizon[i];
  if (fog > 0.f) grey(s->fog, fog * 0.6f, 1.f);
  if (s->flash > 0.f) {
    static const u8 bolt[3] = { 220, 226, 255 };
    float f = s->flash;
    lerp3(s->horizon, s->horizon, bolt, f * 0.7f);
    lerp3(s->zenith, s->zenith, bolt, f * 0.6f);
    lerp3(s->fog, s->fog, bolt, f * 0.5f);
    lerp3(s->amb, s->amb, bolt, f * 0.6f);
  }
  // fill: sky bounce from the side opposite the key, a share of the zenith colour
  s->fill_dir = k64_vec3_normalize((k64_vec3_t){ -s->key_dir.x, 0.7f, -s->key_dir.z });
  for (int i = 0; i < 3; i++) s->fill[i] = u8c(s->zenith[i] * 0.35f);
  // dome: gradient + halo around the sun (and a faint one around the moon)
  k64_vtx_t *v = s->dome.v;
  u32 nv = s->dome.nq * 4;
  float night = 1.f - s->day;
  // u8 -> float conversions hoisted out of the per-vertex loop (same values, same order)
  float hor[3], dzh[3], hal[3];
  for (int c = 0; c < 3; c++) {
    hor[c] = s->horizon[c];
    dzh[c] = s->zenith[c] - s->horizon[c];
    hal[c] = s->halo[c];
  }
  u8 rgb[256][3];
  for (u32 i = 0; i < s->dome_npt; i++) {
    float g = s->grad[i] * (1.f / 255.f);
    k64_vec3_t d = s->vdir[i];
    float ds = d.x * s->sun.x + d.y * s->sun.y + d.z * s->sun.z;
    float dm = d.x * s->moon.x + d.y * s->moon.y + d.z * s->moon.z;
    float hs = 0.f, hm = 0.f;
    if (ds > 0.f) {                                       // ds^12: a tight glow, wider near the horizon
      float d2 = ds * ds, d4 = d2 * d2;
      hs = (d4 * d4 * d4 + 0.35f * d4) * (1.f - 0.5f * g);
    }
    if (dm > 0.9f && night > 0.f) { hm = (dm - 0.9f) * 10.f; hm *= hm * night * (1.f - o) * 0.5f; }
    rgb[i][0] = u8c(hor[0] + dzh[0] * g + hal[0] * hs + 80.f * hm);
    rgb[i][1] = u8c(hor[1] + dzh[1] * g + hal[1] * hs + 90.f * hm);
    rgb[i][2] = u8c(hor[2] + dzh[2] * g + hal[2] * hs + 110.f * hm);
  }
  for (u32 i = 0; i < nv; i++) {
    const u8 *c = rgb[s->dome_pt[i]];
    v[i].r = c[0]; v[i].g = c[1]; v[i].b = c[2];
  }
  k64_dcache_writeback(v, nv * sizeof(k64_vtx_t));
  // clouds: lit by the key (orange at dawn / dusk, dim blue under the moon) over the ambient,
  // a share of the horizon colour; more opaque and greyer as the overcast grows
  s->cover = 0.75f + 0.25f * o;
  u8 cc[3];
  for (int i = 0; i < 3; i++)
    cc[i] = u8c(s->amb[i] * 1.2f + s->key[i] * 0.85f + s->horizon[i] * 0.3f + 255.f * 0.5f * s->flash);
  float cov = s->cover;
  if (!s->cloud_ok || cov != s->cloud_cov || cc[0] != s->cloud_cc[0] || cc[1] != s->cloud_cc[1] ||
      cc[2] != s->cloud_cc[2]) {                          // the vertices hold other values: rewrite them
    s->cloud_ok = true;
    s->cloud_cov = cov;
    for (int i = 0; i < 3; i++) s->cloud_cc[i] = cc[i];
    for (u32 i = 0; i < s->cloud_nq * 4; i++) {
      k64_vtx_t *c = &s->cloud_v[i];
      c->r = cc[0]; c->g = cc[1]; c->b = cc[2];
      c->a = u8c(s->cloud_fade[i] * cov);
    }
    k64_dcache_writeback(s->cloud_v, s->cloud_nq * 4 * sizeof(k64_vtx_t));
  }
  stars_update(s);
}

void k64_sky_stars_scale(k64_sky_t *s, const k64_mat4_t *mvp, const k64_viewport_t *vp) {
  k64_frustum_from_matrix((k64_frustum_t *)s->view, mvp);
  s->view_ok = true;
  if (!s->nstars) return;
  s32 sc = k64_kgfx_particles_scale(mvp, vp);
  k64_particles_set_scale(s->star_blk, sc, sc);
  k64_dcache_writeback(s->star_blk, 16);
}

void k64_sky_lights(const k64_sky_t *s, k64_kgfx_lights_t *out, const k64_mat4_t *model) {
  k64_kgfx_light_t lt[2] = {
    { s->key_dir, s->key[0], s->key[1], s->key[2] },
    { s->fill_dir, s->fill[0], s->fill[1], s->fill[2] },
  };
  k64_kgfx_lights_set(out, lt, 2, s->amb[0], s->amb[1], s->amb[2], model);
}

void k64_sky_draw(k64_kgfx_list_t *l, const k64_sky_t *s) {
  const k64_frustum_t *f = (const k64_frustum_t *)s->view;
  k64_mat_bind(l, &s->dome_mat);
  if (s->view_ok) k64_geo_cells_draw(l, s->dome.v, s->dome.nq, &s->dome_cells, f, K64_FRUSTUM_SIDES);
  else k64_geo_draw(l, s->dome.v, s->dome.nq);
  if (s->nstars && s->stars > 0.01f) {
    k64_kgfx_rdp(l, s->star_rdp, 3 * sizeof(u64));
    k64_kgfx_particles(l, s->star_blk);
  }
  k64_mat_bind(l, &s->cloud_mat);
  if (s->view_ok) k64_geo_cells_draw(l, s->cloud_v, s->cloud_nq, &s->cloud_cells, f, K64_FRUSTUM_SIDES);
  else k64_geo_draw(l, s->cloud_v, s->cloud_nq);
}
