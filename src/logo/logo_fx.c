// kestrel64-sdk — relief maps, per-pixel lighting and sound of the boot logos (logo_fx.h).
#include "logo_fx.h"
#include "logo2d_data.h"

float lfx_sat(float x) { return x < 0.f ? 0.f : x > 1.f ? 1.f : x; }
float lfx_smooth(float x) { x = lfx_sat(x); return x * x * (3.f - 2.f * x); }
static u8 c8(float v) { return (u8)(s32)(v <= 0.f ? 0.f : v >= 255.f ? 255.f : v); }
u32 lfx_rgba(const u8 c[3], float k, float a) {
  return (u32)c8(c[0] * k) << 24 | (u32)c8(c[1] * k) << 16 | (u32)c8(c[2] * k) << 8 | c8(a * 255.f);
}

// ---- normals as indices ----------------------------------------------------------------------
u8 lfx_normal(float gx, float gy, u32 x, u32 y) {
  static const u8 bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
  float s = 1.f / (k64_fabsf(gx) + k64_fabsf(gy) + 1.f);
  float px = -gx * s, py = -gy * s, th = (bayer[(y & 3) * 4 + (x & 3)] + 0.5f) * (1.f / 16.f);
  int u = (int)((px + py) * 7.f + 7.f + th), v = (int)((px - py) * 6.f + 6.f + th);
  return (u8)((v > 12 ? 12 : v) * 16 + (u > 14 ? 14 : u));
}

static k64_vec3_t nrm[LFX_NONE];                 // filled by lfx_glow (once per logo)

static void make_normals(void) {
  for (u32 i = 0; i < 208; i++) {
    float u = ((int)(i & 15) - 7) / 7.f, v = ((int)(i >> 4) - 6) / 6.f;
    float px = (u + v) * 0.5f, py = (u - v) * 0.5f, z = 1.f - k64_fabsf(px) - k64_fabsf(py);
    nrm[i] = k64_vec3_normalize((k64_vec3_t){ px, py, z > 0.f ? z : 0.f });
  }
  for (u32 i = 208; i < LFX_NONE; i++) {         // outline: a 50 degree slope facing outwards
    float a = ((i & 15) >> 1) * (K64_PI / 4.f);
    nrm[i] = (k64_vec3_t){ k64_cosf(a) * 0.77f, k64_sinf(a) * 0.77f, 0.64f };
  }
}

static float tone(const lfx_light_t *p, k64_vec3_t hv, k64_vec3_t n, float *sp) {
  float nl = k64_vec3_dot(n, p->l), v = p->amb, h = 0.f;
  if (nl > 0.f) {
    v += p->dif * nl;
    h = k64_vec3_dot(n, hv);
    for (u32 k = 0; k < p->shine; k++) h *= h;
  }
  if (p->env > 0.f) {
    float rx = 2.f * n.z * n.x, ry = 2.f * n.z * n.y;
    float e = ry > 0.f ? 0.28f + 0.5f * ry : 0.12f + 0.12f * ry, q = 1.f - k64_fabsf(ry - 0.04f) * 5.f;
    if (q > 0.f) e += 0.45f * q;
    q = 1.f - k64_fabsf(rx + 0.5f) * 5.f;
    if (q > 0.f && ry > -0.15f) { e += 0.5f * q; h += 0.45f * q * q; }
    v += p->env * e;
  }
  *sp = h * p->spec;
  return v;
}

static k64_vec3_t half_of(const lfx_light_t *p) {
  return k64_vec3_normalize((k64_vec3_t){ p->l.x, p->l.y, p->l.z + 1.001f });
}
float lfx_tone(const lfx_light_t *p, k64_vec3_t n, float *sp) { return tone(p, half_of(p), n, sp); }

void lfx_light(u16 *base, u16 *spec, const lfx_light_t *p) {
  const k64_vec3_t hv = half_of(p), s = p->ax.s, t = p->ax.t, o = p->ax.n;
  for (u32 i = 0; i < LFX_NONE; i++) {
    if (i < 208 && (i & 15) == 15) continue;
    k64_vec3_t m = nrm[i];
    float sp, cov = i < 208 ? 255.f : (i & 1) ? 180.f : 85.f;
    float v = tone(p, hv, (k64_vec3_t){ m.x * s.x + m.y * t.x + m.z * o.x, m.x * s.y + m.y * t.y + m.z * o.y,
                                        m.x * s.z + m.y * t.z + m.z * o.z }, &sp);
    base[i] = (u16)(c8(v * 255.f) << 8 | (u32)cov);
    if (spec) spec[i] = (u16)(0xFF00 | c8(sp > 1.f ? cov : sp * cov));
  }
  base[LFX_NONE] = 0;
  if (spec) spec[LFX_NONE] = 0;
}

