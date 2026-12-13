// Demo 41 — the same spheres through every RDP cycle type (docs/RDP-MODES.md).
//
//   1CYC FLAT   flat PRIM colour per quad, no Z, painter's order (far to near)
//   COPY        texture rectangles only: a tiled background + sprites of the sphere pre-rendered
//               once by the RDP (triangles are not usable in COPY, see the doc)
//   1CYC GOURAUD  1-cycle + Z, lit vertex colours
//   1CYC TEXTURE  1-cycle + Z, perspective bilinear procedural texture * light
//   2CYC FOG      2-cycle: fog blender (vertex alpha = fog factor) on the textured sphere
//   2CYC TRILINEAR 2-cycle: mipmapped trilinear texture * light
//
// Pad: L / R or D-pad left / right = previous / next mode. Without input the demo cycles by itself
// every 40 frames and logs the per-mode averages (tris, cpu / rsp / rdp us) over ISViewer.
// HUD: mode, tris, CPU = building the list, RSP = kgfx run, RDP = pipeline busy of the 3D part.
// RDP time is the emulator's model (docs/RDP-MODES.md), not hardware.
//
// With Z held at boot a self-test draws one triangle per cycle type into a small image and logs how FILL and
// COPY triangles compare with 1-cycle ones (span ends, texel values).
#include <k64/k64.h>
#include "../common/shapes.h"

#define W 320
#define H 240
#define NOBJ 6
#define SPR_W 44
#define SPR_H 44
#define SPHERE_ROWS 12
#define FOCAL (0.5f * H / 0.4663f)            // fovy 50 degrees: tan(25) = 0.4663

// Pages 6..11: high-resolution texture modes (docs/TEXTURE-HQ.md): the source image on the left
// (RGBA16, 2x), the mode on a flat quad on the right.
enum { M_FILL, M_COPY, M_GOURAUD, M_TEX, M_FOG, M_MIP, M_HQ0, M_HQ_BASE = M_HQ0, M_HQ_SUB, M_HQ_DETAIL, M_HQ_CI4R,
       M_HQ_LUM8, M_HQ_LUM4P, M_COUNT };
static const char *const mode_name[M_COUNT] = { "1CYC FLAT", "COPY", "1CYC GOURAUD", "1CYC TEXTURE", "2CYC FOG", "2CYC TRILINEAR",
  "HQ BASE RGBA16 32x32", "HQ SUB I4+RGBA16", "HQ DETAIL I4+LOD", "HQ CI4 REGIONS", "HQ LUM I8 x SHADE", "HQ LUM I4 x PRIM" };
static const k64_rmode_t rm_of[M_COUNT] = { K64_RM_FLAT, K64_RM_FLAT, K64_RM_GOURAUD, K64_RM_TEX, K64_RM_2C, K64_RM_MIP };
static const char *const mode_note[M_COUNT] = {
  "flat quads, PRIM 1cyc, no Z", "rects only: bg + sprites", "lit vertex colour, Z", "bilinear tex * light, Z",
  "tex + fog blender, Z", "mip trilinear * light, Z",
  "half-res baseline, 2KB", "(I4-RGBA16)*K5 2cyc, 4KB", "detail I4 over low-res, 2cyc", "16 palettes x 16, 1cyc",
  "I8 x vertex colours, 1cyc", "I4 x PRIM tint, 1cyc" };

extern const u8 hq_sub[], hq_det[], hq_ci4[], hq_lum[], hq_lump[], hq_src[], hq_half[];
static k64_hq_t hq[M_COUNT];                       // [M_HQ0 ..]: the parsed blobs (BASE: built by hand)
static k64_tex_t hq_ref;                           // the source, RGBA16 64x64 (4 KB halves, drawn with rects)
static k64_vtx_t hq_grid[81] K64_ALIGN(8);         // 9x9 vertices of the quad
static u64 hq_cmds[K64_HQ_ALL_CMDS] K64_ALIGN(16);
static u64 hq_reg[16 * K64_HQ_REGION_CMDS] K64_ALIGN(16);
static k64_mtxfx_t hq_mtx K64_ALIGN(16);
#define HQ_BASE_PSNR_X100 1819                     // plain half-res RGBA16 vs the source (k64bake.py output)
#define HQ_X 168                                   // screen position of the mode quad (128x128)
#define HQ_Y 56

