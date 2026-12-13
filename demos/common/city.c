// Shared demo city (see city.h).
#include "city.h"
#include <k64/frustum.h>

#define UNIT CITY_UNIT

extern u8 t_road[], t_asphalt[], t_paving[], t_grass[], t_brick[], t_facade[], t_facade_glass[], t_roof_tiles[],
    t_roof_flat[], t_concrete[], t_leaves[], t_tyre[], t_wheel[];

// world materials, in draw order (one geo each)
enum { M_ROAD, M_ASPHALT, M_PAVING, M_CONCRETE, M_GRASS, M_BRICK, M_TILES, M_FACADE, M_GLASSW, M_ROOF, M_METAL,
       M_LEAVES, M_WORLD,
       M_PAINT = M_WORLD, M_WIN, M_TYRE, M_WHEEL, M_COUNT };
static const char *const mat_name[M_COUNT] = { "road", "asphalt", "paving", "concrete", "grass", "brick", "tiles",
                                               "facade", "glassw", "roof", "metal", "leaves", "paint", "win",
                                               "tyre", "wheel" };
static const u16 mat_cap[M_COUNT] = { 24, 4, 48, 160, 80, 64, 48, 48, 24, 24, 400, 96, 40, 16, 48, 40 };

static k64_tex_t tex[M_COUNT];
static k64_mat_t mats[M_COUNT];
static k64_geo_t geo[M_COUNT];
static k64_geo_t paint[CITY_MAX_CAR];
static k64_vtx_t pool[4 * 1800] K64_ALIGN(16);
static u32 pool_used;

city_car_t city_cars[CITY_MAX_CAR];
u32 city_ncar;
k64_vec3_t city_lamps[CITY_MAX_LAMP];
u32 city_nlamps;
u32 city_drawn_q, city_quads, city_fails, city_checks;
k64_mtxfx_t city_mtx_world K64_ALIGN(16), city_mtx_car[CITY_MAX_CAR] K64_ALIGN(16);
static k64_kgfx_lights_t lights_world K64_ALIGN(16), lights_car[CITY_MAX_CAR] K64_ALIGN(16);
static k64_kgfx_light_t lt_world[4];
static u32 lt_n;
static u8 amb[3];

#define V(x, y, z) ((k64_vec3_t){ x, y, z })

static u32 rng = 0x2545F491u;
static float rndf(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float)(rng & 0xFFFF) / 65536.f; }

void city_geo_new(k64_geo_t *g, u32 cap) {
  K64_ASSERT(pool_used + cap <= K64_ARRAY_LEN(pool) / 4);
  k64_geo_init(g, pool + pool_used * 4, cap, UNIT);
  pool_used += cap;
}

// ---- the world -----------------------------------------------------------------------------------
// One road arm in local space: from the crossing (z = 5) out to z = 100, 10 m wide, dashed line along.
static void road_arm(float yaw) {
  k64_geo_t *g = &geo[M_ROAD];
  k64_geo_place(g, V(0, 0, 0), yaw);
  for (float z = 5.f; z < 100.f; z += 19.f)
    k64_geo_quad(g, V(-5, 0, z + 19.f), V(5, 0, z + 19.f), V(5, 0, z), V(-5, 0, z), 10.f, 6.f);
}

// Pavement L along the two roads of a block, kerb faces, then the block's ground (local x, z in 8..100).
static void block_base(float yaw, int ground) {
  const float y = 0.15f;
  k64_geo_t *pv = &geo[M_PAVING], *kb = &geo[M_CONCRETE], *gr = &geo[ground];
  k64_geo_place(pv, V(0, 0, 0), yaw);
  k64_geo_place(kb, V(0, 0, 0), yaw);
  k64_geo_place(gr, V(0, 0, 0), yaw);
  for (float a = 5.f; a < 100.f; a += 19.f) {
    float b = a + 19.f;
    k64_geo_quad(pv, V(5, y, b), V(8, y, b), V(8, y, a), V(5, y, a), 2.f, 2.f);          // along z, by x = 5
    k64_geo_quad(kb, V(5, 0, a), V(5, 0, b), V(5, y, b), V(5, y, a), 2.f, 0.f);          // its kerb, facing -x
    if (b > 8.f) {
      float a2 = a < 8.f ? 8.f : a;
      k64_geo_quad(pv, V(a2, y, 8), V(b, y, 8), V(b, y, 5), V(a2, y, 5), 2.f, 2.f);      // along x, by z = 5
    }
    k64_geo_quad(kb, V(b, 0, 5), V(a < 5.f ? 5.f : a, 0, 5), V(a < 5.f ? 5.f : a, y, 5), V(b, y, 5), 2.f, 0.f);
  }
  for (float z = 8.f; z < 100.f; z += 23.f)
    for (float x = 8.f; x < 100.f; x += 23.f)
      k64_geo_quad(gr, V(x, y, z + 23.f), V(x + 23.f, y, z + 23.f), V(x + 23.f, y, z), V(x, y, z), 4.f, 4.f);
}

