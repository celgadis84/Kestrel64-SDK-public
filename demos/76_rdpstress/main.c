// Demo 76 — RDP stress bench: a fixed scene that loads the RDP command stream on every axis
// docs/ROADMAP.md "RDP command stream optimisation" works on (TMEM loads, mode / combiner
// changes, syncs, 1 / 2-cycle fill, translucent read-modify-write, CPU-side 2D stream).
//
// Scene (deterministic, no animation): 128 lit spheres, 16 materials over 8 procedural 32x32
// textures (3 RGBA16, 3 CI4 + TLUT, 1 RGBA32, 1 I8): opaque, 2-cycle fog, cutout, alpha blend,
// additive. Spheres overlap heavily (4 layers, Z on). Then a 2D pass on the CPU stream: 64
// textured rects cycling through the textures.
// Two submission orders, alternating every PHASE frames:
//   NAIVE   draw order = object index (materials interleaved, translucents mixed in)
//   SORTED  opaque by material then front to back, translucents last back to front
// Per frame it measures the RDP itself: DPC_CLOCK (wall clocks from the first command to idle),
// DPC_PIPEBUSY, DPC_BUFBUSY, DPC_TMEM (GCLK counters, 62.5 MHz) between two k64_rdp_wait_idle,
// so CPU / RSP time is not counted unless the RDP was starved by it (CLOCK > PIPEBUSY).
// Every PHASE frames it logs over ISViewer the averages of the phase:
//   [76] NAIVE  clk  N us  pipe N us  buf N us  tmem N us  2d N us  syncs p/t/l
// A / B: force NAIVE / SORTED (stops alternating), START: alternate again.
#include <k64/k64.h>
#include <k64/mat.h>
#include "../common/shapes.h"

#define W 320
#define H 240
#define NOBJ 128
#define NTEX 8
#define NMAT 16
#define NRECT 64
#define PHASE 64
#define OBJ_SCALE 1.3f
#define TS 32

static k64_kgfx_mtxlights_t inst[NOBJ] K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[4096] K64_ALIGN(16);
static k64_mat_t mat[NMAT];
static u8 mat_of[NOBJ];
static u16 order[NOBJ];
static float depth[NOBJ];
static k64_mat4_t model[NOBJ], rot[NOBJ];
static k64_mat4_t proj, view, viewproj, unit;
static const k64_kgfx_light_t lt[2] = { { { -0.5f, 0.7f, 0.6f }, 255, 230, 190 }, { { 0.9f, -0.2f, -0.3f }, 40, 70, 170 } };
static const k64_vec3_t eye = { 0, 0, 14.f };

// ---- procedural textures --------------------------------------------------------------
static u16 px16[3][TS * TS] K64_ALIGN(16);
static u8 px4[3][TS * TS / 2] K64_ALIGN(16);
static u16 pal4[3][16] K64_ALIGN(16);
static u32 px32[TS * TS] K64_ALIGN(16);
static u8 px8[TS * TS] K64_ALIGN(16);
static k64_tex_t tex[NTEX];

static void tex_make(void) {
  static const u8 base[3][3] = { { 230, 90, 70 }, { 80, 190, 240 }, { 240, 210, 80 } };
  for (u32 k = 0; k < 3; k++) {
    for (u32 y = 0; y < TS; y++)
      for (u32 x = 0; x < TS; x++) {
        bool a = (((x >> (2 + k)) ^ (y >> 2)) & 1) != 0;
        u32 s = a ? 255 : 120;
        px16[k][y * TS + x] = k64_rgba16((u8)(base[k][0] * s / 255), (u8)(base[k][1] * s / 255), (u8)(base[k][2] * s / 255), 255);
        u32 ci = (x / 4 + y / 4 * (k + 1)) & 15;                       // CI4: index 0 = transparent
        u8 *b = &px4[k][(y * TS + x) / 2];
        if (x & 1) *b = (u8)((*b & 0xF0) | ci); else *b = (u8)((*b & 0x0F) | (ci << 4));
      }
    for (u32 i = 0; i < 16; i++)
      pal4[k][i] = i == 0 ? 0 : k64_rgba16((u8)(40 + i * 13), (u8)(200 - i * 9 + k * 20), (u8)(60 + k * 60), 255);
    tex[k] = (k64_tex_t){ .width = TS, .height = TS, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16, .line_bytes = TS * 2,
                          .tmem_line = TS * 2 / 8, .pixels = px16[k] };
    tex[3 + k] = (k64_tex_t){ .width = TS, .height = TS, .fmt = K64_FMT_CI, .siz = K64_SIZ_4, .tlut_count = 16,
                              .line_bytes = TS / 2, .tmem_line = TS / 2 / 8, .pixels = px4[k], .tlut = pal4[k] };
  }
  for (u32 y = 0; y < TS; y++)
    for (u32 x = 0; x < TS; x++) {
      u32 r = x * 8, g = y * 8, b = ((x ^ y) & 8) ? 230 : 60;
      px32[y * TS + x] = r << 24 | g << 16 | b << 8 | 0xFF;
      px8[y * TS + x] = (u8)((((x + y) >> 2) & 1) ? 240 : 90);
    }
  tex[6] = (k64_tex_t){ .width = TS, .height = TS, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_32, .line_bytes = TS * 4,
                        .tmem_line = TS * 2 / 8, .pixels = px32 };
  tex[7] = (k64_tex_t){ .width = TS, .height = TS, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = TS,
                        .tmem_line = TS / 8, .pixels = px8 };
  k64_dcache_writeback(px16, sizeof px16);
  k64_dcache_writeback(px4, sizeof px4);
  k64_dcache_writeback(pal4, sizeof pal4);
  k64_dcache_writeback(px32, sizeof px32);
  k64_dcache_writeback(px8, sizeof px8);
}