// ---- coverage --------------------------------------------------------------------------------
void lfx_bird(u8 *cov, int w, int h, float x, float y, float size) {
  const float s = size / (LOGO2D_BOX_Y1 - LOGO2D_BOX_Y0) * 0.5f * 4.f;   // half units -> 1/4 px
  const float ox = x * 4.f - 2.f * LOGO2D_BOX_X0 * s, oy = y * 4.f - 2.f * LOGO2D_BOX_Y0 * s;
  int y0 = (int)(y * 4.f), y1 = (int)((y + size) * 4.f) + 1;
  for (int sy = y0 < 0 ? 0 : y0; sy < y1 && sy < 4 * h; sy++) {          // 4 x 4 samples, even-odd
    float Y = sy + 0.5f, xs[48];
    u32 nx = 0;
    for (u32 i = 0; i < LOGO2D_NPTS && nx < 48; i++) {
      const u16 *p = logo2d_shape[i], *q = logo2d_shape[i + 1 == LOGO2D_NPTS ? 0 : i + 1];
      float ya = p[1] * s + oy, yb = q[1] * s + oy;
      if ((ya <= Y) == (yb <= Y)) continue;
      float X = p[0] * s + ox + (Y - ya) * (q[0] - (float)p[0]) * s / (yb - ya);
      u32 k = nx++;
      while (k && xs[k - 1] > X) { xs[k] = xs[k - 1]; k--; }
      xs[k] = X;
    }
    u8 *row = cov + (sy >> 2) * w;
    for (u32 i = 0; i + 1 < nx; i += 2)
      for (int a = (int)(xs[i] + 0.5f), b = (int)(xs[i + 1] + 0.5f); a < b; a++)
        if (a >= 0 && a < 4 * w) row[a >> 2]++;
  }
  // the eye: a hole
  float ex = (LOGO2D_EYE_X * 2 * s + ox) * 0.25f, ey = (LOGO2D_EYE_Y * 2 * s + oy) * 0.25f, r = size * 0.017f + 0.4f;
  for (int j = (int)(ey - r); j <= (int)(ey + r); j++)
    for (int i = (int)(ex - r); i <= (int)(ex + r); i++) {
      float dx = i + 0.5f - ex, dy = j + 0.5f - ey;
      if (dx * dx + dy * dy < r * r) cov[j * w + i] = 0;
    }
}

void lfx_title(u8 *cov, int w, int x, int y) {
  for (u32 i = 0; i < LOGO2D_NLETTER; i++) {
    const s16 *L = logo2d_letter[i];
    const u8 *g = logo2d_glyph[L[1]];
    for (int r = 0; r < LOGO2D_ATLAS_H; r++)
      for (int c = 0; c < g[1]; c++) {
        u32 s = g[0] + c, b = logo2d_atlas[r * (LOGO2D_ATLAS_W / 2) + (s >> 1)];
        u32 a = (s & 1) ? b & 15 : b >> 4;
        u8 *o = &cov[(y + r) * w + x + L[0] + c];
        a += a >> 3;                             // 0..15 -> 0..16
        if (a > *o) *o = (u8)a;
      }
  }
}

void lfx_ring(u8 *cov, int w, int h, float cx, float cy, float r0, float r1) {
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = k64_sqrtf(dx * dx + dy * dy);
      float a = lfx_sat((r1 - d < d - r0 ? r1 - d : d - r0) + 0.5f) * 16.f;
      if (a > cov[y * w + x]) cov[y * w + x] = (u8)a;
    }
}

static float atlas_at(int s, int t, u32 g) {
  if (s < 0 || t < 0 || s >= logo2d_glyph[g][1] || t >= LOGO2D_ATLAS_H) return 0.f;
  u32 x = (u32)(logo2d_glyph[g][0] + s), b = logo2d_atlas[t * (LOGO2D_ATLAS_W / 2) + (int)(x >> 1)];
  return (float)((x & 1) ? b & 15 : b >> 4) * (1.f / 15.f);
}

void lfx_glyph(u8 *cov, int w, float x, float y, float scale, u32 g) {
  int cw = (int)(logo2d_glyph[g][1] * scale), ch = (int)(LOGO2D_ATLAS_H * scale);
  for (int j = 0; j < ch; j++)
    for (int i = 0; i < cw; i++) {
      float u = (i + 0.5f) / scale + 0.5f, v = (j + 0.5f) / scale + 0.5f;
      int s = (int)u, t = (int)v;
      u -= s; v -= t;
      float a = (atlas_at(s - 1, t - 1, g) * (1.f - u) + atlas_at(s, t - 1, g) * u) * (1.f - v)
              + (atlas_at(s - 1, t, g) * (1.f - u) + atlas_at(s, t, g) * u) * v;
      a = lfx_sat((a - 0.5f) * scale + 0.5f) * 16.f;           // back to a one pixel edge
      u8 *o = &cov[((int)y + j) * w + (int)x + i];
      if (a > *o) *o = (u8)a;
    }
}

