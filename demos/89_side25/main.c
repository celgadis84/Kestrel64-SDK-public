// Demo 89 — 2.5D side scroller on the baked level pipeline. art/make_level.py (Blender) writes
// two glTF files: level.glb (everything) is baked by tools/k64level.py into the gameplay blob
// (collision grid, moving bodies, path, triggers, spawn: k64/level.h) and render.glb (static
// geometry only) by `k64bake.py world` into the drawn world (k64/world.h). The moving bodies are
// not in the world: they are drawn here from their placement every frame (a lift and a spinning
// disc, as boxes), next to the runner.
// An autopilot runs the track with the platformer controller in path mode (k64/ctl/platformer.h:
// k64_plat_mesh_path along path_main): it jumps at what its probes see (blocks, the gap, the
// ledge wall) and climbs ledges. The side camera follows in path space (k64_path_cam_side).
// Before the loop a headless self-test checks the level, the lookups, the landing, the lateral
// error through the bend, the lift motion, the ray against it and the goal trigger.
#include <k64/k64.h>
#include <k64/collision.h>
#include <k64/level.h>
#include <k64/world.h>
#include <k64/ctl/platformer.h>

#define UNIT    256                        // model units per metre (bodies and runner)
#define DT      (1.f / 60)
#define STAND_H 1.6f
#define RADIUS  0.4f
#define V(x, y, z) ((k64_vec3_t){ x, y, z })

extern u8 side_w[], side_w_end[];
extern u8 side_l[], side_l_end[];

static void *load_blob(const u8 *a, const u8 *b) {
  u32 size = (u32)(b - a + 1) & ~1u;
  void *p = k64_memalign(16, size);
  K64_ASSERT(p);
  k64_pi_read(p, (u32)(uintptr_t)a, size);
  return p;
}

// ---- simulation: level + controller + autopilot ------------------------------------------------------
typedef struct {
  k64_level_t lv;
  k64_plat_params_t p;
  k64_plat_t c;
  k64_colmesh_mover_t mv;
  k64_plat_path_t pl;
  const k64_path_t *path;
  const k64_level_spawn_t *spawn;
  float t;
  u32 hits, goal_enter, disc_enter, falls, ticks;
  u32 move_cyc;                            // cycles spent in the controller + triggers
  u8 jump_hold;                            // ticks of jump_held left
} sim_t;

static bool sim_load(sim_t *s) {
  void *blob = load_blob(side_l, side_l_end);
  u32 msz = k64_level_mem_size(blob);
  void *mem = k64_memalign(16, msz);
  K64_ASSERT(mem);
  if (!k64_level_load(&s->lv, blob, mem, msz)) return false;
  s->path = k64_level_path(&s->lv, "path_main");
  s->spawn = k64_level_spawn(&s->lv, "spawn_start");
  if (!s->path || !s->spawn) return false;
  k64_plat_params_3d(&s->p);
  return true;
}

// Puts the runner at the spawn, `drop` metres up.
static void sim_spawn(sim_t *s, float drop) {
  k64_plat_init(&s->c, &s->p);
  k64_colmesh_mover_init(&s->mv, V(s->spawn->pos.x, s->spawn->pos.y + drop, s->spawn->pos.z), RADIUS, STAND_H);
  k64_plat_path_init(&s->pl, s->path, &s->mv, 0.f);
  s->jump_hold = 0;
}

static void on_trigger(void *user, k64_trigger_t *tr, u8 ev) {
  sim_t *s = user;
  if (ev != K64_TRIG_ENTER) return;
  s->hits++;
  if (tr->id == 1) s->goal_enter++;
  if (tr->id == 2) s->disc_enter++;
}

// What the autopilot presses: always forward; jump when a probe along the path sees a wall in
// front or no floor ahead; up while hanging from a ledge.
static k64_plat_input_t autopilot(sim_t *s) {
  k64_plat_input_t in = { .move_x = 1.f };
  k64_vec3_t tn, nn;
  k64_path_frame(s->path, s->pl.s, &tn, &nn);
  k64_vec3_t p = s->mv.pos;
  k64_col_hit_t h;
  if (s->c.state == K64_PLAT_GROUND) {
    k64_vec3_t a = V(p.x, p.y + 0.6f, p.z);
    bool wall = k64_colmesh_ray(&s->lv.mesh, a, V(a.x + tn.x * 1.f, a.y, a.z + tn.z * 1.f), &h);
    k64_vec3_t g = V(p.x + tn.x * 0.7f, p.y + 0.5f, p.z + tn.z * 0.7f);
    bool gap = s->mv.ride < 0 && !k64_colmesh_ray(&s->lv.mesh, g, V(g.x, g.y - 1.5f, g.z), &h);
    if (wall || gap) {
      in.jump = true;
      s->jump_hold = 30;
    }
  }
  if (s->c.state == K64_PLAT_LEDGE) in.up = true;
  if (s->jump_hold) {
    in.jump_held = true;
    s->jump_hold--;
  }
  return in;
}