static k64_kgfx_mtxlights_t inst[NOBJ] K64_ALIGN(16);
static k64_mtxfx_t fmtx[NOBJ] K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16), vp_spr K64_ALIGN(16);
static u64 list_buf[8192] K64_ALIGN(16);
static u64 fill_cmds[NOBJ * SEGS * MAX_ROWS * 2 + 16] K64_ALIGN(16);
static u64 mode_cmds[K64_RMODE_CMDS] K64_ALIGN(16);
static u16 spr_px[SPR_W * SPR_H] K64_ALIGN(64);
static u16 test_px[64 * 64] K64_ALIGN(64);

static k64_mat4_t proj, view, viewproj, unit;
static k64_mat4_t model[NOBJ], rot[NOBJ];
static float depth[NOBJ], objx[NOBJ], objy[NOBJ];
static u8 omode[NOBJ];
static u16 order[NOBJ];
static const u8 pal[NOBJ][3] = { {235,90,80}, {80,170,240}, {240,200,70}, {190,100,230}, {90,220,170}, {235,235,235} };
static const k64_kgfx_light_t lt[2] = { { { -0.5f, 0.7f, 0.6f }, 255, 230, 190 }, { { 0.9f, -0.2f, -0.3f }, 40, 70, 170 } };
static const k64_vec3_t eye = { 0, 0, 9.f };
#define BG_RGBA 0x232D46FFu
#define BG16 (k64_rgba16(0x23, 0x2D, 0x46, 255) * 0x10001u)

static void xform_dir(float out[3], const k64_mat4_t *m, const float v[3]) {
  for (int r = 0; r < 3; r++) out[r] = m->m[0][r] * v[0] + m->m[1][r] * v[1] + m->m[2][r] * v[2];
}

static void scene_update(float t) {
  for (u32 i = 0; i < NOBJ; i++) {
    float x = ((float)(i % 3) - 1.f) * 3.3f, y = i < 3 ? 1.55f : -1.55f, z = 1.4f * k64_sinf(t * 0.9f + (float)i * 1.3f);
    k64_mat4_t ry, rx, tr;
    k64_mat4_rotate_y(&ry, t * (0.7f + 0.13f * (float)i));
    k64_mat4_rotate_x(&rx, 0.4f);
    k64_mat4_mul(&rot[i], &rx, &ry);
    k64_mat4_translate(&tr, x, y, z);
    k64_mat4_mul(&model[i], &tr, &rot[i]);
    depth[i] = eye.z - z;
    objx[i] = x; objy[i] = y;
  }
}

static void mvp_fixed(k64_mtxfx_t *out, const k64_mat4_t *mdl) {
  k64_mat4_t a, m;
  k64_mat4_mul(&a, &viewproj, mdl);
  k64_mat4_mul(&m, &a, &unit);
  k64_mtx_to_fixed(out, &m);
}

// Lit modes: one matrix + light block and a CALL of the sphere's sub-list per object.
static void draw_lit(k64_kgfx_list_t *l, const k64_rmode_batches_t *b, const u16 *ord, k64_rmode_t rm) {
  for (u32 k = 0; k < b->count[rm]; k++) {
    u32 o = ord[b->first[rm] + k];
    mvp_fixed(&inst[o].mtx, &model[o]);
    k64_kgfx_lights_set(&inst[o].lights, lt, 2, 36, 36, 48, &model[o]);
    k64_kgfx_mtx_lights(l, &inst[o]);
    k64_kgfx_call(l, g_shape.list);
  }
}

