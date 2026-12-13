// Demo 59 — city kit (k64/col/city.h) + actor hash (k64/col/hash.h): a 6x6 block town of
// box buildings over a flat ground plane. Eight arcade cars (k64/veh/arcade.h) drive the road
// grid on the right lane, picking a random turn at each crossing and braking for the car ahead;
// pedestrians walk around the blocks and get knocked over by cars. The spatial hash, rebuilt
// every frame, gives car-car and car-pedestrian pairs; buildings are pushed out by the sector
// grid. The chase camera follows car 0.
//
// Stick: steer car 0 (A gas, B brake, R handbrake; hands off = autopilot). L: follow next car.
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/collision.h>
#include <k64/vehicle.h>

#define UNIT   256                         // model units per world unit (s16: world within +-128 m)
#define MAXQ   1000                        // static quads
#define DYNQ   330                         // cars + pedestrians
#define MAXG   320                         // render groups (culled together)
#define MAXBOX 160
#define BATCH  7

#define NB     6                           // blocks per side
#define PITCH  30.f                        // road centre to road centre
#define ORG    (-90.f)                     // first road centre line
#define LANE   2.5f                        // right lane offset from the centre line
#define NCAR   8
#define NPED   24
#define VIEW_D 110.f                       // draw distance

static k64_vtx_t vbuf[MAXQ * 4] K64_ALIGN(16);
static k64_vtx_t dbuf[DYNQ * 4] K64_ALIGN(16);
static u32 nquads, ndyn, ngroup, nbox;
typedef struct { u16 first, n; k64_vec3_t c; float r; } group_t;
static group_t groups[MAXG];
static k64_aabb_t boxes[MAXBOX];
static k64_city_t city;
static u8 citymem[8192] K64_ALIGN(16);
static k64_hash_t hash;
static u8 hashmem[2048] K64_ALIGN(16);
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_kgfx_lights_t lights;
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[12288] K64_ALIGN(16);

#define V(x, y, z) ((k64_vec3_t){ x, y, z })

static u32 rng = 0x2545F491u;
static u32 rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static float rndf(void) { return (float)(rnd() & 0xFFFF) / 65536.f; }

// ---- scene building ------------------------------------------------------------------------------
static void put_vtx(k64_vtx_t *v, k64_vec3_t p, u16 pn, u8 r, u8 g, u8 b) {
  *v = (k64_vtx_t){ (s16)(p.x * UNIT), (s16)(p.y * UNIT), (s16)(p.z * UNIT), pn, r, g, b, 255, 0, 0 };
}

static void quad(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, k64_vec3_t out, u8 r, u8 g, u8 bl) {
  K64_ASSERT(nquads < MAXQ);
  k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(c, a)));
  if (k64_vec3_dot(n, out) < 0.f) {
    k64_vec3_t t = b;
    b = d;
    d = t;
    n = k64_vec3_scale(n, -1.f);
  }
  u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
  k64_vtx_t *v = &vbuf[nquads++ * 4];
  put_vtx(&v[0], a, pn, r, g, bl);
  put_vtx(&v[1], b, pn, r, g, bl);
  put_vtx(&v[2], c, pn, r, g, bl);
  put_vtx(&v[3], d, pn, r, g, bl);
}

static u8 dim(u8 c, u32 s) { return (u8)(c * s / 255); }

static void group_begin(void) {
  K64_ASSERT(ngroup < MAXG);
  groups[ngroup].first = (u16)nquads;
}

static void group_end(k64_vec3_t lo, k64_vec3_t hi) {
  group_t *g = &groups[ngroup++];
  g->n = (u16)(nquads - g->first);
  g->c = k64_vec3_scale(k64_vec3_add(lo, hi), 0.5f);
  g->r = 0.5f * k64_vec3_len(k64_vec3_sub(hi, lo));
}

