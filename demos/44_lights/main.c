// Demo 44 — kgfx point lights: four coloured lights circle over a tessellated floor and a
// sphere, lit per vertex on the RSP (K64_KGFX_POINTLIGHTS) on top of a dim directional light
// and ambient. Per object the CPU moves the world-space lights into model space
// (k64_kgfx_plights_set); the small unlit cubes mark the lights.
//
// A toggles the point lights (off = directional + ambient only); it also flips by itself every
// 256 frames so a headless run logs the RSP cost of both.
#include <k64/k64.h>

#define UNIT     256                      // model units per world unit
#define GRID     16                       // floor: GRID x GRID vertices (rows in cache halves)
#define SEGS     15                       // sphere: segments around (ring = SEGS + 1 vertices)
#define RINGS    11                       // rings from pole to pole
#define NPL      4
#define NOBJ     (2 + NPL)                // floor, sphere, light markers

static k64_vtx_t floor_v[GRID][GRID] K64_ALIGN(16);
static k64_vtx_t sphere_v[RINGS][SEGS + 1] K64_ALIGN(16);
static k64_vtx_t cube_v[NPL][24] K64_ALIGN(16);
static k64_mtxfx_t mtx[NOBJ] K64_ALIGN(16);
static k64_kgfx_lights_t lights[2];
static k64_kgfx_plights_t plights[2];
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[512] K64_ALIGN(16);

static const u8 plcol[NPL][3] = { { 255, 140, 40 }, { 40, 120, 255 }, { 255, 40, 120 }, { 60, 255, 90 } };

static void build_floor(void) {
  for (int z = 0; z < GRID; z++)
    for (int x = 0; x < GRID; x++) {
      u8 g = (u8)(150 + 50 * ((x + z) & 1));
      floor_v[z][x] = (k64_vtx_t){ (s16)((x * 2 - (GRID - 1)) * UNIT / 3), 0, (s16)((z * 2 - (GRID - 1)) * UNIT / 3),
                                   k64_kgfx_pack_normal(0, 1, 0), g, g, g, 255, 0, 0 };
    }
}

static void build_sphere(void) {
  for (int r = 0; r < RINGS; r++) {
    float th = K64_PI * r / (RINGS - 1), y = k64_cosf(th), s = k64_sinf(th);
    for (int i = 0; i <= SEGS; i++) {
      float ph = 2 * K64_PI * i / SEGS, x = s * k64_cosf(ph), z = s * k64_sinf(ph);
      sphere_v[r][i] = (k64_vtx_t){ (s16)(x * UNIT), (s16)(y * UNIT), (s16)(z * UNIT),
                                    k64_kgfx_pack_normal(x, y, z), 220, 220, 220, 255, 0, 0 };
    }
  }
}

static void build_cubes(void) {
  static const s8 corner[8][3] = { {-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1}, {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1} };
  static const u8 face[6][4] = { {0,3,2,1}, {4,5,6,7}, {0,1,5,4}, {3,7,6,2}, {0,4,7,3}, {1,2,6,5} };
  for (int k = 0; k < NPL; k++)
    for (int f = 0; f < 6; f++)
      for (int c = 0; c < 4; c++) {
        const s8 *p = corner[face[f][c]];
        cube_v[k][f * 4 + c] = (k64_vtx_t){ (s16)(p[0] * UNIT / 16), (s16)(p[1] * UNIT / 16), (s16)(p[2] * UNIT / 16),
                                            0, plcol[k][0], plcol[k][1], plcol[k][2], 255, 0, 0 };
      }
}

// Loads viewproj x model x 1/UNIT; *vtx (if given) = model x 1/UNIT, the space of the vertices.
static void load_mtx(k64_kgfx_list_t *l, u32 o, const k64_mat4_t *viewproj, const k64_mat4_t *model, k64_mat4_t *vtx) {
  k64_mat4_t mvp, sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&mvp, viewproj, model);
  if (vtx) k64_mat4_mul(vtx, model, &sc);
  k64_mat4_mul(&m, &mvp, &sc);
  k64_mtx_to_fixed(&mtx[o], &m);
  k64_kgfx_mtx(l, &mtx[o]);
}