// FLAT: the CPU lights every quad (normal at its centre) and sends a colour change only when
// the colour differs from the last one. Back-facing quads are skipped here (no colour change
// for them); the RSP culls the rest as usual.
static u32 fill_color_changes;
static float qn[MAX_ROWS][SEGS][3];
static bool qn_ready;
static void draw_fill(k64_kgfx_list_t *l, const k64_rmode_batches_t *b, const u16 *ord) {
  u64 *rc = fill_cmds;
  u32 last = 0;
  fill_color_changes = 0;
  const float rows = (float)g_shape.rows;
  float ll = 1.f / k64_sqrtf(lt[0].dir.x * lt[0].dir.x + lt[0].dir.y * lt[0].dir.y + lt[0].dir.z * lt[0].dir.z);
  float L[3] = { lt[0].dir.x * ll, lt[0].dir.y * ll, lt[0].dir.z * ll };
  for (u32 k = 0; k < b->count[K64_RM_FLAT]; k++) {
    u32 o = ord[b->first[K64_RM_FLAT] + k];
    mvp_fixed(&fmtx[o], &model[o]);
    k64_kgfx_mtx(l, &fmtx[o]);
    k64_kgfx_vtx(l, g_shape.v[0], SEGS + 1, 0);
    for (u32 r = 1; r < g_shape.rows; r++) {
      u32 cur = (r & 1) * 16, prev = 16 - cur;
      k64_kgfx_vtx(l, g_shape.v[r], SEGS + 1, cur);
      if (!qn_ready) {                                    // quad-centre normals, built once
        float th = K64_PI * ((float)r - 0.5f) / (rows - 1.f), s = k64_sinf(th), c = k64_cosf(th);
        for (u32 i = 0; i < SEGS; i++) {
          float ph = 2 * K64_PI * ((float)i + 0.5f) / SEGS;
          qn[r][i][0] = s * k64_cosf(ph); qn[r][i][1] = c; qn[r][i][2] = s * k64_sinf(ph);
        }
        if (r == g_shape.rows - 1) qn_ready = true;
      }
      for (u32 i = 0; i < SEGS; i++) {
        float nw[3];
        xform_dir(nw, &rot[o], qn[r][i]);
        float pw[3] = { objx[o] + nw[0], objy[o] + nw[1], depth[o] * -1.f + eye.z + nw[2] };
        float vx = eye.x - pw[0], vy = eye.y - pw[1], vz = eye.z - pw[2];
        if (nw[0] * vx + nw[1] * vy + nw[2] * vz <= 0) continue;          // faces away
        float d = nw[0] * L[0] + nw[1] * L[1] + nw[2] * L[2];
        float kk = (0.30f + (d > 0 ? d * 0.80f : 0)) * (((r + i) & 1) ? 0.72f : 1.f);
        u32 col = k64_flat_color_lit(pal[o][0], pal[o][1], pal[o][2], kk);
        if (col != last) {
          last = col; fill_color_changes++;
          u64 *p = rc;
          rc += k64_rmode_flat_cmds(rc, col);
          k64_kgfx_rdp(l, p, 8);
        }
        k64_kgfx_tri2(l, prev + i, cur + i + 1, cur + i, prev + i, prev + i + 1, cur + i + 1);
      }
    }
  }
  k64_dcache_writeback(fill_cmds, (u32)(rc - fill_cmds) * 8);
  k64_dcache_writeback(fmtx, sizeof fmtx);
}

// COPY: tiled background (one wrapped rectangle) and a pre-rendered sprite per sphere, far to near.
static void draw_copy(const u16 *ord, k64_tex_t *bg, const k64_tex_t *spr) {
  k64_rdp_set_other_modes(K64_OM_COPY);
  k64_rdp_load_tex(0, 0, bg, K64_TEX_WRAP, K64_TEX_WRAP);
  k64_rdp_sprite(0, 0, 0, W, H);
  k64_rdp_set_other_modes(K64_OM_COPY_ALPHA);
  k64_rdp_load_tex(0, 0, spr, K64_TEX_CLAMP, K64_TEX_CLAMP);
  for (u32 k = 0; k < NOBJ; k++) {
    u32 o = ord[k];
    int sx = (int)(W / 2 + objx[o] * FOCAL / depth[o]) - SPR_W / 2;
    int sy = (int)(H / 2 - objy[o] * FOCAL / depth[o]) - SPR_H / 2;
    k64_rdp_sprite(0, sx, sy, SPR_W, SPR_H);
  }
}

