// Demo 58 — vehicle kits (k64/vehicle.h) on a static mesh (k64/col/mesh.h): rolling ground, a
// walled arena around a central block and a jump ramp. Two cars lap it by themselves: a red
// arcade car (Ridge Racer style, k64/veh/arcade.h) and a blue simulation car (Gran Turismo
// style, k64/veh/sim.h: tyres, engine, gearbox). The chase camera (k64/cam/chase.h) follows one.
//
// Stick: steer the followed car (A gas, B brake, R handbrake; hands off = autopilot). L: switch car.
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/collision.h>
#include <k64/vehicle.h>

#define UNIT  256                          // model units per world unit
#define MAXQ  320                          // static quads (render) = 2 triangles each (collision)
#define CARQ  60                           // dynamic quads: 2 cars x 30
#define BATCH 7

static k64_vtx_t vbuf[MAXQ * 4] K64_ALIGN(16);
static k64_vtx_t cbuf[CARQ * 4] K64_ALIGN(16);
static k64_vec3_t cverts[MAXQ * 4];
static u16 cidx[MAXQ * 6];
static u32 nquads, ncv, ntri, ncar;
static k64_colmesh_t mesh;
static u8 colmem[60000] K64_ALIGN(16);
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_kgfx_lights_t lights;
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[4096] K64_ALIGN(16);

#define V(x, y, z) ((k64_vec3_t){ x, y, z })

// ---- scene building: every face goes to the render list and to the collision mesh ---------------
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
  k64_vec3_t p[4] = { a, b, c, d };
  k64_vtx_t *v = &vbuf[nquads++ * 4];
  for (int i = 0; i < 4; i++) put_vtx(&v[i], p[i], pn, r, g, bl);
  u32 base = ncv;
  for (int i = 0; i < 4; i++) cverts[ncv++] = p[i];
  u16 *ix = &cidx[ntri * 3];
  ix[0] = (u16)base; ix[1] = (u16)(base + 1); ix[2] = (u16)(base + 2);
  ix[3] = (u16)base; ix[4] = (u16)(base + 2); ix[5] = (u16)(base + 3);
  ntri += 2;
}

static u8 dim(u8 c, u32 s) { return (u8)(c * s / 255); }

static void box(k64_vec3_t lo, k64_vec3_t hi, u8 r, u8 g, u8 b) {
  float x0 = lo.x, y0 = lo.y, z0 = lo.z, x1 = hi.x, y1 = hi.y, z1 = hi.z;
  quad(V(x0, y1, z0), V(x0, y1, z1), V(x1, y1, z1), V(x1, y1, z0), V(0, 1, 0), r, g, b);
  quad(V(x0, y0, z0), V(x0, y0, z1), V(x0, y1, z1), V(x0, y1, z0), V(-1, 0, 0), dim(r, 200), dim(g, 200), dim(b, 200));
  quad(V(x1, y0, z0), V(x1, y0, z1), V(x1, y1, z1), V(x1, y1, z0), V(1, 0, 0), dim(r, 200), dim(g, 200), dim(b, 200));
  quad(V(x0, y0, z0), V(x1, y0, z0), V(x1, y1, z0), V(x0, y1, z0), V(0, 0, -1), dim(r, 230), dim(g, 230), dim(b, 230));
  quad(V(x0, y0, z1), V(x1, y0, z1), V(x1, y1, z1), V(x0, y1, z1), V(0, 0, 1), dim(r, 230), dim(g, 230), dim(b, 230));
}

static float ground_h(float x, float z) { return 0.5f * k64_sinf(x * 0.21f) * k64_sinf(z * 0.17f); }

static void terrain(float half, float tile) {
  int n = (int)(2.f * half / tile);
  for (int j = 0; j < n; j++)
    for (int i = 0; i < n; i++) {
      float x0 = -half + i * tile, z0 = -half + j * tile, x1 = x0 + tile, z1 = z0 + tile;
      float d = k64_sqrtf((x0 + tile * 0.5f) * (x0 + tile * 0.5f) + (z0 + tile * 0.5f) * (z0 + tile * 0.5f));
      bool road = d > 12.f && d < 28.f;
      u8 c = (u8)((i + j) & 1 ? 0 : 14);
      u8 r = road ? 110 + c : 80 + c, g = road ? 110 + c : 140 + c, b = road ? 118 + c : 70 + c;
      quad(V(x0, ground_h(x0, z0), z0), V(x0, ground_h(x0, z1), z1), V(x1, ground_h(x1, z1), z1), V(x1, ground_h(x1, z0), z0),
           V(0, 1, 0), r, g, b);
    }
}

