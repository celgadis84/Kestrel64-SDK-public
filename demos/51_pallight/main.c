// Demo 51 — palette lighting (k64/pallight.h, docs/PALLIGHT.md): a rotating cube of riveted metal
// plates lit per pixel (diffuse + specular) under an orbiting light. The texture (CI8, 32 x 32)
// holds quantised normal indices baked from a procedural height map; every frame the CPU lights
// the 256 normals for each visible face (light and eye in the face's tangent frame) and loads
// the result as that face's palette.
//
// A toggles the specular term; it also flips by itself every 256 frames.
#include <k64/k64.h>

#define UNIT  256                         // model units per world unit
#define TEXW  32                          // CI8 normal-index texture (1 KB)
#define REP   2                           // texture repeats per face

static u8 hmap[TEXW * TEXW];
static u8 nidx[TEXW * TEXW] K64_ALIGN(8);
static u16 pal[6][K64_PAL_ENTRIES] K64_ALIGN(16);
static k64_vtx_t cube_v[24] K64_ALIGN(16);
static k64_vec3_t face_n[6], face_t[6], face_b[6];
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[256] K64_ALIGN(16);
static u64 rdp_cmds[K64_TEX_LOAD_CMDS + K64_PAL_MODE_CMDS + 6 * K64_PAL_TLUT_CMDS] K64_ALIGN(16);
static k64_tex_t ntex;

// Plates 16 x 16 texels with a bevelled rim, a dome rivet in each corner and a shallow dent.
static void build_texture(void) {
  for (int y = 0; y < TEXW; y++)
    for (int x = 0; x < TEXW; x++) {
      int px = x & 15, py = y & 15;
      int dx = px < 15 - px ? px : 15 - px, dy = py < 15 - py ? py : 15 - py, d = dx < dy ? dx : dy;
      float h = d >= 2 ? 150.f : 60.f + d * 45.f;
      float cx = (px < 8 ? 3.5f : 11.5f) - px, cy = (py < 8 ? 3.5f : 11.5f) - py, r2 = cx * cx + cy * cy;
      if (r2 < 2.2f * 2.2f) h += 100.f * k64_sqrtf(1.f - r2 / (2.2f * 2.2f));   // rivet
      float ex = 7.5f - px, ey = 7.5f - py, e2 = ex * ex + ey * ey;
      if (e2 < 16.f) h -= 30.f * (1.f - e2 / 16.f);                              // dent
      hmap[y * TEXW + x] = (u8)(h > 255.f ? 255.f : h);
    }
  k64_pal_from_height(nidx, hmap, TEXW, TEXW, 3.f);
  ntex = (k64_tex_t){ .width = TEXW, .height = TEXW, .fmt = K64_FMT_CI, .siz = K64_SIZ_8, .tlut_count = 256,
                      .line_bytes = TEXW, .tmem_line = TEXW / 8, .pixels = nidx, .tlut = pal[0] };
}

// Faces counter-clockwise from outside; corner k gets uv (0,0) (S,0) (S,S) (0,S).
static void build_cube(void) {
  static const s8 corner[8][3] = { {-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1}, {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1} };
  static const u8 face[6][4] = { {0,3,2,1}, {4,5,6,7}, {0,1,5,4}, {3,7,6,2}, {0,4,7,3}, {1,2,6,5} };
  static const u8 uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
  for (int f = 0; f < 6; f++) {
    k64_vec3_t p[4];
    for (int c = 0; c < 4; c++) {
      const s8 *q = corner[face[f][c]];
      p[c] = (k64_vec3_t){ q[0], q[1], q[2] };
    }
    face_t[f] = k64_vec3_normalize(k64_vec3_sub(p[1], p[0]));
    face_b[f] = k64_vec3_normalize(k64_vec3_sub(p[3], p[0]));
    face_n[f] = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(p[1], p[0]), k64_vec3_sub(p[2], p[0])));
    for (int c = 0; c < 4; c++)
      cube_v[f * 4 + c] = (k64_vtx_t){ (s16)(p[c].x * UNIT), (s16)(p[c].y * UNIT), (s16)(p[c].z * UNIT), 0,
                                       255, 255, 255, 255, (s16)(uv[c][0] * REP * TEXW * 32),
                                       (s16)(uv[c][1] * REP * TEXW * 32) };
  }
}