static float place_yaw;

static void place_all(k64_vec3_t org, float yaw) {
  for (u32 i = 0; i < M_WORLD; i++) k64_geo_place(&geo[i], org, yaw);
  place_yaw = yaw;
}

// Brick house, w x d footprint at local (x, z), two floors, gable roof.
static void house(float x, float z, float w, float d, bool along_x) {
  k64_geo_box(&geo[M_BRICK], V(x, 0.15f, z), V(x + w, 6.15f, z + d), 4.f, 3.f, K64_GEO_SIDES);
  k64_geo_gable(&geo[M_TILES], V(x, 6.15f, z), V(x + w, 6.15f, z + d), 3.f, 0.4f, along_x, 3.f, 2.f);
}

// Block with window bays (4 m x 3 m), flat roof.
static void tower(int m, float x, float z, float w, float d, float h) {
  k64_geo_box(&geo[m], V(x, 0.15f, z), V(x + w, 0.15f + h, z + d), 4.f, 3.f, K64_GEO_SIDES);
  k64_geo_box(&geo[M_ROOF], V(x, 0.15f, z), V(x + w, 0.15f + h, z + d), 4.f, 4.f, K64_GEO_PY);
  // parapet ring on top
  k64_geo_box(&geo[M_CONCRETE], V(x - 0.2f, 0.15f + h, z - 0.2f), V(x + w + 0.2f, 0.75f + h, z + d + 0.2f), 4.f, 0.6f,
              K64_GEO_SIDES | K64_GEO_PY);
}

static void tree(float x, float z, float s) {
  k64_geo_cross(&geo[M_LEAVES], V(x, 0.15f, z), 5.f * s, 6.5f * s);
}

static void lamp(float x, float z, float arm) {
  k64_geo_t *g = &geo[M_METAL];
  k64_geo_color(g, 70, 74, 80);
  k64_geo_cyl(g, V(x, 0.15f, z), 0.12f, 0.08f, 6.f, 5, 1.f, 0.f, false);
  float ax = x + arm;
  k64_geo_box(g, V(arm < 0 ? ax : x, 5.9f, z - 0.06f), V(arm < 0 ? x : ax, 6.0f, z + 0.06f), 1.f, 1.f, K64_GEO_ALL & ~K64_GEO_NY);
  k64_geo_color(g, 230, 225, 190);
  k64_geo_box(g, V(ax - 0.35f, 5.75f, z - 0.18f), V(ax + 0.35f, 5.95f, z + 0.18f), 1.f, 1.f, K64_GEO_SIDES | K64_GEO_NY);
  if (city_nlamps < CITY_MAX_LAMP)
    city_lamps[city_nlamps++] = city_local_to_world(V(0, 0, 0), place_yaw, V(ax, 5.7f, z));
}

