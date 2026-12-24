// Demo 91 — 3D props physics (k64/phys/body3d.h + verlet.h): crates and balls falling in a room
// made of one triangle mesh (floor, ramp, steps, walls), a Verlet rope hanging from a beam with a
// crate at its end, a cloth strip pinned at two corners. Self-test first (resting box sleeps, stack
// of 3, ball rolling down the ramp, elastic bounce, sliding friction, rope length under load, a
// 20-body drop), then the scene runs: it keeps dropping crates / balls from above.
// Fixed camera; the step cost in us is on screen.
#include <k64/k64.h>
#include <k64/phys/body3d.h>
#include <k64/phys/verlet.h>

#define UNIT  256                          // model units per world unit
#define DT    (1.f / 60)
#define MAXQ  64                           // static quads (render) = up to 2 triangles each (collision)
#define MAXDQ 440                          // dynamic quads per frame
#define BATCH 7
#define MAXB  32
#define MAXC  192
#define V(x, y, z) ((k64_vec3_t){ x, y, z })

static k64_vtx_t vbuf[MAXQ * 4] K64_ALIGN(16);
static k64_vtx_t dbuf[MAXDQ * 4] K64_ALIGN(16);
static k64_vec3_t cverts[MAXQ * 4];
static u16 cidx[MAXQ * 6];
static u32 nquads, ncv, ntri, ndq;
static k64_colmesh_t mesh;
static u8 colmem[24000] K64_ALIGN(16);
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_kgfx_lights_t lights;
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[4096] K64_ALIGN(16);

static k64_b3body_t bodies[MAXB];
static u16 sweep[MAXB];
static k64_b3contact_t contacts[2 * MAXC];
static k64_b3world_t W;
static u8 g_edges;                         // box / mesh edge pass (W.mesh_edges) for the next world_reset
static k64_vparticle_t parts[64];
static k64_vlink_t links[128];
static k64_vattach_t atts[4];
static k64_vworld_t VW;

// ---- static scene: every face goes to the render list and to the collision mesh ----------------------
static void put_vtx(k64_vtx_t *v, k64_vec3_t p, u16 pn, u8 r, u8 g, u8 b) {
  *v = (k64_vtx_t){ (s16)(p.x * UNIT), (s16)(p.y * UNIT), (s16)(p.z * UNIT), pn, r, g, b, 255, 0, 0 };
}

// Quad a b c d (tri: a b c), turned so its front faces `out`.
static void face(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, bool tri, k64_vec3_t out, u8 r, u8 g, u8 bl) {
  K64_ASSERT(nquads < MAXQ);
  k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(c, a)));
  if (k64_vec3_dot(n, out) < 0.f) {
    k64_vec3_t t = b;
    if (tri) { b = c; c = t; d = c; }
    else { b = d; d = t; }
    n = k64_vec3_scale(n, -1.f);
  }
  u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
  k64_vec3_t p[4] = { a, b, c, d };
  k64_vtx_t *v = &vbuf[nquads++ * 4];
  for (int i = 0; i < 4; i++) put_vtx(&v[i], p[i], pn, r, g, bl);
  u32 base = ncv;
  for (int i = 0; i < (tri ? 3 : 4); i++) cverts[ncv++] = p[i];
  u16 *ix = &cidx[ntri * 3];
  ix[0] = (u16)base; ix[1] = (u16)(base + 1); ix[2] = (u16)(base + 2);
  ntri++;
  if (!tri) {
    ix[3] = (u16)base; ix[4] = (u16)(base + 2); ix[5] = (u16)(base + 3);
    ntri++;
  }
}

static void quad(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, k64_vec3_t out, u8 r, u8 g, u8 bl) {
  face(a, b, c, d, false, out, r, g, bl);
}

static u8 dim(u8 c, u32 s) { return (u8)(c * s / 255); }

