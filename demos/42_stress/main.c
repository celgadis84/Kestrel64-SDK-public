// Demo 42 — stress test: how many models per RDP cycle type (docs/RDP-MODES.md).
//
//   A / B           add / remove a model (hold to repeat)
//   D-pad left/right  shape: cube, sphere, torus, cylinder      D-pad up/down: rows of the mesh
//   L / R           RDP mode: 1CYC FLAT, 1CYC GOURAUD, 1CYC TEXTURE, 2CYC FOG, MIXED
//   Z               freeze the animation        START   reset
//
// MIXED picks the mode per model from its size on screen (k64_rmode_select): small / far models
// in FLAT (1-cycle PRIM colour, no Z, painter's order), mid size Gouraud, big textured, drawn as one
// batch per mode (k64_rmode_batch). Models spread over a grid, layer by layer into the depth.
// Without any input it cycles the modes by itself (attract) and logs the averages over ISViewer.
// L+R together: benchmark. Fixed scene (96 spheres, 10 rows, animation stopped at the same time),
// each mode for BENCH_WARM + BENCH_N frames, averages of the last BENCH_N shown as a table that
// stays on screen until the next button press (and logged). Meant for photos on real hardware.
// HUD: models, triangles drawn, fps, CPU = building the list, RSP = kgfx run (it is held up
// by the RDP FIFO), RDP = pipeline busy time of the 3D part (the emulator's model, not HW).
#include <k64/k64.h>
#include "../common/shapes.h"

#define W 320
#define H 240
#define MAXOBJ 192
#define START_OBJ 24
#define FOCAL (0.5f * H / 0.4663f)            // fovy 50 degrees
#define OBJ_SCALE 0.55f

enum { S_FLAT, S_GOURAUD, S_TEX, S_FOG, S_MIXED, S_COUNT };
static const char *const smode_name[S_COUNT] = { "1CYC FLAT", "1CYC GOURAUD", "1CYC TEXTURE", "2CYC FOG", "MIXED" };
static const k64_rmode_t rm_of[S_COUNT] = { K64_RM_FLAT, K64_RM_GOURAUD, K64_RM_TEX, K64_RM_2C, K64_RM_FLAT };

static k64_kgfx_mtxlights_t inst[MAXOBJ] K64_ALIGN(16);
static k64_mtxfx_t fmtx[MAXOBJ] K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[2048] K64_ALIGN(16);
static u64 flat_cmds[MAXOBJ * 2] K64_ALIGN(16);   // one SET_PRIM_COLOR per object, 16-byte slots
static u64 mode_cmds[K64_RM_COUNT][K64_RMODE_CMDS] K64_ALIGN(16);

static k64_mat4_t proj, view, viewproj, unit;
static k64_mat4_t model[MAXOBJ], rot[MAXOBJ];
static float depth[MAXOBJ];
static u8 omode[MAXOBJ];
static u16 order[MAXOBJ];
static const u8 pal[8][3] = { {235,90,80}, {80,170,240}, {240,200,70}, {190,100,230}, {90,220,170}, {235,235,235}, {240,140,60}, {120,200,90} };
static const k64_kgfx_light_t lt[2] = { { { -0.5f, 0.7f, 0.6f }, 255, 230, 190 }, { { 0.9f, -0.2f, -0.3f }, 40, 70, 170 } };
static const k64_vec3_t eye = { 0, 0, 14.f };
#define BENCH_WARM 10
#define BENCH_N 60
#define BENCH_OBJ 96
#define BENCH_T 1.0f
enum { B_FRAME, B_CPU, B_RSP, B_RDP, B_TRI, B_COUNT };
static u32 bres[S_COUNT][B_COUNT];
#define BG_RGBA 0x232D46FFu
#define BG16 (k64_rgba16(0x23, 0x2D, 0x46, 255) * 0x10001u)

static void scene_update(u32 n, float t) {
  for (u32 i = 0; i < n; i++) {
    u32 col = i % 8, row = (i / 8) % 4, layer = i / 32;
    float x = ((float)col - 3.5f) * 2.2f + 0.3f * k64_sinf(t * 0.8f + (float)i);
    float y = ((float)row - 1.5f) * 2.2f + 0.3f * k64_cosf(t * 0.7f + (float)i * 1.7f);
    float z = 3.f - (float)layer * 3.f + 0.8f * k64_sinf(t + (float)i * 0.9f);
    k64_mat4_t ry, rx, tr, sc, a;
    k64_mat4_rotate_y(&ry, t * (0.6f + 0.05f * (float)(i % 7)));
    k64_mat4_rotate_x(&rx, 0.5f + 0.2f * (float)(i % 3));
    k64_mat4_mul(&rot[i], &rx, &ry);
    k64_mat4_scale(&sc, OBJ_SCALE, OBJ_SCALE, OBJ_SCALE);
    k64_mat4_translate(&tr, x, y, z);
    k64_mat4_mul(&a, &rot[i], &sc);
    k64_mat4_mul(&model[i], &tr, &a);
    depth[i] = eye.z - z;
  }
}