// Box: top + 4 sides (no bottom), one render group, one collision box.
static void box(k64_vec3_t lo, k64_vec3_t hi, u8 r, u8 g, u8 b, bool solid) {
  float x0 = lo.x, y0 = lo.y, z0 = lo.z, x1 = hi.x, y1 = hi.y, z1 = hi.z;
  group_begin();
  quad(V(x0, y1, z0), V(x0, y1, z1), V(x1, y1, z1), V(x1, y1, z0), V(0, 1, 0), dim(r, 150), dim(g, 150), dim(b, 150));
  quad(V(x0, y0, z0), V(x0, y0, z1), V(x0, y1, z1), V(x0, y1, z0), V(-1, 0, 0), dim(r, 200), dim(g, 200), dim(b, 200));
  quad(V(x1, y0, z0), V(x1, y0, z1), V(x1, y1, z1), V(x1, y1, z0), V(1, 0, 0), dim(r, 200), dim(g, 200), dim(b, 200));
  quad(V(x0, y0, z0), V(x1, y0, z0), V(x1, y1, z0), V(x0, y1, z0), V(0, 0, -1), r, g, b);
  quad(V(x0, y0, z1), V(x1, y0, z1), V(x1, y1, z1), V(x0, y1, z1), V(0, 0, 1), r, g, b);
  group_end(lo, hi);
  if (solid) {
    K64_ASSERT(nbox < MAXBOX);
    boxes[nbox++] = (k64_aabb_t){ lo, hi };
  }
}

static float road_c(int k) { return ORG + PITCH * (float)k; }

static const u8 palette[6][3] = {
  { 200, 190, 170 }, { 170, 120, 100 }, { 150, 170, 190 }, { 210, 200, 140 }, { 130, 140, 150 }, { 190, 150, 160 },
};

static void build_city(void) {
  nquads = ngroup = nbox = 0;
  rng = 0x2545F491u;
  // road surface: 20 m tiles
  for (int j = 0; j < 10; j++)
    for (int i = 0; i < 10; i++) {
      float x0 = -100.f + 20.f * i, z0 = -100.f + 20.f * j, x1 = x0 + 20.f, z1 = z0 + 20.f;
      u8 c = (u8)((i + j) & 1 ? 0 : 6);
      group_begin();
      quad(V(x0, 0, z0), V(x0, 0, z1), V(x1, 0, z1), V(x1, 0, z0), V(0, 1, 0), 70 + c, 72 + c, 78 + c);
      group_end(V(x0, 0, z0), V(x1, 0, z1));
    }
  // blocks: pavement + 2x2 lots with a building each (some lots are low shops or empty plazas)
  for (int bj = 0; bj < NB; bj++)
    for (int bi = 0; bi < NB; bi++) {
      float bx = road_c(bi) + 5.f, bz = road_c(bj) + 5.f;
      group_begin();
      quad(V(bx, 0.05f, bz), V(bx, 0.05f, bz + 20), V(bx + 20, 0.05f, bz + 20), V(bx + 20, 0.05f, bz), V(0, 1, 0), 150, 148, 140);
      group_end(V(bx, 0, bz), V(bx + 20, 0.1f, bz + 20));
      for (int l = 0; l < 4; l++) {
        float lx = bx + 10.f * (l & 1), lz = bz + 10.f * (l >> 1);
        u32 kind = rnd() % 10;
        if (kind == 0) continue;                                      // plaza
        float m0 = 1.6f + rndf() * 0.6f, m1 = 1.6f + rndf() * 0.6f;
        float h = kind < 3 ? 4.f + rndf() * 2.f : 8.f + rndf() * rndf() * 26.f;
        const u8 *col = palette[rnd() % 6];
        box(V(lx + m0, 0, lz + m1), V(lx + 10.f - m1, h, lz + 10.f - m0), col[0], col[1], col[2], true);
      }
    }
  // town limits
  box(V(-100, 0, -100), V(100, 3, -97), 120, 110, 100, true);
  box(V(-100, 0, 97), V(100, 3, 100), 120, 110, 100, true);
  box(V(-100, 0, -97), V(-97, 3, 97), 120, 110, 100, true);
  box(V(97, 0, -97), V(100, 3, 97), 120, 110, 100, true);
}

static bool build_grid(void) {
  u32 need = k64_city_mem_size(boxes, (u16)nbox, 15.f);
  if (need > sizeof citymem) {
    k64_printf("[59] city needs %u bytes\n", need);
    return false;
  }
  return k64_city_build(&city, boxes, (u16)nbox, 15.f, 0.f, citymem, sizeof citymem);
}

// ---- self-test -----------------------------------------------------------------------------------
#define NEAR(a, b, e) (k64_fabsf((a) - (b)) < (e))
#define CHECK(c, what) do { if (!(c)) { k64_printf("[59] FAIL %s\n", what); ok = false; } } while (0)