// Box faces: top and four sides.
static void box(k64_vec3_t lo, k64_vec3_t hi, u8 r, u8 g, u8 b) {
  float x0 = lo.x, y0 = lo.y, z0 = lo.z, x1 = hi.x, y1 = hi.y, z1 = hi.z;
  quad(V(x0, y1, z0), V(x0, y1, z1), V(x1, y1, z1), V(x1, y1, z0), V(0, 1, 0), r, g, b);
  quad(V(x0, y0, z0), V(x0, y0, z1), V(x0, y1, z1), V(x0, y1, z0), V(-1, 0, 0), dim(r, 200), dim(g, 200), dim(b, 200));
  quad(V(x1, y0, z0), V(x1, y0, z1), V(x1, y1, z1), V(x1, y1, z0), V(1, 0, 0), dim(r, 200), dim(g, 200), dim(b, 200));
  quad(V(x0, y0, z0), V(x1, y0, z0), V(x1, y1, z0), V(x0, y1, z0), V(0, 0, -1), dim(r, 230), dim(g, 230), dim(b, 230));
  quad(V(x0, y0, z1), V(x1, y0, z1), V(x1, y1, z1), V(x0, y1, z1), V(0, 0, 1), dim(r, 230), dim(g, 230), dim(b, 230));
}

static bool build_scene(void) {
  nquads = ncv = ntri = 0;
  for (int j = 0; j < 4; j++)                                      // floor 12 x 12, 3 m tiles
    for (int i = 0; i < 4; i++) {
      float x0 = -6.f + i * 3.f, z0 = -6.f + j * 3.f;
      u8 c = (u8)((i + j) & 1 ? 120 : 160);
      quad(V(x0, 0, z0), V(x0, 0, z0 + 3), V(x0 + 3, 0, z0 + 3), V(x0 + 3, 0, z0), V(0, 1, 0), c, c, (u8)(c + 10));
    }
  const float wh = 1.4f;                                           // inner faces of the four walls
  quad(V(-6, 0, -6), V(6, 0, -6), V(6, wh, -6), V(-6, wh, -6), V(0, 0, 1), 150, 140, 130);
  quad(V(-6, 0, 6), V(6, 0, 6), V(6, wh, 6), V(-6, wh, 6), V(0, 0, -1), 150, 140, 130);
  quad(V(-6, 0, -6), V(-6, 0, 6), V(-6, wh, 6), V(-6, wh, -6), V(1, 0, 0), 140, 130, 120);
  quad(V(6, 0, -6), V(6, 0, 6), V(6, wh, 6), V(6, wh, -6), V(-1, 0, 0), 140, 130, 120);
  // ramp rising towards -x: low end x = -1 (floor), high end x = -5 (1.5 m), z -4..-1
  quad(V(-1, 0, -4), V(-1, 0, -1), V(-5, 1.5f, -1), V(-5, 1.5f, -4), V(0, 1, 0), 120, 170, 130);
  face(V(-1, 0, -4), V(-5, 0, -4), V(-5, 1.5f, -4), V(-5, 1.5f, -4), true, V(0, 0, -1), 100, 140, 105);
  face(V(-1, 0, -1), V(-5, 0, -1), V(-5, 1.5f, -1), V(-5, 1.5f, -1), true, V(0, 0, 1), 100, 140, 105);
  quad(V(-5, 0, -4), V(-5, 0, -1), V(-5, 1.5f, -1), V(-5, 1.5f, -4), V(-1, 0, 0), 90, 130, 100);
  box(V(4.5f, 0, 2), V(6, 0.2f, 5.5f), 190, 180, 140);             // three steps
  box(V(5.0f, 0, 2), V(6, 0.4f, 5.5f), 200, 190, 150);
  box(V(5.5f, 0, 2), V(6, 0.6f, 5.5f), 210, 200, 160);
  // thin ridge along z (base 0.2 m, 0.5 m high, no end caps): a 1 m crate dropped on it has no corner inside a slope prism and no
  // ridge vertex inside it, only the ridge line cuts its bottom face (box edge / triangle edge test, W.mesh_edges)
  quad(V(-2.6f, 0, 2.5f), V(-2.6f, 0, 5.5f), V(-2.5f, 0.5f, 5.5f), V(-2.5f, 0.5f, 2.5f), V(-1, 1, 0), 170, 150, 120);
  quad(V(-2.4f, 0, 2.5f), V(-2.4f, 0, 5.5f), V(-2.5f, 0.5f, 5.5f), V(-2.5f, 0.5f, 2.5f), V(1, 1, 0), 160, 140, 110);
  u32 need = k64_colmesh_mem_size(cverts, cidx, (u16)ntri, 3.f);
  if (need > sizeof colmem) {
    k64_printf("[91] colmesh needs %u bytes\n", need);
    return false;
  }
  return k64_colmesh_build(&mesh, cverts, cidx, (u16)ntri, 3.f, colmem, sizeof colmem);
}