static void build_world(void) {
  k64_geo_place(&geo[M_ASPHALT], V(0, 0, 0), 0.f);
  k64_geo_quad(&geo[M_ASPHALT], V(-5, 0, 5), V(5, 0, 5), V(5, 0, -5), V(-5, 0, -5), 5.f, 5.f);
  for (int k = 0; k < 4; k++) road_arm((float)k * K64_PI * 0.5f);
  // block A (+x +z): houses along both streets, trees behind
  block_base(0.f, M_GRASS);
  place_all(V(0, 0, 0), 0.f);
  for (int i = 0; i < 4; i++) house(11.f, 12.f + (float)i * 20.f, 10.f, 12.f, i & 1);
  for (int i = 1; i < 4; i++) house(12.f + (float)i * 20.f, 11.f, 12.f, 10.f, (i & 1) == 0);
  rng = 0x1234567u;
  for (int i = 0; i < 10; i++) tree(32.f + rndf() * 55.f, 32.f + rndf() * 55.f, 0.8f + 0.5f * rndf());
  // block B (rotated a quarter turn): apartment blocks
  block_base(K64_PI * 0.5f, M_CONCRETE);
  place_all(V(0, 0, 0), K64_PI * 0.5f);
  tower(M_FACADE, 11.f, 11.f, 16.f, 12.f, 12.f);
  tower(M_FACADE, 11.f, 30.f, 12.f, 20.f, 18.f);
  tower(M_FACADE, 34.f, 11.f, 20.f, 12.f, 24.f);
  tower(M_FACADE, 11.f, 58.f, 12.f, 16.f, 9.f);
  for (int i = 0; i < 4; i++) tree(9.5f, 18.f + (float)i * 12.f, 0.7f);
  // block C: glass towers on a plaza
  block_base(K64_PI, M_CONCRETE);
  place_all(V(0, 0, 0), K64_PI);
  tower(M_GLASSW, 14.f, 14.f, 16.f, 16.f, 45.f);
  tower(M_GLASSW, 40.f, 14.f, 14.f, 12.f, 30.f);
  tower(M_FACADE, 14.f, 40.f, 12.f, 14.f, 15.f);
  // block D: park
  block_base(K64_PI * 1.5f, M_GRASS);
  place_all(V(0, 0, 0), K64_PI * 1.5f);
  rng = 0x7654321u;
  for (int j = 0; j < 5; j++)
    for (int i = 0; i < 5; i++)
      tree(14.f + (float)i * 17.f + rndf() * 6.f, 14.f + (float)j * 17.f + rndf() * 6.f, 0.8f + 0.6f * rndf());
  // lamp posts along both sides of each arm, arm over the road
  for (int k = 0; k < 4; k++) {
    place_all(V(0, 0, 0), (float)k * K64_PI * 0.5f);
    for (int i = 0; i < 3; i++) {
      lamp(6.5f, 16.f + (float)i * 30.f, -2.2f);
      lamp(-6.5f, 31.f + (float)i * 30.f, 2.2f);
    }
  }
}

// ---- cars ----------------------------------------------------------------------------------------
// Sedan side profile, back to front (metres, car origin on the ground, +x forward).
static const k64_geo_prof_t sedan[] = {
  { -2.20f, 0.32f, 0.72f, 0.74f, 0.84f },
  { -1.95f, 0.26f, 0.84f, 0.88f, 0.84f },
  { -1.15f, 0.26f, 0.88f, 0.94f, 0.80f },   // rear window from here
  { -0.55f, 0.26f, 0.92f, 1.38f, 0.66f },   // roof
  { 0.45f, 0.26f, 0.92f, 1.40f, 0.66f },    // windscreen from here
  { 1.20f, 0.26f, 0.88f, 0.94f, 0.80f },    // bonnet
  { 2.05f, 0.30f, 0.74f, 0.80f, 0.82f },
  { 2.25f, 0.36f, 0.58f, 0.64f, 0.78f },    // nose
};
static const u8 car_col[CITY_MAX_CAR][3] = { { 200, 30, 30 }, { 30, 70, 190 }, { 230, 190, 30 }, { 225, 225, 230 },
                                             { 30, 140, 70 }, { 40, 40, 45 }, { 150, 40, 160 }, { 210, 110, 30 } };