static void pair_count(void *user, u16 a, u16 b) {
  u32 *n = user;
  n[0]++;
  n[1] += a + b;
}

static bool self_test(void) {
  bool ok = true;
  nbox = 0;
  boxes[nbox++] = (k64_aabb_t){ V(0, 0, 0), V(10, 20, 10) };
  boxes[nbox++] = (k64_aabb_t){ V(20, 0, -10), V(30, 5, 0) };
  if (!build_grid()) return false;
  k64_col_hit_t h;
  bool r = k64_city_ray(&city, V(5, 30, 5), V(5, -10, 5), &h);
  CHECK(r && NEAR(h.t, 0.25f, 1e-3f) && h.id == 0 && h.normal.y > 0.99f, "ray top");
  r = k64_city_ray(&city, V(-10, 1, 5), V(40, 1, 5), &h);
  CHECK(r && NEAR(h.t, 0.2f, 1e-3f) && h.id == 0 && h.normal.x < -0.99f, "ray side");
  r = k64_city_ray(&city, V(50, 3, -5), V(-10, 3, -5), &h);
  CHECK(r && NEAR(h.t, 20.f / 60.f, 1e-3f) && h.id == 1 && h.normal.x > 0.99f, "ray side 2");
  r = k64_city_ray(&city, V(15, 10, 5), V(15, -10, 5), &h);
  CHECK(r && NEAR(h.t, 0.5f, 1e-3f) && h.id == K64_CITY_GROUND, "ray ground between");
  r = k64_city_ray(&city, V(100, 2, 100), V(100, -2, 100), &h);
  CHECK(r && NEAR(h.t, 0.5f, 1e-3f) && h.id == K64_CITY_GROUND, "ray ground outside");
  CHECK(!k64_city_ray(&city, V(15, 1, 5), V(18, 1, 5), &h), "ray miss");
  float t;
  CHECK(k64_city_cam_ray(&city, V(5, 10, 30), V(5, 10, -10), &t) && NEAR(t, 0.5f, 1e-3f), "cam ray");
  k64_vec3_t push;
  r = k64_city_sphere_push(&city, V(11, 1, 5), 1.5f, &push);
  CHECK(r && NEAR(push.x, 0.5f, 1e-3f) && NEAR(push.z, 0.f, 1e-3f), "sphere push");
  CHECK(!k64_city_sphere_push(&city, V(15, 1, 5), 1.5f, &push), "sphere free");
  // hash
  k64_hash_init(&hash, 4.f, 64, 32, hashmem);
  k64_hash_insert(&hash, 0, V(0, 0, 0), 1.f);
  k64_hash_insert(&hash, 1, V(1.5f, 0, 0), 1.f);
  k64_hash_insert(&hash, 2, V(10, 0, 0), 1.f);
  k64_hash_insert(&hash, 3, V(-1, 0, 1), 0.5f);
  k64_hash_insert(&hash, 4, V(-4.5f, 0, -0.5f), 1.f);
  u16 ids[8];
  u32 n = k64_hash_query(&hash, V(0, 0, 0), 1.f, 0, ids, 8);
  CHECK(n == 2 && ids[0] + ids[1] == 4, "hash query");
  n = k64_hash_query(&hash, V(-3, 0, 0), 1.f, K64_HASH_NONE, ids, 8);
  CHECK(n == 1 && ids[0] == 4, "hash query across cells");
  u32 pc[2] = { 0, 0 };
  k64_hash_pairs(&hash, pair_count, pc);
  CHECK(pc[0] == 2 && pc[1] == 4, "hash pairs");
  // arcade car into the box: stops at its face
  k64_veh_arcade_t a;
  k64_veh_arcade_init(&a, V(5, 0.6f, 40), 0.f);
  a.ray = k64_city_hit_ray;
  a.push = k64_city_sphere_push;
  a.user = &city;
  k64_veh_input_t in = { 1, 0, 0, false, 0 };
  k64_veh_result_t res;
  bool wall = false;
  for (int i = 0; i < 120; i++) { k64_veh_arcade_update(&a, &in, 1.f / 30, &res); wall |= res.wall; }
  k64_printf("[59] car wall z %d wheels %u\n", (int)(a.pos.z * 100), res.wheels);
  CHECK(wall && a.pos.z > 10.f && a.pos.z < 13.f && res.wheels == 4, "car vs building");
  return ok;
}