static void mvp_fixed(k64_mtxfx_t *out, const k64_mat4_t *mdl) {
  k64_mat4_t a, m;
  k64_mat4_mul(&a, &viewproj, mdl);
  k64_mat4_mul(&m, &a, &unit);
  k64_mtx_to_fixed(out, &m);
}

static u32 repeat(u32 *cnt, bool held) {            // 1 on the press, then every 2 frames after 16
  if (!held) { *cnt = 0; return 0; }
  u32 c = (*cnt)++;
  return c == 0 || (c > 16 && !(c & 1));
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_mat4_perspective(&proj, 50.f * K64_PI / 180.f, (float)W / H, 1.f, 80.f);
  k64_mat4_lookat(&view, eye, (k64_vec3_t){ 0, 0, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);
  k64_mat4_scale(&unit, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  tex_build();
  k64_tex_t tex1 = g_tex;
  tex1.levels = 1;
  int shape = SHAPE_SPHERE;
  u32 rows = 10;
  shape_build(shape, rows);

  const k64_rmode_policy_t policy = { 11.5f, 9.5f };
  u32 n = 96, mode = S_FLAT, frozen = 0, cnt_a = 0, cnt_b = 0;
  bool attract = true;
  float t = 0;
  u32 acc_n = 0, acc_cpu = 0, acc_rsp = 0, acc_rdp = 0, acc_tri = 0;
  u32 tris = 0, cpu_us = 0, rsp_us = 0, rdp_us = 0, fps = 0, last = k64_count(), fr_acc = 0, fr_n = 0;
  u32 mix[K64_RM_COUNT] = { 0 };
  bool bench = false, bdone = false;
  u32 bmode = 0, bframe = 0, bsum[B_COUNT] = { 0 };
  for (u32 frame = 0;; frame++) {
    u32 now = k64_count();
    u32 dt_us = K64_US(now - last);
    fr_acc += now - last; last = now;
    if (++fr_n == 16) { u32 us = K64_US(fr_acc); fps = us ? 16000000u / us : 0; fr_acc = fr_n = 0; }

    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    if (attract) { mode = (frame / 40) % S_COUNT; n = 96; }
    if (bench) { mode = bmode; n = BENCH_OBJ; t = BENCH_T; }
    else if (!frozen) t += 0.025f;
    scene_update(n, t);

    bool z = mode != S_FLAT;
    for (u32 i = 0; i < n; i++) {
      float r = k64_rmode_screen_radius(OBJ_SCALE, depth[i], FOCAL);
      omode[i] = mode == S_MIXED ? (u8)k64_rmode_select(&policy, r) : (u8)rm_of[mode];
    }
    k64_rmode_batches_t bt;
    k64_rmode_batch(&bt, order, depth, omode, n);
    for (u32 m = 0; m < K64_RM_COUNT; m++) mix[m] = bt.count[m];

    u32 t0 = k64_count();
    k64_rdp_wait_idle();
    u32 pb0 = DPC_PIPEBUSY & 0xFFFFFF;
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, z ? zbuf : NULL);
    k64_rdp_clear(BG16, z);
    if (bt.count[K64_RM_TEX] || bt.count[K64_RM_2C]) {
      k64_rdp_set_other_modes(k64_rmode_cfg(K64_RM_TEX)->om);
      k64_rdp_set_combine(k64_rmode_cfg(K64_RM_TEX)->cc);
      k64_rdp_load_tex(0, 0, &tex1, K64_TEX_WRAP, K64_TEX_WRAP);
    }
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    static const k64_rmode_t sequence[4] = { K64_RM_FLAT, K64_RM_GOURAUD, K64_RM_TEX, K64_RM_2C };
    for (u32 s = 0; s < 4; s++) {
      k64_rmode_t rm = sequence[s];
      if (!bt.count[rm]) continue;
      k64_rmode_kgfx(&l, mode_cmds[rm], rm, 0, K64_KGFX_CULL_BACK | (rm == K64_RM_FLAT ? 0 : K64_KGFX_LIGHTING), BG_RGBA, 12, 30);
      for (u32 k = 0; k < bt.count[rm]; k++) {
        u32 o = order[bt.first[rm] + k];
        if (rm == K64_RM_FLAT) {
          float kk = 1.1f - 0.025f * depth[o];                  // flat colour, darker with distance
          u32 colr = k64_flat_color_lit(pal[o % 8][0], pal[o % 8][1], pal[o % 8][2], kk < 0.3f ? 0.3f : kk);
          k64_rmode_flat_cmds(&flat_cmds[o * 2], colr);
          k64_kgfx_rdp(&l, &flat_cmds[o * 2], 8);
          mvp_fixed(&fmtx[o], &model[o]);
          k64_kgfx_mtx(&l, &fmtx[o]);
        } else {
          mvp_fixed(&inst[o].mtx, &model[o]);
          k64_kgfx_lights_set(&inst[o].lights, lt, 2, 36, 36, 48, &rot[o]);
          k64_kgfx_mtx_lights(&l, &inst[o]);
        }
        k64_kgfx_call(&l, g_shape.list);
      }
    }
    k64_kgfx_end(&l);
    k64_dcache_writeback(flat_cmds, n * 16);
    k64_dcache_writeback(fmtx, n * sizeof fmtx[0]);
    k64_dcache_writeback(inst, n * sizeof inst[0]);
    u32 t1 = k64_count();
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t1);
    tris = k64_kgfx_tri_count();
    k64_rmode_forget();
    cpu_us = K64_US(t1 - t0);
    k64_rdp_wait_idle();
    rdp_us = (((DPC_PIPEBUSY & 0xFFFFFF) - pb0) & 0xFFFFFF) * 2 / 125;     // 62.5 MHz GCLK
    if (st) k64_printf("[42] kgfx status %x\n", st);
    if (attract && (frame % 40) >= 20) { acc_n++; acc_cpu += cpu_us; acc_rsp += rsp_us; acc_rdp += rdp_us; acc_tri += tris; }
    if (bench) {                                                   // the frame time is the previous frame's
      if (bframe >= BENCH_WARM) {
        bsum[B_FRAME] += dt_us; bsum[B_CPU] += cpu_us; bsum[B_RSP] += rsp_us; bsum[B_RDP] += rdp_us; bsum[B_TRI] += tris;
      }
      if (++bframe == BENCH_WARM + BENCH_N) {
        for (u32 k = 0; k < B_COUNT; k++) { bres[bmode][k] = bsum[k] / BENCH_N; bsum[k] = 0; }
        k64_printf("[42] bench %-12s frame %6u us  cpu %5u rsp %6u rdp %6u us  tris %5u\n", smode_name[bmode], bres[bmode][B_FRAME],
                   bres[bmode][B_CPU], bres[bmode][B_RSP], bres[bmode][B_RDP], bres[bmode][B_TRI]);
        bframe = 0;
        if (++bmode == S_COUNT) { bench = false; bdone = true; frozen = 1; n = 0; k64_printf("[42] bench done\n"); }
      }
    }

    k64_text_printf(8, 8, 0xFFFFFFFF, "42 stress  %s  %s", shape_name[shape], smode_name[mode]);
    if (bench) k64_text_printf(8, 20, 0xFF8080FF, "BENCH %u/%u  frame %u/%u", bmode + 1, S_COUNT, bframe, BENCH_WARM + BENCH_N);
    else k64_text_printf(8, 20, 0xC0C0C0FF, "models %u  rows %u%s", n, g_shape.rows, frozen ? "  FROZEN" : "");
    if (bdone) {                                                   // results table, average of BENCH_N frames
      k64_text_printf(8, 44, 0xFFFFFFFF, "BENCH %u models  ms/frame cpu rsp rdp", BENCH_OBJ);
      for (u32 m = 0; m < S_COUNT; m++)
        k64_text_printf(8, 58 + 12 * m, 0xFFFFFFFF, "%-12s %3u.%u %2u.%u %3u.%u %3u.%u", smode_name[m],
                        bres[m][B_FRAME] / 1000, bres[m][B_FRAME] / 100 % 10, bres[m][B_CPU] / 1000, bres[m][B_CPU] / 100 % 10,
                        bres[m][B_RSP] / 1000, bres[m][B_RSP] / 100 % 10, bres[m][B_RDP] / 1000, bres[m][B_RDP] / 100 % 10);
      k64_text_printf(8, 58 + 12 * S_COUNT, 0xC0C0C0FF, "tris %u (sphere, %u rows)", bres[S_GOURAUD][B_TRI], g_shape.rows);
    }
    if (mode == S_MIXED) k64_text_printf(8, 32, 0xC0C0C0FF, "flat %u  gouraud %u  tex %u", mix[K64_RM_FLAT], mix[K64_RM_GOURAUD], mix[K64_RM_TEX]);
    k64_text_printf(8, 196, 0xFFE040FF, "tris %u  fps %u", tris, fps);
    k64_text_printf(8, 208, 0xFFE040FF, "cpu %u  rsp %u  rdp %u us", cpu_us, rsp_us, rdp_us);
    k64_text_printf(8, 220, 0x90B0FFFF, "A+ B-  L/R mode  <> shape  Z frz  START");
    k64_pad_poll_end();

    u16 p = k64_pads[0].pressed, h = k64_pads[0].held;
    if (bench) p = h = 0;                                          // no input while measuring
    if (bdone && p) { bdone = false; frozen = 0; n = BENCH_OBJ; p = 0; }  // first press only closes the table; the table hides the scene
    if ((h & (K64_PAD_L | K64_PAD_R)) == (K64_PAD_L | K64_PAD_R) && (p & (K64_PAD_L | K64_PAD_R))) {
      bench = true; bdone = false; attract = false; bmode = 0; bframe = 0; frozen = 0;
      for (u32 k = 0; k < B_COUNT; k++) bsum[k] = 0;
      if (shape != SHAPE_SPHERE || rows != 10) { shape = SHAPE_SPHERE; rows = 10; shape_build(shape, rows); }
      k64_printf("[42] bench start\n");
      p = h = 0;
    }
    u32 prev_n = n, prev_mode = mode;
    int prev_shape = shape;
    if (p || h) attract = attract && !(p & ~0u);                 // any press ends the attract mode
    if (repeat(&cnt_a, (h & K64_PAD_A) != 0) && n < MAXOBJ) n++;
    if (repeat(&cnt_b, (h & K64_PAD_B) != 0) && n > 1) n--;
    if (p & K64_PAD_R) mode = (mode + 1) % S_COUNT;
    if (p & K64_PAD_L) mode = (mode + S_COUNT - 1) % S_COUNT;
    if (p & K64_PAD_RIGHT) shape = (shape + 1) % SHAPE_COUNT;
    if (p & K64_PAD_LEFT) shape = (shape + SHAPE_COUNT - 1) % SHAPE_COUNT;
    if ((p & K64_PAD_UP) && rows < MAX_ROWS) { rows++; prev_shape = -1; }
    if ((p & K64_PAD_DOWN) && rows > 4) { rows--; prev_shape = -1; }
    if (p & K64_PAD_Z) frozen = !frozen;
    if (p & K64_PAD_START) { n = START_OBJ; mode = S_GOURAUD; shape = SHAPE_SPHERE; rows = 10; frozen = 0; t = 0; prev_shape = -1; }
    {                                                              // direct mode pick by C buttons (+ L: MIXED); scripted tests
      int pick = (h & K64_PAD_CUP) ? 0 : (h & K64_PAD_CDOWN) ? 1 : (h & K64_PAD_CLEFT) ? 2 : (h & K64_PAD_CRIGHT) ? 3 : -1;
      if (pick >= 0) { attract = false; mode = (h & K64_PAD_L) ? S_MIXED : (u32)pick; }
    }
    if (shape != prev_shape) shape_build(shape, rows);
    if (!attract && (n != prev_n || mode != prev_mode || shape != prev_shape) && !(h & (K64_PAD_A | K64_PAD_B)))
      k64_printf("[42] frame %u models %u %s %s\n", frame, n, shape_name[shape], smode_name[mode]);
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if (attract && (frame % 40) == 39) {
      k64_printf("[42] %-12s models %3u (flat %u gouraud %u tex %u)  tris %5u  cpu %5u rsp %5u rdp %5u us\n", smode_name[mode], n,
                 mix[K64_RM_FLAT], mix[K64_RM_GOURAUD], mix[K64_RM_TEX] + mix[K64_RM_2C], acc_tri / acc_n, acc_cpu / acc_n,
                 acc_rsp / acc_n, acc_rdp / acc_n);
      acc_n = acc_cpu = acc_rsp = acc_rdp = acc_tri = 0;
    }
  }
}
