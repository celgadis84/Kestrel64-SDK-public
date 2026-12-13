// Demo 57 — 3D character vs static mesh (k64/col/mesh.h): a yard with stairs, a ramp, a too
// steep ramp, a kerb, a low wall, a tunnel and pillars, all one triangle mesh in a uniform grid.
// A capsule walks a loop of waypoints by itself (jumps when stuck, skips what it cannot reach);
// the third person camera (k64/cam/tps.h) uses the mesh ray so walls never hide the runner.
//
// Stick: move (camera relative). A: jump. C buttons: look.
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/collision.h>

#define UNIT  256                          // model units per world unit
#define DEG   (K64_PI / 180.f)
#define MAXQ  224                          // quads (render) = up to 2 triangles each (collision)
#define BATCH 7

static k64_vtx_t vbuf[MAXQ * 4] K64_ALIGN(16);
static k64_vtx_t pbuf[5 * 4] K64_ALIGN(16);
static k64_vec3_t cverts[MAXQ * 4];
static u16 cidx[MAXQ * 6];
static u32 nquads, ncv, ntri;
static k64_colmesh_t mesh;
static u8 colmem[20000] K64_ALIGN(16);
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_kgfx_lights_t lights;
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[2048] K64_ALIGN(16);

// ---- scene building: every face goes to the render list and to the collision mesh ---------------
static void put_vtx(k64_vtx_t *v, k64_vec3_t p, u16 pn, u8 r, u8 g, u8 b) {
  *v = (k64_vtx_t){ (s16)(p.x * UNIT), (s16)(p.y * UNIT), (s16)(p.z * UNIT), pn, r, g, b, 255, 0, 0 };
}

// Quad a b c d (d == c: triangle), turned so its front faces `out`.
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

// Box faces: top, four sides, and the bottom only when asked (roofs).
static void box(k64_vec3_t lo, k64_vec3_t hi, bool bottom, u8 r, u8 g, u8 b) {
  float x0 = lo.x, y0 = lo.y, z0 = lo.z, x1 = hi.x, y1 = hi.y, z1 = hi.z;
  quad((k64_vec3_t){ x0, y1, z0 }, (k64_vec3_t){ x0, y1, z1 }, (k64_vec3_t){ x1, y1, z1 }, (k64_vec3_t){ x1, y1, z0 },
       (k64_vec3_t){ 0, 1, 0 }, r, g, b);
  quad((k64_vec3_t){ x0, y0, z0 }, (k64_vec3_t){ x0, y0, z1 }, (k64_vec3_t){ x0, y1, z1 }, (k64_vec3_t){ x0, y1, z0 },
       (k64_vec3_t){ -1, 0, 0 }, dim(r, 200), dim(g, 200), dim(b, 200));
  quad((k64_vec3_t){ x1, y0, z0 }, (k64_vec3_t){ x1, y0, z1 }, (k64_vec3_t){ x1, y1, z1 }, (k64_vec3_t){ x1, y1, z0 },
       (k64_vec3_t){ 1, 0, 0 }, dim(r, 200), dim(g, 200), dim(b, 200));
  quad((k64_vec3_t){ x0, y0, z0 }, (k64_vec3_t){ x1, y0, z0 }, (k64_vec3_t){ x1, y1, z0 }, (k64_vec3_t){ x0, y1, z0 },
       (k64_vec3_t){ 0, 0, -1 }, dim(r, 230), dim(g, 230), dim(b, 230));
  quad((k64_vec3_t){ x0, y0, z1 }, (k64_vec3_t){ x1, y0, z1 }, (k64_vec3_t){ x1, y1, z1 }, (k64_vec3_t){ x0, y1, z1 },
       (k64_vec3_t){ 0, 0, 1 }, dim(r, 230), dim(g, 230), dim(b, 230));
  if (bottom)
    quad((k64_vec3_t){ x0, y0, z0 }, (k64_vec3_t){ x0, y0, z1 }, (k64_vec3_t){ x1, y0, z1 }, (k64_vec3_t){ x1, y0, z0 },
         (k64_vec3_t){ 0, -1, 0 }, dim(r, 150), dim(g, 150), dim(b, 150));
}

