// Demo 65 — planar reflections (k64/fx/mirror.h): the demo 53 scene (lit floor, spinning cube,
// bobbing sphere, emissive lamp cube) drawn a second time from the camera mirrored in the floor
// plane into a small image, then laid on the floor as a translucent Fresnel layer (CPU
// triangles, a TMEM load per 32x32-texel screen tile, z-tested so the objects hide their own
// reflection).
//
// Modes (A cycles, also every 192 frames): off, polished floor (160x120, f0 0.35), water tint
// (160x120, blue, f0 0.3), low res (80x60). HUD: RDP clocks of the reflection pass and of the
// layer, triangles. Frame-0 self-test: reflection matrix (involution, plane points fixed) and the
// layer's texture mapping (a gradient image laid on a screen-filling plane at alpha 1 must come
// back at every pixel within the bilinear step).
#include <k64/k64.h>
#include <k64/fx/mirror.h>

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

// mirror: the reflection pass (no floor, front faces culled: the mirror flips the winding)
static void scene_pass(const k64_mat4_t *viewproj, float ang, const k64_viewport_t *view, bool mirror) {
  k64_mat4_t a, b, c, model;
  k64_kgfx_light_t dl = { k64_vec3_normalize((k64_vec3_t){ 0.5f, 1.f, 0.4f }), 220, 215, 200 };
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, view);
  u32 n = k64_rmode_cmds(rdp_cmds, K64_RM_GOURAUD, 0);
  k64_kgfx_rdp(&l, rdp_cmds, n * 8);
  u32 cull = mirror ? K64_KGFX_CULL_FRONT : K64_KGFX_CULL_BACK;
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, cull | K64_KGFX_LIGHTING);
  // floor
  k64_mat4_translate(&model, 0, -1.f, 0);
  load_mtx(&l, 0, viewproj, &model);
  k64_kgfx_lights_set(&lights[0], &dl, 1, 40, 40, 55, &model);
  k64_kgfx_lights(&l, &lights[0]);
  k64_kgfx_vtx(&l, floor_v[0], GRID, 0);
  for (int z = 1; z < GRID && !mirror; z++) {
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
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, cull);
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

#define FLOOR_Y   -1.f
#define FLOOR_E   ((GRID - 1) / 4.f)

static u16 *zbuf;
static k64_mirror_t mir, mir_lo;
static const char *const mode_name[4] = { "off", "polished", "water", "low res" };

static void wait_rdp(void) {
  u32 st = k64_kgfx_wait();
  k64_rdp_wait_idle();
  k64_rmode_forget();
  k64_tex_tmem_forget();
  if (st) k64_printf("[65] kgfx status %x\n", st);
}

static int ch5(u16 p, int s) { return (p >> s) & 31; }