// ---- worlds --------------------------------------------------------------------------------------------
static void world_reset(void) {
  k64_b3_init(&W, bodies, MAXB, sweep, contacts, MAXC);
  W.mesh = &mesh;
  W.mesh_edges = g_edges;
  k64_vl_init(&VW, parts, 64, links, 128, atts, 4);
  VW.rb = &W;
  VW.mesh = &mesh;
}

static int add_crate(k64_vec3_t p, float h) {
  int i = k64_b3_add_box(&W, p, V(h, h, h), k64_quat_identity(), 150.f);
  k64_b3_set_material(&W, i, 0.5f, 0.1f);
  return i;
}

static int add_ball(k64_vec3_t p, float r) {
  int i = k64_b3_add_sphere(&W, p, r, 120.f);
  k64_b3_set_material(&W, i, 0.5f, 0.4f);
  return i;
}

// Rope of 8 links from a beam at (x, 3.2, z) with a crate on its end; the end is displaced by dx.
static int make_rope(float x, float z, float dx, int *first) {
  k64_vec3_t top = V(x, 3.2f, z), bot = V(x + dx, 1.5f, z);
  int f = k64_vl_chain(&VW, top, bot, 8, 10.f, 0.f, K64_VL_ROPE);
  if (f < 0) return -1;
  VW.iterations = 24;                  // a crate 40x heavier than a particle needs more sweeps
  k64_vl_unpin(&VW, f + 8, 1.f);
  int bi = k64_b3_add_box(&W, V(bot.x, bot.y - 0.15f, bot.z), V(0.15f, 0.15f, 0.15f), k64_quat_identity(), 60.f);
  k64_b3_set_material(&W, bi, 0.5f, 0.1f);
  k64_vl_attach(&VW, f + 8, bi, V(0.f, 0.15f, 0.f));
  *first = f;
  return bi;
}

static void sim_step(void) {
  k64_b3_step(&W, DT);
  k64_vl_step(&VW, DT);
}

// ---- self-test -----------------------------------------------------------------------------------------
static bool ok = true;
#define MM(v) ((int)((v) * 1000.f))
#define CHECK(cond, what, val) do { if (!(cond)) { k64_printf("[91] self-test FAIL %s (%d)\n", what, (int)(val)); ok = false; } } while (0)

static bool test_rest(void) {
  world_reset();
  int bi = add_crate(V(1.5f, 0.30f, -1.5f), 0.25f);
  k64_b3body_t *b = &bodies[bi];
  k64_vec3_t p1 = b->p;
  for (int i = 0; i < 300; i++) {
    sim_step();
    if (i == 119) p1 = b->p;
  }
  float drift = k64_vec3_len(k64_vec3_sub(b->p, p1));
  k64_printf("[91] test rest y=%d mm drift=%d mm asleep=%d\n", MM(b->p.y), MM(drift), b->asleep);
  CHECK(drift < 0.01f, "rest drift mm", MM(drift));
  CHECK(b->asleep, "rest asleep", 0);
  CHECK(k64_fabsf(b->p.y - 0.25f) < 0.02f, "rest height mm", MM(b->p.y));
  return true;
}