// ---- actors --------------------------------------------------------------------------------------
typedef struct {
  k64_veh_arcade_t v;
  k64_veh_result_t res;
  s8 ni, nj, dir;                          // target crossing, travel direction 0 +x 1 +z 2 -x 3 -z
  float want;
  u8 r, g, b;
} car_t;

typedef struct {
  u8 bi, bj;
  float s, speed;                          // along the block's walk loop
  k64_vec3_t pos, vel;
  float down;                              // knocked over: seconds left
  float cross;                             // crossing a road: metres walked, < 0 = not crossing
  k64_vec3_t ca, cb;                       // crossing from / to
  u8 r, g, b;
} ped_t;

static car_t cars[NCAR];
static ped_t peds[NPED];
static const s8 DX[4] = { 1, 0, -1, 0 }, DZ[4] = { 0, 1, 0, -1 };

static k64_vec3_t lane_point(s32 i, s32 j, s32 dir) {
  // right of travel direction d is (-dz, dx) in x/z for y up and yaw 0 = -z
  return V(road_c(i) - DZ[dir] * LANE, 0.f, road_c(j) + DX[dir] * LANE);
}

static void car_pick_next(car_t *c) {
  s8 opts[3], n = 0;
  for (int t = -1; t <= 1; t++) {
    s8 d = (s8)((c->dir + 4 + t) & 3);
    s32 i = c->ni + DX[d], j = c->nj + DZ[d];
    if (i >= 0 && i <= NB && j >= 0 && j <= NB) opts[n++] = d;
  }
  if (!n) { c->dir = (s8)((c->dir + 2) & 3); }                     // dead end: U-turn
  else c->dir = opts[rnd() % n];
  c->ni = (s8)(c->ni + DX[c->dir]);
  c->nj = (s8)(c->nj + DZ[c->dir]);
}

static void car_spawn(car_t *c, int k) {
  s32 i = (s32)(rnd() % (NB + 1)), j = (s32)(rnd() % NB);
  c->dir = 1;
  c->ni = (s8)i;
  c->nj = (s8)(j + 1);
  k64_vec3_t p = lane_point(i, j, 1);
  p.z += 8.f;
  p.y = 0.6f;
  k64_veh_arcade_init(&c->v, p, K64_PI);                           // yaw pi faces +z
  c->v.ray = k64_city_hit_ray;
  c->v.push = k64_city_sphere_push;
  c->v.user = &city;
  c->v.max_speed = 30.f;
  c->want = 11.f + rndf() * 4.f;
  c->res = (k64_veh_result_t){ 0 };
  const u8 *col = palette[k % 6];
  c->r = (u8)(k == 0 ? 230 : col[1]);
  c->g = (u8)(k == 0 ? 40 : col[2]);
  c->b = (u8)(k == 0 ? 30 : col[0]);
}

static float heading(k64_vec3_t f) { return k64_atan2f(f.x, -f.z); }

static void car_ai(car_t *c, int self, k64_veh_input_t *in) {
  k64_vec3_t tgt = lane_point(c->ni, c->nj, c->dir), p = c->v.pos;
  float dx = tgt.x - p.x, dz = tgt.z - p.z, dist = k64_sqrtf(dx * dx + dz * dz);
  if (dist < 6.f) {                                                 // at the crossing: next leg
    car_pick_next(c);
    tgt = lane_point(c->ni, c->nj, c->dir);
    dx = tgt.x - p.x;
    dz = tgt.z - p.z;
    dist = k64_sqrtf(dx * dx + dz * dz);
  }
  float e = k64_wrap_angle(k64_atan2f(dx, -dz) - heading(c->v.fwd));
  in->steer = k64_clampf(e * 2.f, -1.f, 1.f);
  float want = dist < 18.f ? 7.f : c->want;
  if (k64_fabsf(e) > 0.6f) want = 5.f;
  // car ahead (hash): slow down behind it
  u16 near[8];
  k64_vec3_t ahead = k64_vec3_add(p, k64_vec3_scale(c->v.fwd, 7.f));
  u32 n = k64_hash_query(&hash, ahead, 4.f, (u16)self, near, 8);
  for (u32 k = 0; k < n; k++)
    if (near[k] < NCAR) { float s = k64_vec3_dot(cars[near[k]].v.vel, c->v.fwd) - 1.f; if (s < want) want = s; }
    else if (peds[near[k] - NCAR].down <= 0.f) want = 0.f;          // somebody crossing: stop
  float speed = c->res.speed, d = want - speed;
  in->throttle = k64_clampf(d * 0.4f, 0.f, 1.f);
  in->brake = k64_clampf(-d * 0.3f, 0.f, 1.f);
  in->handbrake = false;
  in->shift = 0;
}

