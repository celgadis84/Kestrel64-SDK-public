// kestrel64-sdk — fx kit: open water (see k64/fx/water.h).
#include <k64/fx/water.h>
#include <k64/mem.h>
#include <k64/rdp.h>

#define BAND 15                       // quads per band: two rows of 16 vertices fill the cache
#define TWO_PI (2.f * K64_PI)

static float wrap2pi(float a) {
  while (a > TWO_PI) a -= TWO_PI;
  while (a < 0.f) a += TWO_PI;
  return a;
}

void k64_water_init(k64_water_t *w, float unit, u32 n, float cell, float radius) {
  *w = (k64_water_t){ 0 };
  if (n > K64_WATER_MAX_N) n = K64_WATER_MAX_N;
  n = (n - 1) / BAND * BAND + 1;
  if (n < BAND + 1) n = BAND + 1;
  w->unit = unit;
  w->n = n;
  w->cell = cell;
  w->radius = radius;
  w->vb[0] = k64_mem_alloc(K64_ZONE_TEX, n * n * sizeof(k64_vtx_t), 16);
  w->vb[1] = k64_mem_alloc(K64_ZONE_TEX, n * n * sizeof(k64_vtx_t), 16);
  w->v = w->vb[0];
  w->off = k64_mem_alloc(K64_ZONE_HEAP, n * sizeof(float), 8);
  w->spacing = k64_mem_alloc(K64_ZONE_HEAP, n * sizeof(float), 8);
  w->rowvis = k64_mem_alloc(K64_ZONE_HEAP, (n - 1) / BAND * n, 4);
  for (int i = 0; i < 2; i++) {
    w->stamp[i] = k64_mem_alloc(K64_ZONE_HEAP, n * n, 4);
    __builtin_memset(w->stamp[i], 0, n * n);
  }
  // offsets: cell * (j + g j^2), g so the edge reaches the radius (uniform when it already does)
  float h = (float)(n - 1) / 2.f;
  float g = (radius / cell - h) / (h * h);
  if (g < 0.f) g = 0.f;
  for (u32 i = 0; i < n; i++) {
    float j = (float)i - h, a = j < 0.f ? -j : j;
    w->off[i] = (j < 0.f ? -1.f : 1.f) * cell * (a + g * a * a);
    w->spacing[i] = cell * (1.f + 2.f * g * a);
  }
  w->tex_m = radius / 30.f > 8.f ? radius / 30.f : 8.f;
  // ripple detail: a few periodic swirls, bright (the texture only modulates the vertex colour)
  u8 *p = k64_mem_alloc(K64_ZONE_TEX, 32 * 32, 64);
  for (u32 y = 0; y < 32; y++)
    for (u32 x = 0; x < 32; x++) {
      float u = (float)x * TWO_PI / 32.f, t = (float)y * TWO_PI / 32.f;
      float v = k64_sinf(u + 0.6f * k64_sinf(t * 2.f)) * k64_sinf(t + 0.5f * k64_sinf(u * 3.f)) +
                0.5f * k64_sinf(2.f * u - 3.f * t + 1.3f) + 0.35f * k64_sinf(5.f * u + 4.f * t);
      p[y * 32 + x] = k64_f2u8_sat(222.f + 26.f * v);
    }
  k64_dcache_writeback(p, 32 * 32);
  w->ripple = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = 32,
                           .tmem_line = 4, .pixels = p };
  k64_mat_init(&w->mat, &w->ripple, K64_MAT_UNLIT | K64_MAT_WRAP);
  w->mat.flags |= K64_MAT_WATER;
  static const u8 deep[3] = { 18, 52, 74 }, scatter[3] = { 40, 150, 140 }, foam[3] = { 235, 242, 245 };
  for (int i = 0; i < 3; i++) { w->deep[i] = deep[i]; w->scatter[i] = scatter[i]; w->foam[i] = foam[i]; }
  static const u8 tlo[3] = { 36, 100, 222 }, thi[3] = { 100, 186, 255 };
  for (int i = 0; i < 3; i++) { w->toon_lo[i] = tlo[i]; w->toon_hi[i] = thi[i]; }
  for (u32 i = 0; i < K64_WATER_WAVES; i++) w->wave[i].phase = (float)i * 1.7f;
  w->chaos = 0.f;
  k64_water_waves(w, 0.5f, 0.4f);
}

// ---- toon style ----------------------------------------------------------------------------------
#define NET_N 64                      // net texture side (texels)
#define NET_CELLS 5                   // Voronoi cells per side
#define NET_CS ((float)NET_N / NET_CELLS)