#define V(x, y, z) ((k64_vec3_t){ x, y, z })

// Ramp along x from (xa, 0) up to (xb, h), z0..z1, with its two side triangles.
static void ramp_x(float xa, float xb, float h, float z0, float z1, u8 r, u8 g, u8 b) {
  quad(V(xa, 0, z0), V(xa, 0, z1), V(xb, h, z1), V(xb, h, z0), V(0, 1, 0), r, g, b);
  face(V(xa, 0, z0), V(xb, 0, z0), V(xb, h, z0), V(xb, h, z0), true, V(0, 0, -1), dim(r, 200), dim(g, 200), dim(b, 200));
  face(V(xa, 0, z1), V(xb, 0, z1), V(xb, h, z1), V(xb, h, z1), true, V(0, 0, 1), dim(r, 200), dim(g, 200), dim(b, 200));
}

// Same along z.
static void ramp_z(float za, float zb, float h, float x0, float x1, u8 r, u8 g, u8 b) {
  quad(V(x0, 0, za), V(x1, 0, za), V(x1, h, zb), V(x0, h, zb), V(0, 1, 0), r, g, b);
  face(V(x0, 0, za), V(x0, 0, zb), V(x0, h, zb), V(x0, h, zb), true, V(-1, 0, 0), dim(r, 200), dim(g, 200), dim(b, 200));
  face(V(x1, 0, za), V(x1, 0, zb), V(x1, h, zb), V(x1, h, zb), true, V(1, 0, 0), dim(r, 200), dim(g, 200), dim(b, 200));
}

static void floor_grid(float half, float tile) {
  int n = (int)(2.f * half / tile);
  for (int j = 0; j < n; j++)
    for (int i = 0; i < n; i++) {
      float x0 = -half + i * tile, z0 = -half + j * tile;
      u8 c = (u8)((i + j) & 1 ? 120 : 160);
      quad(V(x0, 0, z0), V(x0, 0, z0 + tile), V(x0 + tile, 0, z0 + tile), V(x0 + tile, 0, z0), V(0, 1, 0), c, c, (u8)(c + 10));
    }
}

static void reset_scene(void) { nquads = ncv = ntri = 0; }

static bool build_mesh(void) {
  u32 need = k64_colmesh_mem_size(cverts, cidx, (u16)ntri, 2.f);
  if (need > sizeof colmem) {
    k64_printf("[57] colmesh needs %u bytes\n", need);
    return false;
  }
  return k64_colmesh_build(&mesh, cverts, cidx, (u16)ntri, 2.f, colmem, sizeof colmem);
}

static void build_scene(void) {
  reset_scene();
  floor_grid(20.f, 5.f);
  box(V(-20, 0, -20.5f), V(20, 1, -20), false, 150, 140, 130);   // border
  box(V(-20, 0, 20), V(20, 1, 20.5f), false, 150, 140, 130);
  box(V(-20.5f, 0, -20), V(-20, 1, 20), false, 150, 140, 130);
  box(V(20, 0, -20), V(20.5f, 1, 20), false, 150, 140, 130);
  box(V(4, 0, -4), V(10, 1.5f, 2), false, 120, 160, 200);        // platform
  for (int i = 0; i < 6; i++)                                     // stairs up to it, 0.25 m steps
    box(V(1 + 0.5f * i, 0, -4), V(1.5f + 0.5f * i, 0.25f * (i + 1), -1), false, 200, 190, 150);
  ramp_z(6.5f, 2.f, 1.5f, 4, 10, 150, 200, 140);                 // 18 degree ramp down from it
  box(V(-7, 0, 3), V(-5, 2, 7), false, 190, 110, 90);            // block with a 55 degree ramp
  ramp_x(-8.4f, -7.f, 2.f, 3, 7, 210, 130, 100);
  box(V(-6, 0, 8), V(6, 0.25f, 8.6f), false, 200, 200, 210);      // kerb: stepped over
  box(V(-10, 0, -9), V(-4, 0.7f, -8.5f), false, 170, 170, 180);   // low wall: jumped over
  box(V(-14, 0, -2), V(-13.5f, 1.9f, 2), false, 180, 160, 120);   // tunnel
  box(V(-10.5f, 0, -2), V(-10, 1.9f, 2), false, 180, 160, 120);
  box(V(-14, 1.9f, -2), V(-10, 2.4f, 2), true, 160, 140, 110);
  box(V(12, 0, 8), V(13, 4, 9), false, 120, 160, 200);           // pillars (camera pull-in)
  box(V(-16, 0, 12), V(-15, 4, 13), false, 120, 160, 200);
  box(V(14, 0, -10), V(15, 4, -9), false, 120, 160, 200);
  box(V(0, 0, 13), V(1, 4, 14), false, 120, 160, 200);
}