static bool test_stack(void) {
  world_reset();
  int a = add_crate(V(1.5f, 0.26f, -1.5f), 0.25f);
  int b = add_crate(V(1.5f, 0.77f, -1.5f), 0.25f);
  int c = add_crate(V(1.5f, 1.28f, -1.5f), 0.25f);
  for (int i = 0; i < 300; i++) sim_step();
  k64_vec3_t pa = bodies[a].p, pb = bodies[b].p, pc = bodies[c].p;
  float off = k64_fabsf(pc.x - 1.5f) + k64_fabsf(pc.z + 1.5f) + k64_fabsf(pb.x - 1.5f) + k64_fabsf(pb.z + 1.5f);
  k64_printf("[91] test stack y=%d %d %d mm off=%d mm\n", MM(pa.y), MM(pb.y), MM(pc.y), MM(off));
  CHECK(k64_fabsf(pc.y - 1.25f) < 0.05f && k64_fabsf(pb.y - 0.75f) < 0.05f, "stack height mm", MM(pc.y));
  CHECK(off < 0.15f, "stack offset mm", MM(off));
  return true;
}

static bool test_ramp(void) {
  world_reset();
  int s = add_ball(V(-4.5f, 1.60f, -2.5f), 0.25f);
  k64_b3_set_material(&W, s, 0.5f, 0.f);
  for (int i = 0; i < 60; i++) sim_step();
  float sp = k64_vec3_len(bodies[s].v);
  k64_printf("[91] test ramp x=%d mm speed=%d mm/s\n", MM(bodies[s].p.x), MM(sp));
  CHECK(sp > 1.2f, "ramp speed mm/s", MM(sp));
  CHECK(bodies[s].p.x > -3.7f, "ramp travel mm", MM(bodies[s].p.x));
  return true;
}

static bool test_bounce(void) {
  world_reset();
  int s = add_ball(V(1.5f, 2.25f, -0.5f), 0.25f);
  k64_b3_set_material(&W, s, 0.5f, 1.f);
  W.sleep_time = 1000.f;
  int phase = 0;
  float maxy = 0.f;
  for (int i = 0; i < 300 && phase < 2; i++) {
    sim_step();
    float vy = bodies[s].v.y, y = bodies[s].p.y;
    if (phase == 0 && vy > 0.5f) phase = 1;
    if (phase == 1) {
      if (y > maxy) maxy = y;
      if (vy < 0.f) phase = 2;
    }
  }
  float h = maxy - 0.25f;
  k64_printf("[91] test bounce apex=%d mm (drop 2000)\n", MM(h));
  CHECK(phase == 2 && h > 1.7f && h < 2.3f, "bounce apex mm", MM(h));
  return true;
}

static bool test_slide(void) {
  world_reset();
  int bi = add_crate(V(0.2f, 0.2505f, -0.5f), 0.25f);
  bodies[bi].v = V(4.f, 0.f, 0.f);
  for (int i = 0; i < 150; i++) sim_step();
  float sp = k64_vec3_len(bodies[bi].v);
  k64_printf("[91] test slide x=%d mm speed=%d mm/s\n", MM(bodies[bi].p.x), MM(sp));
  CHECK(sp < 0.05f && bodies[bi].p.x > 0.8f && bodies[bi].p.x < 2.6f, "slide stop mm", MM(bodies[bi].p.x));
  return true;
}

static bool test_rope(void) {
  world_reset();
  int first;
  int bi = make_rope(1.5f, -1.5f, 0.f, &first);
  CHECK(bi >= 0, "rope build", 0);
  float rest = k64_vl_chain_length(&VW, first, 8);
  for (int i = 0; i < 240; i++) sim_step();
  float len = k64_vl_chain_length(&VW, first, 8);
  float stretch = (len - rest) / rest;
  k64_printf("[91] test rope rest=%d mm len=%d mm stretch=%d permille box y=%d mm\n", MM(rest), MM(len), (int)(stretch * 1000.f),
             MM(bodies[bi].p.y));
  CHECK(k64_fabsf(stretch) < 0.02f, "rope stretch permille", stretch * 1000.f);
  return true;
}

static u32 step_us_avg, step_us_max;

