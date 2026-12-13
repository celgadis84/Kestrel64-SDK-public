// Demo 52 — projected texture shadows (k64/shadow.h, docs/SHADOW.md): a spinning cube and a
// bobbing sphere cast a soft shadow on a lit floor under a moving light. Each frame the two
// occluders are drawn from the light into a 44 x 44 RGBA16 map (flat colour on white, kgfx
// with an orthographic matrix), then the floor samples the map through s, t projected from its
// vertices and multiplies its lighting by it.
//
// A toggles the shadow; it also flips by itself every 256 frames.
#include <k64/k64.h>

#define UNIT  256                         // model units per world unit
#define GRID  16                          // floor: GRID x GRID vertices
#define SEGS  15                          // sphere: segments around (ring = SEGS + 1 vertices)
#define RINGS 11
#define MAPW  44

static k64_vtx_t floor_v[GRID][GRID] K64_ALIGN(16);
static k64_vec3_t floor_p[GRID][GRID];
static k64_vtx_t sphere_v[RINGS][SEGS + 1] K64_ALIGN(16);
static k64_vtx_t cube_v[24] K64_ALIGN(16);
static k64_mtxfx_t mtx[5] K64_ALIGN(16);
static k64_kgfx_lights_t lights[3] K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u16 shadow_buf[MAPW * MAPW] K64_ALIGN(64);
static u64 list_buf[512] K64_ALIGN(16);    // shadow pass list
static u64 main_buf[512] K64_ALIGN(16);    // main pass list, recorded while the shadow pass runs
static u64 rdp_cmds[K64_SHADOW_CMDS + 2 * K64_RMODE_CMDS] K64_ALIGN(16);
static k64_shadow_t sh;

static void build_floor(void) {
  for (int z = 0; z < GRID; z++)
    for (int x = 0; x < GRID; x++) {
      u8 g = (u8)(150 + 40 * ((x + z) & 1));
      float wx = (x * 2 - (GRID - 1)) / 4.f, wz = (z * 2 - (GRID - 1)) / 4.f;
      floor_p[z][x] = (k64_vec3_t){ wx, -1.f, wz };
      floor_v[z][x] = (k64_vtx_t){ (s16)(wx * UNIT), 0, (s16)(wz * UNIT), k64_kgfx_pack_normal(0, 1, 0),
                                   g, g, (u8)(g - 20), 255, 0, 0 };
    }
}

static void build_sphere(void) {
  for (int r = 0; r < RINGS; r++) {
    float th = K64_PI * r / (RINGS - 1), y = k64_cosf(th), s = k64_sinf(th);
    for (int i = 0; i <= SEGS; i++) {
      float ph = 2 * K64_PI * i / SEGS, x = s * k64_cosf(ph), z = s * k64_sinf(ph);
      sphere_v[r][i] = (k64_vtx_t){ (s16)(x * UNIT), (s16)(y * UNIT), (s16)(z * UNIT),
                                    k64_kgfx_pack_normal(x, y, z), 90, 160, 230, 255, 0, 0 };
    }
  }
}

static void build_cube(void) {
  static const s8 corner[8][3] = { {-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1}, {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1} };
  static const u8 face[6][4] = { {0,3,2,1}, {4,5,6,7}, {0,1,5,4}, {3,7,6,2}, {0,4,7,3}, {1,2,6,5} };
  for (int f = 0; f < 6; f++) {
    const s8 *a = corner[face[f][0]], *b = corner[face[f][1]], *c = corner[face[f][2]];
    k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross((k64_vec3_t){ b[0] - a[0], b[1] - a[1], b[2] - a[2] },
                                                     (k64_vec3_t){ c[0] - a[0], c[1] - a[1], c[2] - a[2] }));
    for (int k = 0; k < 4; k++) {
      const s8 *p = corner[face[f][k]];
      cube_v[f * 4 + k] = (k64_vtx_t){ (s16)(p[0] * UNIT), (s16)(p[1] * UNIT), (s16)(p[2] * UNIT),
                                       k64_kgfx_pack_normal(n.x, n.y, n.z), 230, 120, 60, 255, 0, 0 };
    }
  }
}