// Jump ramp along -z (the cars' direction at x ~ 22), riding on the ground.
static void jump_ramp(float x0, float x1, float za, float zb, float h) {
  k64_vec3_t a = V(x0, ground_h(x0, za), za), b = V(x1, ground_h(x1, za), za);
  k64_vec3_t c = V(x1, ground_h(x1, zb) + h, zb), d = V(x0, ground_h(x0, zb) + h, zb);
  quad(a, b, c, d, V(0, 1, 0), 230, 200, 60);
  k64_vec3_t c0 = V(x1, ground_h(x1, zb) - 0.2f, zb), d0 = V(x0, ground_h(x0, zb) - 0.2f, zb);
  quad(d0, c0, c, d, V(0, 0, -1), 160, 130, 40);                 // drop face
  quad(a, d0, d, d, V(-1, 0, 0), 180, 150, 50);                  // sides (one degenerate corner)
  quad(b, c0, c, c, V(1, 0, 0), 180, 150, 50);
}

static void reset_scene(void) { nquads = ncv = ntri = 0; }

static bool build_mesh(void) {
  u32 need = k64_colmesh_mem_size(cverts, cidx, (u16)ntri, 4.f);
  if (need > sizeof colmem) {
    k64_printf("[58] colmesh needs %u bytes\n", need);
    return false;
  }
  return k64_colmesh_build(&mesh, cverts, cidx, (u16)ntri, 4.f, colmem, sizeof colmem);
}

static void build_scene(void) {
  reset_scene();
  terrain(32.f, 4.f);
  box(V(-32, -1, -33), V(32, 1.2f, -32), 170, 160, 150);          // arena walls
  box(V(-32, -1, 32), V(32, 1.2f, 33), 170, 160, 150);
  box(V(-33, -1, -32), V(-32, 1.2f, 32), 170, 160, 150);
  box(V(32, -1, -32), V(33, 1.2f, 32), 170, 160, 150);
  box(V(-9, -1, -9), V(9, 2.5f, 9), 120, 150, 190);               // central block
  jump_ramp(23.f, 27.f, 3.f, -1.5f, 0.8f);
}

// ---- self-test -----------------------------------------------------------------------------------
#define NEAR(a, b, e) (k64_fabsf((a) - (b)) < (e))
#define CHECK(c, what) do { if (!(c)) { k64_printf("[58] FAIL %s\n", what); ok = false; } } while (0)

static void sim_run(k64_veh_sim_t *s, float thr, float brk, float steer, int frames, k64_veh_result_t *r) {
  k64_veh_input_t in = { thr, brk, steer, false, 0 };
  for (int i = 0; i < frames; i++) k64_veh_sim_update(s, &in, 1.f / 30, r);
}

static void arc_run(k64_veh_arcade_t *a, float thr, float brk, float steer, int frames, k64_veh_result_t *r) {
  k64_veh_input_t in = { thr, brk, steer, false, 0 };
  for (int i = 0; i < frames; i++) k64_veh_arcade_update(a, &in, 1.f / 30, r);
}

