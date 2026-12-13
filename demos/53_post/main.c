// Demo 53 — post-processing (k64/post.h, docs/POST.md): a kgfx scene (lit floor, spinning cube,
// bobbing sphere, a bright emissive block) is rendered into an offscreen buffer + Z, then the
// kpost RSP microcode filters it into the screen:
//   0 off     plain copy
//   1 grade   warm, desaturated colour grade
//   2 curve   tone curve: S-curve contrast, cool lifted shadows in blue (split toning)
//   3 edge    outlines from Z jumps
//   4 dof     depth of field, autofocus on the screen centre
//   5 bloom   RDP down x4 -> kpost bright pass + blur -> blur -> RDP up x4 -> kpost glow
//   6 motion  blend with the previous frame
//   7 all     bloom + dof + edge + grade + curve + motion
// A cycles the modes (they also advance every 128 frames). Each kpost pass is checked against
// k64_post_cpu on a few rows; log `[53] ...` with the mismatch count. Frame 0 first runs a
// full-image self-test of every mode (also the deterministic kpost profiling window).
#include <k64/k64.h>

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

static u16 *scene, *zbuf, *glow, *small0, *small1, *ref;
static u32 mismatches, checked;

static const char *const mode_name[8] = { "off", "grade", "curve", "edge", "dof", "bloom", "motion", "all" };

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

// Runs one kpost pass on the RSP and checks rows [y0, y0 + 4) against the CPU reference.
static void post(const k64_post_t *p, bool check) {
  k64_post_run(p, 0, p->h);
  k64_post_wait();
  if (!check) return;
  u32 y0 = p->h / 2;
  u32 bytes = p->w * p->h * 2;   // inputs were written by the RDP / RSP: drop stale cache lines
  k64_dcache_invalidate((void *)p->src, bytes);
  if (p->z) k64_dcache_invalidate((void *)p->z, bytes);
  if (p->prev) k64_dcache_invalidate((void *)p->prev, bytes);
  if (p->glow) k64_dcache_invalidate((void *)p->glow, bytes);
  k64_post_t q = *p;
  q.dst = ref;
  k64_post_cpu(&q, y0, y0 + 4);
  for (u32 i = y0 * p->w; i < (y0 + 4) * p->w; i++) mismatches += ref[i] != p->dst[i];
  checked += 4 * p->w;
}

