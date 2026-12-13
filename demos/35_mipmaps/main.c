// Demo 35 — mipmapped texture on a receding floor. The checker is baked with `k64bake tex
// --mips` (32x32 RGBA16 + 5 halved levels); k64_rdp_load_tex puts every level in TMEM, the
// RDP samples them trilinearly (2-cycle, TEX_LOD) and kgfx passes the level count into the
// triangle command (K64_KGFX_LEVELS). A switches to level 0 only (1-cycle bilinear) to compare:
// the far floor shimmers and turns to noise without mips. The demo also switches by itself
// every 64 frames so a headless run logs both.
#include <k64/k64.h>

#define UNIT 256                           // model units per world unit
#define NU   8                             // quads across (2 units each) and deep (4 units each)
#define NV   8

extern const u8 t_check[];

static k64_vtx_t vbuf[(NU + 1) * (NV + 1)] K64_ALIGN(16);
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[256] K64_ALIGN(16);

// The floor: x -8..8, z 2..-30 (partly behind the camera: the RSP clips it), 16 texels per unit.
static void build_floor(void) {
  for (u32 j = 0; j <= NV; j++)
    for (u32 i = 0; i <= NU; i++) {
      float x = -8.f + 2.f * i, z = 2.f - 4.f * j;
      vbuf[j * (NU + 1) + i] = (k64_vtx_t){ (s16)(x * UNIT), 0, (s16)(z * UNIT), 0, 255, 255, 255, 255,
                                            (s16)(i * 32 * 32), (s16)(j * 64 * 32) };
    }
}

static void draw(const k64_mat4_t *viewproj, u32 levels) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX, K64_KGFX_LEVELS(levels), 0);
  k64_mat4_t sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, viewproj, &sc);
  k64_mtx_to_fixed(&mtx, &m);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_vtx(&l, vbuf, NU + 1, 0);
  for (u32 j = 1; j <= NV; j++) {
    u32 cur = (j & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(&l, vbuf + j * (NU + 1), NU + 1, cur);
    for (u32 i = 0; i < NU; i++)
      k64_kgfx_tri2(&l, prev + i, cur + i + 1, cur + i, prev + i, prev + i + 1, cur + i + 1);
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_kgfx_run(&l);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  build_floor();
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(vbuf, sizeof vbuf);

  k64_tex_t mip, flat;
  if (!k64_tex_from_blob(&mip, t_check)) k64_printf("[35] bad blob\n");
  flat = mip;
  flat.levels = 1;
  k64_printf("[35] %ux%u, %u levels, %u bytes of TMEM\n", mip.width, mip.height, k64_tex_levels(&mip),
             k64_tex_tmem_bytes(&mip));

  k64_mat4_t proj, view, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 0.1f, 100.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 1.f, 3.f }, (k64_vec3_t){ 0, 0.6f, -10.f }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  bool use_mips = true;
  u32 cpu_us = 0, rsp_us = 0, rdp_clk = 0, tris = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count(), c0 = k64_rdp_clock();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(60, 90, 160, 255) * 0x10001u, true);
    if (use_mips) {
      k64_rdp_set_other_modes(K64_OM_2C_MIP | K64_OM_ZBUF);
      k64_rdp_set_combine(K64_CC_2C_MIP_SHADE);
      k64_rdp_load_tex(0, 0, &mip, K64_TEX_WRAP, K64_TEX_WRAP);
    } else {
      k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR);
      k64_rdp_set_combine(K64_CC_TEX_SHADE);
      k64_rdp_load_tex(0, 0, &flat, K64_TEX_WRAP, K64_TEX_WRAP);
    }
    draw(&viewproj, use_mips ? k64_tex_levels(&mip) : 1);
    u32 t1 = k64_count();
    u32 st = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t1);
    cpu_us = K64_US(t1 - t0);
    tris = k64_kgfx_tri_count();
    if (st) k64_printf("[35] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  35 mipmaps  %s", use_mips ? "ON" : "OFF");
    k64_text_printf(8, 208, 0xFFE040FF, "tris %u  cpu %5u us  rsp %5u us", tris, cpu_us, rsp_us);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: toggle mips", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[35] frame %u mips %s tris %u cpu %u us rsp %u us rdp %u clk\n", frame,
                 use_mips ? "on" : "off", tris, cpu_us, rsp_us, rdp_clk);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame & 63) == 63) use_mips = !use_mips;
  }
}