static void sim_tick(sim_t *s) {
  s->t += DT;
  u32 t0 = k64_count();
  k64_level_update(&s->lv, s->t);
  k64_plat_input_t in = autopilot(s);
  k64_plat_mesh_path(&s->c, &s->lv.mesh, &s->mv, STAND_H, &s->pl, &in, DT);
  k64_trigger_update_all(s->lv.trig, s->lv.ntrig, &s->mv, on_trigger, s);
  s->move_cyc += k64_count() - t0;
  s->ticks++;
  if (s->mv.pos.y < -6.f) {                // fell into the gap: back to the start
    s->falls++;
    sim_spawn(s, 0.f);
  }
}

// ---- self-test -----------------------------------------------------------------------------------------
static const char *why;
#define NEAR(a, b, e) (k64_fabsf((a) - (b)) < (e))
#define REQUIRE(cond, w) do { if (!(cond)) { why = w; return false; } } while (0)

static sim_t st;

static bool self_test(void) {
  // level and lookups
  REQUIRE(sim_load(&st), "load");
  k64_level_t *lv = &st.lv;
  REQUIRE(lv->nkin == 2 && lv->npath == 1 && lv->ntrig == 2 && lv->nspawn == 1, "counts");
  s32 ilift = k64_level_kin(lv, "kin_lift"), idisc = k64_level_kin(lv, "kin_disc");
  REQUIRE(ilift >= 0 && idisc >= 0 && ilift != idisc, "kin lookup");
  REQUIRE(k64_level_kin(lv, "kin_nope") == -1 && !k64_level_path(lv, "path_nope") && !k64_level_spawn(lv, "spawn_nope"),
          "missing names");
  REQUIRE(st.path->n >= 2 && NEAR(st.path->len, 20.f + 6.f * K64_PI * 0.5f + 20.f, 0.3f), "path length");
  REQUIRE(NEAR(st.spawn->pos.x, 1.f, 0.01f) && NEAR(st.spawn->pos.y, 0.1f, 0.01f) && NEAR(st.spawn->pos.z, 0.f, 0.01f),
          "spawn pos");

  // a body dropped at the spawn lands on the ground
  k64_level_update(lv, 0.f);
  sim_spawn(&st, 1.f);
  k64_plat_input_t idle = { 0 };
  for (int i = 0; i < 90; i++) k64_plat_mesh_path(&st.c, &lv->mesh, &st.mv, STAND_H, &st.pl, &idle, DT);
  REQUIRE(st.c.state == K64_PLAT_GROUND && NEAR(st.mv.pos.y, 0.f, 0.02f), "land");

  // the run: lateral error along the path (bend included) and the goal trigger
  REQUIRE(sim_load(&st), "reload");
  lv = &st.lv;
  st.t = 0.f;
  st.hits = st.goal_enter = st.disc_enter = st.falls = st.ticks = st.move_cyc = 0;
  sim_spawn(&st, 0.f);
  float maxlat = 0.f, maxs = 0.f;
  for (int i = 0; i < 60 * 40 && !st.goal_enter; i++) {
    sim_tick(&st);
    float lat;
    k64_path_project(st.path, st.mv.pos, -1, &lat);
    if (k64_fabsf(lat) > maxlat) maxlat = k64_fabsf(lat);
    if (st.pl.s > maxs) maxs = st.pl.s;
  }
  k64_printf("[89] run %u ticks s %d mm lat %d mm falls %u hits %u goal %u t %d ms\n", st.ticks, (int)(maxs * 1000), (int)(maxlat * 1000),
             st.falls, st.hits, st.goal_enter, (int)(st.t * 1000));
  k64_printf("[89] move us=%u\n", K64_US(st.move_cyc) / (st.ticks ? st.ticks : 1));
  REQUIRE(maxlat < 0.01f, "lateral error");
  REQUIRE(st.goal_enter == 1, "goal trigger");

  // lift: up 3 m at half period, a ray down from above hits it
  REQUIRE(sim_load(&st), "reload 2");
  lv = &st.lv;
  ilift = k64_level_kin(lv, "kin_lift");
  k64_level_update(lv, 0.f);
  REQUIRE(NEAR(lv->kin[ilift].pos.y, 1.f, 0.01f), "lift at t 0");
  k64_level_update(lv, 2.f);
  REQUIRE(NEAR(lv->kin[ilift].pos.y, 4.f, 0.01f) && NEAR(lv->kin[ilift].pos.x, 8.f, 0.01f), "lift at t 2");
  k64_col_hit_t h;
  REQUIRE(k64_colmesh_ray(&lv->mesh, V(8.f, 6.f, 0.f), V(8.f, -1.f, 0.f), &h) && NEAR(h.pos.y, 4.15f, 0.02f), "ray on lift");
  k64_level_update(lv, 4.f);
  REQUIRE(k64_colmesh_ray(&lv->mesh, V(8.f, 6.f, 0.f), V(8.f, -1.f, 0.f), &h) && NEAR(h.pos.y, 1.15f, 0.02f), "ray on lift low");
  return true;
}