// World vector into object space (row vectors: world = obj x R, R a rotation).
static k64_vec3_t to_obj(const k64_mat4_t *r, k64_vec3_t w) {
  return (k64_vec3_t){ w.x * r->m[0][0] + w.y * r->m[0][1] + w.z * r->m[0][2],
                       w.x * r->m[1][0] + w.y * r->m[1][1] + w.z * r->m[1][2],
                       w.x * r->m[2][0] + w.y * r->m[2][1] + w.z * r->m[2][2] };
}

static u32 light_us;

static void draw(const k64_mat4_t *viewproj, k64_vec3_t eye, float ang, bool spec) {
  k64_mat4_t rx, ry, model, sc, m;
  k64_mat4_rotate_x(&rx, ang * 0.37f);
  k64_mat4_rotate_y(&ry, ang * 0.6f);
  k64_mat4_mul(&model, &ry, &rx);
  k64_vec3_t lw = k64_vec3_normalize((k64_vec3_t){ k64_cosf(ang * 1.3f), 0.7f, k64_sinf(ang * 1.3f) + 0.6f });
  k64_vec3_t lo = to_obj(&model, lw), eo = to_obj(&model, eye);

  // Palettes of the faces turned towards the eye.
  u32 t0 = k64_count();
  bool vis[6];
  for (u32 f = 0; f < 6; f++) {
    k64_vec3_t to_eye = k64_vec3_sub(eo, face_n[f]);   // face centre = its normal on a unit cube
    vis[f] = k64_vec3_dot(to_eye, face_n[f]) > 0.f;
    if (!vis[f]) continue;
    k64_pal_light_t p = {
      .light = k64_pal_tangent(lo, face_t[f], face_b[f], face_n[f]),
      .view = k64_pal_tangent(k64_vec3_normalize(to_eye), face_t[f], face_b[f], face_n[f]),
      .albedo = 0xA8B0C0FF, .ambient = 0x283040FF, .diffuse = 0xF0E8D0FF, .specular = spec ? 0xFFF0D0FF : 0,
      .shine = spec ? 5 : 0,
    };
    k64_pal_light(pal[f], &p);
  }
  k64_dcache_writeback(pal, sizeof pal);
  light_us = K64_US(k64_count() - t0);

  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  u32 n = k64_tex_load_cmds(rdp_cmds, 0, 0, &ntex, K64_TEX_WRAP, K64_TEX_WRAP);
  n += k64_pal_mode_cmds(rdp_cmds + n, 0);
  k64_kgfx_rdp(&l, rdp_cmds, n * 8);
  k64_kgfx_geommode(&l, K64_TRI_TEX, 0, K64_KGFX_CULL_BACK);
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, &model, &sc);
  k64_mat4_mul(&sc, viewproj, &m);
  k64_mtx_to_fixed(&mtx, &sc);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_vtx(&l, cube_v, 24, 0);
  for (u32 f = 0; f < 6; f++) {
    if (!vis[f]) continue;
    u64 *c = rdp_cmds + n;
    n += k64_pal_tlut_cmds(c, pal[f]);
    k64_kgfx_rdp(&l, c, K64_PAL_TLUT_CMDS * 8);
    k64_kgfx_tri2(&l, f * 4, f * 4 + 1, f * 4 + 2, f * 4, f * 4 + 2, f * 4 + 3);
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(rdp_cmds, n * 8);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_kgfx_run(&l);
}

// Reference for the self-test: k64_pal_light as first written (straight float loop over the 256
// normals). The library version must give the same palette bit for bit.
static void pal_light_ref(u16 *tlut, const k64_pal_light_t *p) {
  static k64_vec3_t nrm[K64_PAL_ENTRIES];
  static bool ready;
  if (!ready) {
    for (u32 i = 0; i < K64_PAL_ENTRIES; i++) nrm[i] = k64_pal_normal(i);
    ready = true;
  }
  k64_vec3_t hv = k64_vec3_normalize(k64_vec3_add(p->light, p->view));
  float base[3], dif[3], spc[3];
  for (int c = 0; c < 3; c++) {
    float a = ((p->albedo >> (24 - 8 * c)) & 255) / 255.f;
    base[c] = a * ((p->ambient >> (24 - 8 * c)) & 255);
    dif[c] = a * ((p->diffuse >> (24 - 8 * c)) & 255);
    spc[c] = (float)((p->specular >> (24 - 8 * c)) & 255);
  }
  for (u32 i = 0; i < K64_PAL_ENTRIES; i++) {
    float nl = k64_vec3_dot(nrm[i], p->light), sp = 0.f;
    if (nl > 0.f && p->shine) {
      sp = k64_vec3_dot(nrm[i], hv);
      sp = sp > 0.f ? sp : 0.f;
      for (u32 k = 0; k < p->shine; k++) sp *= sp;
    }
    if (nl < 0.f) nl = 0.f;
    u32 rgb[3];
    for (int c = 0; c < 3; c++) {
      float v = base[c] + nl * dif[c] + sp * spc[c];
      rgb[c] = v >= 255.f ? 255 : (u32)v;
    }
    tlut[i] = k64_rgba16((u8)rgb[0], (u8)rgb[1], (u8)rgb[2], 255);
  }
}