// Frame-0 self-test.
static void self_test(const k64_mat4_t *viewproj, k64_vec3_t eye, u16 *fb) {
  u32 bad = 0;
  // 1: reflection: R R = I, a plane point stays, a point above goes as far below
  k64_mat4_t r, rr;
  k64_vec3_t n = k64_vec3_normalize((k64_vec3_t){ 0.3f, 0.9f, -0.2f });
  k64_mirror_reflect(&r, n, 0.7f);
  k64_mat4_mul(&rr, &r, &r);
  for (int c = 0; c < 4; c++)
    for (int k = 0; k < 4; k++)
      if (k64_fabsf(rr.m[c][k] - (c == k ? 1.f : 0.f)) > 1e-4f) bad |= 1;
  k64_vec3_t p = k64_vec3_scale(n, 0.7f + 0.5f);
  float y[3];
  for (int k = 0; k < 3; k++) y[k] = r.m[0][k] * p.x + r.m[1][k] * p.y + r.m[2][k] * p.z + r.m[3][k];
  if (k64_fabsf(y[0] * n.x + y[1] * n.y + y[2] * n.z - (0.7f - 0.5f)) > 1e-4f) bad |= 1;
  // 2: mapping: gradient reflection image, a plane facing the camera covering the screen,
  // alpha 1, no tint: frame pixel = image at its position >> 1 (bilinear: between neighbours)
  u32 rw = mir.tex.width, rh = mir.tex.height;
  u16 *img = K64_KSEG1(mir.color);
  for (u32 j = 0; j < rh; j++)
    for (u32 i = 0; i < rw; i++)
      img[j * rw + i] = (u16)(((i * 31 / (rw - 1)) << 11) | ((j * 31 / (rh - 1)) << 6) | (((i + j) & 7) << 1) | 1);
  k64_vec3_t f = k64_vec3_normalize(k64_vec3_sub((k64_vec3_t){ 0, -0.5f, 0 }, eye));
  k64_vec3_t ax = k64_vec3_normalize(k64_vec3_cross(f, (k64_vec3_t){ 0, 1, 0 }));
  k64_vec3_t ay = k64_vec3_cross(ax, f), o = k64_vec3_add(eye, k64_vec3_scale(f, 3.f));
  k64_vec3_t q[4] = {
    k64_vec3_add(o, k64_vec3_add(k64_vec3_scale(ax, -20.f), k64_vec3_scale(ay, -20.f))),
    k64_vec3_add(o, k64_vec3_add(k64_vec3_scale(ax, 20.f), k64_vec3_scale(ay, -20.f))),
    k64_vec3_add(o, k64_vec3_add(k64_vec3_scale(ax, 20.f), k64_vec3_scale(ay, 20.f))),
    k64_vec3_add(o, k64_vec3_add(k64_vec3_scale(ax, -20.f), k64_vec3_scale(ay, 20.f))) };
  mir.n = k64_vec3_scale(f, -1.f);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb, zbuf);
  k64_rdp_clear(0, true);
  k64_mirror_draw(&mir, viewproj, eye, q, 4, 1.f, 1.f, 255, 255, 255);
  k64_rdp_wait_idle();
  k64_tex_tmem_forget();
  k64_dcache_invalidate(fb, W * H * 2);
  u32 worst = 0;
  for (u32 yy = 1; yy < H - 1; yy++)
    for (u32 x = 1; x < W - 1; x++) {
      u16 o2 = fb[yy * W + x];
      for (int s = 11; s >= 6; s -= 5) {
        int lo = 31, hi = 0;
        for (int dj = -1; dj <= 1; dj++)
          for (int di = -1; di <= 1; di++) {
            int ii = ((int)x + di) >> 1, jj = ((int)yy + dj) >> 1;
            if (ii >= (int)rw) ii = rw - 1;
            if (jj >= (int)rh) jj = rh - 1;
            int v = ch5(img[jj * rw + ii], s);
            if (v < lo) lo = v;
            if (v > hi) hi = v;
          }
        int v = ch5(o2, s), e = v < lo ? lo - v : v > hi ? v - hi : 0;
        if ((u32)e > worst) worst = (u32)e;
      }
    }
  if (worst > 1) bad |= 2;
  k64_printf("[65] self-test reflect / mapping (worst %u, tris %u): %s (bad %x)\n", worst, mir.tris,
             bad ? "FAIL" : "OK", bad);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_mirror_init(&mir, W, H, 1);
  k64_mirror_init(&mir_lo, W, H, 2);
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
  k64_vec3_t eye = { 0, 1.2f, 3.6f };
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, (float)W / H, 1.f, 100.f);
  k64_mat4_lookat(&view, eye, (k64_vec3_t){ 0, -0.5f, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  {
    const k64_surface_t *fb = k64_display_acquire();
    self_test(&viewproj, eye, fb->pixels);
    k64_display_show(fb);
  }

  const k64_vec3_t floor_q[4] = { { -FLOOR_E, FLOOR_Y, -FLOOR_E }, { FLOOR_E, FLOOR_Y, -FLOOR_E },
                                  { FLOOR_E, FLOOR_Y, FLOOR_E }, { -FLOOR_E, FLOOR_Y, FLOOR_E } };
  const u32 clear = k64_rgba16(14, 16, 24, 255) * 0x10001u;
  u32 mode = 1, rdp_clk = 0, pass_clk = 0, lay_clk = 0, tris = 0;
  for (u32 frame = 0;; frame++) {
    float ang = frame * 0.03f;
    k64_pad_poll_start();
    u32 c0 = k64_rdp_clock();
    k64_mirror_t *m = mode == 3 ? &mir_lo : &mir;
    if (mode) {
      k64_mirror_begin(m, &viewproj, (k64_vec3_t){ 0, 1, 0 }, FLOOR_Y, clear);
      scene_pass(&m->viewproj, ang, &m->vp, true);
      wait_rdp();
      pass_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    }
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, zbuf);
    k64_rdp_clear(clear, true);
    scene_pass(&viewproj, ang, &vp, false);
    wait_rdp();
    if (mode) {
      u32 d0 = k64_rdp_clock();
      if (mode == 2) k64_mirror_draw(m, &viewproj, eye, floor_q, 4, 0.3f, 0.9f, 120, 170, 255);
      else k64_mirror_draw(m, &viewproj, eye, floor_q, 4, 0.35f, 0.95f, 255, 255, 255);
      k64_rdp_wait_idle();
      k64_tex_tmem_forget();
      lay_clk = (k64_rdp_clock() - d0) & 0xFFFFFF;
      tris = m->tris;
    } else {
      pass_clk = lay_clk = tris = 0;
    }

    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  65 mirror: %u %s", mode, mode_name[mode]);
    k64_text_printf(8, 196, 0xFFE040FF, "pass %6u clk  layer %6u clk", pass_clk, lay_clk);
    k64_text_printf(8, 208, 0xFFE040FF, "layer tris %u", tris);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: next", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 191) == 100)
      k64_printf("[65] frame %u mode %s pass %u layer %u clk tris %u rdp %u clk\n", frame, mode_name[mode],
                 pass_clk, lay_clk, tris, rdp_clk);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame % 192) == 191) mode = (mode + 1) % 4;
  }
}