// ---- coverage -> relief ------------------------------------------------------------------------
void lfx_emboss(lfx_map_t *m, const u8 *cov, int y0, int y1, float r, float depth) {
  const int w = m->w, n = y1 - y0;
  const u8 *c = cov + y0 * w;
  float *h = k64_mem_alloc(K64_ZONE_HEAP, (u32)(w * n) * 4, 16);
  // distance to the outline (chamfer 1 / 1.4), then a round shoulder
  for (int i = 0; i < w * n; i++) h[i] = c[i] >= 16 ? 1e3f : c[i] * (1.f / 16.f);
#define RELAX(o, d) if (h[i + (o)] + (d) < h[i]) h[i] = h[i + (o)] + (d)
  for (int i = w + 1; i < w * n - 1; i++) { RELAX(-1, 1.f); RELAX(-w, 1.f); RELAX(-w - 1, 1.4f); RELAX(1 - w, 1.4f); }
  for (int i = w * n - w - 2; i > 0; i--) { RELAX(1, 1.f); RELAX(w, 1.f); RELAX(w + 1, 1.4f); RELAX(w - 1, 1.4f); }
#undef RELAX
  for (int i = 0; i < w * n; i++) {
    float d = 1.f - (h[i] < r ? h[i] / r : 1.f);
    h[i] = h[i] <= 0.f ? 0.f : k64_sqrtf(1.f - d * d) * r * depth;
  }
  for (u32 pass = 0; pass < 2; pass++)           // the creases of the distance field, softened
    for (int i = w + 1; i < w * n - w - 1; i++)
      if (c[i]) h[i] = (h[i] * 2.f + h[i - 1] + h[i + 1] + h[i - w] + h[i + w]) * (1.f / 6.f);
  for (int y = 1; y < n - 1; y++)
    for (int x = 1; x < w - 1; x++) {
      int i = y * w + x;
      if (c[i] < 3) continue;
      float gx = (h[i + 1] - h[i - 1]) * 0.5f, gy = (h[i + w] - h[i - w]) * 0.5f;
      u8 *o = &m->px[y0 * w + i];
      if (c[i] >= 14) *o = lfx_normal(gx, gy, (u32)x, (u32)y);
      else {
        int a = (int)(k64_atan2f(-gy, -gx) * (4.f / K64_PI) + 8.5f) & 7;
        *o = (u8)(208 + a * 2 + (c[i] >= 8));
      }
    }
}

void lfx_glow(u8 *glow, u8 *star) {
  make_normals();
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 32; x++) {
      float dx = k64_fabsf(x - 15.5f) / 15.5f, dy = k64_fabsf(y - 15.5f) / 15.5f;
      float d = lfx_sat(1.f - k64_sqrtf(dx * dx + dy * dy)), e = d * d;
      glow[y * 32 + x] = c8(255.f * e * (0.35f + 0.65f * e));
      float a = 0.012f * d / (dx * dy + 0.012f) * d;                     // hyperbolas: thin arms
      star[y * 32 + x] = c8(255.f * a);
    }
}