// Pedestrian loop: rectangle 0.9 m inside the block edge, counter-clockwise, 4 x 18.2 m.
#define PED_SIDE 18.2f
static k64_vec3_t ped_loop(const ped_t *p) {
  float bx = road_c(p->bi) + 5.9f, bz = road_c(p->bj) + 5.9f, s = p->s;
  int side = (int)(s / PED_SIDE);
  float f = s - side * PED_SIDE;
  switch (side & 3) {
  case 0: return V(bx + f, 0.05f, bz);
  case 1: return V(bx + PED_SIDE, 0.05f, bz + f);
  case 2: return V(bx + PED_SIDE - f, 0.05f, bz + PED_SIDE);
  default: return V(bx, 0.05f, bz + PED_SIDE - f);
  }
}

static void peds_init(void) {
  for (int i = 0; i < NPED; i++) {
    ped_t *p = &peds[i];
    p->bi = (u8)(rnd() % NB);
    p->bj = (u8)(rnd() % NB);
    p->s = rndf() * 4.f * PED_SIDE;
    p->speed = (1.1f + rndf() * 0.6f) * (rnd() & 1 ? 1.f : -1.f);
    p->down = 0.f;
    p->cross = -1.f;
    p->pos = ped_loop(p);
    p->vel = V(0, 0, 0);
    p->r = (u8)(60 + rnd() % 180);
    p->g = (u8)(60 + rnd() % 180);
    p->b = (u8)(60 + rnd() % 180);
  }
}

static u32 knocks;

static void ped_update(ped_t *p, float dt) {
  if (p->down > 0.f) {                                              // flying / lying
    p->vel.y -= 9.8f * dt;
    p->pos = k64_vec3_add(p->pos, k64_vec3_scale(p->vel, dt));
    if (p->pos.y < 0.05f) {
      p->pos.y = 0.05f;
      p->vel = k64_vec3_scale(p->vel, 0.5f);
      p->vel.y = 0.f;
    }
    k64_vec3_t push;
    if (k64_city_sphere_push(&city, V(p->pos.x, 0.5f, p->pos.z), 0.3f, &push)) p->pos = k64_vec3_add(p->pos, push);
    if ((p->down -= dt) <= 0.f) { p->cross = -1.f; p->pos = ped_loop(p); }   // back on the pavement
    return;
  }
  k64_vec3_t q;
  if (p->cross >= 0.f) {                                            // on the zebra
    float len = k64_vec3_len(k64_vec3_sub(p->cb, p->ca));
    p->cross += k64_fabsf(p->speed) * dt;
    if (p->cross >= len) p->cross = -1.f;
    q = p->cross < 0.f ? p->cb : k64_vec3_add(p->ca, k64_vec3_scale(k64_vec3_sub(p->cb, p->ca), p->cross / len));
  } else {
    float loop = 4.f * PED_SIDE;
    int side0 = (int)(p->s / PED_SIDE);
    p->s += p->speed * dt;
    if (p->s < 0.f) p->s += loop;
    if (p->s >= loop) p->s -= loop;
    int side1 = (int)(p->s / PED_SIDE);
    if (side1 != side0 && rnd() % 100 < 35) {                       // at a corner: cross a road
      static const s8 cdx[4] = { -1, 1, 1, -1 }, cdz[4] = { -1, -1, 1, 1 };
      static const u8 mx[4] = { 1, 0, 3, 2 }, mz[4] = { 3, 2, 1, 0 };
      int c = p->speed > 0.f ? side1 & 3 : side0 & 3;
      bool alongx = rnd() & 1;
      s32 bi = p->bi + (alongx ? cdx[c] : 0), bj = p->bj + (alongx ? 0 : cdz[c]);
      if (bi >= 0 && bi < NB && bj >= 0 && bj < NB) {
        p->s = (float)c * PED_SIDE;
        p->ca = ped_loop(p);
        p->bi = (u8)bi;
        p->bj = (u8)bj;
        p->s = (float)(alongx ? mx[c] : mz[c]) * PED_SIDE;
        p->cb = ped_loop(p);
        p->cross = 0.f;
      }
    }
    q = p->cross >= 0.f ? p->ca : ped_loop(p);
  }
  p->vel = k64_vec3_scale(k64_vec3_sub(q, p->pos), 1.f / dt);
  p->pos = q;
}

