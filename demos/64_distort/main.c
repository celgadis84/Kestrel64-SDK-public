// Demo 64 — screen distortion (k64/fx/distort.h): the demo 53 scene (lit floor, spinning cube,
// bobbing sphere, a bright block) is rendered into an offscreen buffer, then the RDP draws it
// into the screen as cells that each sample it at their own offset:
//   0 off     plain copy (all cells whole-pixel: copy mode)
//   1 haze    heat shimmer rising over the lower half (rows sway on a moving wave)
//   2 shock   a blast ring growing from the block, restarting every 64 frames
//   3 both    haze + two shock rings
// A cycles the modes (they also advance every 192 frames). Frame 0 self-test (CPU readback):
// zero offsets copy the scene exactly, a whole-pixel offset (+3, -2) moves it exactly (inside
// the clamped border), a half-pixel offset averages neighbours. Log `[64] ...`.
#include <k64/k64.h>
#include <k64/fx/distort.h>

#define UNIT  256
#define GRID  16
#define SEGS  15
#define RINGS 11
#define W     320
#define H     240

static k64_vtx_t floor_v[GRID][GRID] K64_ALIGN(16);
static k64_vtx_t sphere_v[RINGS][SEGS + 1] K64_ALIGN(16);
static k64_vtx_t cube_v[24] K64_ALIGN(16);
static k64_vtx_t lamp_v[24] K64_ALIGN(16);
static k64_mtxfx_t mtx[4] K64_ALIGN(16);
static k64_kgfx_lights_t lights[3] K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[512] K64_ALIGN(16);
static u64 rdp_cmds[2 * K64_RMODE_CMDS] K64_ALIGN(16);


static void build_floor(void) {
  for (int z = 0; z < GRID; z++)
    for (int x = 0; x < GRID; x++) {
      u8 g = (u8)(150 + 40 * ((x + z) & 1));
      float wx = (x * 2 - (GRID - 1)) / 4.f, wz = (z * 2 - (GRID - 1)) / 4.f;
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

static void build_cube(k64_vtx_t *v, u8 r, u8 g, u8 b) {
  static const s8 corner[8][3] = { {-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1}, {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1} };
  static const u8 face[6][4] = { {0,3,2,1}, {4,5,6,7}, {0,1,5,4}, {3,7,6,2}, {0,4,7,3}, {1,2,6,5} };
  for (int f = 0; f < 6; f++) {
    const s8 *a = corner[face[f][0]], *b0 = corner[face[f][1]], *c = corner[face[f][2]];
    k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross((k64_vec3_t){ b0[0] - a[0], b0[1] - a[1], b0[2] - a[2] },
                                                     (k64_vec3_t){ c[0] - a[0], c[1] - a[1], c[2] - a[2] }));
    for (int k = 0; k < 4; k++) {
      const s8 *p = corner[face[f][k]];
      v[f * 4 + k] = (k64_vtx_t){ (s16)(p[0] * UNIT), (s16)(p[1] * UNIT), (s16)(p[2] * UNIT),
                                  k64_kgfx_pack_normal(n.x, n.y, n.z), r, g, b, 255, 0, 0 };
    }
  }
}

static void load_mtx(k64_kgfx_list_t *l, u32 o, const k64_mat4_t *viewproj, const k64_mat4_t *model) {
  k64_mat4_t mvp, sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&mvp, viewproj, model);
  k64_mat4_mul(&m, &mvp, &sc);
  k64_mtx_to_fixed(&mtx[o], &m);
  k64_kgfx_mtx(l, &mtx[o]);
}

static void draw_cube(k64_kgfx_list_t *l, const k64_vtx_t *v) {
  k64_kgfx_vtx(l, v, 24, 0);
  for (u32 f = 0; f < 6; f++) k64_kgfx_tri2(l, f * 4, f * 4 + 1, f * 4 + 2, f * 4, f * 4 + 2, f * 4 + 3);
}