// ---- self-test on a small hand-made mesh -----------------------------------------------------------
#define NEAR(a, b, e) (k64_fabsf((a) - (b)) < (e))
#define CHECK(c, what) do { if (!(c)) { k64_printf("[57] FAIL %s x %d y %d z %d\n", what, (int)(mv.pos.x * 100), \
                                         (int)(mv.pos.y * 100), (int)(mv.pos.z * 100)); ok = false; } } while (0)

// Walks towards (tx, tz) at 0.15 per call with a little gravity, `frames` calls.
static void walk(k64_colmesh_mover_t *mv, float tx, float tz, int frames, k64_colmesh_result_t *r) {
  bool g = true;
  for (int i = 0; i < frames; i++) {
    float dx = k64_clampf(tx - mv->pos.x, -0.15f, 0.15f), dz = k64_clampf(tz - mv->pos.z, -0.15f, 0.15f);
    k64_colmesh_move(&mesh, mv, V(dx, -0.1f, dz), g, r);
    g = r->ground;
  }
}

static bool self_test(void) {
  bool ok = true;
  reset_scene();
  quad(V(-10, 0, -10), V(-10, 0, 10), V(10, 0, 10), V(10, 0, -10), V(0, 1, 0), 0, 0, 0);
  box(V(2, 0, -2), V(4, 0.25f, 2), false, 0, 0, 0);               // step
  box(V(6, 0, -2), V(7, 2, 2), false, 0, 0, 0);                   // wall
  ramp_x(-2.f, -5.f, 1.732f, -1, 1, 0, 0, 0);                     // 30 degrees, rising to -x
  ramp_z(4.f, 5.f, 1.732f, -1, 1, 0, 0, 0);                       // 60 degrees, rising to +z
  box(V(-1, 1.9f, -8), V(1, 2.3f, -6), true, 0, 0, 0);            // roof
  if (!build_mesh()) return false;
  k64_colmesh_mover_t mv;
  k64_colmesh_result_t r;
  k64_colmesh_mover_init(&mv, V(0, 1, 0), 0.35f, 1.7f);
  k64_colmesh_move(&mesh, &mv, V(0, -2, 0), false, &r);
  CHECK(r.ground && NEAR(mv.pos.y, 0.f, 0.01f), "land");
  walk(&mv, 3.f, 0.f, 30, &r);
  CHECK(r.ground && NEAR(mv.pos.y, 0.25f, 0.01f) && NEAR(mv.pos.x, 3.f, 0.01f), "step up");
  walk(&mv, 8.f, 0.f, 40, &r);
  CHECK(r.wall && NEAR(mv.pos.x, 5.65f, 0.02f) && NEAR(mv.pos.y, 0.f, 0.01f), "step down + wall");
  mv.pos = V(0, 0, 0);
  walk(&mv, -4.f, 0.f, 40, &r);
  float slope_y = 2.f * 0.57735f + 0.35f / 0.866f - 0.35f;        // feet on a 30 degree slope at x -4
  CHECK(r.ground && NEAR(mv.pos.y, slope_y, 0.05f), "ramp 30");
  mv.pos = V(0, 0, 0);
  walk(&mv, 0.f, 6.f, 40, &r);
  CHECK(mv.pos.y < 0.6f && mv.pos.z < 4.5f, "ramp 60 blocks");
  mv.pos = V(0, 0, -7);
  k64_colmesh_move(&mesh, &mv, V(0, 1, 0), true, &r);
  CHECK(r.ceiling && NEAR(mv.pos.y, 0.2f, 0.02f), "ceiling");
  k64_col_hit_t h;
  bool hit = k64_colmesh_ray(&mesh, V(0, 5, 0), V(0, -5, 0), &h);
  CHECK(hit && NEAR(h.t, 0.5f, 1e-4f) && h.normal.y > 0.99f, "ray down");
  CHECK(!k64_colmesh_ray(&mesh, V(0, 5, -3), V(0, 8, -3), &h), "ray miss");
  float t;
  CHECK(k64_colmesh_cam_ray(&mesh, V(5, 1, 0), V(8, 1, 0), &t) && NEAR(t, 1.f / 3.f, 1e-4f), "cam ray");
  return ok;
}