// Boot: 128 light / eye / colour / shine combinations against the reference, then the time of
// 32 specular palettes (fixed input, so the number is comparable between builds).
static void selftest(void) {
  static u16 a[K64_PAL_ENTRIES], b[K64_PAL_ENTRIES];
  static const u32 col[4] = { 0xA8B0C0FF, 0xFFFFFFFF, 0x283040FF, 0xF0E8D0FF };
  u32 bad = 0;
  for (u32 t = 0; t < 128; t++) {
    float ang = t * 0.37f, el = (float)(t % 11) * 0.2f - 1.f;
    k64_pal_light_t p = {
      .light = k64_vec3_normalize((k64_vec3_t){ k64_cosf(ang), k64_sinf(ang), el }),
      .view = k64_vec3_normalize((k64_vec3_t){ k64_sinf(ang * 1.7f), 0.3f, 1.f - el * 0.5f }),
      .albedo = col[t & 3], .ambient = col[(t >> 2) & 3] & 0x7F7F7FFF, .diffuse = col[(t >> 4) & 3],
      .specular = (t & 1) ? 0xFFF0D0FF : 0, .shine = t % 8,
    };
    k64_pal_light(a, &p);
    pal_light_ref(b, &p);
    for (u32 i = 0; i < K64_PAL_ENTRIES; i++) bad += a[i] != b[i];
  }
  k64_pal_light_t p = { .light = k64_vec3_normalize((k64_vec3_t){ 0.4f, 0.5f, 0.75f }),
                        .view = (k64_vec3_t){ 0, 0, 1 }, .albedo = 0xA8B0C0FF, .ambient = 0x283040FF,
                        .diffuse = 0xF0E8D0FF, .specular = 0xFFF0D0FF, .shine = 5 };
  u32 t0 = k64_count();
  for (u32 k = 0; k < 32; k++) k64_pal_light(a, &p);
  u32 us = K64_US(k64_count() - t0);
  k64_printf("[51] self-test 128 palettes vs reference: %s (bad %u); bench %u us per palette\n",
             bad ? "FAIL" : "OK", bad, us / 32);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_viewport_set(&vp, 320, 240);
  build_texture();
  build_cube();
  k64_dcache_writeback(nidx, sizeof nidx);
  k64_dcache_writeback(cube_v, sizeof cube_v);
  k64_dcache_writeback(&vp, sizeof vp);
  selftest();

  k64_vec3_t eye = { 0, 0.8f, 3.6f };
  k64_mat4_t proj, view, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 1.f, 100.f);
  k64_mat4_lookat(&view, eye, (k64_vec3_t){ 0, 0, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  bool spec = true;
  u32 cpu_us = 0, rsp_us = 0, rdp_clk = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count(), c0 = k64_rdp_clock();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_rdp_clear(k64_rgba16(16, 18, 26, 255) * 0x10001u, false);
    draw(&viewproj, eye, frame * 0.02f, spec);
    u32 t1 = k64_count();
    u32 st = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t1);
    cpu_us = K64_US(t1 - t0);
    k64_rmode_forget();
    k64_tex_tmem_forget();
    if (st) k64_printf("[51] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  51 palette lighting");
    k64_text_printf(8, 196, 0xFFE040FF, "specular %s   palettes %5u us", spec ? "on " : "off", light_us);
    k64_text_printf(8, 208, 0xFFE040FF, "cpu %5u us  rsp %5u us", cpu_us, rsp_us);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: specular", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[51] frame %u specular %s palettes %u us cpu %u us rsp %u us rdp %u clk\n", frame,
                 spec ? "on" : "off", light_us, cpu_us, rsp_us, rdp_clk);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame & 255) == 255) spec = !spec;
  }
}