// A 1 m crate dropped across the ridge: with the edge pass it stays on top of it (centre y about 1.0 m or tilted resting on the floor
// corner, always > 0.6); without it the ridge is not seen and the crate sinks to the floor (y = 0.5).
static bool test_ridge(void) {
  float yv[2];
  for (int on = 0; on < 2; on++) {
    g_edges = (u8)on;
    world_reset();
    int bi = add_crate(V(-2.5f, 1.2f, 4.f), 0.5f);
    for (int i = 0; i < 240; i++) sim_step();
    yv[on] = bodies[bi].p.y;
  }
  g_edges = 0;
  k64_printf("[91] test ridge y off=%d mm on=%d mm\n", MM(yv[0]), MM(yv[1]));
  CHECK(yv[1] > 0.62f, "ridge crate sank (edge pass)", MM(yv[1]));
  CHECK(yv[0] < 0.55f, "ridge ignored without the pass (limit changed?)", MM(yv[0]));
  return true;
}

// A capsule lying across the ridge (radius 0.1, 1.2 m long: four samples 0.4 m apart, wider than the radius, so the ridge line used to
// slip between two spheres): it must stay on top of it (centre above 0.45 m; the floor would be 0.1 m).
static bool test_capridge(void) {
  world_reset();
  int bi = k64_b3_add_capsule(&W, V(-2.5f, 1.2f, 4.f), 0.1f, 0.5f, k64_quat_from_axis_angle(V(0, 0, 1), 1.5707963f), 150.f);
  k64_b3_set_material(&W, bi, 0.5f, 0.1f);
  for (int i = 0; i < 240; i++) sim_step();
  float y = bodies[bi].p.y;
  k64_printf("[91] test capridge y=%d mm\n", MM(y));
  CHECK(y > 0.45f, "capsule sank through the ridge", MM(y));
  return true;
}

// Cost of the level-mesh query: 4000 boxes of 0.5 m spread over the room (us for the whole loop, and triangles returned).
static void bench_query(void) {
  u16 tris[48];
  u32 tot = 0, found = 0, rng2 = 777u;
  for (int rep = 0; rep < 2; rep++) {
    tot = 0;
    found = 0;
    rng2 = 777u;
    u32 t = k64_count();
    for (int i = 0; i < 4000; i++) {
      rng2 = rng2 * 1664525u + 1013904223u;
      float x = -5.5f + (float)(rng2 >> 20) * (11.f / 4096.f);
      rng2 = rng2 * 1664525u + 1013904223u;
      float z = -5.5f + (float)(rng2 >> 20) * (11.f / 4096.f);
      k64_aabb_t b = { V(x - 0.25f, 0.f, z - 0.25f), V(x + 0.25f, 0.5f, z + 0.25f) };
      found += k64_colmesh_query(&mesh, &b, tris, 48);
    }
    tot = K64_US(k64_count() - t);
  }
  k64_printf("[91] bench colmesh_query 4000 queries %u us (%u ns each), %u tris\n", tot, tot / 4u, found);
}

static bool test_drop(void) {
  world_reset();
  int first;
  make_rope(3.2f, 3.2f, 0.8f, &first);
  int n = 1;
  for (int i = 0; i < 19; i++) {
    k64_vec3_t p = V(-3.f + (float)(i % 5) * 1.5f, 0.8f + 0.35f * (float)i, -3.f + (float)(i / 5) * 1.6f);
    if (i % 5 == 2) add_ball(p, 0.22f);
    else add_crate(p, 0.2f);
    n++;
  }
  u32 total = 0;
  step_us_max = 0;
  for (int i = 0; i < 300; i++) {
    u32 t = k64_count();
    sim_step();
    u32 us = K64_US(k64_count() - t);
    total += us;
    if (us > step_us_max) step_us_max = us;
  }
  step_us_avg = total / 300;
  float miny = 1e9f;
  bool inside = true;
  for (int i = 0; i < W.nbodies; i++) {
    const k64_b3body_t *b = &bodies[i];
    if (b->p.y < miny) miny = b->p.y;
    if (k64_fabsf(b->p.x) > 6.f || k64_fabsf(b->p.z) > 6.f) inside = false;
  }
  k64_printf("[91] test drop min y=%d mm inside=%d contacts=%d\n", MM(miny), inside, W.ncontacts);
  CHECK(miny > -0.01f, "drop fell through mm", MM(miny));
  CHECK(inside, "drop left the room", 0);
  k64_printf("[91] step us=%u bodies=%d (max %u)\n", step_us_avg, n, step_us_max);
  return true;
}

