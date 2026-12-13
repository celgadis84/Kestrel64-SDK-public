// Demo 83 — RSP arbiter (k64/rsp.h): a kgfx 3D scene every frame while the ULC music (demo 77's
// file) decodes with its DCT-IV on the RSP. The audio tick runs while the frame's kgfx task is
// in flight (worst case): each ULC transform queues behind it and runs after it, and the next
// frame's k64_kgfx_run drains whatever is queued first. Prints underruns, blocks decoded and
// the time k64_ulc_update takes (the wait for the in-flight kgfx task included).
#include <k64/k64.h>

#define RATE    32000
#define FRAMES  544
#define MAXREC  256
#define NCUBES  15
#define UNIT    256

static const k64_vtx_t cube_v[8] K64_ALIGN(16) = {
  {-UNIT,-UNIT,-UNIT,0, 255, 40, 40,255, 0,0}, { UNIT,-UNIT,-UNIT,0,  40,255, 40,255, 0,0},
  { UNIT, UNIT,-UNIT,0,  40, 40,255,255, 0,0}, {-UNIT, UNIT,-UNIT,0, 255,255, 40,255, 0,0},
  {-UNIT,-UNIT, UNIT,0, 255, 40,255,255, 0,0}, { UNIT,-UNIT, UNIT,0,  40,255,255,255, 0,0},
  { UNIT, UNIT, UNIT,0, 255,255,255,255, 0,0}, {-UNIT, UNIT, UNIT,0,  60, 60, 60,255, 0,0},
};
static const u8 cube_i[12][3] = {
  {0,2,1},{0,3,2}, {4,5,6},{4,6,7}, {0,1,5},{0,5,4}, {3,6,2},{3,7,6}, {0,4,7},{0,7,3}, {1,2,6},{1,6,5},
};

static k64_mtxfx_t mtx[NCUBES] K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[4 + NCUBES * 8] K64_ALIGN(16);

extern const u8 music[];
static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static k64_ulc_t mus;
static u8 rsp_mem[K64_ULC_RSP_BYTES] K64_ALIGN(16);
static u32 upd_n, upd_us, upd_max, peak;

// One audio tick: refill the ULC stream, mix a buffer. Returns false when no buffer is free.
static bool audio_tick(void) {
  s16 *buf = k64_audio_next();
  if (!buf) return false;
  u32 before = mus.decoded;
  u32 t0 = k64_count();
  k64_ulc_update(&mus);
  if (mus.decoded != before) {
    u32 us = K64_US(k64_count() - t0);
    upd_n++; upd_us += us;
    if (us > upd_max) upd_max = us;
  }
  k64_mixer_build(&mixer, recs, MAXREC, buf, FRAMES);
  k64_mixer_run_cpu(recs);
  for (u32 i = 0; i < FRAMES * 2; i += 2) {
    u32 a = buf[i] < 0 ? -buf[i] : buf[i];
    if (a > peak) peak = a;
  }
  return true;
}

int main(void) {
  k64_printf("[83] start\n");
  k64_audio_init(RATE, FRAMES);
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_dcache_writeback(&vp, sizeof vp);

  if (!k64_ulc_open_rom(&mus, (u32)(uintptr_t)music)) k64_panic("83: bad ulc");
  k64_ulc_rsp(&mus, rsp_mem);
  k64_ulc_play(&mus, &mixer.v[0], &mixer.v[1], k64_audio_rate(), 24000, 0);

  k64_printf("[83] playing\n");
  k64_mat4_t proj, view, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 1.f, 100.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 1.5f, 9.f }, (k64_vec3_t){ 0, 0, -2.f }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  for (u32 frame = 0;; frame++) {
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(16, 20, 40, 255) * 0x10001u, true);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
    k64_rdp_set_combine(K64_CC_SHADE);

    float ang = frame * 0.02f;
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_CULL_BACK);
    for (u32 i = 0; i < NCUBES; i++) {
      k64_mat4_t ry, rx, tr, t1, model, mvp, sc, m;
      float fx = (float)(i % 5) - 2.f, fy = (float)(i / 5) - 1.f;
      k64_mat4_rotate_y(&ry, ang * (1.f + 0.13f * i));
      k64_mat4_rotate_x(&rx, ang * 0.7f + i);
      k64_mat4_translate(&tr, fx * 2.4f, fy * 2.4f, -2.f);
      k64_mat4_mul(&t1, &ry, &rx);
      k64_mat4_mul(&model, &tr, &t1);
      k64_mat4_mul(&mvp, &viewproj, &model);
      k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
      k64_mat4_mul(&m, &mvp, &sc);
      k64_mtx_to_fixed(&mtx[i], &m);
      k64_kgfx_mtx(&l, &mtx[i]);
      k64_kgfx_vtx(&l, cube_v, 8, 0);
      for (int t = 0; t < 12; t += 2)
        k64_kgfx_tri2(&l, cube_i[t][0], cube_i[t][1], cube_i[t][2], cube_i[t + 1][0], cube_i[t + 1][1], cube_i[t + 1][2]);
    }
    k64_kgfx_end(&l);
    k64_dcache_writeback(mtx, sizeof mtx);
    k64_kgfx_run(&l);
    for (int k = 0; k < 2 && audio_tick(); k++) {}            // ULC transforms queue behind the kgfx task in flight
    u32 st = k64_kgfx_wait();
    if (st) k64_printf("[83] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "83  kgfx + ULC on the RSP arbiter");
    k64_text_printf(8, 220, 0xFFE040FF, "blocks %u  underruns %u", mus.decoded, k64_ulc_underruns(&mus));
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame % 120) == 119) {
      k64_printf("[83] frame %u blocks %u underruns %u peak %u update %u us avg %u max\n", frame, mus.decoded,
                 k64_ulc_underruns(&mus), peak, upd_n ? upd_us / upd_n : 0, upd_max);
      upd_n = upd_us = upd_max = 0;
    }
  }
}