// ---- drawing -------------------------------------------------------------------------------------------
#define MAXBOX 4
static k64_vtx_t vbuf[MAXBOX * 24] K64_ALIGN(16);
static u32 nbox;
static k64_mtxfx_t mtx_box K64_ALIGN(16);
static k64_kgfx_lights_t lights K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[2048] K64_ALIGN(16);
static u64 rdp_state[3] K64_ALIGN(16);
static k64_world_t world;

static u8 dim(u8 c, u32 s) { return (u8)(c * s / 255); }

// One quad of a convex solid (centre c): turned so the front faces away from it.
static void quad(k64_vtx_t *v, k64_vec3_t a, k64_vec3_t b, k64_vec3_t cc, k64_vec3_t d, k64_vec3_t c, u8 r, u8 g, u8 bl) {
  k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(cc, a)));
  k64_vec3_t mid = k64_vec3_scale(k64_vec3_add(k64_vec3_add(a, b), k64_vec3_add(cc, d)), 0.25f);
  if (k64_vec3_dot(n, k64_vec3_sub(mid, c)) < 0.f) {
    k64_vec3_t t = b;
    b = d;
    d = t;
    n = k64_vec3_scale(n, -1.f);
  }
  u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
  k64_vec3_t p[4] = { a, b, cc, d };
  for (int i = 0; i < 4; i++)
    v[i] = (k64_vtx_t){ (s16)(p[i].x * UNIT), (s16)(p[i].y * UNIT), (s16)(p[i].z * UNIT), pn, r, g, bl, 255, 0, 0 };
}

// A box from its 8 world corners (bit 0 = +u, bit 1 = +v, bit 2 = +w), shaded per face.
static void box8(const k64_vec3_t *k, u8 r, u8 g, u8 b) {
  K64_ASSERT(nbox < MAXBOX);
  k64_vtx_t *v = &vbuf[nbox++ * 24];
  k64_vec3_t c = V(0, 0, 0);
  for (int i = 0; i < 8; i++) c = k64_vec3_add(c, k[i]);
  c = k64_vec3_scale(c, 0.125f);
  static const u8 f[6][4] = { { 0, 1, 3, 2 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 3, 7, 5 } };
  static const u8 sh[6] = { 150, 255, 200, 230, 215, 215 };
  for (int i = 0; i < 6; i++)
    quad(v + i * 4, k[f[i][0]], k[f[i][1]], k[f[i][2]], k[f[i][3]], c, dim(r, sh[i]), dim(g, sh[i]), dim(b, sh[i]));
}

// A kinematic body's local box (half sizes hx, hy, hz about its origin) at its current placement.
static void body_box(const k64_colkin_t *kin, float hx, float hy, float hz, u8 r, u8 g, u8 b) {
  k64_vec3_t k[8];
  for (int i = 0; i < 8; i++)
    k[i] = k64_colkin_to_world(kin, V((i & 1) ? hx : -hx, (i & 2) ? hy : -hy, (i & 4) ? hz : -hz));
  box8(k, r, g, b);
}

static void runner_box(const sim_t *s) {
  k64_vec3_t tn, nn;
  k64_path_frame(s->path, s->pl.s, &tn, &nn);
  k64_vec3_t p = s->mv.pos, k[8];
  for (int i = 0; i < 8; i++) {
    float u = (i & 1) ? 0.3f : -0.3f, w = (i & 4) ? 0.3f : -0.3f, y = (i & 2) ? STAND_H : 0.f;
    k[i] = V(p.x + tn.x * u + nn.x * w, p.y + y, p.z + tn.z * u + nn.z * w);
  }
  bool air = s->c.state != K64_PLAT_GROUND;
  box8(k, 240, air ? 110 : 200, 60);
}