static void on_pair(void *user, u16 a, u16 b) {
  (void)user;
  if (a >= NCAR && b < NCAR) { u16 t = a; a = b; b = t; }
  if (a >= NCAR) return;                                            // ped vs ped: ignore
  if (b < NCAR) { k64_veh_arcade_collide(&cars[a].v, &cars[b].v); return; }
  ped_t *p = &peds[b - NCAR];
  car_t *c = &cars[a];
  if (p->down > 0.f || k64_vec3_len(c->v.vel) < 2.f) return;
  k64_vec3_t d = k64_vec3_sub(p->pos, c->v.pos);
  d.y = 0.f;
  if (k64_vec3_len(d) > 1.6f) return;                               // hash circle is loose: car is 4 m long
  p->vel = k64_vec3_add(k64_vec3_scale(c->v.vel, 0.8f), V(0, 3.5f, 0));
  p->down = 3.f;
  knocks++;
}

// ---- dynamic geometry ----------------------------------------------------------------------------
static void dyn_quad(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, u8 r, u8 g, u8 bl) {
  if (ndyn >= DYNQ) return;
  k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(c, a)));
  u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
  k64_vtx_t *v = &dbuf[ndyn++ * 4];
  put_vtx(&v[0], a, pn, r, g, bl);
  put_vtx(&v[1], b, pn, r, g, bl);
  put_vtx(&v[2], c, pn, r, g, bl);
  put_vtx(&v[3], d, pn, r, g, bl);
}

static void obox(k64_vec3_t c, k64_vec3_t rt, k64_vec3_t up, k64_vec3_t fw, k64_vec3_t hs, u8 r, u8 g, u8 b) {
  k64_vec3_t p[8];
  for (int i = 0; i < 8; i++) {
    k64_vec3_t l = { i & 1 ? hs.x : -hs.x, i & 2 ? hs.y : -hs.y, i & 4 ? hs.z : -hs.z };
    p[i] = k64_veh_to_world(c, rt, up, fw, l);
  }
  dyn_quad(p[2], p[3], p[7], p[6], r, g, b);
  dyn_quad(p[4], p[5], p[7], p[6], 255, 255, 230);
  dyn_quad(p[0], p[2], p[3], p[1], dim(r, 160), dim(g, 160), dim(b, 160));
  dyn_quad(p[0], p[4], p[6], p[2], dim(r, 210), dim(g, 210), dim(b, 210));
  dyn_quad(p[1], p[3], p[7], p[5], dim(r, 210), dim(g, 210), dim(b, 210));
}

static void draw_car(const car_t *c) {
  const k64_veh_arcade_t *v = &c->v;
  k64_vec3_t base = k64_veh_arcade_point(v, V(0, 0.15f, 0));
  obox(k64_veh_to_world(base, v->right, v->up, v->fwd, V(0, 0.15f, 0)), v->right, v->up, v->fwd, V(0.85f, 0.3f, 2.1f), c->r,
       c->g, c->b);
  obox(k64_veh_to_world(base, v->right, v->up, v->fwd, V(0, 0.65f, -0.3f)), v->right, v->up, v->fwd, V(0.7f, 0.22f, 1.f), 60,
       70, 90);
}