// Renders one lit sphere into spr_px (RGBA16, alpha 0 around it) for the COPY mode.
static void render_sprite(u16 *zbuf) {
  k64_viewport_set(&vp_spr, SPR_W, SPR_H);
  k64_dcache_writeback(&vp_spr, sizeof vp_spr);
  k64_dcache_writeback_invalidate(spr_px, sizeof spr_px);
  k64_mat4_t p, v, vpm, rx, ry, m, a, mm;
  k64_mat4_perspective(&p, 33.4f * K64_PI / 180.f, (float)SPR_W / SPR_H, 1.f, 30.f);
  k64_mat4_lookat(&v, (k64_vec3_t){ 0, 0, 3.5f }, (k64_vec3_t){ 0, 0, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&vpm, &p, &v);
  k64_mat4_rotate_x(&rx, 0.4f);
  k64_mat4_rotate_y(&ry, 0.8f);
  k64_mat4_mul(&mm, &rx, &ry);
  k64_mat4_mul(&a, &vpm, &mm);
  k64_mat4_mul(&m, &a, &unit);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, SPR_W, SPR_H, spr_px, zbuf);
  k64_rdp_clear(0, true);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp_spr);
  k64_rmode_kgfx(&l, mode_cmds, K64_RM_GOURAUD, 0, K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING, 0, 0, 0);
  k64_mtx_to_fixed(&inst[0].mtx, &m);
  k64_kgfx_lights_set(&inst[0].lights, lt, 2, 36, 36, 48, &mm);
  k64_dcache_writeback(inst, sizeof inst[0]);
  k64_kgfx_mtx_lights(&l, &inst[0]);
  k64_kgfx_call(&l, g_shape.list);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  k64_kgfx_wait();
  k64_rmode_forget();
  k64_rdp_wait_idle();
  k64_dcache_invalidate(spr_px, sizeof spr_px);
  // The 1-bit alpha of a 5551 pixel is coverage: antialiased triangle edges leave holes inside
  // the sphere. Any colour is solid, black (the clear) is transparent.
  for (u32 i = 0; i < SPR_W * SPR_H; i++) spr_px[i] = (spr_px[i] & 0xFFFE) ? (u16)(spr_px[i] | 1) : 0;
  k64_dcache_writeback(spr_px, sizeof spr_px);
}

// ---- self-test: what FILL and COPY triangles do, against the 1-cycle triangle --------------
static const k64_svtx_t tv[3] = {
  { 6.25f, 4.5f, 0, 1, 255, 255, 255, 255, 6.25f, 4.5f }, { 52.f, 9.75f, 0, 1, 255, 255, 255, 255, 52.f, 9.75f },
  { 20.5f, 57.f, 0, 1, 255, 255, 255, 255, 20.5f, 57.f } };
static u16 snap[2][64 * 64];