// mtx[o] = viewproj x model x 1/UNIT.
static void load_mtx(k64_kgfx_list_t *l, u32 o, const k64_mat4_t *viewproj, const k64_mat4_t *model) {
  k64_mat4_t mvp, sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&mvp, viewproj, model);
  k64_mat4_mul(&m, &mvp, &sc);
  k64_mtx_to_fixed(&mtx[o], &m);
  k64_kgfx_mtx(l, &mtx[o]);
}

static void draw_sphere(k64_kgfx_list_t *l) {
  k64_kgfx_vtx(l, sphere_v[0], SEGS + 1, 0);
  for (int r = 1; r < RINGS; r++) {
    u32 cur = (u32)(r & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(l, sphere_v[r], SEGS + 1, cur);
    for (u32 i = 0; i < SEGS; i++)
      k64_kgfx_tri2(l, prev + i, cur + i + 1, cur + i, prev + i, prev + i + 1, cur + i + 1);
  }
}

static void draw_cube(k64_kgfx_list_t *l) {
  k64_kgfx_vtx(l, cube_v, 24, 0);
  for (u32 f = 0; f < 6; f++) k64_kgfx_tri2(l, f * 4, f * 4 + 1, f * 4 + 2, f * 4, f * 4 + 2, f * 4 + 3);
}

static void models(float ang, k64_mat4_t *cube, k64_mat4_t *sphere) {
  k64_mat4_t a, b, c;
  k64_mat4_rotate_y(&a, ang * 0.8f);
  k64_mat4_rotate_x(&b, ang * 0.5f);
  k64_mat4_mul(&c, &a, &b);
  k64_mat4_scale(&a, 0.35f, 0.35f, 0.35f);
  k64_mat4_mul(&b, &c, &a);
  k64_mat4_translate(&a, -0.5f, 0.1f, 0.f);
  k64_mat4_mul(cube, &a, &b);
  k64_mat4_scale(&a, 0.4f, 0.4f, 0.4f);
  k64_mat4_translate(&b, 0.6f, -0.1f + 0.35f * k64_sinf(ang * 1.7f), 0.2f);
  k64_mat4_mul(sphere, &b, &a);
}

// Shadow pass: both occluders, flat, from the light. Starts the task and returns; the caller
// records the main pass meanwhile, then waits (k64_kgfx_wait + k64_shadow_end) before any CPU
// RDP command (the ring belongs to the RSP while a task runs).
static bool shadow_pass(float ang, bool on) {
  k64_mat4_t cube, sphere;
  models(ang, &cube, &sphere);
  k64_shadow_begin(&sh, 0x585868FF);
  if (on) {
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &sh.vp);
    k64_kgfx_geommode(&l, 0, 0, 0);
    load_mtx(&l, 3, &sh.viewproj, &cube);
    draw_cube(&l);
    load_mtx(&l, 4, &sh.viewproj, &sphere);
    draw_sphere(&l);
    k64_kgfx_end(&l);
    k64_dcache_writeback(&mtx[3], 2 * sizeof mtx[0]);
    k64_kgfx_run(&l);
  }
  return on;
}