static void build_cars(void) {
  const float hw = 0.88f;
  for (u32 k = 0; k < city_ncar; k++) {
    city_geo_new(&paint[k], mat_cap[M_PAINT]);
    k64_geo_color(&paint[k], car_col[k][0], car_col[k][1], car_col[k][2]);
    k64_geo_color(&geo[M_WIN], 40, 50, 65);
    k64_geo_t *glass = &geo[M_WIN];                             // windows once (shared), then skipped
    k64_geo_t dummy;
    static k64_vtx_t dv[4 * 16];
    if (k) { k64_geo_init(&dummy, dv, 16, UNIT); glass = &dummy; }
    k64_geo_hull(&paint[k], glass, sedan, K64_ARRAY_LEN(sedan), hw, (1u << 2) | (1u << 4), (1u << 2) | (1u << 3) | (1u << 4));
  }
  // wheels: tyre cylinders along z, hub discs facing out
  static const float wx[2] = { -1.35f, 1.40f };
  for (int i = 0; i < 2; i++)
    for (int s = 0; s < 2; s++) {
      float z = s ? hw - 0.18f : -(hw - 0.18f);
      k64_vec3_t ay = s ? V(0, 0, 1) : V(0, 0, -1), az = s ? V(0, -1, 0) : V(0, 1, 0);
      k64_geo_place_basis(&geo[M_TYRE], V(wx[i], 0.33f, z), V(1, 0, 0), ay, az);
      k64_geo_place_basis(&geo[M_WHEEL], V(wx[i], 0.33f, z), V(1, 0, 0), ay, az);
      k64_geo_cyl(&geo[M_TYRE], V(0, 0, 0), 0.33f, 0.33f, 0.22f, 10, 4.f, 0.f, false);
      k64_geo_disc(&geo[M_WHEEL], V(0, 0.22f, 0), 0.33f, 10, true);
    }
}

static void car_init(city_car_t *c, u32 k) {
  c->axis = k & 1;                                             // 0: along z, 1: along x
  c->dir = (k >> 1) & 1 ? -1 : 1;
  c->lane = 2.5f * (float)c->dir;
  c->pos = -60.f + 45.f * (float)k;
  c->speed = 9.f + 3.f * (float)(k % 3);
}

static void car_update(city_car_t *c, float dt) {
  c->pos += c->speed * dt * (float)c->dir;
  while (c->pos > 95.f) c->pos -= 190.f;
  while (c->pos < -95.f) c->pos += 190.f;
  // right-hand traffic: lane on the driver's right
  if (c->axis == 0) { c->p = V(c->lane, 0, c->pos); c->yaw = c->dir > 0 ? -K64_PI * 0.5f : K64_PI * 0.5f; }
  else { c->p = V(c->pos, 0, -c->lane); c->yaw = c->dir > 0 ? 0.f : K64_PI; }
}

void city_update(float dt) {
  for (u32 k = 0; k < city_ncar; k++) car_update(&city_cars[k], dt);
}

// World matrix of a placement (same convention as k64_geo_place) times the unit scale.
void city_place_mtx(k64_mat4_t *out, const k64_mat4_t *viewproj, k64_vec3_t p, float yaw) {
  float c = k64_cosf(yaw), s = k64_sinf(yaw), u = 1.f / UNIT;
  k64_mat4_t w;
  k64_mat4_identity(&w);
  w.m[0][0] = c * u;  w.m[0][1] = 0; w.m[0][2] = -s * u;
  w.m[1][0] = 0;      w.m[1][1] = u; w.m[1][2] = 0;
  w.m[2][0] = s * u;  w.m[2][1] = 0; w.m[2][2] = c * u;
  w.m[3][0] = p.x;    w.m[3][1] = p.y; w.m[3][2] = p.z;
  k64_mat4_mul(out, viewproj, &w);
}

void city_set_lights(const k64_kgfx_light_t *lt, u32 n, u8 ar, u8 ag, u8 ab) {
  if (n > 4) n = 4;
  for (u32 i = 0; i < n; i++) lt_world[i] = lt[i];
  lt_n = n;
  amb[0] = ar; amb[1] = ag; amb[2] = ab;
}

// Lights in a placed object's local space (kgfx lights the model-space normals).
static void place_lights(k64_kgfx_lights_t *out, float yaw) {
  float c = k64_cosf(yaw), s = k64_sinf(yaw);
  k64_kgfx_light_t lt[4];
  for (u32 i = 0; i < lt_n; i++) {
    k64_vec3_t d = lt_world[i].dir;
    lt[i] = lt_world[i];
    lt[i].dir = V(d.x * c - d.z * s, d.y, d.x * s + d.z * c);  // inverse of the placement rotation
  }
  k64_kgfx_lights_set(out, lt, lt_n, amb[0], amb[1], amb[2], 0);
}