static void draw(const k64_mat4_t *viewproj, float ang, bool pls) {
  k64_kgfx_light_t dl = { { -0.3f, 1.f, 0.4f }, 50, 50, 70 };
  k64_kgfx_plight_t pl[NPL];
  for (int k = 0; k < NPL; k++) {
    float a = ang * (0.7f + 0.15f * k) + k * (K64_PI / 2), r = 2.2f + 0.8f * k64_sinf(ang * 0.5f + k);
    pl[k] = (k64_kgfx_plight_t){ { r * k64_cosf(a), -0.4f + 0.3f * k64_sinf(ang * 1.3f + k), -1.f + r * k64_sinf(a) },
                                 1.3f, plcol[k][0], plcol[k][1], plcol[k][2] };
  }
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  u32 mode = K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING | (pls ? K64_KGFX_POINTLIGHTS : 0);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, mode);
  // floor: world y = -1, centred at z = -1
  k64_mat4_t model, s, mv;
  k64_mat4_translate(&model, 0, -1.f, -1.f);
  load_mtx(&l, 0, viewproj, &model, &mv);
  k64_kgfx_lights_set(&lights[0], &dl, 1, 24, 24, 32, &model);
  k64_kgfx_plights_set(&plights[0], &lights[0], pl, NPL, &mv);
  k64_kgfx_lights(&l, &lights[0]);
  k64_kgfx_vtx(&l, floor_v[0], GRID, 0);
  for (int z = 1; z < GRID; z++) {
    u32 cur = (u32)(z & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(&l, floor_v[z], GRID, cur);
    for (u32 i = 0; i < GRID - 1; i++)   // counter-clockwise from above
      k64_kgfx_tri2(&l, prev + i, cur + i, cur + i + 1, prev + i, cur + i + 1, prev + i + 1);
  }
  // sphere: radius 0.9, resting on the floor
  k64_mat4_t tr, ry;
  k64_mat4_rotate_y(&ry, ang * 0.3f);
  k64_mat4_scale(&s, 0.9f, 0.9f, 0.9f);
  k64_mat4_translate(&tr, 0, -0.1f, -1.f);
  k64_mat4_mul(&model, &ry, &s);
  k64_mat4_mul(&s, &tr, &model);
  model = s;
  load_mtx(&l, 1, viewproj, &model, &mv);
  k64_kgfx_lights_set(&lights[1], &dl, 1, 24, 24, 32, &model);
  k64_kgfx_plights_set(&plights[1], &lights[1], pl, NPL, &mv);
  k64_kgfx_lights(&l, &lights[1]);
  k64_kgfx_vtx(&l, sphere_v[0], SEGS + 1, 0);
  for (int r = 1; r < RINGS; r++) {
    u32 cur = (u32)(r & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(&l, sphere_v[r], SEGS + 1, cur);
    for (u32 i = 0; i < SEGS; i++)
      k64_kgfx_tri2(&l, prev + i, cur + i + 1, cur + i, prev + i, prev + i + 1, cur + i + 1);
  }
  // light markers, unlit
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_CULL_BACK);
  for (int k = 0; k < NPL; k++) {
    k64_mat4_translate(&model, pl[k].pos.x, pl[k].pos.y, pl[k].pos.z);
    load_mtx(&l, 2 + k, viewproj, &model, NULL);
    k64_kgfx_vtx(&l, cube_v[k], 24, 0);
    for (u32 f = 0; f < 6; f++)
      k64_kgfx_tri2(&l, f * 4, f * 4 + 1, f * 4 + 2, f * 4, f * 4 + 2, f * 4 + 3);
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(mtx, sizeof mtx);
  k64_dcache_writeback(lights, sizeof lights);
  k64_dcache_writeback(plights, sizeof plights);
  k64_kgfx_run(&l);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  build_floor();
  build_sphere();
  build_cubes();
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(floor_v, sizeof floor_v);
  k64_dcache_writeback(sphere_v, sizeof sphere_v);
  k64_dcache_writeback(cube_v, sizeof cube_v);

  k64_mat4_t proj, view, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 1.f, 100.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 2.5f, 5.f }, (k64_vec3_t){ 0, -0.8f, -1.f }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  bool pls = true;
  u32 cpu_us = 0, rsp_us = 0, rdp_clk = 0, tris = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count(), c0 = k64_rdp_clock();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(6, 6, 12, 255) * 0x10001u, true);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
    k64_rdp_set_combine(K64_CC_SHADE);

    draw(&viewproj, frame * 0.02f, pls);
    u32 t1 = k64_count();
    u32 st = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t1);
    cpu_us = K64_US(t1 - t0);
    tris = k64_kgfx_tri_count();
    if (st) k64_printf("[44] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  44 point lights  %s", pls ? "on" : "off");
    k64_text_printf(8, 208, 0xFFE040FF, "tris %u  cpu %5u us  rsp %5u us", tris, cpu_us, rsp_us);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: toggle", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[44] frame %u point lights %s tris %u cpu %u us rsp %u us rdp %u clk\n", frame,
                 pls ? "on" : "off", tris, cpu_us, rsp_us, rdp_clk);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame & 255) == 255) pls = !pls;
  }
}