static u32 hash16(const u16 *p, u32 n) {
  k64_dcache_invalidate((void *)p, n * 2);
  u32 h = 2166136261u;
  for (u32 i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
  return h;
}

// Frame-0 self-test and benchmark: one fixed scene, every mode's kpost passes back to back on the
// RSP (hashing each full output), then the same passes on the CPU over the whole image. The RSP
// part is a deterministic profiling window (POST.md "Optimisation"): the CPU part that
// follows is long, so a window that ends there holds exactly these kpost tasks.
static void bench(const k64_mat4_t *viewproj, k64_post_t *fin, k64_post_t *bp, k64_post_t *bb, u16 *out) {
  static const u32 ops[8] = { 0, K64_POST_GRADE, K64_POST_CURVE, K64_POST_EDGE, K64_POST_BLUR, K64_POST_GLOW,
                              K64_POST_MIX, K64_POST_BLUR | K64_POST_GLOW | K64_POST_GRADE | K64_POST_CURVE |
                              K64_POST_EDGE | K64_POST_MIX };
  u32 hr[8], hs0, hs1, bad = 0;
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, scene, zbuf);
  k64_rdp_clear(k64_rgba16(14, 16, 24, 255) * 0x10001u, true);
  scene_pass(viewproj, 0);
  k64_kgfx_wait();
  k64_rdp_wait_idle();
  k64_rmode_forget();
  k64_tex_tmem_forget();
  k64_dcache_invalidate(&zbuf[H / 2 * W + W / 2], 2);
  fin->focus = (s16)((zbuf[H / 2 * W + W / 2] & 0xFFFC) >> 1);
  fin->dst = out;
  fin->prev = glow;   // MIX blends with the glow buffer (fixed content after the first bloom)
  for (u32 m = 0; m < 8; m++) {
    if (m == 5 || m == 7) {
      k64_post_down4(small0, scene, W, H);
      k64_rdp_wait_idle();
      post(bp, false);
      post(bb, false);
      k64_post_up4(glow, small0, W / 4, H / 4);
      k64_rdp_wait_idle();
    }
    fin->ops = ops[m];
    post(fin, false);
    hr[m] = hash16(out, W * H);
  }
  hs1 = hash16(small1, W * H / 16);
  hs0 = hash16(small0, W * H / 16);
  k64_dcache_invalidate(scene, W * H * 2);
  k64_dcache_invalidate(zbuf, W * H * 2);
  k64_dcache_invalidate(glow, W * H * 2);
  for (u32 m = 0; m < 8; m++) {
    k64_post_t q = *fin;
    q.ops = ops[m];
    q.dst = ref;
    k64_post_cpu(&q, 0, H);
    k64_dcache_writeback(ref, W * H * 2);
    if (hash16(ref, W * H) != hr[m]) { bad |= 1u << m; }
  }
  k64_post_down4(small0, scene, W, H);   // bloom passes: RDP down x4 again, then both on the CPU
  k64_rdp_wait_idle();
  k64_post_t q = *bp;
  q.dst = ref;
  k64_post_cpu(&q, 0, q.h);
  q = *bb;
  q.src = ref;
  q.dst = ref + W * H / 16;
  k64_post_cpu(&q, 0, q.h);
  k64_dcache_writeback(ref, W * H / 8 * 2);
  if (hash16(ref, W * H / 16) != hs1) bad |= 1u << 8;
  if (hash16(ref + W * H / 16, W * H / 16) != hs0) bad |= 1u << 9;
  k64_printf("[53] self-test full image, all modes: %s (bad %x)\n", bad ? "FAIL" : "OK", bad);
  mismatches += bad != 0;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  scene = k64_mem_alloc(K64_ZONE_HEAP, W * H * 2, 64);
  glow = k64_mem_alloc(K64_ZONE_HEAP, W * H * 2, 64);
  ref = k64_mem_alloc(K64_ZONE_HEAP, W * H * 2, 64);
  small0 = k64_mem_alloc(K64_ZONE_HEAP, W * H / 8, 64);
  small1 = k64_mem_alloc(K64_ZONE_HEAP, W * H / 8, 64);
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

  k64_post_t fin = { .src = scene, .z = zbuf, .w = W, .h = H, .glow = glow, .blur_k = 24, .edge_thr = 40,
                     .edge_k = 400, .mix = 20000 };
  k64_post_grade_set(&fin, 0.45f, 1.15f, 0.02f, 0xFFE0B8FF);
  k64_post_curve_set(&fin, 3, 0.22f, 0.76f, 1.f);
  k64_post_curve_set(&fin, 4, 0.40f, 0.74f, 0.94f);
  k64_post_t bp = { .ops = K64_POST_BLUR | K64_POST_BRIGHT, .src = small0, .dst = small1, .w = W / 4, .h = H / 4,
                    .blur_base = 32767, .bright_thr = 170, .bright_gain = 640 };
  k64_post_t bb = { .ops = K64_POST_BLUR, .src = small1, .dst = small0, .w = W / 4, .h = H / 4, .blur_base = 32767 };

  bench(&viewproj, &fin, &bp, &bb, k64_mem_alloc(K64_ZONE_HEAP, W * H * 2, 64));

  u32 mode = 0, post_us = 0, rdp_clk = 0;
  const u16 *last = NULL;
  for (u32 frame = 0;; frame++) {
    float ang = frame * 0.03f;
    bool check = (frame & 15) == 0;
    k64_pad_poll_start();
    u32 c0 = k64_rdp_clock();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, scene, zbuf);
    k64_rdp_clear(k64_rgba16(14, 16, 24, 255) * 0x10001u, true);
    scene_pass(&viewproj, ang);
    u32 st = k64_kgfx_wait();
    k64_rdp_wait_idle();
    k64_rmode_forget();
    k64_tex_tmem_forget();
    if (st) k64_printf("[53] kgfx status %x\n", st);

    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count();
    bool bloom = mode == 5 || mode == 7;
    if (bloom) {
      k64_post_down4(small0, scene, W, H);
      k64_rdp_wait_idle();
      post(&bp, check);
      post(&bb, check);
      k64_post_up4(glow, small0, W / 4, H / 4);
      k64_rdp_wait_idle();
    }
    static const u32 ops[8] = { 0, K64_POST_GRADE, K64_POST_CURVE, K64_POST_EDGE, K64_POST_BLUR, K64_POST_GLOW,
                                K64_POST_MIX, K64_POST_BLUR | K64_POST_GLOW | K64_POST_GRADE | K64_POST_CURVE |
                                K64_POST_EDGE | K64_POST_MIX };
    fin.ops = ops[mode];
    if ((fin.ops & K64_POST_MIX) && !last) fin.ops &= ~K64_POST_MIX;
    fin.dst = fb->pixels;
    fin.prev = last;
    k64_dcache_invalidate(&zbuf[H / 2 * W + W / 2], 2);
    fin.focus = (s16)((zbuf[H / 2 * W + W / 2] & 0xFFFC) >> 1);   // autofocus: what the centre shows
    post(&fin, check);
    post_us = K64_US(k64_count() - t0);
    last = fb->pixels;

    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  53 post: %u %s", mode, mode_name[mode]);
    k64_text_printf(8, 208, 0xFFE040FF, "post %5u us  rsp==cpu %s", post_us, mismatches ? "FAIL" : "ok");
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: next", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 127) == 127 || (frame & 127) == 16)
      k64_printf("[53] frame %u mode %s post %u us rdp %u clk mismatch %u/%u\n", frame, mode_name[mode], post_us,
                 rdp_clk, mismatches, checked);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame & 127) == 127) mode = (mode + 1) % 8;
  }
}