static void test_tri(int kind, k64_tex_t *tex) {
  k64_dcache_writeback_invalidate(test_px, sizeof test_px);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, 64, 64, test_px, NULL);
  k64_rdp_clear(0, false);
  switch (kind) {
    case 0: k64_rdp_set_other_modes(K64_OM_FILL); k64_rdp_set_fill_color(0xFFFFFFFFu); break;
    case 1: k64_rdp_set_other_modes(K64_OM_1C_OPAQUE); k64_rdp_set_combine(K64_CC_PRIM); k64_rdp_set_prim_color(0xFFFFFFFFu); break;
    case 2: k64_rdp_set_other_modes(K64_OM_COPY); k64_rdp_load_tex(0, 0, tex, K64_TEX_WRAP, K64_TEX_WRAP); break;
    default: k64_rdp_set_other_modes(K64_OM_1C_OPAQUE); k64_rdp_set_combine(K64_CC_TEX); k64_rdp_load_tex(0, 0, tex, K64_TEX_WRAP, K64_TEX_WRAP); break;
  }
  k64_rdp_tri(kind >= 2 ? K64_TRI_TEX : 0, 0, &tv[0], &tv[1], &tv[2]);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(test_px, sizeof test_px);
}
static u32 count_set(const u16 *p) { u32 n = 0; for (u32 i = 0; i < 64 * 64; i++) n += p[i] != 0; return n; }
static void span(const u16 *p, u32 y, int *x0, int *x1) {
  *x0 = -1; *x1 = -1;
  for (int x = 0; x < 64; x++) if (p[y * 64 + x]) { if (*x0 < 0) *x0 = x; *x1 = x; }
}
static void selftest(k64_tex_t *tex, u16 *zbuf) {
  (void)zbuf;
  test_tri(0, tex); for (u32 i = 0; i < 64 * 64; i++) snap[0][i] = test_px[i];
  test_tri(1, tex); for (u32 i = 0; i < 64 * 64; i++) snap[1][i] = test_px[i];
  u32 nf = 0, n1 = count_set(snap[1]), xor_ = 0, fill_n = 0;
  for (u32 i = 0; i < 64 * 64; i++) { nf += snap[0][i] != 0; xor_ += (snap[0][i] != 0) != (snap[1][i] != 0); }
  fill_n = nf;
  k64_printf("[41] selftest FILL tri: %u px, 1-cycle tri: %u px, differing pixels %u\n", fill_n, n1, xor_);
  for (u32 y = 12; y <= 48; y += 18) {
    int a0, a1, b0, b1;
    span(snap[0], y, &a0, &a1); span(snap[1], y, &b0, &b1);
    k64_printf("[41]   row %u: FILL x %d..%d  1-cycle x %d..%d\n", y, a0, a1, b0, b1);
  }
  test_tri(2, tex); for (u32 i = 0; i < 64 * 64; i++) snap[0][i] = test_px[i];
  test_tri(3, tex); for (u32 i = 0; i < 64 * 64; i++) snap[1][i] = test_px[i];
  u32 nc = count_set(snap[0]), nt = count_set(snap[1]), same = 0, both = 0;
  for (u32 i = 0; i < 64 * 64; i++) if (snap[0][i] && snap[1][i]) { both++; same += snap[0][i] == snap[1][i]; }
  k64_printf("[41] selftest COPY tri: %u px, 1-cycle tex tri: %u px, same texel in %u of %u common pixels\n", nc, nt, same, both);
  for (u32 y = 12; y <= 48; y += 18) {
    int a0, a1, b0, b1;
    span(snap[0], y, &a0, &a1); span(snap[1], y, &b0, &b1);
    k64_printf("[41]   row %u: COPY x %d..%d  1-cycle x %d..%d\n", y, a0, a1, b0, b1);
  }
}

// ---- HQ pages -------------------------------------------------------------------------------
static void hq_init(void) {
  K64_ASSERT(k64_hq_from_blob(&hq[M_HQ_SUB], hq_sub) && k64_hq_from_blob(&hq[M_HQ_DETAIL], hq_det) &&
             k64_hq_from_blob(&hq[M_HQ_CI4R], hq_ci4) && k64_hq_from_blob(&hq[M_HQ_LUM8], hq_lum) &&
             k64_hq_from_blob(&hq[M_HQ_LUM4P], hq_lump));
  K64_ASSERT(k64_tex_from_blob(&hq_ref, hq_src));
  // BASE: the half-res RGBA16 as a one-texture LUM page with white vertices (tex * shade)
  k64_hq_t *b = &hq[M_HQ_BASE];
  b->mode = K64_HQ_LUM; b->ntex = 1; b->param = 1; b->width = b->height = 32;
  b->psnr_x100 = HQ_BASE_PSNR_X100; b->tmem_bytes = 2048;
  K64_ASSERT(k64_tex_from_blob(&b->tex[0], hq_half));
}