u64 *lfx_sprite_mode(u64 *p, const u8 *glow) {
  *p++ = k64_rdpc_sync_pipe();
  *p++ = k64_rdpc_sync_load();
  *p++ = k64_rdpc_sync_tile();
  *p++ = k64_rdpc_tex_image(K64_FMT_I, K64_SIZ_8, 32, K64_PHYS(glow));
  *p++ = k64_rdpc_set_tile(K64_FMT_I, K64_SIZ_8, 4, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  *p++ = k64_rdpc_load_tile(7, 0, 0, 31 << 2, 63 << 2);
  *p++ = k64_rdpc_sync_tile();
  for (u32 k = 0; k < 2; k++) {
    *p++ = k64_rdpc_set_tile(K64_FMT_I, K64_SIZ_8, 4, k * 128, k, 0, 1, 0, 0, 0, 1, 0, 0, 0);
    *p++ = k64_rdpc_tile_size(k, 0, 0, 31 << 2, 31 << 2);
  }
  *p++ = k64_rdpc_other_modes(K64_OM_1C_SCREEN | K64_OM_SAMPLE_BILINEAR);
  *p++ = k64_rdpc_combine(K64_CC_SCREEN_PRIM);
  return p;
}

u64 *lfx_sprite(u64 *p, int w, int h, u32 tile, float x, float y, float size, const u8 rgb[3], float a) {
  if (a <= 0.f || size < 1.f) return p;
  float x0 = x - size * 0.5f, y0 = y - size * 0.5f, x1 = x0 + size, y1 = y0 + size, s = 0.f, t = 0.f, k = 32.f / size;
  if (x0 < 0.f) { s = -x0 * k; x0 = 0.f; }
  if (y0 < 0.f) { t = -y0 * k; y0 = 0.f; }
  if (x1 > w) x1 = (float)w;
  if (y1 > h) y1 = (float)h;
  if (x1 <= x0 || y1 <= y0) return p;
  *p++ = k64_rdpc_sync_pipe();
  *p++ = k64_rdpc_prim_color(lfx_rgba(rgb, 1.f, lfx_sat(a)), 0, 0);
  *p++ = k64_rdpc_tex_rect0(tile, (u32)(x0 * 4.f), (u32)(y0 * 4.f), (u32)(x1 * 4.f), (u32)(y1 * 4.f));
  *p++ = k64_rdpc_tex_rect1((s16)(s * 32.f), (s16)(t * 32.f), (s16)(k * 1024.f), (s16)(k * 1024.f));
  return p;
}

// ---- sound -----------------------------------------------------------------------------------
#define ARATE 22050
#define AFRAMES 1472
#define NV 20                                    // bell partials ringing at once
typedef struct { u32 ph, inc; float l, r, k; } voice_t;
static float *sine;
static voice_t vc[NV];
static const lfx_note_t *note;
static u32 nnote, next_note, next_v, clk, seed;
static float sw0, sw1, lp1, lp2;

void lfx_audio_start(const lfx_note_t *notes, u32 n, float swell_t0, float swell_t1) {
  sine = k64_mem_alloc(K64_ZONE_HEAP, 1024 * 4, 16);
  for (u32 i = 0; i < 1024; i++) sine[i] = k64_sinf(i * (2.f * K64_PI / 1024.f));
  for (u32 i = 0; i < NV; i++) vc[i] = (voice_t){ 0 };
  note = notes; nnote = n; sw0 = swell_t0; sw1 = swell_t1;
  next_note = next_v = clk = 0;
  seed = 0x4B455354u;
  lp1 = lp2 = 0.f;
  k64_audio_init(ARATE, AFRAMES);
}

static void strike(const lfx_note_t *e) {
  static const float ratio[4] = { 1.f, 2.003f, 3.01f, 5.43f }, amp[4] = { 1.f, 0.5f, 0.28f, 0.16f };
  static const float tau[4] = { 1.1f, 0.7f, 0.4f, 0.16f };
  for (u32 k = 0; k < 4; k++) {
    float pan = 0.5f + 0.25f * k64_sinf(e->hz * 0.05f + k * 2.f);
    vc[next_v] = (voice_t){ 0, (u32)(e->hz * ratio[k] * (4294967296.f / ARATE)), e->amp * amp[k] * pan,
                            e->amp * amp[k] * (1.f - pan), 1.f - 1.f / (tau[k] * ARATE) };
    next_v = (next_v + 1) % NV;
  }
}

void lfx_audio(float master) {
  s16 *b;
  while ((b = k64_audio_next())) {
    for (u32 k = 0; k < AFRAMES; k += 32) {      // events and the swell per 32 frames
      float ts = (float)clk / ARATE, u = (ts - sw0) / (sw1 - sw0), sw = 0.f;
      clk += 32;
      while (next_note < nnote && note[next_note].t <= ts) strike(&note[next_note++]);
      if (u > 0.f && u < 1.f) { sw = u * u * (1.f - u) * 6.75f; sw *= sw; }
      for (u32 q = 0; q < NV; q++) if (vc[q].l + vc[q].r < 1e-3f) vc[q].inc = 0;    // rung out
      for (u32 j = k; j < k + 32; j++) {
        seed = seed * 1664525u + 1013904223u;
        lp1 += ((float)(s32)seed * (1.f / 2147483648.f) - lp1) * (0.02f + 0.25f * sw);
        lp2 += (lp1 - lp2) * (0.02f + 0.35f * sw);
        float l = lp2 * sw * 1.1f, r = l;
        for (u32 q = 0; q < NV; q++) {
          voice_t *v = &vc[q];
          if (v->inc == 0) continue;
          float s = sine[v->ph >> 22];
          v->ph += v->inc;
          l += s * v->l; r += s * v->r;
          v->l *= v->k; v->r *= v->k;
        }
        l *= master * 32000.f; r *= master * 32000.f;
        b[2 * j] = (s16)(l > 32767.f ? 32767.f : l < -32767.f ? -32767.f : l);
        b[2 * j + 1] = (s16)(r > 32767.f ? 32767.f : r < -32767.f ? -32767.f : r);
      }
    }
    k64_dcache_writeback(b, AFRAMES * 4);
    k64_audio_submit(b);
  }
}