static bool self_test(void) {
  bool ok = true;
  reset_scene();
  quad(V(-100, 0, -100), V(-100, 0, 100), V(100, 0, 100), V(100, 0, -100), V(0, 1, 0), 0, 0, 0);
  box(V(-50, 0, 10), V(50, 2, 11), 0, 0, 0);                       // wall across +z
  if (!build_mesh()) return false;
  k64_veh_result_t r;
  // simulation car: settle, accelerate, brake, turn, wall
  k64_veh_sim_t s;
  k64_veh_sim_init(&s, V(0, 1.2f, 0), 0.f);
  s.ray = k64_colmesh_hit_ray;
  s.push = k64_colmesh_sphere_push;
  s.user = &mesh;
  sim_run(&s, 0, 0, 0, 90, &r);
  k64_printf("[58] sim rest y %d v %d up %d\n", (int)(s.pos.y * 1000), (int)(k64_vec3_len(s.vel) * 1000), (int)(s.up.y * 1000));
  CHECK(r.wheels == 4 && k64_vec3_len(s.vel) < 0.05f && s.pos.y > 0.4f && s.pos.y < 0.65f && s.up.y > 0.998f, "sim settle");
  sim_run(&s, 1, 0, 0, 120, &r);
  k64_printf("[58] sim 4s: %d km/h gear %d rpm %d x %d\n", (int)k64_veh_sim_speed_kmh(&s), s.gear_i, (int)s.rpm,
             (int)(s.pos.x * 100));
  CHECK(r.speed > 15.f && s.gear_i >= 2 && k64_fabsf(s.pos.x) < 0.5f && s.fwd.z < -0.99f, "sim accelerate");
  float z0 = s.pos.z, stop = 1e9f;
  int stop_f = -1;
  for (int i = 0; i < 150 && stop_f < 0; i++) {                    // brake to a stop
    sim_run(&s, 0, 1, 0, 1, &r);
    if (k64_fabsf(r.speed) < 0.3f) { stop_f = i; stop = z0 - s.pos.z; }
  }
  k64_printf("[58] sim brake: stop frame %d dist %d\n", stop_f, (int)stop);
  CHECK(stop_f > 0 && stop < 40.f && s.fwd.z < -0.98f, "sim brake");
  sim_run(&s, 0, 1, 0, 60, &r);                                    // keep holding: reverse
  CHECK(s.gear_i == 0 && r.speed < -0.5f, "sim reverse");
  k64_veh_sim_init(&s, V(0, 0.6f, 0), 0.f);
  s.ray = k64_colmesh_hit_ray;
  s.push = k64_colmesh_sphere_push;
  s.user = &mesh;
  sim_run(&s, 0.5f, 0, 0, 60, &r);
  sim_run(&s, 0.3f, 0, 0.5f, 60, &r);
  k64_printf("[58] sim turn fwd %d %d\n", (int)(s.fwd.x * 1000), (int)(s.fwd.z * 1000));
  CHECK(s.fwd.x > 0.3f && r.wheels == 4 && s.up.y > 0.95f, "sim turn right");
  k64_veh_sim_init(&s, V(0, 0.6f, 0), K64_PI);                     // facing +z, the wall at 10
  s.ray = k64_colmesh_hit_ray;
  s.push = k64_colmesh_sphere_push;
  s.user = &mesh;
  bool wall = false;
  for (int i = 0; i < 150; i++) { sim_run(&s, 1, 0, 0, 1, &r); wall |= r.wall; }
  k64_printf("[58] sim wall z %d wall %d\n", (int)(s.pos.z * 100), wall);
  CHECK(wall && s.pos.z < 10.f - 0.5f && s.pos.z > 5.f, "sim wall");
  // arcade car: settle, accelerate, turn
  k64_veh_arcade_t a;
  k64_veh_arcade_init(&a, V(0, 1.f, 0), 0.f);
  a.ray = k64_colmesh_hit_ray;
  a.push = k64_colmesh_sphere_push;
  a.user = &mesh;
  arc_run(&a, 0, 0, 0, 90, &r);
  CHECK(r.wheels == 4 && k64_vec3_len(a.vel) < 0.05f, "arcade settle");
  arc_run(&a, 1, 0, 0, 90, &r);
  CHECK(r.speed > 15.f && k64_fabsf(a.pos.x) < 0.5f, "arcade accelerate");
  arc_run(&a, 0.5f, 0, -1, 45, &r);
  CHECK(a.fwd.x < -0.3f, "arcade turn left");
  return ok;
}

// ---- cars ------------------------------------------------------------------------------------------
static void car_quad(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, u8 r, u8 g, u8 bl) {
  K64_ASSERT(ncar < CARQ);
  k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(c, a)));
  u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
  k64_vtx_t *v = &cbuf[ncar++ * 4];
  put_vtx(&v[0], a, pn, r, g, bl);
  put_vtx(&v[1], b, pn, r, g, bl);
  put_vtx(&v[2], c, pn, r, g, bl);
  put_vtx(&v[3], d, pn, r, g, bl);
}