static void draw_ped(const ped_t *p) {
  k64_vec3_t up = V(0, 1, 0), rt = V(1, 0, 0), fw = V(0, 0, 1);
  if (p->down > 0.f) { up = V(0, 0, 1); fw = V(0, -1, 0); }         // lying
  k64_vec3_t base = p->down > 0.f ? k64_vec3_add(p->pos, V(0, 0.2f, 0)) : p->pos;
  obox(k64_veh_to_world(base, rt, up, fw, V(0, 0.75f, 0)), rt, up, fw, V(0.25f, 0.45f, 0.15f), p->r, p->g, p->b);
  obox(k64_veh_to_world(base, rt, up, fw, V(0, 1.4f, 0)), rt, up, fw, V(0.14f, 0.16f, 0.14f), 230, 190, 160);
}

// ---- drawing -------------------------------------------------------------------------------------
static u32 drawn_q;

static void draw_quads(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 n) {
  drawn_q += n;
  for (u32 q = 0; q < n; q += BATCH) {
    u32 k = n - q < BATCH ? n - q : BATCH;
    k64_kgfx_vtx(l, v + q * 4, k * 4, 0);
    for (u32 i = 0; i < k; i++) {
      u32 b = i * 4;
      k64_kgfx_tri2(l, b, b + 1, b + 2, b, b + 2, b + 3);
    }
  }
}

