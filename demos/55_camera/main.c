// Demo 55 — camera kit (k64/camera.h): one scene, every camera type in turn with an eased
// blend between them. A runner circles an arena of boxes; the third person camera pulls in
// when a box comes between it and the runner (ray against the box AABBs).
//
// Stick: move the runner (camera relative; autopilot when idle). C buttons: look.
// A: next camera. Z: shake. Cameras also advance by themselves every 6 s.
#include <k64/k64.h>
#include <k64/camera.h>

#define UNIT  256                          // model units per world unit
#define DEG   (K64_PI / 180.f)
#define MAXQ  128                          // static quads
#define BATCH 7                            // quads per vertex load (28 cache slots)

typedef struct { k64_vec3_t lo, hi; u8 r, g, b; } box_t;

static const box_t boxes[] = {
  { { -1.0f, 0.f, -1.0f }, { 1.0f, 2.2f, 1.0f }, 210, 60, 50 },     // the lock-on "enemy"
  { { 11.5f, 0.f, -1.5f }, { 13.f, 4.f, 1.5f }, 200, 200, 210 },
  { { -13.f, 0.f, -1.5f }, { -11.5f, 4.f, 1.5f }, 200, 200, 210 },
  { { -1.5f, 0.f, 11.5f }, { 1.5f, 3.f, 13.f }, 190, 170, 120 },
  { { -1.5f, 0.f, -13.f }, { 1.5f, 3.f, -11.5f }, 190, 170, 120 },
  { { 7.f, 0.f, 7.f }, { 8.5f, 5.f, 8.5f }, 120, 160, 200 },
  { { -8.5f, 0.f, 7.f }, { -7.f, 5.f, 8.5f }, 120, 160, 200 },
  { { 7.f, 0.f, -8.5f }, { 8.5f, 5.f, -7.f }, 120, 160, 200 },
  { { -8.5f, 0.f, -8.5f }, { -7.f, 5.f, -7.f }, 120, 160, 200 },
  { { 4.f, 0.f, -2.f }, { 5.f, 1.f, 2.f }, 150, 200, 140 },
};
#define NBOX K64_ARRAY_LEN(boxes)

static k64_vtx_t vbuf[MAXQ * 4] K64_ALIGN(16);
static k64_vtx_t pbuf[5 * 4] K64_ALIGN(16);  // runner, rebuilt every frame
static u32 nquads;
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_kgfx_lights_t lights;
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[2048] K64_ALIGN(16);

static void quad(k64_vtx_t *v, k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, u8 r, u8 g, u8 bl) {
  k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(c, a)));
  u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
  k64_vec3_t p[4] = { a, b, c, d };
  for (int i = 0; i < 4; i++)
    v[i] = (k64_vtx_t){ (s16)(p[i].x * UNIT), (s16)(p[i].y * UNIT), (s16)(p[i].z * UNIT), pn, r, g, bl, 255, 0, 0 };
}

// Five faces (no bottom) of a box from its 8 corners: c[0..3] bottom, c[4..7] top, both
// counter-clockwise seen from above.
static void box_faces(k64_vtx_t *v, const k64_vec3_t c[8], u8 r, u8 g, u8 b) {
  quad(v, c[4], c[5], c[6], c[7], r, g, b);
  for (int i = 0; i < 4; i++) {
    int j = (i + 1) & 3;
    u8 s = (u8)(i & 1 ? 215 : 255);        // alternate sides a little darker
    quad(v + 4 + i * 4, c[i], c[j], c[j + 4], c[i + 4], (u8)(r * s / 255), (u8)(g * s / 255), (u8)(b * s / 255));
  }
}

static void aabb_corners(k64_vec3_t c[8], k64_vec3_t lo, k64_vec3_t hi) {
  c[0] = (k64_vec3_t){ lo.x, lo.y, lo.z }; c[1] = (k64_vec3_t){ lo.x, lo.y, hi.z };
  c[2] = (k64_vec3_t){ hi.x, lo.y, hi.z }; c[3] = (k64_vec3_t){ hi.x, lo.y, lo.z };
  for (int i = 0; i < 4; i++) c[i + 4] = (k64_vec3_t){ c[i].x, hi.y, c[i].z };
}