// ---- culling cells -------------------------------------------------------------------------------
// The world quads of each material are sorted by the ground cell their centre falls in; a cell
// is drawn when its box (all its quads, every material) meets the view. Runs of visible cells
// stay one draw.
#define CELLS     6                         // per side, over +-CELL_HALF metres
#define CELL_HALF 105.f
#define NCELL     (CELLS * CELLS)
static u16 cell_q0[M_WORLD][NCELL + 1];     // per material: first quad of each cell (+ end)
static k64_vec3_t cell_lo[NCELL], cell_hi[NCELL];   // model units

static int cell_of(const k64_vtx_t *q) {
  const float k = (float)CELLS / (2.f * CELL_HALF * UNIT);
  int cx = (int)(((float)(q[0].x + q[1].x + q[2].x + q[3].x) * 0.25f + CELL_HALF * UNIT) * k);
  int cz = (int)(((float)(q[0].z + q[1].z + q[2].z + q[3].z) * 0.25f + CELL_HALF * UNIT) * k);
  cx = cx < 0 ? 0 : cx >= CELLS ? CELLS - 1 : cx;
  cz = cz < 0 ? 0 : cz >= CELLS ? CELLS - 1 : cz;
  return cz * CELLS + cx;
}

static void cells_build(void) {
  static k64_vtx_t tmp[4 * 400];
  for (int c = 0; c < NCELL; c++) { cell_lo[c] = V(1e9f, 1e9f, 1e9f); cell_hi[c] = V(-1e9f, -1e9f, -1e9f); }
  for (int m = 0; m < M_WORLD; m++) {
    k64_geo_t *g = &geo[m];
    K64_ASSERT(g->nq <= K64_ARRAY_LEN(tmp) / 4);
    u16 *q0 = cell_q0[m], pos[NCELL];
    for (int c = 0; c <= NCELL; c++) q0[c] = 0;
    for (u32 q = 0; q < g->nq; q++) {
      const k64_vtx_t *v = g->v + q * 4;
      int c = cell_of(v);
      q0[c + 1]++;
      k64_vec3_t *lo = &cell_lo[c], *hi = &cell_hi[c];
      for (int i = 0; i < 4; i++) {
        float x = (float)v[i].x, y = (float)v[i].y, z = (float)v[i].z;
        if (x < lo->x) lo->x = x;
        if (y < lo->y) lo->y = y;
        if (z < lo->z) lo->z = z;
        if (x > hi->x) hi->x = x;
        if (y > hi->y) hi->y = y;
        if (z > hi->z) hi->z = z;
      }
    }
    for (int c = 0; c < NCELL; c++) { q0[c + 1] += q0[c]; pos[c] = q0[c]; }
    for (u32 q = 0; q < g->nq; q++) {
      u32 d = pos[cell_of(g->v + q * 4)]++;
      for (int i = 0; i < 4; i++) tmp[d * 4 + i] = g->v[q * 4 + i];
    }
    for (u32 i = 0; i < g->nq * 4; i++) g->v[i] = tmp[i];
  }
}

// ---- drawing -------------------------------------------------------------------------------------
static void draw_geo(k64_kgfx_list_t *l, int m, const k64_geo_t *g) {
  if (!g->nq) return;
  k64_mat_bind(l, &mats[m]);
  k64_geo_draw(l, g->v, g->nq);
  city_drawn_q += g->nq;
}

// World material m: the quads of the visible cells.
static void draw_cells(k64_kgfx_list_t *l, int m, const u8 *vis) {
  const k64_geo_t *g = &geo[m];
  const u16 *q0 = cell_q0[m];
  bool bound = false;
  for (int c = 0; c < NCELL;) {
    if (!vis[c]) { c++; continue; }
    u32 a = q0[c];
    while (c < NCELL && vis[c]) c++;
    u32 n = q0[c] - a;
    if (!n) continue;
    if (!bound) { k64_mat_bind(l, &mats[m]); bound = true; }
    k64_geo_draw(l, g->v + a * 4, n);
    city_drawn_q += n;
  }
}