// 9x9 vertices of the quad, centred on the mode quad; colours from the blob (LUM x vertex colours) or white.
static void hq_grid_build(const k64_hq_t *h) {
  const float ppu = (0.5f * H) / (eye.z * 0.4663f);                // pixels per world unit at z = 0
  const float cx = ((float)(HQ_X + 64) - W * 0.5f) / ppu, cy = (H * 0.5f - (float)(HQ_Y + 64)) / ppu, half = 64.f / ppu;
  for (u32 j = 0; j < 9; j++)
    for (u32 i = 0; i < 9; i++) {
      u32 texel_s = i * h->width / 8, texel_t = j * h->height / 8;
      k64_vtx_t *v = &hq_grid[j * 9 + i];
      u8 r = 255, g = 255, bl = 255;
      if (h->mode == K64_HQ_LUM && h->param && h->extra_len >= 81 * 4) {
        const u8 *c = h->extra + (j * 9 + i) * 4;
        r = c[0]; g = c[1]; bl = c[2];
      }
      *v = (k64_vtx_t){ (s16)((cx - half + (float)i * half / 4.f) * UNIT), (s16)((cy + half - (float)j * half / 4.f) * UNIT), 0, 0,
                        r, g, bl, 255, (s16)(texel_s * 32), (s16)(texel_t * 32) };
    }
  k64_dcache_writeback(hq_grid, sizeof hq_grid);
}

// Source on the left: two 64x32 RGBA16 chunks (4 KB each) as 1-cycle rects at 2x.
static void hq_draw_ref(void) {
  k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_SAMPLE_BILINEAR);
  k64_rdp_set_combine(K64_CC_TEX);
  for (u32 c = 0; c < 2; c++) {
    k64_rdp_load_tex_sub(4, 0, &hq_ref, 0, c * 32, 64, 32);
    k64_rdp_tex_rect(4, 24, (int)(HQ_Y + c * 64), 128, 64, 0, 0, 512, 512);
  }
}