// 16 materials: 8 plain opaque, 3 fog (2-cycle), 2 cutout (CI4), 2 alpha blend, 1 additive.
static const struct { u8 tex; u16 flags; } mdef[NMAT] = {
  { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 }, { 4, 0 }, { 5, 0 }, { 6, 0 }, { 7, 0 },
  { 0, K64_MAT_FOG }, { 4, K64_MAT_FOG }, { 6, K64_MAT_FOG },
  { 3, K64_MAT_CUTOUT }, { 5, K64_MAT_CUTOUT },
  { 1, K64_MAT_XLU }, { 7, K64_MAT_XLU }, { 2, K64_MAT_ADD },
};
static bool mat_xlu(u32 m) { return (mdef[m].flags & (K64_MAT_XLU | K64_MAT_ADD)) != 0; }
// Sort key: 1-cycle opaque, then 2-cycle (fog), then translucent; inside a class by texture
// (consecutive binds skip the TMEM load), then by material.
static u32 mat_key(u32 m) {
  u32 cls = mat_xlu(m) ? 2 : (mdef[m].flags & K64_MAT_FOG) ? 1 : 0;
  return cls << 16 | (u32)mdef[m].tex << 8 | m;
}

static void scene_make(void) {
  for (u32 i = 0; i < NOBJ; i++) {
    u32 col = i % 8, row = (i / 8) % 4, layer = i / 32;
    float x = ((float)col - 3.5f) * 1.6f + 0.4f * (float)(layer & 1);
    float y = ((float)row - 1.5f) * 1.6f + 0.4f * (float)(layer >> 1);
    float z = 2.f - (float)layer * 1.5f;
    k64_mat4_t ry, rx, tr, sc, a;
    k64_mat4_rotate_y(&ry, 0.37f * (float)i);
    k64_mat4_rotate_x(&rx, 0.5f + 0.2f * (float)(i % 3));
    k64_mat4_mul(&rot[i], &rx, &ry);
    k64_mat4_scale(&sc, OBJ_SCALE, OBJ_SCALE, OBJ_SCALE);
    k64_mat4_translate(&tr, x, y, z);
    k64_mat4_mul(&a, &rot[i], &sc);
    k64_mat4_mul(&model[i], &tr, &a);
    depth[i] = eye.z - z;
    mat_of[i] = (u8)((i * 7) % NMAT);                      // interleaved: neighbours differ
    k64_mat4_t m4, mm;
    k64_mat4_mul(&m4, &viewproj, &model[i]);
    k64_mat4_mul(&mm, &m4, &unit);
    k64_mtx_to_fixed(&inst[i].mtx, &mm);
    k64_kgfx_lights_set(&inst[i].lights, lt, 2, 36, 36, 48, &rot[i]);
  }
  k64_dcache_writeback(inst, sizeof inst);
}

// SORTED: opaque by mat_key, front to back inside one material; translucents last, back to front.
static void order_make(bool sorted) {
  for (u32 i = 0; i < NOBJ; i++) order[i] = (u16)i;
  if (!sorted) return;
  for (u32 i = 1; i < NOBJ; i++) {                          // insertion sort, 128 entries
    u16 v = order[i];
    u32 kv = mat_key(mat_of[v]);
    float dv = mat_xlu(mat_of[v]) ? -depth[v] : depth[v];
    u32 j = i;
    while (j > 0) {
      u16 u = order[j - 1];
      u32 ku = mat_key(mat_of[u]);
      float du = mat_xlu(mat_of[u]) ? -depth[u] : depth[u];
      if (ku < kv || (ku == kv && du <= dv)) break;
      order[j] = u; j--;
    }
    order[j] = v;
  }
}