static bool self_test(void) {
  test_rest();
  test_stack();
  test_ramp();
  test_bounce();
  test_slide();
  test_rope();
  test_drop();
  u32 a0 = step_us_avg;
  g_edges = 1;
  test_drop();
  g_edges = 0;
  k64_printf("[91] drop step us: edges off %u / on %u\n", a0, step_us_avg);
  test_ridge();
  test_capridge();
  bench_query();
  return ok;
}

// ---- scene ----------------------------------------------------------------------------------------------
#define NDYN 14
static int dyn[NDYN];
static bool is_ball[NDYN];
static int rope_first, rope_box, cloth_first;
static u32 rng = 12345u;
static float frand(void) {
  rng = rng * 1664525u + 1013904223u;
  return (float)(rng >> 8) * (1.f / 16777216.f);
}

static void spawn(int k) {
  k64_b3body_t *b = &bodies[dyn[k]];
  k64_vec3_t p = V(-2.5f + frand() * 6.f, 3.f + frand() * 1.5f, -3.f + frand() * 6.f);
  float yaw = frand() * 6.28f;
  k64_b3_set_pose(&W, dyn[k], p, k64_quat_from_axis_angle(V(0, 1, 0), yaw));
  b->v = V((frand() - 0.5f) * 2.f, 0.f, (frand() - 0.5f) * 2.f);
  b->w = V(frand() - 0.5f, frand() - 0.5f, frand() - 0.5f);
}

static void scene_init(void) {
  world_reset();
  for (int k = 0; k < NDYN; k++) {
    is_ball[k] = (k % 3) == 2;
    k64_vec3_t p = V(-1.f + (float)(k % 4) * 1.2f, 0.6f + 0.55f * (float)(k / 4), -2.f + (float)(k % 5) * 0.9f);
    dyn[k] = is_ball[k] ? add_ball(p, 0.22f + 0.04f * (float)(k % 2)) : add_crate(p, 0.2f + 0.04f * (float)(k % 3));
  }
  rope_box = make_rope(2.5f, 0.f, 1.1f, &rope_first);
  cloth_first = k64_vl_grid(&VW, V(-4.5f, 3.f, 1.5f), V(0.3f, 0.f, 0.f), V(0.f, -0.25f, 0.f), 6, 3, 8.f);
  if (cloth_first >= 0) {
    k64_vl_pin(&VW, cloth_first, VW.parts[cloth_first].p);
    k64_vl_pin(&VW, cloth_first + 5, VW.parts[cloth_first + 5].p);
  }
}

// ---- drawing --------------------------------------------------------------------------------------------
static k64_vec3_t sph[5][9];                // unit sphere: 5 rings x (8 segments + wrap)
static const k64_vec3_t cam_eye = { 0.f, 5.8f, 11.f }, cam_at = { 0.f, 0.9f, 0.f };

static void push_quad(const k64_vec3_t *p, const k64_vec3_t *n, u8 r, u8 g, u8 b) {
  if (ndq >= MAXDQ) return;
  k64_vtx_t *v = &dbuf[ndq++ * 4];
  for (int i = 0; i < 4; i++) put_vtx(&v[i], p[i], k64_kgfx_pack_normal(n[i].x, n[i].y, n[i].z), r, g, b);
}

static void push_flat(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, k64_vec3_t n, u8 r, u8 g, u8 bl) {
  k64_vec3_t p[4] = { a, b, c, d }, nn[4] = { n, n, n, n };
  push_quad(p, nn, r, g, bl);
}