// Oriented box: centre c, half sizes (x right, y up, z forward) on the given axes; top + 4 sides.
static void obox(k64_vec3_t c, k64_vec3_t rt, k64_vec3_t up, k64_vec3_t fw, k64_vec3_t hs, u8 r, u8 g, u8 b) {
  k64_vec3_t p[8];
  for (int i = 0; i < 8; i++) {
    k64_vec3_t l = { i & 1 ? hs.x : -hs.x, i & 2 ? hs.y : -hs.y, i & 4 ? hs.z : -hs.z };
    p[i] = k64_veh_to_world(c, rt, up, fw, l);
  }
  // winding: counter-clockwise seen from outside (world is right handed, body x right z forward)
  car_quad(p[2], p[3], p[7], p[6], r, g, b);                                             // top
  car_quad(p[4], p[5], p[7], p[6], 255, 255, 230);                                       // front (lit)
  car_quad(p[0], p[2], p[3], p[1], dim(r, 160), dim(g, 160), dim(b, 160));               // back
  car_quad(p[0], p[4], p[6], p[2], dim(r, 210), dim(g, 210), dim(b, 210));               // left
  car_quad(p[1], p[3], p[7], p[5], dim(r, 210), dim(g, 210), dim(b, 210));               // right
}

static void draw_car(k64_vec3_t base, k64_vec3_t rt, k64_vec3_t up, k64_vec3_t fw, const k64_vec3_t *wheels, float wr,
                     u8 r, u8 g, u8 b) {
  obox(k64_veh_to_world(base, rt, up, fw, V(0, 0.15f, 0)), rt, up, fw, V(0.85f, 0.3f, 2.1f), r, g, b);
  obox(k64_veh_to_world(base, rt, up, fw, V(0, 0.65f, -0.3f)), rt, up, fw, V(0.7f, 0.22f, 1.0f), 60, 70, 90);
  for (int i = 0; i < 4; i++) obox(wheels[i], rt, up, fw, V(0.14f, wr, wr), 30, 30, 34);
}

// ---- drawing -------------------------------------------------------------------------------------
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
  draw_quads(&l, cbuf, ncar);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_kgfx_run(&l);
}

// ---- autopilot: follow a circle counter-clockwise (seen from above), radius rad ---------------------
static void autopilot(k64_vec3_t pos, k64_vec3_t fwd, float speed, float rad, float want, k64_veh_input_t *in) {
  float ang = k64_atan2f(pos.z, pos.x) - 0.35f;                  // target a bit ahead (angle decreasing)
  k64_vec3_t tgt = { rad * k64_cosf(ang), 0.f, rad * k64_sinf(ang) };
  float th = k64_atan2f(tgt.x - pos.x, -(tgt.z - pos.z)), hd = k64_atan2f(fwd.x, -fwd.z);
  float e = k64_wrap_angle(th - hd);
  in->steer = k64_clampf(e * 2.5f, -1.f, 1.f);
  float d = want - speed;
  in->throttle = k64_clampf(d * 0.4f, 0.f, 1.f);
  in->brake = k64_clampf(-d * 0.3f, 0.f, 1.f);
  in->handbrake = false;
  in->shift = 0;
}