void city_draw(k64_kgfx_list_t *l, const k64_mat4_t *viewproj, int fog0, int fog1) {
  city_drawn_q = 0;
  k64_mat4_t m;
  k64_kgfx_fog(l, fog0, fog1);
  city_place_mtx(&m, viewproj, V(0, 0, 0), 0.f);
  k64_mtx_to_fixed(&city_mtx_world, &m);
  k64_kgfx_lights_set(&lights_world, lt_world, lt_n, amb[0], amb[1], amb[2], 0);
  k64_kgfx_mtx(l, &city_mtx_world);
  k64_kgfx_lights(l, &lights_world);
  k64_frustum_t f;
  k64_frustum_from_matrix(&f, &m);              // model units (the world matrix carries 1 / unit)
  u8 vis[NCELL];
  for (int c = 0; c < NCELL; c++) vis[c] = cell_lo[c].x <= cell_hi[c].x && k64_frustum_aabb(&f, cell_lo[c], cell_hi[c]);
  for (int i = 0; i < M_WORLD; i++) draw_cells(l, i, vis);
  k64_frustum_from_matrix(&f, viewproj);        // world metres
  for (u32 k = 0; k < city_ncar; k++) {
    city_car_t *c = &city_cars[k];
    city_place_mtx(&m, viewproj, c->p, c->yaw);
    k64_mtx_to_fixed(&city_mtx_car[k], &m);
    if (!k64_frustum_sphere(&f, (k64_vec3_t){ c->p.x, c->p.y + 0.8f, c->p.z }, 3.f)) continue;
    place_lights(&lights_car[k], c->yaw);
    k64_kgfx_mtx(l, &city_mtx_car[k]);
    k64_kgfx_lights(l, &lights_car[k]);
    draw_geo(l, M_PAINT, &paint[k]);
    draw_geo(l, M_WIN, &geo[M_WIN]);
    draw_geo(l, M_TYRE, &geo[M_TYRE]);
    draw_geo(l, M_WHEEL, &geo[M_WHEEL]);
  }
  k64_dcache_writeback(&city_mtx_world, sizeof city_mtx_world);
  k64_dcache_writeback(city_mtx_car, sizeof city_mtx_car);
  k64_dcache_writeback(&lights_world, sizeof lights_world);
  k64_dcache_writeback(lights_car, sizeof lights_car);
}

void city_init(u32 ncar, const char *tag) {
  if (ncar > CITY_MAX_CAR) ncar = CITY_MAX_CAR;
  city_ncar = ncar;
  u8 *blob[M_COUNT] = { t_road, t_asphalt, t_paving, t_concrete, t_grass, t_brick, t_roof_tiles, t_facade,
                        t_facade_glass, t_roof_flat, 0, t_leaves, 0, 0, t_tyre, t_wheel };
  for (int i = 0; i < M_COUNT; i++) {
    u32 flags = K64_MAT_FOG | K64_MAT_WRAP;
    if (i == M_LEAVES) flags |= K64_MAT_CUTOUT | K64_MAT_TWO;
    if (i == M_WHEEL) flags = K64_MAT_FOG;
    if (blob[i]) K64_ASSERT(k64_tex_from_blob(&tex[i], blob[i]));
    k64_mat_init(&mats[i], blob[i] ? &tex[i] : 0, flags);
    if (i != M_PAINT) {
      city_geo_new(&geo[i], mat_cap[i]);
      if (blob[i]) k64_geo_tex(&geo[i], tex[i].width, tex[i].height);
    }
  }
  build_world();
  cells_build();
  build_cars();
  for (u32 k = 0; k < city_ncar; k++) { car_init(&city_cars[k], k); car_update(&city_cars[k], 0.f); }
  city_quads = 0;
  for (int i = 0; i < M_COUNT; i++) {
    if (i == M_PAINT) continue;
    city_checks++;
    if (geo[i].full) { city_fails++; k64_printf("[%s] FAIL geo %s full (%u)\n", tag, mat_name[i], geo[i].cap); }
    city_quads += geo[i].nq;
  }
  for (u32 k = 0; k < city_ncar; k++) {
    city_checks++;
    if (paint[k].full) { city_fails++; k64_printf("[%s] FAIL car %u paint full\n", tag, k); }
    city_quads += paint[k].nq;
  }
  k64_printf("[%s] city: %u quads, %u lamps, pool %u/%u quads\n", tag, city_quads, city_nlamps, pool_used,
             (u32)K64_ARRAY_LEN(pool) / 4);
}

// Writes back the vertex pool (after the caller added its own geometry too).
void city_finish(void) { k64_dcache_writeback(pool, sizeof pool); }