enum { M_CLK, M_PIPE, M_BUF, M_TMEM, M_2D, M_SP, M_ST, M_SL, M_COUNT };
static const char *const mode_name[2] = { "NAIVE ", "SORTED" };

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
  tex_make();
  for (u32 m = 0; m < NMAT; m++) k64_mat_init(&mat[m], &tex[mdef[m].tex], mdef[m].flags | K64_MAT_WRAP);
  k64_rdp_set_fog_color(0x405070FF);
  shape_build(SHAPE_SPHERE, 5);
  scene_make();

  u32 acc[2][M_COUNT] = { { 0 } }, nacc[2] = { 0 }, show[2][M_COUNT] = { { 0 } };
  int force = -1;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    u32 mode = force >= 0 ? (u32)force : (frame / PHASE) & 1;
    order_make(mode == 1);

    k64_rdp_wait_idle();
    u32 sp0 = k64_rdps.stat_syncs_pipe, st0 = k64_rdps.stat_syncs_tile, sl0 = k64_rdps.stat_syncs_load;
    u32 c0 = DPC_CLOCK & 0xFFFFFF, p0 = DPC_PIPEBUSY & 0xFFFFFF, b0 = DPC_BUFBUSY & 0xFFFFFF, t0 = DPC_TMEM & 0xFFFFFF;
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(0x40, 0x50, 0x70, 255) * 0x10001u, true);
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_kgfx_fog(&l, 6, 20);
    int cur = -1;
    for (u32 k = 0; k < NOBJ; k++) {
      u32 o = order[k];
      if (mat_of[o] != cur) {                 // SORTED binds only what changed since the last one
        if (mode && cur >= 0) k64_mat_bind_delta(&l, &mat[mat_of[o]], &mat[cur]);
        else k64_mat_bind(&l, &mat[mat_of[o]]);
        cur = mat_of[o];
      }
      k64_kgfx_mtx_lights(&l, &inst[o]);
      k64_kgfx_call(&l, g_shape.list);
    }
    k64_kgfx_end(&l);
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    k64_rmode_forget();
    k64_tex_tmem_forget();
    k64_rdp_wait_idle();
    u32 c3d = DPC_CLOCK & 0xFFFFFF;
    // 2D pass on the CPU stream: 64 rects 24x24, textures cycling (a load per rect).
    k64_rdp_set_combine(K64_CC_TEX);
    for (u32 r = 0; r < NRECT; r++) {
      const k64_tex_t *t = &tex[mode ? r * NTEX / NRECT : r % NTEX];
      k64_rdp_set_other_modes(K64_OM_BASE | K64_OM_CYCLE_1 | k64_tex_tlut_mode(t) |
                              K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, 0, 0, 0, 0));
      k64_rdp_load_tex(0, 0, t, K64_TEX_WRAP, K64_TEX_WRAP);
      k64_rdp_tex_rect(0, 4 + (int)(r % 16) * 19, 138 + (int)(r / 16) * 19, 24, 24, 0, 0, 1 << 10, 1 << 10);
    }
    k64_rdp_wait_idle();
    u32 v[M_COUNT];
    v[M_CLK] = ((DPC_CLOCK & 0xFFFFFF) - c0) & 0xFFFFFF;
    v[M_PIPE] = ((DPC_PIPEBUSY & 0xFFFFFF) - p0) & 0xFFFFFF;
    v[M_BUF] = ((DPC_BUFBUSY & 0xFFFFFF) - b0) & 0xFFFFFF;
    v[M_TMEM] = ((DPC_TMEM & 0xFFFFFF) - t0) & 0xFFFFFF;
    v[M_2D] = ((DPC_CLOCK & 0xFFFFFF) - c3d) & 0xFFFFFF;
    v[M_SP] = k64_rdps.stat_syncs_pipe - sp0; v[M_ST] = k64_rdps.stat_syncs_tile - st0; v[M_SL] = k64_rdps.stat_syncs_load - sl0;
    if (st) k64_printf("[76] kgfx status %x\n", st);
    if (frame % PHASE >= 8) { for (u32 i = 0; i < M_COUNT; i++) acc[mode][i] += v[i]; nacc[mode]++; }
    if (frame % PHASE == PHASE - 1 && nacc[mode]) {
      for (u32 i = 0; i < M_COUNT; i++) { show[mode][i] = acc[mode][i] / nacc[mode]; acc[mode][i] = 0; }
      nacc[mode] = 0;
      const u32 *s = show[mode];
      k64_printf("[76] %s clk %6u us  pipe %6u us  buf %6u us  tmem %5u us  2d %5u us  cpu-syncs p%u t%u l%u\n",
                 mode_name[mode], s[M_CLK] * 2 / 125, s[M_PIPE] * 2 / 125, s[M_BUF] * 2 / 125, s[M_TMEM] * 2 / 125,
                 s[M_2D] * 2 / 125, s[M_SP], s[M_ST], s[M_SL]);
    }

    k64_text_printf(8, 8, 0xFFFFFFFF, "76 rdp stress  %s%s  A/B/START", mode_name[mode], force >= 0 ? " (forced)" : "");
    for (u32 m = 0; m < 2; m++)
      k64_text_printf(8, 218 + 10 * m, m == mode ? 0xFFE040FF : 0xC0C0C0FF, "%s clk %5u tmem %4u 2d %4u us", mode_name[m],
                      show[m][M_CLK] * 2 / 125, show[m][M_TMEM] * 2 / 125, show[m][M_2D] * 2 / 125);
    k64_pad_poll_end();
    u16 p = k64_pads[0].pressed;
    if (p & K64_PAD_A) force = 0;
    if (p & K64_PAD_B) force = 1;
    if (p & K64_PAD_START) force = -1;
    k64_rdp_wait_idle();
    k64_display_show(fb);
  }
}