static void draw(const k64_mat4_t *viewproj, const k64_view_t *view) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_LIGHTING);
  k64_mat4_t sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, viewproj, &sc);
  k64_mtx_to_fixed(&mtx, &m);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_lights(&l, &lights);
  // group culling: distance and behind the eye
  k64_vec3_t eye = view->eye, fw = k64_vec3_normalize(k64_vec3_sub(view->at, view->eye));
  drawn_q = 0;
  u32 run0 = 0, run_n = 0;                 // merge consecutive visible groups into one stream
  for (u32 i = 0; i < ngroup; i++) {
    const group_t *g = &groups[i];
    k64_vec3_t d = k64_vec3_sub(g->c, eye);
    float along = k64_vec3_dot(d, fw), dist2 = k64_vec3_dot(d, d), far = VIEW_D + g->r;
    bool vis = along > -g->r && dist2 < far * far;
    if (vis && run_n && run0 + run_n == g->first) { run_n += g->n; continue; }
    if (run_n) draw_quads(&l, vbuf + run0 * 4, run_n);
    run_n = 0;
    if (vis) { run0 = g->first; run_n = g->n; }
  }
  if (run_n) draw_quads(&l, vbuf + run0 * 4, run_n);
  draw_quads(&l, dbuf, ndyn);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_kgfx_run(&l);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_printf("[59] self-test %s\n", self_test() ? "PASS" : "FAIL");
  build_city();
  bool built = build_grid();
  k64_printf("[59] city %u quads %u groups %u boxes grid %ux%u mem %u built %d hash mem %u\n", nquads, ngroup, nbox, city.gw,
             city.gd, k64_city_mem_size(boxes, (u16)nbox, 15.f), built, k64_hash_mem_size(64, NCAR + NPED));
  k64_hash_init(&hash, 8.f, 64, NCAR + NPED, hashmem);
  k64_kgfx_light_t lt[2] = {
    { { 0.4f, 1.f, 0.3f }, 220, 215, 200 },
    { { -0.6f, 0.3f, -0.7f }, 70, 80, 110 },
  };
  k64_kgfx_lights_set(&lights, lt, 2, 70, 70, 80, 0);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(vbuf, sizeof vbuf);
  k64_dcache_writeback(&lights, sizeof lights);

  rng = 0x9E3779B9u;
  for (int k = 0; k < NCAR; k++) car_spawn(&cars[k], k);
  peds_init();
  {                                        // self-test in the town: car 0 runs over pedestrian 0
    car_t *c = &cars[0];
    ped_t *p = &peds[0];
    p->cross = 0.f;
    p->ca = p->cb = p->pos = k64_vec3_add(c->v.pos, V(0, -0.55f, 10.f));
    p->speed = 0.f;
    k64_veh_input_t in = { 1, 0, 0, false, 0 };
    for (int f = 0; f < 90 && !knocks; f++) {
      k64_hash_clear(&hash);
      k64_hash_insert(&hash, 0, c->v.pos, 2.2f);
      k64_hash_insert(&hash, NCAR, p->pos, 0.4f);
      k64_hash_pairs(&hash, on_pair, NULL);
      k64_veh_arcade_update(&c->v, &in, 1.f / 30, &c->res);
    }
    k64_printf("[59] knock test %s (vel y %d)\n", knocks == 1 && p->down > 0.f && p->vel.y > 3.f ? "PASS" : "FAIL",
               (int)(p->vel.y * 10));
    rng = 0x9E3779B9u;
    for (int k = 0; k < NCAR; k++) car_spawn(&cars[k], k);
    peds_init();
    knocks = 0;
  }

  k64_cam_chase_t cam;
  k64_cam_chase_init(&cam);
  const float dt = 1.f / 30;
  int follow = 0;
  u32 cpu_us = 0, rsp_us = 0, cars_us = 0, hash_us = 0, pairs = 0, walls = 0;
  k64_view_t view = { 0 };
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    if (pad->pressed & K64_PAD_L) follow = (follow + 1) % NCAR;

    // broad phase from last frame's positions (AI lookahead + contacts)
    u32 h0 = k64_count();
    k64_hash_clear(&hash);
    for (int k = 0; k < NCAR; k++) k64_hash_insert(&hash, (u16)k, cars[k].v.pos, 2.2f);
    for (int i = 0; i < NPED; i++) k64_hash_insert(&hash, (u16)(NCAR + i), peds[i].pos, 0.4f);
    pairs = k64_hash_pairs(&hash, on_pair, NULL);
    u32 h1 = k64_count();

    float sx, sy;
    k64_stick_shape(&K64_STICK_DEFAULT, pad->x, pad->y, &sx, &sy);
    for (int k = 0; k < NCAR; k++) {
      k64_veh_input_t in;
      car_ai(&cars[k], k, &in);
      if (k == follow && (sx != 0.f || (pad->held & (K64_PAD_A | K64_PAD_B)))) {
        in.steer = sx;
        in.throttle = pad->held & K64_PAD_A ? 1.f : 0.f;
        in.brake = pad->held & K64_PAD_B ? 1.f : 0.f;
        in.handbrake = (pad->held & K64_PAD_R) != 0;
      }
      k64_veh_arcade_update(&cars[k].v, &in, dt, &cars[k].res);
      walls += cars[k].res.wall;
    }
    for (int i = 0; i < NPED; i++) ped_update(&peds[i], dt);
    u32 m1 = k64_count();
    hash_us = K64_US(h1 - h0);
    cars_us = K64_US(m1 - h1);

    const car_t *fc = &cars[follow];
    k64_cam_chase_update(&cam, fc->v.pos, heading(fc->v.fwd), fc->res.speed, dt, &view);
    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, 320.f / 240.f, 0.3f, 160.f);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    // pipelined: the update above ran while the RSP / RDP drew the previous frame; finish it
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);   // RSP / RDP time not hidden
      if (st) k64_printf("[59] kgfx status %x\n", st);

      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  59 city  car %d %3d km/h", follow, (int)(fc->res.speed * 3.6f));
      k64_text_printf(8, 20, 0xFFE040FF, "quads %4u  pairs %2u  knocks %u", drawn_q, pairs, knocks);
      k64_text_printf(8, 220, 0xFFE040FF, "us hash %3u cars %4u cpu %5u rsp %4u", hash_us, cars_us, cpu_us, rsp_us);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 63) {
        k64_printf("[59] frame %u quads %u pairs %u knocks %u walls %u | us hash %u cars %u cpu %u rsp %u | car0 %d,%d %dkmh\n",
                   frame, drawn_q, pairs, knocks, walls, hash_us, cars_us, cpu_us, rsp_us, (int)cars[0].v.pos.x,
                   (int)cars[0].v.pos.z, (int)(cars[0].res.speed * 3.6f));
        walls = 0;
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    ndyn = 0;
    for (int k = 0; k < NCAR; k++) draw_car(&cars[k]);
    for (int i = 0; i < NPED; i++) {
      k64_vec3_t d = k64_vec3_sub(peds[i].pos, view.eye);
      if (k64_vec3_dot(d, d) < 60.f * 60.f) draw_ped(&peds[i]);
    }
    k64_dcache_writeback(dbuf, ndyn * 4 * sizeof(k64_vtx_t));

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(120, 160, 210, 255) * 0x10001u, true);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
    k64_rdp_set_combine(K64_CC_SHADE);
    draw(&viewproj, &view);
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);   // list N kicked, finished next frame
    prev_fb = fb;
    }
  }
}