// Records the main pass into main_buf (no RDP or RSP access: it can run while the shadow task
// does). Floor s, t only need sh.viewproj, set by k64_shadow_aim before the shadow pass.
static k64_kgfx_list_t main_pass(const k64_mat4_t *viewproj, k64_vec3_t lw, float ang) {
  k64_mat4_t cube, sphere, model;
  models(ang, &cube, &sphere);
  for (int z = 0; z < GRID; z++)
    for (int x = 0; x < GRID; x++) k64_shadow_st(&sh, floor_p[z][x], &floor_v[z][x].s, &floor_v[z][x].t);
  k64_dcache_writeback(floor_v, sizeof floor_v);

  k64_kgfx_light_t dl = { lw, 220, 215, 200 };
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, main_buf, K64_ARRAY_LEN(main_buf));
  k64_kgfx_viewport(&l, &vp);
  // floor: lit shade x shadow map
  u32 n = k64_shadow_cmds(rdp_cmds, &sh, 0, 0, K64_OM_ZBUF);
  k64_kgfx_rdp(&l, rdp_cmds, n * 8);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z, 0, K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING);
  k64_mat4_translate(&model, 0, -1.f, 0);
  load_mtx(&l, 0, viewproj, &model);
  k64_kgfx_lights_set(&lights[0], &dl, 1, 40, 40, 55, &model);
  k64_kgfx_lights(&l, &lights[0]);
  k64_kgfx_vtx(&l, floor_v[0], GRID, 0);
  for (int z = 1; z < GRID; z++) {
    u32 cur = (u32)(z & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(&l, floor_v[z], GRID, cur);
    for (u32 i = 0; i < GRID - 1; i++)
      k64_kgfx_tri2(&l, prev + i, cur + i, cur + i + 1, prev + i, cur + i + 1, prev + i + 1);
  }
  // occluders: lit Gouraud
  u32 m = k64_rmode_cmds(rdp_cmds + n, K64_RM_GOURAUD, 0);
  k64_kgfx_rdp(&l, rdp_cmds + n, m * 8);
  n += m;
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING);
  load_mtx(&l, 1, viewproj, &cube);
  k64_kgfx_lights_set(&lights[1], &dl, 1, 40, 40, 55, &cube);
  k64_kgfx_lights(&l, &lights[1]);
  draw_cube(&l);
  load_mtx(&l, 2, viewproj, &sphere);
  k64_kgfx_lights_set(&lights[2], &dl, 1, 40, 40, 55, &sphere);
  k64_kgfx_lights(&l, &lights[2]);
  draw_sphere(&l);
  k64_kgfx_end(&l);
  k64_dcache_writeback(rdp_cmds, n * 8);
  k64_dcache_writeback(mtx, 3 * sizeof mtx[0]);
  k64_dcache_writeback(lights, sizeof lights);
  return l;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_shadow_init(&sh, shadow_buf, MAPW, MAPW);
  build_floor();
  build_sphere();
  build_cube();
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(sphere_v, sizeof sphere_v);
  k64_dcache_writeback(cube_v, sizeof cube_v);

  k64_mat4_t proj, view, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 1.f, 100.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 1.6f, 3.6f }, (k64_vec3_t){ 0, -0.6f, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  bool on = true;
  u32 shadow_us = 0, main_us = 0, rdp_clk = 0;
  for (u32 frame = 0;; frame++) {
    float ang = frame * 0.02f;
    k64_vec3_t lw = k64_vec3_normalize((k64_vec3_t){ 0.7f * k64_cosf(ang * 0.6f), 1.f, 0.7f * k64_sinf(ang * 0.6f) });
    k64_pad_poll_start();
    u32 t0 = k64_count(), c0 = k64_rdp_clock();
    k64_shadow_aim(&sh, lw, (k64_vec3_t){ 0, -0.1f, 0.1f }, 1.25f);
    // Overlap (5b): the main pass is recorded on the CPU while the RSP/RDP draw the map.
    bool ran = shadow_pass(ang, on);
    k64_kgfx_list_t ml = main_pass(&viewproj, lw, ang);
    if (ran) k64_kgfx_wait();
    k64_shadow_end();
    u32 t1 = k64_count();
    shadow_us = K64_US(t1 - t0);
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(14, 16, 24, 255) * 0x10001u, true);
    k64_kgfx_run(&ml);
    u32 st = k64_kgfx_wait();
    main_us = K64_US(k64_count() - t1);
    k64_rmode_forget();
    k64_tex_tmem_forget();
    if (st) k64_printf("[52] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  52 projected shadow  %s", on ? "on" : "off");
    k64_text_printf(8, 208, 0xFFE040FF, "shadow pass %5u us  main %5u us", shadow_us, main_us);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: toggle", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[52] frame %u shadow %s pass %u us main %u us total %u us rdp %u clk\n", frame,
                 on ? "on" : "off", shadow_us, main_us, shadow_us + main_us, rdp_clk);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame & 255) == 255) on = !on;
  }
}