// The mode's quad: load + mode + 8x8 cells (CI4R: one batch per region, 16 palettes).
static void hq_draw(k64_kgfx_list_t *l, u32 mode, const k64_hq_t *h) {
  k64_mat4_t tr, m, a;
  k64_mat4_translate(&tr, 0, 0, 0);
  k64_mat4_mul(&a, &viewproj, &tr);
  k64_mat4_mul(&m, &a, &unit);
  k64_mtx_to_fixed(&hq_mtx, &m);
  k64_dcache_writeback(&hq_mtx, sizeof hq_mtx);
  k64_kgfx_mtx(l, &hq_mtx);
  k64_hq_kgfx(l, hq_cmds, h, 0, 0, K64_TEX_CLAMP, 0);
  if (mode == M_HQ_CI4R) {
    for (u32 r = 0; r < (u32)h->cols * h->rows; r++) {
      u32 rx = r % h->cols, ry = r / h->cols, cw = 8 / h->cols, ch = 8 / h->rows;     // cells per region
      k64_hq_region_cmds(hq_reg + r * K64_HQ_REGION_CMDS, 0, 0, h, r);
      k64_dcache_writeback(hq_reg + r * K64_HQ_REGION_CMDS, K64_HQ_REGION_CMDS * 8);
      k64_kgfx_rdp(l, hq_reg + r * K64_HQ_REGION_CMDS, K64_HQ_REGION_CMDS * 8);
      for (u32 j = 0; j <= ch; j++) k64_kgfx_vtx(l, &hq_grid[(ry * ch + j) * 9 + rx * cw], cw + 1, j * (cw + 1));
      for (u32 j = 0; j < ch; j++)
        for (u32 i = 0; i < cw; i++) {
          u32 tl = j * (cw + 1) + i, bl = tl + cw + 1;
          k64_kgfx_tri2(l, tl, bl + 1, bl, tl, tl + 1, bl + 1);
        }
    }
    return;
  }
  k64_kgfx_vtx(l, &hq_grid[0], 9, 0);
  for (u32 j = 1; j < 9; j++) {
    u32 cur = (j & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(l, &hq_grid[j * 9], 9, cur);
    for (u32 i = 0; i < 8; i++) k64_kgfx_tri2(l, prev + i, cur + i + 1, cur + i, prev + i, prev + i + 1, cur + i + 1);
  }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_mat4_perspective(&proj, 50.f * K64_PI / 180.f, (float)W / H, 1.f, 60.f);
  k64_mat4_lookat(&view, eye, (k64_vec3_t){ 0, 0, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);
  k64_mat4_scale(&unit, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  tex_build();
  shape_build(SHAPE_SPHERE, SPHERE_ROWS);
  k64_tex_t bg = g_tex;
  bg.levels = 1;                                         // the background only needs level 0
  k64_tex_t spr = { .width = SPR_W, .height = SPR_H, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                    .line_bytes = SPR_W * 2, .tmem_line = SPR_W * 2 / 8, .pixels = spr_px };
  hq_init();
  render_sprite(zbuf);
  // FILL / COPY triangles are undefined on HW (a run of tiny FILL triangles hangs the RDP, demo 42):
  // the self-test only runs with Z held at boot.
  k64_pad_poll();
  if (k64_pads[0].held & K64_PAD_Z) selftest(&bg, zbuf);

  bool autoplay = true;
  u32 hq_built = ~0u, mode = M_FILL, acc_n = 0, acc_cpu = 0, acc_rsp = 0, acc_rdp = 0, tris = 0, cpu_us = 0, rsp_us = 0, rdp_us = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    if (autoplay) mode = (frame / 40) % M_COUNT;
    scene_update((float)frame * 0.025f);
    for (u32 i = 0; i < NOBJ; i++) omode[i] = K64_RM_FLAT;         // the whole scene in one mode
    k64_rmode_batches_t bt;
    k64_rmode_batch(&bt, order, depth, omode, NOBJ);               // all in the FILL batch: far to near
    u16 near_first[NOBJ];
    for (u32 i = 0; i < NOBJ; i++) near_first[i] = order[NOBJ - 1 - i];
    k64_rmode_t rm = rm_of[mode];
    const k64_rmode_cfg_t *cfg = k64_rmode_cfg(rm);

    u32 t0 = k64_count();
    k64_rdp_wait_idle();
    u32 pb0 = DPC_PIPEBUSY & 0xFFFFFF;
    bool z = mode >= M_GOURAUD && mode < M_HQ0;
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, z ? zbuf : NULL);
    tris = 0; u32 t1 = t0, rsp_start = t0;
    if (mode >= M_HQ0) {
      const k64_hq_t *h = &hq[mode];
      k64_rdp_clear(BG16, false);
      hq_draw_ref();
      if (mode != hq_built) { hq_grid_build(h); hq_built = mode; }
      k64_rdp_wait_idle();
      pb0 = DPC_PIPEBUSY & 0xFFFFFF;                               // RDP time of the mode's quad only
      k64_kgfx_list_t l;
      k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
      k64_kgfx_viewport(&l, &vp);
      hq_draw(&l, mode, h);
      k64_kgfx_end(&l);
      t1 = k64_count();
      k64_kgfx_run(&l);
      rsp_start = k64_count();
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - rsp_start);
      tris = k64_kgfx_tri_count();
      k64_rmode_forget();
      k64_tex_tmem_forget();
      if (st) k64_printf("[41] kgfx status %x\n", st);
    } else if (mode == M_COPY) {
      draw_copy(order, &bg, &spr);
      t1 = k64_count(); rsp_start = t1;
    } else {
      k64_rdp_clear(BG16, z);
      if (z) {
        k64_rdp_set_other_modes(cfg->om);
        k64_rdp_set_combine(cfg->cc);
        k64_rdp_load_tex(0, 0, rm == K64_RM_MIP ? &g_tex : &bg, K64_TEX_WRAP, K64_TEX_WRAP);
      }
      k64_kgfx_list_t l;
      k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
      k64_kgfx_viewport(&l, &vp);
      u32 tile = rm == K64_RM_MIP ? K64_KGFX_LEVELS(TEX_LEVELS) : 0;
      k64_rmode_kgfx(&l, mode_cmds, rm, tile, K64_KGFX_CULL_BACK | (z ? K64_KGFX_LIGHTING : 0), BG_RGBA, 7, 16);
      k64_rmode_batches_t bz = bt;                                 // the Z modes: near to far
      bz.first[rm] = 0; bz.count[rm] = NOBJ;
      if (mode == M_FILL) draw_fill(&l, &bt, order);
      else draw_lit(&l, &bz, near_first, rm);
      k64_kgfx_end(&l);
      if (z) k64_dcache_writeback(inst, sizeof inst);
      t1 = k64_count();
      k64_kgfx_run(&l);
      rsp_start = k64_count();
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - rsp_start);
      tris = k64_kgfx_tri_count();
      k64_rmode_forget();
      if (st) k64_printf("[41] kgfx status %x\n", st);
    }
    cpu_us = K64_US(t1 - t0);
    if (mode == M_COPY) rsp_us = 0;
    k64_rdp_wait_idle();
    u32 busy = ((DPC_PIPEBUSY & 0xFFFFFF) - pb0) & 0xFFFFFF;
    rdp_us = busy * 2 / 125;                                       // 62.5 MHz GCLK
    if ((frame % 40) >= 20) { acc_n++; acc_cpu += cpu_us; acc_rsp += rsp_us; acc_rdp += rdp_us; }

    if (mode == M_COPY) {                                          // the checker would swallow the HUD text
      k64_rdp_set_other_modes(K64_OM_FILL);
      k64_rdp_set_fill_color(k64_fill_color(16, 20, 40));
      k64_rdp_fill_rect(0, 0, W, 44); k64_rdp_fill_rect(0, 204, W, H);
    }
    k64_text_printf(8, 8, 0xFFFFFFFF, "41 rdp modes  %s", mode_name[mode]);
    k64_text_printf(8, 20, 0xC0C0C0FF, "%s   L/R: mode", mode_note[mode]);
    if (mode == M_COPY) k64_text_printf(8, 32, 0xFF9060FF, "triangles not usable in COPY");
    k64_text_printf(8, 208, 0xFFE040FF, "tris %u  cpu %u  rsp %u  rdp %u us", tris, cpu_us, rsp_us, rdp_us);
    if (mode >= M_HQ0) {
      const k64_hq_t *h = &hq[mode];
      k64_text_printf(24, 44, 0xC0C0C0FF, "source 64x64");
      k64_text_printf(HQ_X, 44, 0xC0C0C0FF, "mode (%ux%u)", h->width, h->height);
      k64_text_printf(8, 220, 0xFFE040FF, "tmem %u B  psnr %u.%02u dB  (model)", h->tmem_bytes, h->psnr_x100 / 100, h->psnr_x100 % 100);
    } else
    k64_text_printf(8, 220, 0xFFE040FF, "rdp clk %u  (model, not HW)", busy);
    k64_pad_poll_end();
    u16 p = k64_pads[0].pressed;
    u32 prev_mode = mode;
    if (p & (K64_PAD_R | K64_PAD_RIGHT)) { autoplay = false; mode = (mode + 1) % M_COUNT; }
    if (p & (K64_PAD_L | K64_PAD_LEFT)) { autoplay = false; mode = (mode + M_COUNT - 1) % M_COUNT; }
    {                                                              // direct pick by C buttons (+ L: modes 4, 5); used by scripted tests
      u16 h = k64_pads[0].held;
      int pick = (h & K64_PAD_CUP) ? 0 : (h & K64_PAD_CDOWN) ? 1 : (h & K64_PAD_CLEFT) ? 2 : (h & K64_PAD_CRIGHT) ? 3 : -1;
      if (pick >= 0) { autoplay = false; mode = (h & K64_PAD_L) ? 4 + (u32)pick % 2 : (u32)pick; }
      if (pick >= 0 && (h & K64_PAD_A)) mode = M_HQ0 + (u32)pick;           // A + C: HQ pages 6..9
      if (pick >= 0 && (h & K64_PAD_B)) mode = M_HQ0 + 4 + (u32)pick % 2;   // B + C up/down: HQ pages 10, 11
    }
    if (mode != prev_mode) k64_printf("[41] pad: frame %u mode %s\n", frame, mode_name[mode]);
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if (autoplay && (frame % 40) == 39) {
      k64_printf("[41] %-14s tris %4u  cpu %5u rsp %5u rdp %5u us  (avg %u frames)%s\n", mode_name[mode], tris,
                 acc_cpu / acc_n, acc_rsp / acc_n, acc_rdp / acc_n, acc_n,
                 mode == M_FILL ? "" : "");
      acc_n = acc_cpu = acc_rsp = acc_rdp = 0;
    }
    if (autoplay && (frame % 40) == 30 && mode == M_FILL) k64_printf("[41] FLAT colour changes per frame: %u\n", fill_color_changes);
  }
}