static float heading(k64_vec3_t f) { return k64_atan2f(f.x, -f.z); }

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_printf("[58] self-test %s\n", self_test() ? "PASS" : "FAIL");
  build_scene();
  bool built = build_mesh();
  k64_printf("[58] scene %u quads %u tris grid %ux%u mem %u built %d\n", nquads, ntri, mesh.gw, mesh.gd,
             k64_colmesh_mem_size(cverts, cidx, (u16)ntri, 4.f), built);
  k64_kgfx_light_t lt[2] = {
    { { 0.4f, 1.f, 0.3f }, 220, 215, 200 },
    { { -0.6f, 0.3f, -0.7f }, 70, 80, 110 },
  };
  k64_kgfx_lights_set(&lights, lt, 2, 70, 70, 80, 0);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(vbuf, sizeof vbuf);
  k64_dcache_writeback(&lights, sizeof lights);

  // both start on the east side heading -z (counter-clockwise lap seen from above)
  k64_veh_arcade_t arc;
  k64_veh_arcade_init(&arc, V(25.f, 1.f, 12.f), 0.f);
  arc.ray = k64_colmesh_hit_ray;
  arc.push = k64_colmesh_sphere_push;
  arc.user = &mesh;
  k64_veh_sim_t sim;
  k64_veh_sim_init(&sim, V(18.f, 1.f, 10.f), 0.f);
  sim.ray = k64_colmesh_hit_ray;
  sim.push = k64_colmesh_sphere_push;
  sim.user = &mesh;

  k64_cam_chase_t cam;
  k64_cam_chase_init(&cam);
  const float dt = 1.f / 30;
  int follow = 1;                          // 0 arcade, 1 sim
  u32 cpu_us = 0, rsp_us = 0, arc_us = 0, sim_us = 0, jumps = 0;
  bool arc_air = false;
  float sim_top = 0.f;
  k64_veh_result_t ra = { 0 }, rs = { 0 };
  k64_view_t view = { 0 };
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    if (pad->pressed & K64_PAD_L) follow ^= 1;

    k64_veh_input_t ia, is;
    autopilot(arc.pos, arc.fwd, ra.speed, 25.f, 24.f, &ia);
    autopilot(sim.pos, sim.fwd, rs.speed, 18.f, 13.f, &is);
    float sx, sy;
    k64_stick_shape(&K64_STICK_DEFAULT, pad->x, pad->y, &sx, &sy);
    if (sx != 0.f || (pad->held & (K64_PAD_A | K64_PAD_B))) {
      k64_veh_input_t *p = follow ? &is : &ia;
      p->steer = sx;
      p->throttle = pad->held & K64_PAD_A ? 1.f : 0.f;
      p->brake = pad->held & K64_PAD_B ? 1.f : 0.f;
      p->handbrake = (pad->held & K64_PAD_R) != 0;
    }
    u32 m0 = k64_count();
    k64_veh_arcade_update(&arc, &ia, dt, &ra);
    u32 m1 = k64_count();
    k64_veh_sim_update(&sim, &is, dt, &rs);
    u32 m2 = k64_count();
    arc_us = K64_US(m1 - m0);
    sim_us = K64_US(m2 - m1);
    if (!ra.wheels && !arc_air) jumps++;
    arc_air = ra.wheels == 0;
    if (rs.speed > sim_top) sim_top = rs.speed;

    k64_vec3_t tgt = follow ? sim.pos : arc.pos, fw = follow ? sim.fwd : arc.fwd;
    k64_cam_chase_update(&cam, tgt, heading(fw), follow ? rs.speed : ra.speed, dt, &view);

    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, 320.f / 240.f, 0.1f, 120.f);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    // pipelined: the update above ran while the RSP / RDP drew the previous frame; finish it
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);   // RSP / RDP time not hidden
      if (st) k64_printf("[58] kgfx status %x\n", st);

      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  58 vehicle  [%s]", follow ? "sim" : "arcade");
      k64_text_printf(8, 20, 0xFFE040FF, "sim %3d km/h g%d %4d rpm  arc %3d km/h", (int)k64_veh_sim_speed_kmh(&sim),
                      sim.gear_i, (int)sim.rpm, (int)(ra.speed * 3.6f));
      k64_text_printf(8, 220, 0xFFE040FF, "us arc %3u sim %3u cpu %5u rsp %4u", arc_us, sim_us, cpu_us, rsp_us);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 63)
        k64_printf("[58] frame %u arc %d,%d %dkmh w%u jumps %u | sim %d,%d %dkmh g%d top %d w%u imp %d | us arc %u sim %u\n",
                   frame, (int)arc.pos.x, (int)arc.pos.z, (int)(ra.speed * 3.6f), ra.wheels, jumps, (int)sim.pos.x,
                   (int)sim.pos.z, (int)k64_veh_sim_speed_kmh(&sim), sim.gear_i, (int)(sim_top * 3.6f), rs.wheels,
                   (int)(rs.impact * 10), arc_us, sim_us);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    ncar = 0;
    k64_vec3_t wh[4];
    for (int i = 0; i < 4; i++) wh[i] = k64_veh_arcade_wheel_pos(&arc, i);
    draw_car(k64_veh_arcade_point(&arc, V(0, 0.15f, 0)), arc.right, arc.up, arc.fwd, wh, arc.wheel_r, 220, 50, 40);
    for (int i = 0; i < 4; i++) wh[i] = k64_veh_sim_wheel_pos(&sim, i);
    draw_car(sim.pos, sim.right, sim.up, sim.fwd, wh, sim.wheel_r, 50, 90, 220);
    k64_dcache_writeback(cbuf, sizeof cbuf);

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(110, 150, 200, 255) * 0x10001u, true);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
    k64_rdp_set_combine(K64_CC_SHADE);
    draw(&viewproj);
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);   // list N kicked, finished next frame
    prev_fb = fb;
  }
}