static u32 net_hash(u32 x, u32 y, u32 s) {
  u32 h = x * 374761393u + y * 668265263u + s * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

// F2 - F1 of the jittered seeds (wrapped grid) at texel (x, y), after a periodic sine warp that
// bends the cell edges: about twice the distance to the nearest edge.
static float net_edge(float x, float y) {
  const float a = TWO_PI / (float)NET_N;
  float qx = x + 2.4f * k64_sinf(a * 2.f * y + 0.7f) + 1.1f * k64_sinf(a * 5.f * y + 2.1f);
  float qy = y + 2.4f * k64_sinf(a * 2.f * x + 4.1f) + 1.1f * k64_sinf(a * 5.f * x + 0.3f);
  qx -= k64_floorf(qx / (float)NET_N) * (float)NET_N;
  qy -= k64_floorf(qy / (float)NET_N) * (float)NET_N;
  int cx = (int)(qx / NET_CS), cy = (int)(qy / NET_CS);
  float f1 = 1e9f, f2 = 1e9f;
  for (int j = -1; j <= 1; j++)
    for (int i = -1; i <= 1; i++) {
      int gx = cx + i, gy = cy + j;
      u32 h = net_hash((u32)((gx + NET_CELLS) % NET_CELLS), (u32)((gy + NET_CELLS) % NET_CELLS), 7u);
      float sx = ((float)gx + 0.15f + 0.7f * (float)(h & 255) / 255.f) * NET_CS;
      float sy = ((float)gy + 0.15f + 0.7f * (float)((h >> 8) & 255) / 255.f) * NET_CS;
      float dx = sx - qx, dy = sy - qy;
      float d = k64_sqrtf(dx * dx + dy * dy);
      if (d < f1) { f2 = f1; f1 = d; }
      else if (d < f2) f2 = d;
    }
  return f2 - f1;
}

// 0..1 line coverage for edge measure `e`: width varies with a slow sine, ~2 texel ramp on each side
// (a soft edge: bilinear magnification shows no texel steps)
static float net_line(float e, float x, float y) {
  const float a = TWO_PI / (float)NET_N;
  float th = 2.6f + 1.0f * (0.5f + 0.5f * k64_sinf(a * (3.f * x + 2.f * y)));
  float c = k64_saturatef((th - e) * 0.3f);
  return c * c * (3.f - 2.f * c);
}

static void net_make(k64_water_t *w) {
  u8 *p = k64_mem_alloc(K64_ZONE_TEX, NET_N * NET_N, 64);
  for (u32 y = 0; y < NET_N; y++)
    for (u32 x = 0; x < NET_N; x++) {
      float fx = (float)x, fy = (float)y;
      float wl = net_line(net_edge(fx, fy), fx, fy);
      // shadow net: the same lines, offset
      float dk = net_line(net_edge(fx - 4.f, fy - 3.f), fx - 4.f, fy - 3.f) * (1.f - wl);
      p[y * NET_N + x] = k64_f2u8_sat(96.f + 159.f * wl - 76.f * dk + 0.5f);
    }
  k64_dcache_writeback(p, NET_N * NET_N);
  w->net = (k64_tex_t){ .width = NET_N, .height = NET_N, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = NET_N,
                        .tmem_line = 8, .pixels = p };
  k64_mat_init(&w->toon_mat, &w->net, K64_MAT_UNLIT | K64_MAT_WRAP);
  w->toon_mat.flags |= K64_MAT_WATER;
  // block = [texture load..., other modes, combine]: put SET_ENV_COLOR before the modes and swap the
  // combiner for (TEX0 - ENV) * SHADE_A + SHADE, alpha 1. ENV = 96 = the base texel: the plain
  // texture adds nothing, white lines add up to +159 x line strength, shadow lines take up to 76 (shade is capped at 224: shade + 159 stays under the 9-bit clamp).
  k64_mat_t *m = &w->toon_mat;
  K64_ASSERT(m->n >= 2 && m->n < K64_MAT_WORDS && (m->rdp[m->n - 1] >> 56) == 0x3C);
  m->rdp[m->n] = m->rdp[m->n - 1];
  m->rdp[m->n - 1] = m->rdp[m->n - 2];
  m->rdp[m->n - 2] = k64_rdpc_env_color(0x60606060u);
  m->rdp[m->n] = k64_rdpc_combine(K64_CC_1CYC(CC_TEX0, CC_ENV, CC_SHADE_A, CC_SHADE,
                                              CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE));
  m->n++;
  k64_dcache_writeback(m, sizeof *m);
}

void k64_water_toon(k64_water_t *w, bool on) {
  if (on && !w->net.pixels) net_make(w);
  w->toon = on;
  w->toon_tex_m = w->radius / 18.f > 10.f ? w->radius / 18.f : 10.f;
}

static float env_phase(const k64_water_t *w, int i);

void k64_water_waves(k64_water_t *w, float wind, float rough) {
  static const float lf[K64_WATER_WAVES] = { 1.f, 0.71f, 0.53f, 0.37f, 0.26f, 0.17f };
  static const float da[K64_WATER_WAVES] = { 0.f, 0.45f, -0.38f, 0.9f, -0.75f, 0.2f };
  static const float wt[K64_WATER_WAVES] = { 1.f, 0.85f, 0.75f, 0.65f, 0.55f, 0.5f };
  rough = k64_saturatef(rough);
  w->rough = rough;
  w->wind = wind;
  w->nwave = K64_WATER_WAVES;
  float l0 = 14.f + 46.f * rough, steep = 0.10f + 0.16f * rough;
  float pinch = (0.45f + 0.45f * rough) / (float)K64_WATER_WAVES;   // sum of Q k A stays below 1
  for (u32 i = 0; i < K64_WATER_WAVES; i++) {
    k64_wave_t *v = &w->wave[i];
    float a = wind + da[i];
    v->dx = k64_cosf(a);
    v->dz = k64_sinf(a);
    v->len = l0 * lf[i];
    v->k = TWO_PI / v->len;
    v->w = k64_sqrtf(9.81f * v->k);
    v->amp = steep * wt[i] / v->k;
    v->q = pinch / v->k;   // phases carry on: the sea state can glide frame by frame
    float f = v->len / w->cell - 2.f;   // the fade of eval on the near cell, once here
    w->cfade[i] = f <= 0.f ? 0.f : f > 1.f ? 1.f : f;
  }
  // wave-group envelope: two long swells (240 m and 410 m, not along the wind exactly, so the
  // pattern does not tile), moving as groups do, a few m/s
  static const float elen[2] = { 240.f, 410.f }, eda[2] = { 0.35f, -0.6f }, esp[2] = { 4.f, 3.f };
  for (int i = 0; i < 2; i++) {
    float k = TWO_PI / elen[i];
    w->env_kx[i] = k * k64_cosf(wind + eda[i]);
    w->env_kz[i] = k * k64_sinf(wind + eda[i]);
    w->env_w[i] = k * esp[i];
  }
  w->env_ph[0] = env_phase(w, 0);
  w->env_ph[1] = env_phase(w, 1);
}

void k64_water_chaos(k64_water_t *w, float amount) { w->chaos = k64_saturatef(amount); }

// Time phase of envelope term i (wrapped: float stays precise over long runs).
static float env_phase(const k64_water_t *w, int i) {
  float a = -w->env_w[i] * w->t;
  return a - k64_floorf(a * (1.f / TWO_PI)) * TWO_PI;
}

// Displacement and normal terms of the wave sum at (px, pz); waves shorter than 3 near cells
// fade out, gone at 2.
typedef struct { float x, y, z, nx, ny, nz; } wsum_t;
// (Fades and envelope phases precomputed: cfade for the near cell, env_ph at time t.)
static void eval(const k64_water_t *w, float px, float pz, wsum_t *o) {
  *o = (wsum_t){ 0 };
  for (u32 i = 0; i < w->nwave; i++) {
    const k64_wave_t *v = &w->wave[i];
    float f = w->cfade[i];
    if (f <= 0.f) continue;
    float s, c;
    k64_sincosf(v->k * (v->dx * px + v->dz * pz) + v->phase, &s, &c);
    float qc = v->q * f * c, ka = v->k * v->amp * f * c;
    o->x += v->dx * qc;
    o->z += v->dz * qc;
    o->y += v->amp * f * s;
    o->nx += v->dx * ka;
    o->nz += v->dz * ka;
    o->ny += v->q * v->k * f * s;
  }
  if (w->chaos > 0.f) {
    float g = 0.6f * k64_sinf(w->env_kx[0] * px + w->env_kz[0] * pz + w->env_ph[0]) +
              0.4f * k64_sinf(w->env_kx[1] * px + w->env_kz[1] * pz + w->env_ph[1]);
    float e = 1.f + 0.6f * w->chaos * g;
    o->x *= e; o->y *= e; o->z *= e; o->nx *= e; o->ny *= e; o->nz *= e;
  }
}

// The envelope factor of eval at (px, pz).
K64_INLINE float env_scale(const k64_water_t *w, float px, float pz) {
  if (w->chaos <= 0.f) return 1.f;
  float g = 0.6f * k64_sinf(w->env_kx[0] * px + w->env_kz[0] * pz + w->env_ph[0]) +
            0.4f * k64_sinf(w->env_kx[1] * px + w->env_kz[1] * pz + w->env_ph[1]);
  return 1.f + 0.6f * w->chaos * g;
}

// eval's horizontal displacement only (the cos terms): same sums, same results.
static void eval_xz(const k64_water_t *w, float px, float pz, float *ox, float *oz) {
  float x = 0.f, z = 0.f;
  for (u32 i = 0; i < w->nwave; i++) {
    const k64_wave_t *v = &w->wave[i];
    float f = w->cfade[i];
    if (f <= 0.f) continue;
    float s, c;
    k64_sincosf(v->k * (v->dx * px + v->dz * pz) + v->phase, &s, &c);
    float qc = v->q * f * c;
    x += v->dx * qc;
    z += v->dz * qc;
  }
  float e = env_scale(w, px, pz);
  *ox = x * e;
  *oz = z * e;
}

// eval's height only (the sin terms).
static float eval_y(const k64_water_t *w, float px, float pz) {
  float y = 0.f;
  for (u32 i = 0; i < w->nwave; i++) {
    const k64_wave_t *v = &w->wave[i];
    float f = w->cfade[i];
    if (f <= 0.f) continue;
    float s, c;
    k64_sincosf(v->k * (v->dx * px + v->dz * pz) + v->phase, &s, &c);
    y += v->amp * f * s;
  }
  return y * env_scale(w, px, pz);
}

float k64_water_height(const k64_water_t *w, float x, float z, k64_vec3_t *n) {
  // the surface point above (x, z) started further back: undo the horizontal displacement
  float px = x, pz = z;
  // (short waves fade as on the near grid, so the answer lands on the drawn surface)
  for (int it = 0; it < 2; it++) {
    float dx, dz;
    eval_xz(w, px, pz, &dx, &dz);
    px = x - dx;
    pz = z - dz;
  }
  if (!n) return eval_y(w, px, pz);
  wsum_t o;
  eval(w, px, pz, &o);
  *n = k64_vec3_normalize((k64_vec3_t){ -o.nx, 1.f - o.ny, -o.nz });
  return o.y;
}

float k64_water_height_approx(const k64_water_t *w, float x, float z) { return eval_y(w, x, z); }


void k64_water_update(k64_water_t *w, float dt, k64_vec3_t eye, const k64_mat4_t *viewproj, const k64_sky_t *sky,
                      int fog0, int fog1) {
  w->t += dt;
  w->env_ph[0] = env_phase(w, 0);
  w->env_ph[1] = env_phase(w, 1);
  for (u32 i = 0; i < w->nwave; i++) w->wave[i].phase = wrap2pi(w->wave[i].phase - w->wave[i].w * dt);
  // the grid follows the eye in whole near cells: near vertices stay put on the water
  float ox = k64_floorf(eye.x / w->cell + 0.5f) * w->cell, oz = k64_floorf(eye.z / w->cell + 0.5f) * w->cell;
  w->origin = (k64_vec3_t){ ox, 0.f, oz };
  // texture coordinates locked to the world (wrapped near the origin), drifting with the wind
  float drift = w->t * 0.25f;
  float tx = ox + k64_cosf(w->wind) * drift, tz = oz + k64_sinf(w->wind) * drift;
  bool toon = w->toon;
  float tm = toon ? w->toon_tex_m : w->tex_m;
  tx -= k64_floorf(tx / tm) * tm;
  tz -= k64_floorf(tz / tm) * tm;
  float st = (toon ? 2048.f : 1024.f) / tm;   // s10.5 per metre for a 32- (64- toon) texel repeat

  const float k255 = 1.f / 255.f;
  float key[3], amb[3], hor[3], zen[3], fog[3];
  for (int i = 0; i < 3; i++) {
    key[i] = (float)sky->key[i]; amb[i] = (float)sky->amb[i];
    hor[i] = (float)sky->horizon[i]; zen[i] = (float)sky->zenith[i]; fog[i] = (float)sky->fog[i];
  }
  float light = (key[0] + key[1] + key[2]) * (k255 / 3.f);
  // per channel: body = cA + cB ndl + cS sss, reflection = hor + zh zt, foam = fA + fB ndl
  float cA[3], cB[3], cS[3], zh[3], fA[3], fB[3];
  for (int i = 0; i < 3; i++) {
    cA[i] = (float)w->deep[i] * amb[i] * k255 * 0.7f;
    cB[i] = (float)w->deep[i] * key[i] * k255 * 1.3f;
    cS[i] = (float)w->scatter[i] * 0.55f * light;
    zh[i] = zen[i] - hor[i];
    fA[i] = (float)w->foam[i] * (amb[i] * 1.2f + key[i] * 0.3f) * k255;
    fB[i] = (float)w->foam[i] * key[i] * k255 * 0.6f;
  }
  k64_vec3_t L = sky->key_dir;
  float amp_sum = 0.f;
  for (u32 i = 0; i < w->nwave; i++) amp_sum += w->wave[i].amp;
  float inv_amp = amp_sum > 0.f ? 1.f / amp_sum : 0.f;
  float foam_on = 0.45f - 0.12f * w->rough, foam_k = 0.25f + 0.75f * w->rough;
  float fr0 = (float)fog0, fr = fog1 > fog0 ? 1.f / (float)(fog1 - fog0) : 0.f;
  const float (*m)[4] = viewproj->m;
  // toon: light tint from the sky, line fade distances
  float tlo[3], tdl[3], ttint = 0.f, inv_fe = fog1 > 0 ? 1.f / (float)fog1 : 0.f;
  if (toon) {
    ttint = 0.45f + 0.55f * k64_saturatef(((key[0] + key[1] + key[2]) * 0.55f + (amb[0] + amb[1] + amb[2])) * (k255 / 3.f));
    for (int i = 0; i < 3; i++) { tlo[i] = (float)w->toon_lo[i]; tdl[i] = (float)w->toon_hi[i] - tlo[i]; }
  }

  u32 n = w->n, nb = (n - 1) / BAND;
  // pass 1: view outcodes of the flat grid, ANDed per band and row. A plane rejects a vertex
  // only past the largest distance the waves can move it (|gradient of the plane| x reach).
  float reach = amp_sum;
  for (u32 i = 0; i < w->nwave; i++) reach += w->wave[i].q;
  reach *= 1.f + 0.6f * w->chaos;   // the envelope can enlarge the waves
  float slack[5];
  for (int p = 0; p < 5; p++) {
    float g2 = 0.f;
    for (int a = 0; a < 3; a++) {
      float g = p == 4 ? m[a][3] : m[a][3] + ((p & 1) ? -1.f : 1.f) * m[a][p >> 1];
      g2 += g * g;
    }
    slack[p] = k64_sqrtf(g2) * reach;
  }
  // A half-space is convex: a row segment of a band is outside a plane when both of its ends
  // are, so only the vertices on band edges need outcodes.
  for (u32 j = 0; j < n; j++) {
    float pz = oz + w->off[j];
    float bx = m[2][0] * pz + m[3][0], by = m[2][1] * pz + m[3][1], bw = m[2][3] * pz + m[3][3];
    u8 prev = 0;
    for (u32 b = 0; b <= nb; b++) {
      float px = ox + w->off[b * BAND];
      float cx = m[0][0] * px + bx, cy = m[0][1] * px + by, cw = m[0][3] * px + bw;
      u8 oc = (cx + cw < -slack[0] ? 1 : 0) | (cw - cx < -slack[1] ? 2 : 0) | (cy + cw < -slack[2] ? 4 : 0) |
              (cw - cy < -slack[3] ? 8 : 0) | (cw < 0.05f - slack[4] ? 16 : 0);
      if (b > 0) w->rowvis[(b - 1) * n + j] = prev & oc;
      prev = oc;
    }
  }
  // per band and row: does a drawn quad use it (same test as k64_water_draw)
  static u8 need[(K64_WATER_MAX_N - 1) / BAND * K64_WATER_MAX_N];
  for (u32 b = 0; b < nb; b++) {
    const u8 *vis = w->rowvis + b * n;
    for (u32 j = 0; j < n; j++)
      need[b * n + j] = (j > 0 && !(vis[j - 1] & vis[j])) || (j + 1 < n && !(vis[j] & vis[j + 1]));
  }
  // per wave, per grid column / row: the phase splits as k dx x + (k dz z + phase), so sin / cos
  // per vertex come from the angle sum; the fade of short waves is the smaller of column / row
  // laid out per grid index (all waves of a column / row on adjacent cache lines)
  typedef struct { float s, c, f; } wt_t;
  static wt_t tab[K64_WATER_MAX_N][2][K64_WATER_WAVES];   // [index][0 column x, 1 row z][wave]
  typedef struct { float qdx, qdz, kdx, kdz, amp, qk; } wk_t;   // per-wave products
  wk_t wk[K64_WATER_WAVES];
  u32 nw = w->nwave;
  for (u32 k = 0; k < nw; k++) {
    const k64_wave_t *v = &w->wave[k];
    float ka = v->k * v->amp;
    wk[k] = (wk_t){ v->q * v->dx, v->q * v->dz, ka * v->dx, ka * v->dz, v->amp, v->q * v->k };
    for (u32 i = 0; i < n; i++) {
      wt_t *tx = &tab[i][0][k], *tz = &tab[i][1][k];
      k64_sincosf(v->k * v->dx * (ox + w->off[i]), &tx->s, &tx->c);
      k64_sincosf(v->k * v->dz * (oz + w->off[i]) + v->phase, &tz->s, &tz->c);
      tx->f = tz->f = k64_saturatef(v->len / w->spacing[i] - 2.f);
    }
  }
  // envelope: sin / cos of both swells per column (x part) and row (z part + time)
  typedef struct { float s0, c0, s1, c1; } et_t;
  static et_t ecol[K64_WATER_MAX_N], erow[K64_WATER_MAX_N];
  float echaos = 0.6f * w->chaos;
  if (echaos > 0.f) {
    float ep0 = w->env_ph[0], ep1 = w->env_ph[1];
    for (u32 i = 0; i < n; i++) {
      k64_sincosf(w->env_kx[0] * (ox + w->off[i]), &ecol[i].s0, &ecol[i].c0);
      k64_sincosf(w->env_kx[1] * (ox + w->off[i]), &ecol[i].s1, &ecol[i].c1);
      k64_sincosf(w->env_kz[0] * (oz + w->off[i]) + ep0, &erow[i].s0, &erow[i].c0);
      k64_sincosf(w->env_kz[1] * (oz + w->off[i]) + ep1, &erow[i].s1, &erow[i].c1);
    }
  }
  // toon: tone swell and net wobble are sines of the grid position, split per column / row the
  // same way (angle sum), so the vertex loop has no sine left
  typedef struct { float s[3], c[3]; } tt_t;
  static tt_t tcol[K64_WATER_MAX_N], trow[K64_WATER_MAX_N];
  if (toon) {
    static const float tkx[3] = { 0.157f, 0.9f, -0.6f }, tkz[3] = { 0.103f, 0.7f, 0.8f };
    const float tph[3] = { w->t * 0.35f, w->t * 1.6f, w->t * 1.3f + 1.f };
    for (u32 i = 0; i < n; i++)
      for (int k = 0; k < 3; k++) {
        k64_sincosf(tkx[k] * (ox + w->off[i]), &tcol[i].s[k], &tcol[i].c[k]);
        k64_sincosf(tkz[k] * (oz + w->off[i]) + tph[k], &trow[i].s[k], &trow[i].c[k]);
      }
  }
  // pass 2: displace and shade only the vertices of drawn quads
  // alternate vertex buffers: the list of the previous frame may still be reading the other one
  u32 bi = w->v == w->vb[0];
  w->v = w->vb[bi];
  // half-rate shading: while the grid stays put, a checkerboard half of the vertices takes the
  // colour it got last frame (in the other buffer; shaded then, as the parity alternates)
  // instead of shading again. Positions are new every frame. (The far part of the grid is
  // stretched, so after the grid moved a cell no vertex sits where one was: all shade then.)
  u8 fno = (u8)++w->frame, *stc = w->stamp[bi];
  const u8 *stp = w->stamp[!bi];
  const k64_vtx_t *pv = w->vb[!bi];
  bool half = !toon && w->frame > 1 && ox == w->sh_ox && oz == w->sh_oz;
  w->sh_ox = ox;
  w->sh_oz = oz;
  k64_vtx_t *vt = w->v;
  u8 use[K64_WATER_MAX_N];
  for (u32 j = 0; j < n; j++) {
    float lz = w->off[j];
    const wt_t *row = tab[j][1];
    for (u32 i = 0; i < n; i++) use[i] = 0;
    for (u32 b = 0; b < nb; b++)
      if (need[b * n + j])
        for (u32 i = b * BAND; i <= b * BAND + BAND; i++) use[i] = 1;
    for (u32 i = 0; i < n; i++, vt++) {
      if (!use[i]) continue;
      float lx = w->off[i];
      u32 vi = j * n + i;
      stc[vi] = fno;
      if (half && ((i + j + fno) & 1) && stp[vi] == (u8)(fno - 1)) {
        // positions only (the cos / sin sums), colour from the other buffer
        float x = 0.f, y = 0.f, z = 0.f;
        const wt_t *col = tab[i][0];
        for (u32 k = 0; k < nw; k++) {
          float f = col[k].f < row[k].f ? col[k].f : row[k].f;
          if (f <= 0.f) continue;
          const wk_t *v = &wk[k];
          float sa = col[k].s, ca = col[k].c, sb = row[k].s, cb = row[k].c;
          float s = (sa * cb + ca * sb) * f, c = (ca * cb - sa * sb) * f;
          x += v->qdx * c;
          z += v->qdz * c;
          y += v->amp * s;
        }
        if (echaos > 0.f) {
          const et_t *ec = &ecol[i], *er = &erow[j];
          float g = 0.6f * (ec->s0 * er->c0 + ec->c0 * er->s0) + 0.4f * (ec->s1 * er->c1 + ec->c1 * er->s1);
          float e = 1.f + echaos * g;
          x *= e; y *= e; z *= e;
        }
        vt->x = (s16)((lx + x) * w->unit);
        vt->y = (s16)(y * w->unit);
        vt->z = (s16)((lz + z) * w->unit);
        vt->norm = 0;
        __builtin_memcpy(&vt->r, &pv[vi].r, 4);
        vt->s = (s16)((tx + lx) * st);
        vt->t = (s16)((tz + lz) * st);
        continue;
      }
      wsum_t o = { 0 };
      const wt_t *col = tab[i][0];
      for (u32 k = 0; k < nw; k++) {
        float f = col[k].f < row[k].f ? col[k].f : row[k].f;
        if (f <= 0.f) continue;
        const wk_t *v = &wk[k];
        float sa = col[k].s, ca = col[k].c, sb = row[k].s, cb = row[k].c;
        float s = (sa * cb + ca * sb) * f, c = (ca * cb - sa * sb) * f;
        o.x += v->qdx * c;
        o.z += v->qdz * c;
        o.nx += v->kdx * c;
        o.nz += v->kdz * c;
        o.y += v->amp * s;
        o.ny += v->qk * s;
      }
      if (echaos > 0.f) {
        const et_t *ec = &ecol[i], *er = &erow[j];
        float g = 0.6f * (ec->s0 * er->c0 + ec->c0 * er->s0) + 0.4f * (ec->s1 * er->c1 + ec->c1 * er->s1);
        float e = 1.f + echaos * g;
        o.x *= e; o.y *= e; o.z *= e; o.nx *= e; o.ny *= e; o.nz *= e;
      }
      float px = ox + lx + o.x, py = o.y, pz = oz + lz + o.z;
      // shading
      float vx = eye.x - px, vy = eye.y - py, vz = eye.z - pz;
      float d2 = vx * vx + vy * vy + vz * vz + 1e-6f, id = k64_rsqrtf(d2), d = d2 * id;
      float fg = (d - fr0) * fr;
      float c3[3];
      u8 va = 255;
      float wsx = 0.f, wsy = 0.f;     // toon: net wobble, texels
      if (fg >= 1.f) {
        c3[0] = fog[0]; c3[1] = fog[1]; c3[2] = fog[2];
        if (toon) va = 0;
      } else if (toon) {
        const tt_t *tc = &tcol[i], *tr = &trow[j];
        float kc = k64_saturatef(o.y * inv_amp * 0.6f + 0.5f);
        kc = kc * kc * (3.f - 2.f * kc);
        float kl = 0.5f + 0.5f * (tc->s[0] * tr->c[0] + tc->c[0] * tr->s[0]);   // ~40 m swell of tone
        // the slope towards the light: the lit side of every wave a tone up, the far side down
        float ks = k64_saturatef(0.5f - (o.nx * L.x + o.nz * L.z) * 3.2f);
        float kk = 0.35f * kc + 0.15f * kl + 0.5f * ks;
        float foam = k64_saturatef((o.ny - foam_on) * 3.f) * foam_k;
        float wh = k64_saturatef(foam * 0.9f + (kc - 0.7f) * 4.f) * 0.8f;
        if (fg < 0.f) fg = 0.f;
        for (int k = 0; k < 3; k++) {
          float c = (tlo[k] + tdl[k] * kk) * ttint;
          c += (255.f - c) * wh;
          c += (fog[k] - c) * fg;
          c3[k] = c > 224.f ? 224.f : c;   // headroom for the net's white (combiner clamp)
        }
        float u = d * inv_fe;
        va = k64_f2u8_sat(255.f * k64_saturatef((0.6f - u) * (1.f / 0.35f)));
        wsx = 2.2f * (tc->s[1] * tr->c[1] + tc->c[1] * tr->s[1]);
        wsy = 2.2f * (tc->s[2] * tr->c[2] + tc->c[2] * tr->s[2]);
      } else {
        vx *= id; vy *= id; vz *= id;
        float nx = -o.nx, ny = 1.f - o.ny, nz = -o.nz, r = k64_rsqrtf(nx * nx + ny * ny + nz * nz);
        nx *= r; ny *= r; nz *= r;
        float ndv = nx * vx + ny * vy + nz * vz;
        if (ndv < 0.f) ndv = 0.f;
        float t2 = 2.f * ndv;
        float rx = t2 * nx - vx, ry = t2 * ny - vy, rz = t2 * nz - vz;
        float e = 1.f - ndv, e2 = e * e, fres = 0.03f + 0.85f * e2 * e2 * e;
        float zt = k64_saturatef(ry * 1.6f);
        float ndl = nx * L.x + ny * L.y + nz * L.z;
        if (ndl < 0.f) ndl = 0.f;
        float rl = rx * L.x + ry * L.y + rz * L.z, spec = 0.f;
        if (rl > 0.f) {
          float p8 = k64_powif(rl, 8);
          spec = k64_powif(p8, 8) * 2.5f + p8 * 0.12f;
        }
        float crest = k64_saturatef(o.y * inv_amp * 0.8f + 0.5f), sss = crest * crest * crest;
        float foam = k64_saturatef((o.ny - foam_on) * 3.f) * foam_k;
        if (fg < 0.f) fg = 0.f;
        for (int k = 0; k < 3; k++) {
          float body = cA[k] + cB[k] * ndl + cS[k] * sss;
          float c = body + (hor[k] + zh[k] * zt - body) * fres + key[k] * spec;
          if (foam > 0.f) c += (fA[k] + fB[k] * ndl - c) * foam;
          c3[k] = c + (fog[k] - c) * fg;
        }
      }
      vt->x = (s16)((lx + o.x) * w->unit);
      vt->y = (s16)(py * w->unit);
      vt->z = (s16)((lz + o.z) * w->unit);
      vt->norm = 0;
      vt->r = k64_f2u8_sat(c3[0]); vt->g = k64_f2u8_sat(c3[1]); vt->b = k64_f2u8_sat(c3[2]); vt->a = va;
      vt->s = (s16)((tx + lx) * st + wsx * 32.f);
      vt->t = (s16)((tz + lz) * st + wsy * 32.f);
    }
  }
  k64_dcache_writeback(w->v, n * n * sizeof(k64_vtx_t));
}

void k64_water_draw(k64_kgfx_list_t *l, k64_water_t *w) {
  u32 n = w->n, nb = (n - 1) / BAND, q = 0;
  k64_mat_bind(l, w->toon ? &w->toon_mat : &w->mat);
  for (u32 b = 0; b < nb; b++) {
    const u8 *vis = w->rowvis + b * n;
    int loaded[2] = { -1, -1 };
    for (u32 j = 0; j + 1 < n; j++) {
      if (vis[j] & vis[j + 1]) continue;              // both rows off the same side of the view
      for (u32 r = j; r <= j + 1; r++)
        if (loaded[r & 1] != (int)r) {
          k64_kgfx_vtx(l, w->v + r * n + b * BAND, BAND + 1, (r & 1) * 16);
          loaded[r & 1] = (int)r;
        }
      u32 a = (j & 1) * 16, c = ((j + 1) & 1) * 16;  // row j (lower z), row j + 1
      for (u32 i = 0; i < BAND; i++) k64_kgfx_tri2(l, c + i, c + i + 1, a + i + 1, c + i, a + i + 1, a + i);
      q += BAND;
    }
  }
  w->drawn_q = q;
}