// ---- drawing -----------------------------------------------------------------------------------------
static void runner_quad(k64_vtx_t *v, k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, u8 r, u8 g, u8 bl) {
  k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(c, a)));
  u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
  put_vtx(&v[0], a, pn, r, g, bl);
  put_vtx(&v[1], b, pn, r, g, bl);
  put_vtx(&v[2], c, pn, r, g, bl);
  put_vtx(&v[3], d, pn, r, g, bl);
}

// Runner: radius x height box turned to its heading, white nose face.
static void build_runner(k64_vec3_t p, float yaw, float rad, float hgt, bool ground) {
  k64_vec3_t f = k64_yaw_forward(yaw), rt = k64_yaw_right(yaw), c[8];
  k64_vec3_t o[4] = { { rad, 0, -rad }, { rad, 0, rad }, { -rad, 0, rad }, { -rad, 0, -rad } };
  for (int i = 0; i < 4; i++) {
    k64_vec3_t w = k64_vec3_add(p, k64_vec3_add(k64_vec3_scale(rt, o[i].x), k64_vec3_scale(f, o[i].z)));
    c[i] = w;
    c[i + 4] = V(w.x, w.y + hgt, w.z);
  }
  u8 r = 240, g = ground ? 200 : 120, b = 60;
  runner_quad(pbuf, c[4], c[5], c[6], c[7], r, g, b);
  for (int i = 0; i < 4; i++) {
    int j = (i + 1) & 3;
    bool nose = i == 0;
    runner_quad(pbuf + 4 + i * 4, c[i], c[j], c[j + 4], c[i + 4], nose ? 255 : r, nose ? 255 : g, nose ? 255 : b);
  }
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
  draw_quads(&l, pbuf, 5);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_kgfx_run(&l);
}