static void draw(const sim_t *s, const k64_mat4_t *viewproj, k64_vec3_t eye) {
  nbox = 0;
  const k64_level_t *lv = &s->lv;
  body_box(&lv->kin[k64_level_kin(lv, "kin_lift")], 1.f, 0.15f, 1.f, 230, 150, 30);
  body_box(&lv->kin[k64_level_kin(lv, "kin_disc")], 1.2f, 0.15f, 1.2f, 50, 110, 220);
  runner_box(s);
  k64_dcache_writeback(vbuf, sizeof vbuf);

  k64_world_view(&world, viewproj, eye);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_world_draw(&world, &l);
  // the bodies and the runner: smooth shaded boxes after the world's own state
  k64_kgfx_rdp(&l, rdp_state, sizeof rdp_state);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_LIGHTING);
  k64_mat4_t sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, viewproj, &sc);
  k64_mtx_to_fixed(&mtx_box, &m);
  k64_kgfx_mtx(&l, &mtx_box);
  k64_kgfx_lights(&l, &lights);
  for (u32 i = 0; i < nbox; i++) {
    k64_kgfx_vtx(&l, vbuf + i * 24, 24, 0);
    for (u32 q = 0; q < 6; q++) {
      u32 b = q * 4;
      k64_kgfx_tri2(&l, b, b + 1, b + 2, b, b + 2, b + 3);
    }
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_box, sizeof mtx_box);
  k64_kgfx_run(&l);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);

  bool pass = self_test();
  if (pass) k64_printf("[89] self-test PASS\n");
  else k64_printf("[89] self-test FAIL %s\n", why);

  // the game: a fresh copy of the level, the baked world, the lights
  static sim_t g;
  K64_ASSERT(sim_load(&g));
  K64_ASSERT(k64_world_load(&world, load_blob(side_w, side_w_end)));
  k64_kgfx_light_t lt[2] = {
    { { 0.4f, 1.f, 0.3f }, 220, 215, 200 },
    { { -0.6f, 0.3f, -0.7f }, 70, 80, 110 },
  };
  k64_kgfx_lights_set(&lights, lt, 2, 70, 70, 80, 0);
  rdp_state[0] = k64_rdpc_sync_pipe();
  rdp_state[1] = k64_rdpc_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
  rdp_state[2] = k64_rdpc_combine(K64_CC_SHADE);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(&lights, sizeof lights);
  k64_dcache_writeback(rdp_state, sizeof rdp_state);

  sim_spawn(&g, 0.f);
  k64_cam_side_t cam;
  k64_cam_side_init(&cam);
  k64_view_t view = { 0 };
  float acc = 0.f, wait = 0.f;
  u32 last = k64_count(), fps_t = last, fps_n = 0, fps = 0, frame_us = 0;
  for (u32 frame = 0;; frame++) {
    u32 now = k64_count();
    float dt = (float)K64_US(now - last) * 1e-6f;
    last = now;
    if (dt > 0.1f) dt = 0.1f;
    frame_us = (u32)(dt * 1e6f);
    acc += dt;
    for (int n = 0; acc >= DT && n < 4; n++, acc -= DT) {
      if (g.goal_enter && wait < 2.f) wait += DT;       // goal reached: a pause, then again
      else {
        if (g.goal_enter) {
          g.goal_enter = 0;
          g.t = 0.f;
          sim_spawn(&g, 0.f);
        }
        sim_tick(&g);
      }
    }
    if (g.goal_enter == 0) wait = 0.f;
    if (acc > DT) acc = 0.f;
    k64_path_cam_side(g.path, &cam, V(g.pl.s, g.mv.pos.y, 0.f), g.c.vel.x, dt > 0.f ? dt : DT, &view);
    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, 320.f / 240.f, 0.1f, 80.f);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(90, 120, 170, 255) * 0x10001u, true);
    draw(&g, &viewproj, view.eye);
    u32 st_ = k64_kgfx_wait();
    if (st_) k64_printf("[89] kgfx status %x\n", st_);
    k64_rmode_forget();
    fps_n++;
    if (K64_US(k64_count() - fps_t) >= 1000000) {
      fps = fps_n;
      fps_n = 0;
      fps_t = k64_count();
    }
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  89 side25  self-test %s", pass ? "PASS" : "FAIL");
    k64_text_printf(8, 20, 0xFFE040FF, "s %d.%02d  lane %d  trig hits %u  falls %u", (int)g.pl.s, (int)(g.pl.s * 100) % 100, (int)g.pl.lane,
                    g.hits, g.falls);
    k64_text_printf(8, 220, 0xFFE040FF, "%u fps  %u.%u ms  move %u us", fps, frame_us / 1000, frame_us / 100 % 10,
                    K64_US(g.move_cyc) / (g.ticks ? g.ticks : 1));
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 127) == 127)
      k64_printf("[89] frame %u s %d t %d hits %u falls %u state %d\n", frame, (int)(g.pl.s * 100), (int)(g.t * 100), g.hits, g.falls, g.c.state);
  }
}