static void draw_body(const k64_b3body_t *b, int k, bool ball) {
  u8 sh = b->asleep ? 150 : 255;
  if (ball) {
    k64_vec3_t w[5][9];
    for (int j = 0; j < 5; j++)
      for (int s = 0; s < 9; s++) {
        k64_vec3_t u = sph[j][s];
        w[j][s] = k64_vec3_add(b->p, k64_vec3_scale(k64_vec3_add(k64_vec3_add(k64_vec3_scale(b->ax[0], u.x), k64_vec3_scale(b->ax[1], u.y)),
                                                                 k64_vec3_scale(b->ax[2], u.z)), b->radius));
      }
    for (int j = 0; j < 4; j++)
      for (int s = 0; s < 8; s++) {
        k64_vec3_t p[4] = { w[j][s], w[j][s + 1], w[j + 1][s + 1], w[j + 1][s] }, n[4];
        k64_vec3_t uu[4] = { sph[j][s], sph[j][s + 1], sph[j + 1][s + 1], sph[j + 1][s] };
        for (int i = 0; i < 4; i++)
          n[i] = k64_vec3_add(k64_vec3_add(k64_vec3_scale(b->ax[0], uu[i].x), k64_vec3_scale(b->ax[1], uu[i].y)),
                              k64_vec3_scale(b->ax[2], uu[i].z));
        bool alt = (s + j) & 1;
        push_quad(p, n, (u8)((alt ? 230 : 70) * sh / 255), (u8)((alt ? 80 : 120) * sh / 255), (u8)((alt ? 70 : 220) * sh / 255));
      }
    return;
  }
  u8 cr = (u8)((200 + 12 * (k % 3)) * sh / 255), cg = (u8)((150 + 10 * (k % 4)) * sh / 255), cb = (u8)(90 * sh / 255);
  const float *h = &b->half.x;
  for (int i = 0; i < 3; i++)
    for (int sg = -1; sg <= 1; sg += 2) {
      k64_vec3_t nrm = k64_vec3_scale(b->ax[i], (float)sg);
      k64_vec3_t c = k64_vec3_add(b->p, k64_vec3_scale(nrm, h[i]));
      k64_vec3_t u = k64_vec3_scale(b->ax[(i + 1) % 3], h[(i + 1) % 3]), v = k64_vec3_scale(b->ax[(i + 2) % 3], h[(i + 2) % 3]);
      push_flat(k64_vec3_add(k64_vec3_add(c, u), v), k64_vec3_add(k64_vec3_sub(c, u), v),
                k64_vec3_sub(k64_vec3_sub(c, u), v), k64_vec3_sub(k64_vec3_add(c, u), v), nrm,
                (u8)(cr - (i == 1 ? 0 : 30)), (u8)(cg - (i == 1 ? 0 : 25)), (u8)(cb - (i == 1 ? 0 : 20)));
    }
}

static void build_dynamic(void) {
  ndq = 0;
  for (int k = 0; k < NDYN; k++) draw_body(&bodies[dyn[k]], k, is_ball[k]);
  draw_body(&bodies[rope_box], 1, false);
  k64_vec3_t toc = k64_vec3_normalize(k64_vec3_sub(cam_eye, V(0.f, 2.f, 0.f)));
  for (int i = 0; i < 8; i++) {                         // rope: ribbons facing the camera
    k64_vec3_t a = VW.parts[rope_first + i].p, b = VW.parts[rope_first + i + 1].p;
    k64_vec3_t sd = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), toc));
    sd = k64_vec3_scale(sd, 0.025f);
    push_flat(k64_vec3_add(a, sd), k64_vec3_sub(a, sd), k64_vec3_sub(b, sd), k64_vec3_add(b, sd), toc, 220, 200, 120);
  }
  if (cloth_first >= 0)
    for (int v = 0; v < 2; v++)
      for (int u = 0; u < 5; u++) {
        int i = cloth_first + v * 6 + u;
        k64_vec3_t a = VW.parts[i].p, b = VW.parts[i + 1].p, c = VW.parts[i + 7].p, d = VW.parts[i + 6].p;
        k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(c, a), k64_vec3_sub(d, b)));
        if (k64_vec3_dot(n, toc) < 0.f) n = k64_vec3_scale(n, -1.f);
        bool alt = (u + v) & 1;
        push_flat(a, b, c, d, n, alt ? 210 : 90, alt ? 60 : 90, alt ? 70 : 200);
      }
  k64_dcache_writeback(dbuf, ndq * 4 * sizeof(k64_vtx_t));
}