// ---- autopilot -----------------------------------------------------------------------------------
static const float route[][2] = {
  { 0, 4 }, { -1, -2.5f }, { 7, -2.5f }, { 7, 1 }, { 7, 7.5f }, { -3, 10 }, { -12, 7 }, { -12, -6 },
  { -3, -10 }, { -11, 5 }, { -5, 5 }, { -8, 10.5f },
};
#define NROUTE K64_ARRAY_LEN(route)

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_printf("[57] self-test %s\n", self_test() ? "PASS" : "FAIL");
  build_scene();
  bool built = build_mesh();
  k64_printf("[57] scene %u quads %u tris grid %ux%u mem %u built %d\n", nquads, ntri, mesh.gw, mesh.gd,
             k64_colmesh_mem_size(cverts, cidx, (u16)ntri, 2.f), built);
  k64_kgfx_light_t lt[2] = {
    { { 0.4f, 1.f, 0.3f }, 220, 215, 200 },
    { { -0.6f, 0.3f, -0.7f }, 70, 80, 110 },
  };
  k64_kgfx_lights_set(&lights, lt, 2, 70, 70, 80, 0);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(vbuf, sizeof vbuf);
  k64_dcache_writeback(&lights, sizeof lights);

  k64_cam_tps_t tps;
  k64_cam_tps_init(&tps);
  tps.ray = k64_colmesh_cam_ray;
  tps.ray_user = &mesh;

  const float dt = 1.f / 30, grav = 20.f, jump = 7.f, speed = 4.5f;
  k64_colmesh_mover_t mv;
  k64_colmesh_mover_init(&mv, V(0, 0.5f, 4), 0.35f, 1.7f);
  k64_colmesh_result_t res = { 0 };
  float vy = 0.f, yaw = K64_PI, best = 1e9f, since = 0.f;
  u32 wp = 1, jumps = 0, skips = 0, cpu_us = 0, rsp_us = 0, move_us = 0;
  k64_view_t view = { 0 };
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();

    float sx, sy, vx = 0.f, vz = 0.f;
    bool want_jump = (pad->pressed & K64_PAD_A) != 0;
    k64_stick_shape(&K64_STICK_DEFAULT, pad->x, pad->y, &sx, &sy);
    if (sx != 0.f || sy != 0.f) {          // camera relative
      k64_vec3_t d = k64_vec3_sub(view.at, view.eye);
      float cy = k64_atan2f(d.x, -d.z);
      k64_vec3_t m = k64_vec3_add(k64_vec3_scale(k64_yaw_right(cy), sx), k64_vec3_scale(k64_yaw_forward(cy), sy));
      vx = m.x * speed;
      vz = m.z * speed;
    } else {                               // autopilot along the route
      float dx = route[wp][0] - mv.pos.x, dz = route[wp][1] - mv.pos.z, dist = k64_sqrtf(dx * dx + dz * dz);
      if (dist < 0.5f) {
        wp = (wp + 1) % NROUTE;
        best = 1e9f;
        since = 0.f;
      } else {
        vx = dx / dist * speed;
        vz = dz / dist * speed;
        if (dist < best - 0.3f) { best = dist; since = 0.f; }
        else since += dt;
        if (since > 1.f && res.ground && since < 1.f + dt * 1.5f) want_jump = true;
        if (since > 3.f) {                 // cannot get there: next waypoint
          wp = (wp + 1) % NROUTE;
          best = 1e9f;
          since = 0.f;
          skips++;
        }
      }
    }
    if (vx != 0.f || vz != 0.f) yaw = k64_atan2f(vx, -vz);
    if (want_jump && res.ground) { vy = jump; jumps++; }
    vy -= grav * dt;
    if (vy < -30.f) vy = -30.f;
    u32 m0 = k64_count();
    bool was = res.ground;
    k64_colmesh_move(&mesh, &mv, V(vx * dt, vy * dt, vz * dt), was && vy <= 0.f, &res);
    move_us = K64_US(k64_count() - m0);
    if (res.ground && vy < 0.f) vy = 0.f;
    if (res.ceiling && vy > 0.f) vy = 0.f;

    k64_cam_input_t in;
    k64_cam_input_pad(&in, pad, &K64_STICK_DEFAULT, false);
    k64_cam_tps_update(&tps, mv.pos, yaw, k64_sqrtf(vx * vx + vz * vz), &in, dt, &view);

    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, 320.f / 240.f, 0.1f, 80.f);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);
    // pipelined: the update above ran while the RSP / RDP drew the previous frame; finish it
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);   // RSP / RDP time not hidden
      if (st) k64_printf("[57] kgfx status %x\n", st);

      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  57 colmesh");
      k64_text_printf(8, 20, 0xFFE040FF, "%s%s%s  wp %u  jumps %u skips %u", res.ground ? "ground " : "air    ",
                      res.wall ? "wall " : "     ", res.ceiling ? "ceil" : "    ", wp, jumps, skips);
      k64_text_printf(8, 220, 0xFFE040FF, "move %4u us  cpu %5u us  rsp %5u us", move_us, cpu_us, rsp_us);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 63)
        k64_printf("[57] frame %u pos %d %d %d wp %u move %u us contacts %u jumps %u skips %u\n", frame,
                   (int)(mv.pos.x * 100), (int)(mv.pos.y * 100), (int)(mv.pos.z * 100), wp, move_us, res.contacts, jumps,
                   skips);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    build_runner(mv.pos, yaw, mv.radius, mv.height, res.ground);

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(90, 120, 170, 255) * 0x10001u, true);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
    k64_rdp_set_combine(K64_CC_SHADE);
    draw(&viewproj);
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);   // list N kicked, finished next frame
    prev_fb = fb;
  }
}