static void build_scene(void) {
  for (int j = 0; j < 8; j++)              // 40 x 40 checker floor
    for (int i = 0; i < 8; i++) {
      float x0 = -20.f + i * 5.f, z0 = -20.f + j * 5.f;
      u8 c = (u8)((i + j) & 1 ? 120 : 160);
      quad(&vbuf[nquads++ * 4], (k64_vec3_t){ x0, 0, z0 }, (k64_vec3_t){ x0, 0, z0 + 5 },
           (k64_vec3_t){ x0 + 5, 0, z0 + 5 }, (k64_vec3_t){ x0 + 5, 0, z0 }, c, c, (u8)(c + 10));
    }
  for (u32 b = 0; b < NBOX; b++) {
    k64_vec3_t c[8];
    aabb_corners(c, boxes[b].lo, boxes[b].hi);
    box_faces(&vbuf[nquads * 4], c, boxes[b].r, boxes[b].g, boxes[b].b);
    nquads += 5;
  }
  K64_ASSERT(nquads <= MAXQ);
}

// Runner: 0.8 x 1.6 x 1.2 box turned to its heading, with a bright nose face.
static void build_runner(k64_vec3_t p, float yaw) {
  k64_vec3_t f = k64_yaw_forward(yaw), r = k64_yaw_right(yaw), c[8];
  const float hw = 0.4f, hl = 0.6f;
  k64_vec3_t o[4] = { { -hw, 0, -hl }, { -hw, 0, hl }, { hw, 0, hl }, { hw, 0, -hl } };   // (right, -, fwd)
  for (int i = 0; i < 4; i++) {
    k64_vec3_t w = k64_vec3_add(p, k64_vec3_add(k64_vec3_scale(r, o[i].x), k64_vec3_scale(f, o[i].z)));
    c[i] = w;
    c[i + 4] = (k64_vec3_t){ w.x, w.y + 1.6f, w.z };
  }
  // corners go left-back, left-front, right-front, right-back: counter-clockwise from above
  // when right x forward points down, so flip to keep the faces outward
  k64_vec3_t s[8] = { c[3], c[2], c[1], c[0], c[7], c[6], c[5], c[4] };
  box_faces(pbuf, s, 240, 200, 60);
  for (int i = 0; i < 4; i++) { pbuf[8 + i].r = 255; pbuf[8 + i].g = 255; pbuf[8 + i].b = 255; }   // front face
  k64_dcache_writeback(pbuf, sizeof pbuf);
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

static void draw(const k64_mat4_t *viewproj, bool runner) {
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
  if (runner) draw_quads(&l, pbuf, 5);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_kgfx_run(&l);
}

// ---- camera collision: segment against the box AABBs --------------------------------------------
static bool seg_aabb(k64_vec3_t f, k64_vec3_t d, k64_vec3_t lo, k64_vec3_t hi, float *t) {
  float t0 = 0.f, t1 = 1.f;
  const float *pf = &f.x, *pd = &d.x, *pl = &lo.x, *ph = &hi.x;
  for (int a = 0; a < 3; a++) {
    if (k64_fabsf(pd[a]) < 1e-6f) {
      if (pf[a] < pl[a] || pf[a] > ph[a]) return false;
      continue;
    }
    float inv = 1.f / pd[a], ta = (pl[a] - pf[a]) * inv, tb = (ph[a] - pf[a]) * inv;
    if (ta > tb) { float x = ta; ta = tb; tb = x; }
    if (ta > t0) t0 = ta;
    if (tb < t1) t1 = tb;
    if (t0 > t1) return false;
  }
  if (t0 <= 0.f) return false;             // starts inside: ignore that box
  *t = t0;
  return true;
}

static bool scene_ray(void *user, k64_vec3_t from, k64_vec3_t to, float *t) {
  (void)user;
  k64_vec3_t d = k64_vec3_sub(to, from);
  bool hit = false;
  float best = 1.f, h;
  for (u32 b = 0; b < NBOX; b++)
    if (seg_aabb(from, d, boxes[b].lo, boxes[b].hi, &h) && h < best) { best = h; hit = true; }
  *t = best;
  return hit;
}

// ---- self-test: CPU-side checks of the kit's maths ------------------------------------------------
static bool always_half(void *u, k64_vec3_t a, k64_vec3_t b, float *t) { (void)u; (void)a; (void)b; *t = 0.5f; return true; }

#define CHECK(c, ...) do { if (!(c)) { k64_printf("[55] FAIL " __VA_ARGS__); k64_printf("\n"); ok = false; } } while (0)

static bool self_test(void) {
  bool ok = true;
  const float dt = 1.f / 30;
  // spring: no overshoot, converges
  float x = 0.f, v = 0.f, mx = 0.f;
  for (int i = 0; i < 120; i++) { x = k64_smooth(x, 1.f, &v, 0.2f, dt); if (x > mx) mx = x; }
  CHECK(mx <= 1.0001f && x > 0.999f, "smooth x %d mx %d", (int)(x * 1e4f), (int)(mx * 1e4f));
  // angles
  CHECK(k64_fabsf(k64_fabsf(k64_wrap_angle(3.f * K64_PI)) - K64_PI) < 1e-3f, "wrap 3pi");
  CHECK(k64_fabsf(k64_wrap_angle(-0.5f) + 0.5f) < 1e-6f, "wrap -0.5");
  float a = 3.f, av = 0.f;
  a = k64_smooth_angle(a, -3.f, &av, 0.3f, dt);
  bool short_way = a > 3.f || a < -3.f;    // moved up through pi, not down through 0
  for (int i = 0; i < 90; i++) a = k64_smooth_angle(a, -3.f, &av, 0.3f, dt);
  CHECK(short_way && k64_fabsf(k64_wrap_angle(a + 3.f)) < 0.01f, "smooth_angle");
  // spline passes through the control points
  static const k64_vec3_t sp[4] = { { 0, 0, 0 }, { 4, 1, 0 }, { 4, 2, 5 }, { -1, 0, 3 } };
  for (int c = 0; c < 2; c++)
    for (int i = 0; i < 4; i++) {
      if (!c && i == 3) continue;
      k64_vec3_t p = k64_spline_eval(sp, 4, c, (float)i), e = k64_vec3_sub(p, sp[i]);
      CHECK(k64_vec3_dot(e, e) < 1e-6f, "spline %d %d", c, i);
    }
  // third person: snaps in on a hit, eases back out when clear
  k64_cam_tps_t t;
  k64_view_t out;
  k64_cam_tps_init(&t);
  k64_cam_tps_update(&t, (k64_vec3_t){ 0 }, 0.f, 0.f, NULL, dt, &out);
  t.ray = always_half;
  k64_cam_tps_update(&t, (k64_vec3_t){ 0 }, 0.f, 0.f, NULL, dt, &out);
  CHECK(t._dist <= t.dist * 0.5f, "tps pull-in %d", (int)(t._dist * 100));
  t.ray = NULL;
  for (int i = 0; i < 60; i++) k64_cam_tps_update(&t, (k64_vec3_t){ 0 }, 0.f, 0.f, NULL, dt, &out);
  CHECK(k64_fabsf(t._dist - t.dist) < 0.01f, "tps ease-out %d", (int)(t._dist * 100));
  // fixed spots: switch on entry, hold the current spot where boxes overlap
  static const k64_cam_spot_t spots[2] = {
    { { -10, -1, -10 }, { 1, 5, 10 }, { -8, 4, 0 }, { 0 }, 0.f, true },
    { { -1, -1, -10 }, { 10, 5, 10 }, { 8, 4, 0 }, { 0 }, 0.f, true },
  };
  k64_cam_fixed_t fx;
  k64_cam_fixed_init(&fx, spots, 2);
  k64_cam_fixed_update(&fx, (k64_vec3_t){ -5, 0, 0 }, dt, &out);
  u32 s0 = fx.cur;
  k64_cam_fixed_update(&fx, (k64_vec3_t){ 0, 0, 0 }, dt, &out);   // overlap: keep spot 0
  u32 s1 = fx.cur;
  k64_cam_fixed_update(&fx, (k64_vec3_t){ 5, 0, 0 }, dt, &out);
  CHECK(s0 == 0 && s1 == 0 && fx.cur == 1, "fixed %u %u %u", s0, s1, fx.cur);
  // shake decays to rest
  k64_cam_shake_t sh;
  k64_cam_shake_init(&sh);
  k64_cam_shake_add(&sh, 0.7f);
  for (int i = 0; i < 30; i++) k64_cam_shake_apply(&sh, &out, dt);
  CHECK(sh.trauma == 0.f, "shake");
  // collision ray against the arena: at y 1 the low block at x 4 is hit first; at y 2 the ray
  // passes over it and hits the +x pillar at 11.5
  float h = 0.f, h2 = 0.f;
  bool r1 = scene_ray(NULL, (k64_vec3_t){ 2, 0.5f, 0 }, (k64_vec3_t){ 22, 0.5f, 0 }, &h);
  bool r2 = scene_ray(NULL, (k64_vec3_t){ 2, 2, 0 }, (k64_vec3_t){ 22, 2, 0 }, &h2);
  CHECK(r1 && r2 && k64_fabsf(h - 0.1f) < 1e-3f && k64_fabsf(h2 - 0.475f) < 1e-3f, "ray %d %d",
        (int)(h * 1000), (int)(h2 * 1000));
  return ok;
}

// ---- cameras --------------------------------------------------------------------------------------
enum { C_TPS, C_ORBIT, C_CHASE, C_COCKPIT, C_TOPDOWN, C_ISO, C_SIDE, C_FIXED, C_RAIL, C_LOCKON, C_FPS, C_FLY, C_N };
static const char *const cam_names[C_N] = { "third person", "orbit", "chase", "cockpit", "top-down",
                                            "isometric", "side scroll", "fixed spots", "rail", "lock-on",
                                            "first person", "free fly" };

static k64_cam_tps_t tps;
static k64_cam_orbit_t orbit;
static k64_cam_chase_t chase;
static k64_cam_cockpit_t cockpit;
static k64_cam_topdown_t topdown, iso;
static k64_cam_side_t side;
static k64_cam_fixed_t fixd;
static k64_cam_rail_t rail;
static k64_cam_lockon_t lockon;
static k64_cam_fps_t fps;
static k64_cam_fly_t fly;
static k64_cam_shake_t shake;
static k64_cam_blend_t blend;

static const k64_cam_spot_t spots[4] = {   // one per quadrant, two tracking, two framed
  { { 0, -1, 0 }, { 20, 9, 20 }, { 18, 7, 18 }, { 0 }, 50.f * DEG, true },
  { { -20, -1, 0 }, { 0, 9, 20 }, { -18, 3, 4 }, { -9, 1, 9 }, 70.f * DEG, false },
  { { -20, -1, -20 }, { 0, 9, 0 }, { -18, 7, -18 }, { 0 }, 50.f * DEG, true },
  { { 0, -1, -20 }, { 20, 9, 0 }, { 4, 3, -18 }, { 9, 1, -9 }, 70.f * DEG, false },
};
static k64_vec3_t rail_path[8];

static void cams_init(void) {
  k64_cam_tps_init(&tps);
  tps.ray = scene_ray;
  tps.shoulder = 0.5f;
  k64_cam_orbit_init(&orbit);
  orbit.spin = 0.3f;
  k64_cam_chase_init(&chase);
  k64_cam_cockpit_init(&cockpit);
  k64_cam_topdown_init(&topdown, false);
  k64_cam_topdown_init(&iso, true);
  k64_cam_side_init(&side);
  k64_cam_fixed_init(&fixd, spots, 4);
  for (int i = 0; i < 8; i++) {
    float a = i * (2.f * K64_PI / 8);
    rail_path[i] = (k64_vec3_t){ 16.f * k64_cosf(a), 5.f + 2.f * (i & 1), 16.f * k64_sinf(a) };
  }
  k64_cam_rail_init(&rail, rail_path, 8, true);
  rail.lead = -0.3f;
  k64_cam_lockon_init(&lockon);
  k64_cam_fps_init(&fps);
  k64_cam_fly_init(&fly, (k64_vec3_t){ 0, 3, 15 });
  k64_cam_shake_init(&shake);
}

typedef struct { k64_vec3_t pos, vel; float yaw, speed, turn; } runner_t;

static void update_cam(int cam, const runner_t *r, const k64_cam_input_t *in, float dt, k64_view_t *v) {
  static const k64_vec3_t enemy = { 0, 1, 0 };
  switch (cam) {
  case C_TPS: k64_cam_tps_update(&tps, r->pos, r->yaw, r->speed, in, dt, v); break;
  case C_ORBIT: k64_cam_orbit_update(&orbit, r->pos, in, dt, v); break;
  case C_CHASE: k64_cam_chase_update(&chase, r->pos, r->yaw, r->speed, dt, v); break;
  case C_COCKPIT: k64_cam_cockpit_update(&cockpit, r->pos, r->yaw, 0.f, -r->turn * 0.15f, in, dt, v); break;
  case C_TOPDOWN: k64_cam_topdown_update(&topdown, r->pos, in, dt, v); break;
  case C_ISO: k64_cam_topdown_update(&iso, r->pos, in, dt, v); break;
  case C_SIDE: k64_cam_side_update(&side, r->pos, r->vel.x, dt, v); break;
  case C_FIXED: k64_cam_fixed_update(&fixd, r->pos, dt, v); break;
  case C_RAIL: k64_cam_rail_update(&rail, r->pos, dt, v); break;
  case C_LOCKON: k64_cam_lockon_update(&lockon, r->pos, enemy, dt, v); break;
  case C_FPS: k64_cam_fps_update(&fps, r->pos, r->speed, in, dt, v); break;
  default: {
    k64_cam_input_t a = *in;               // drift forward and around when idle
    if (a.look_x == 0.f && a.look_y == 0.f) { a.look_x = 0.25f; a.move_z = 0.4f; }
    k64_cam_fly_update(&fly, &a, dt, v);
  } break;
  }
}

// Entering a camera: start it where the action is.
static void enter_cam(int cam, const runner_t *r, const k64_view_t *now) {
  switch (cam) {
  case C_TPS: tps.yaw = r->yaw; break;
  case C_FPS: fps.yaw = r->yaw; fps.pitch = 0.f; break;
  case C_FLY: {
    k64_vec3_t d = k64_vec3_sub(now->at, now->eye);
    fly.pos = now->eye;
    fly.yaw = k64_atan2f(d.x, -d.z);
    fly.pitch = k64_atan2f(d.y, k64_sqrtf(d.x * d.x + d.z * d.z));
  } break;
  default: break;
  }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_printf("[55] self-test %s\n", self_test() ? "PASS" : "FAIL");
  build_scene();
  k64_kgfx_light_t lt[2] = {
    { { 0.4f, 1.f, 0.3f }, 220, 215, 200 },
    { { -0.6f, 0.3f, -0.7f }, 70, 80, 110 },
  };
  k64_kgfx_lights_set(&lights, lt, 2, 70, 70, 80, 0);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(vbuf, sizeof vbuf);
  k64_dcache_writeback(&lights, sizeof lights);
  cams_init();

  const float dt = 1.f / 30;
  runner_t run = { 0 };
  float path_t = 0.f, cam_time = 0.f;
  int cam = C_TPS;
  k64_view_t view = { 0 };
  u32 cpu_us = 0, rsp_us = 0, rdp_clk = 0;
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  u32 prev_c0 = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();

    // runner: stick moves it relative to the camera, otherwise a wobbly loop round the arena
    float sx, sy;
    k64_stick_shape(&K64_STICK_DEFAULT, pad->x, pad->y, &sx, &sy);
    k64_vec3_t prev = run.pos;
    float prev_yaw = run.yaw;
    if (sx != 0.f || sy != 0.f) {
      k64_vec3_t d = k64_vec3_sub(view.at, view.eye);
      float cy = k64_atan2f(d.x, -d.z);
      k64_vec3_t m = k64_vec3_add(k64_vec3_scale(k64_yaw_right(cy), sx), k64_vec3_scale(k64_yaw_forward(cy), sy));
      run.pos = k64_vec3_add(run.pos, k64_vec3_scale(m, 6.f * dt));
      run.pos.x = k64_clampf(run.pos.x, -19.f, 19.f);
      run.pos.z = k64_clampf(run.pos.z, -19.f, 19.f);
    } else {
      path_t += dt * 0.32f;
      float rr = 9.5f + 1.5f * k64_sinf(path_t * 3.f);
      run.pos = (k64_vec3_t){ rr * k64_cosf(path_t), 0.f, rr * k64_sinf(path_t) };
    }
    run.vel = k64_vec3_scale(k64_vec3_sub(run.pos, prev), 1.f / dt);
    run.speed = k64_sqrtf(run.vel.x * run.vel.x + run.vel.z * run.vel.z);
    if (run.speed > 0.1f) run.yaw = k64_atan2f(run.vel.x, -run.vel.z);
    if (frame == 0) run.vel = (k64_vec3_t){ 0 }, run.speed = 0.f;
    run.turn = k64_wrap_angle(run.yaw - prev_yaw) / dt;

    k64_cam_input_t in;
    k64_cam_input_pad(&in, pad, &K64_STICK_DEFAULT, false);
    cam_time += dt;
    if ((pad->pressed & K64_PAD_A) || cam_time > 6.f) {
      cam = (cam + 1) % C_N;
      cam_time = 0.f;
      enter_cam(cam, &run, &view);
      if (frame) k64_cam_blend_start(&blend, &view, 0.8f);
      k64_printf("[55] camera %s\n", cam_names[cam]);
    }
    if (pad->pressed & K64_PAD_Z) k64_cam_shake_add(&shake, 0.6f);
    update_cam(cam, &run, &in, dt, &view);
    k64_cam_blend_apply(&blend, &view, dt);
    k64_view_t shown = view;               // shake only what is drawn, not the camera state
    k64_cam_shake_apply(&shake, &shown, dt);

    k64_mat4_t proj, vm, viewproj;
    k64_mat4_perspective(&proj, shown.fov, 320.f / 240.f, 0.1f, 80.f);
    k64_view_matrix(&shown, &vm);
    k64_mat4_mul(&viewproj, &proj, &vm);
    bool runner = cam != C_FPS && cam != C_COCKPIT;
    // pipelined: the update above ran while the RSP / RDP drew the previous frame; finish it
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);   // RSP / RDP time not hidden
      if (st) k64_printf("[55] kgfx status %x\n", st);

      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  55 camera");
      k64_text_printf(8, 20, 0xFFE040FF, "%-12s  A: next  Z: shake", cam_names[cam]);
      k64_text_printf(8, 220, 0xFFE040FF, "cpu %5u us  rsp %5u us  rdp %6u", cpu_us, rsp_us, rdp_clk);
      k64_rdp_wait_idle();
      rdp_clk = (k64_rdp_clock() - prev_c0) & 0xFFFFFF;
      k64_display_show(prev_fb);
      if ((frame & 63) == 63) k64_printf("[55] frame %u cpu %u us rsp %u us rdp %u clk\n", frame, cpu_us, rsp_us, rdp_clk);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    if (runner) build_runner(run.pos, run.yaw);

    const k64_surface_t *fb = k64_display_acquire();
    u32 c0 = k64_rdp_clock();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(90, 120, 170, 255) * 0x10001u, true);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
    k64_rdp_set_combine(K64_CC_SHADE);
    draw(&viewproj, runner);
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);   // list N kicked, finished next frame
    prev_fb = fb;
    prev_c0 = c0;
  }
}