static void draw_quads(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 n) {
  for (u32 q = 0; q < n; q += BATCH) {
    u32 k = n - q < BATCH ? n - q : BATCH;
    k64_kgfx_vtx(l, v + q * 4, k * 4, 0);
    for (u32 i = 0; i < k; i++) {
      u32 b = i * 4;
      k64_kgfx_tri2(l, b, b + 1, b + 2, b, b + 2, b + 3);
    }
  }
}

static void draw(const k64_mat4_t *viewproj) {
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
  draw_quads(&l, vbuf, nquads);
  draw_quads(&l, dbuf, ndq);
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
  bool built = build_scene();
  k64_printf("[91] scene %u quads %u tris built %d, body %u B contact %u B\n", nquads, ntri, built, (u32)sizeof(k64_b3body_t),
             (u32)sizeof(k64_b3contact_t));
  if (built) k64_printf("[91] self-test %s\n", self_test() ? "PASS" : "FAIL");
  else k64_printf("[91] self-test FAIL no mesh\n");

  for (int j = 0; j < 5; j++)
    for (int s = 0; s < 9; s++) {
      float th = K64_PI * (float)j / 4.f, ph = 2.f * K64_PI * (float)s / 8.f;
      sph[j][s] = V(k64_sinf(th) * k64_cosf(ph), k64_cosf(th), k64_sinf(th) * k64_sinf(ph));
    }
  build_scene();
  scene_init();
  k64_kgfx_light_t lt[2] = {
    { { 0.4f, 1.f, 0.5f }, 220, 215, 200 },
    { { -0.6f, 0.3f, 0.7f }, 70, 80, 110 },
  };
  k64_kgfx_lights_set(&lights, lt, 2, 70, 70, 80, 0);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(vbuf, sizeof vbuf);
  k64_dcache_writeback(&lights, sizeof lights);

  k64_mat4_t proj, vmx, viewproj;
  k64_mat4_perspective(&proj, 50.f * (K64_PI / 180.f), 320.f / 240.f, 0.5f, 60.f);
  k64_mat4_lookat(&vmx, cam_eye, cam_at, V(0.f, 1.f, 0.f));
  k64_mat4_mul(&viewproj, &proj, &vmx);

  u32 step_us = 0, cpu_us = 0, rsp_us = 0, spawn_k = 0;
  const k64_surface_t *prev_fb = 0;
  for (u32 frame = 0;; frame++) {
    u32 t0 = k64_count();
    if (frame % 45 == 44) spawn(spawn_k++ % NDYN);
    for (int k = 0; k < NDYN; k++)                       // anything that left the room comes back
      if (bodies[dyn[k]].p.y < -2.f || k64_fabsf(bodies[dyn[k]].p.x) > 7.f || k64_fabsf(bodies[dyn[k]].p.z) > 7.f) spawn(k);
    u32 s0 = k64_count();
    sim_step();
    step_us = K64_US(k64_count() - s0);

    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);
      if (st) k64_printf("[91] kgfx status %x\n", st);
      int awake = 0, tot = 0;
      for (int i = 0; i < W.nbodies; i++)
        if (bodies[i].active && bodies[i].inv_m > 0.f) {
          tot++;
          if (!bodies[i].asleep) awake++;
        }
      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  91 props");
      k64_text_printf(8, 20, 0xFFE040FF, "bodies awake %d/%d  contacts %u", awake, tot, W.ncontacts);
      k64_text_printf(8, 220, 0xFFE040FF, "step %4u us  cpu %5u us  rsp %5u us", step_us, cpu_us, rsp_us);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 63) k64_printf("[91] frame %u awake %d/%d step %u us contacts %u\n", frame, awake, tot, step_us, W.ncontacts);
    }
    u32 t2 = k64_count();
    build_dynamic();

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(90, 120, 170, 255) * 0x10001u, true);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
    k64_rdp_set_combine(K64_CC_SHADE);
    draw(&viewproj);
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);
    prev_fb = fb;
  }
}