static void scene_pass(const k64_mat4_t *viewproj, float ang) {
  k64_mat4_t a, b, c, model;
  k64_kgfx_light_t dl = { k64_vec3_normalize((k64_vec3_t){ 0.5f, 1.f, 0.4f }), 220, 215, 200 };
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  u32 n = k64_rmode_cmds(rdp_cmds, K64_RM_GOURAUD, 0);
  k64_kgfx_rdp(&l, rdp_cmds, n * 8);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING);
  // floor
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
  // fast spinning cube (near, left)
  k64_mat4_rotate_y(&a, ang * 2.4f);
  k64_mat4_rotate_x(&b, ang * 1.5f);
  k64_mat4_mul(&c, &a, &b);
  k64_mat4_scale(&a, 0.32f, 0.32f, 0.32f);
  k64_mat4_mul(&b, &c, &a);
  k64_mat4_translate(&a, -0.8f, -0.3f, 1.0f);
  k64_mat4_mul(&model, &a, &b);
  load_mtx(&l, 1, viewproj, &model);
  k64_kgfx_lights_set(&lights[1], &dl, 1, 40, 40, 55, &model);
  k64_kgfx_lights(&l, &lights[1]);
  draw_cube(&l, cube_v);
  // bobbing sphere (middle)
  k64_mat4_scale(&a, 0.4f, 0.4f, 0.4f);
  k64_mat4_translate(&b, 0.5f, -0.3f + 0.3f * k64_sinf(ang * 1.7f), 0.f);
  k64_mat4_mul(&model, &b, &a);
  load_mtx(&l, 2, viewproj, &model);
  k64_kgfx_lights_set(&lights[2], &dl, 1, 40, 40, 55, &model);
  k64_kgfx_lights(&l, &lights[2]);
  for (int r = 0; r < RINGS; r++) {
    u32 cur = (u32)(r & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(&l, sphere_v[r], SEGS + 1, cur);
    if (r)
      for (u32 i = 0; i < SEGS; i++)
        k64_kgfx_tri2(&l, prev + i, cur + i + 1, cur + i, prev + i, prev + i + 1, cur + i + 1);
  }
  // emissive lamp (far, unlit, near white): what bloom picks up
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_CULL_BACK);
  k64_mat4_rotate_y(&a, ang * 0.7f);
  k64_mat4_scale(&b, 0.25f, 0.25f, 0.25f);
  k64_mat4_mul(&c, &a, &b);
  k64_mat4_translate(&a, 0.2f, 0.2f, -2.2f);
  k64_mat4_mul(&model, &a, &c);
  load_mtx(&l, 3, viewproj, &model);
  draw_cube(&l, lamp_v);
  k64_kgfx_end(&l);
  k64_dcache_writeback(rdp_cmds, n * 8);
  k64_dcache_writeback(mtx, sizeof mtx);
  k64_dcache_writeback(lights, sizeof lights);
  k64_kgfx_run(&l);
}


#define CW 16
#define CH 4
#define COLS (W / CW)
#define ROWS (H / CH)

static u16 *scene, *zbuf, *out;
static k64_distort_off_t off[COLS * ROWS];
static const char *const mode_name[4] = { "off", "haze", "shock", "both" };

static u32 rgb(u16 p) { return p >> 1; }   // drop alpha

// Frame-0 self-test: distort a fixed scene with fixed offsets, read back, compare.
static void self_test(const k64_mat4_t *viewproj) {
  u32 bad = 0;
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, scene, zbuf);
  k64_rdp_clear(k64_rgba16(14, 16, 24, 255) * 0x10001u, true);
  scene_pass(viewproj, 0.7f);
  k64_kgfx_wait();
  k64_rdp_wait_idle();
  k64_rmode_forget();
  k64_tex_tmem_forget();
  k64_dcache_invalidate(scene, W * H * 2);
  // 1: zero offsets = copy
  k64_distort_clear(off, COLS, ROWS);
  k64_distort_grid(out, scene, W, H, CW, CH, off);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(out, W * H * 2);
  for (u32 i = 0; i < W * H; i++) if (rgb(out[i]) != rgb(scene[i])) { bad |= 1; break; }
  // 2: whole pixels (+3, -2) everywhere: out(x, y) = scene(x + 3, y - 2) inside the border
  for (u32 i = 0; i < COLS * ROWS; i++) off[i] = (k64_distort_off_t){ 3 * 32, -2 * 32 };
  k64_distort_grid(out, scene, W, H, CW, CH, off);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(out, W * H * 2);
  for (u32 y = 2; y < H; y++)
    for (u32 x = 0; x < W - 3; x++)
      if (rgb(out[y * W + x]) != rgb(scene[(y - 2) * W + x + 3])) { bad |= 2; y = H; break; }
  // 3: half a pixel right on one cell row: each channel between its two neighbours
  k64_distort_clear(off, COLS, ROWS);
  for (u32 c = 0; c < COLS; c++) off[30 * COLS + c].dx = 16;
  k64_distort_grid(out, scene, W, H, CW, CH, off);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(out, W * H * 2);
  for (u32 y = 30 * CH; y < 31 * CH; y++)
    for (u32 x = 0; x < W - 1; x++) {
      u16 a = scene[y * W + x], b = scene[y * W + x + 1], o = out[y * W + x];
      for (int s = 1; s < 16; s += 5) {
        int ca = (a >> s) & 31, cb = (b >> s) & 31, co = (o >> s) & 31;
        int lo = ca < cb ? ca : cb, hi = ca < cb ? cb : ca;
        if (co < lo - 1 || co > hi + 1) { bad |= 4; y = H; x = W; break; }
      }
    }
  // rows outside the distorted one are untouched
  for (u32 i = 0; i < 30 * CH * W; i++) if (rgb(out[i]) != rgb(scene[i])) { bad |= 8; break; }
  // 4: in place (only the shifted cells redrawn) = the whole frame redrawn, for a mix of whole
  // and sub-pixel offsets
  k64_distort_clear(off, COLS, ROWS);
  k64_distort_add_shock(off, COLS, ROWS, CW, CH, W * 0.4f, H * 0.5f, 50.f, 14.f, 7.f);
  for (u32 c = 3; c < 9; c++) off[2 * COLS + c] = (k64_distort_off_t){ -2 * 32, 1 * 32 };
  k64_distort_grid(out, scene, W, H, CW, CH, off);
  k64_distort_apply(scene, zbuf, W, H, CW, CH, off);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(out, W * H * 2);
  k64_dcache_invalidate(scene, W * H * 2);
  for (u32 i = 0; i < W * H; i++) if (out[i] != scene[i]) { bad |= 16; break; }
  k64_distort_clear(off, COLS, ROWS);
  if (k64_distort_apply(scene, zbuf, W, H, CW, CH, off)) bad |= 32;   // nothing to do
  k64_printf("[64] self-test copy / whole px / half px / untouched / in place: %s (bad %x)\n",
             bad ? "FAIL" : "OK", bad);
}

// screen position of a world point
static bool project(const k64_mat4_t *m, float x, float y, float z, float *sx, float *sy) {
  float cx = m->m[0][0] * x + m->m[1][0] * y + m->m[2][0] * z + m->m[3][0];
  float cy = m->m[0][1] * x + m->m[1][1] * y + m->m[2][1] * z + m->m[3][1];
  float cw = m->m[0][3] * x + m->m[1][3] * y + m->m[2][3] * z + m->m[3][3];
  if (cw <= 0.01f) return false;
  *sx = (cx / cw * 0.5f + 0.5f) * W;
  *sy = (0.5f - cy / cw * 0.5f) * H;
  return true;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  scene = k64_mem_alloc(K64_ZONE_HEAP, W * H * 2, 64);
  out = k64_mem_alloc(K64_ZONE_HEAP, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  build_floor();
  build_sphere();
  build_cube(cube_v, 230, 120, 60);
  build_cube(lamp_v, 255, 250, 220);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(floor_v, sizeof floor_v);
  k64_dcache_writeback(sphere_v, sizeof sphere_v);
  k64_dcache_writeback(cube_v, sizeof cube_v);
  k64_dcache_writeback(lamp_v, sizeof lamp_v);

  k64_mat4_t proj, view, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, (float)W / H, 1.f, 100.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 1.2f, 3.6f }, (k64_vec3_t){ 0, -0.5f, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  self_test(&viewproj);

  u32 mode = 1, rdp_clk = 0, dist_clk = 0;
  for (u32 frame = 0;; frame++) {
    float ang = frame * 0.03f;
    k64_pad_poll_start();
    u32 c0 = k64_rdp_clock();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(14, 16, 24, 255) * 0x10001u, true);
    scene_pass(&viewproj, ang);
    u32 st = k64_kgfx_wait();
    k64_rdp_wait_idle();
    k64_rmode_forget();
    k64_tex_tmem_forget();
    if (st) k64_printf("[64] kgfx status %x\n", st);

    k64_distort_clear(off, COLS, ROWS);
    if (mode == 1 || mode == 3)
      k64_distort_add_haze(off, COLS, ROWS, CW, CH, H / 2, H, 1.6f, 22.f, frame * 0.21f);
    if (mode >= 2) {
      float bx, by;
      if (project(&viewproj, 0.2f, 0.2f, -2.2f, &bx, &by)) {
        float r = (frame & 63) * 3.2f, fade = 1.f - (frame & 63) / 64.f;
        k64_distort_add_shock(off, COLS, ROWS, CW, CH, bx, by, r, 14.f, 7.f * fade);
        if (mode == 3) {
          float r2 = ((frame + 32) & 63) * 3.2f, f2 = 1.f - ((frame + 32) & 63) / 64.f;
          k64_distort_add_shock(off, COLS, ROWS, CW, CH, W * 0.25f, H * 0.7f, r2, 10.f, 5.f * f2);
        }
      }
    }
    u32 d0 = k64_rdp_clock();
    k64_distort_apply(fb->pixels, scene, W, H, CW, CH, off);   // scene: scratch
    k64_rdp_wait_idle();
    dist_clk = (k64_rdp_clock() - d0) & 0xFFFFFF;

    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  64 distort: %u %s", mode, mode_name[mode]);
    k64_text_printf(8, 208, 0xFFE040FF, "distort %6u clk", dist_clk);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: next", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 191) == 100)
      k64_printf("[64] frame %u mode %s distort %u clk rdp %u clk\n", frame, mode_name[mode], dist_clk, rdp_clk);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame % 192) == 191) mode = (mode + 1) % 4;
  }
}
