// Demo 93 — engine material layer (k64/material.h, docs/MATERIAL.md): fifteen rotating objects, each
// drawn with one technique of a material set baked offline from materials.json by tools/k64mat.py
// (plain, trilinear mip, fog, unlit, palette, vertex colour, cutout, translucent, additive, scrolling
// water, decal, tint, emboss bump, shine layer, toon + ink). The set is resolved once at start; per
// object the program only calls k64_material_bind, which sends the prebuilt RDP words and only what
// differs from the last bound material.
//
// Controls: stick orbits the camera, A freezes the spin.
//
// Self-test (CPU, before the first frame): for every technique the baked record must equal, word
// for word, what the hand-written k64_mat_init / rmode calls build; a redundant bind emits 0
// words; on the first frame the picture has many distinct colours.
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/geo.h>
#include <k64/material.h>
#include <k64/rdpmode.h>
#include "mats.h"

#define W       320
#define H       240
#define UNIT    64.f
#define NEAR    0.3f
#define FAR     60.f
#define NOBJ    15
#define COLS    5
#define TS      32                          // all textures are 32 x 32

extern const u8 mats[], mats_end[];

// ---- procedural textures -----------------------------------------------------------------------
static u16 px_checker[TS * TS] K64_ALIGN(16), px_mip[TS * TS + 16 * 16] K64_ALIGN(16), px_leaf[TS * TS] K64_ALIGN(16);
static u16 px_dots[TS * TS] K64_ALIGN(16), px_env[TS * TS] K64_ALIGN(16), px_band[TS * TS] K64_ALIGN(16);
static u16 px_glow[TS * TS] K64_ALIGN(16), px_waves[TS * TS] K64_ALIGN(16), pal_tlut[256] K64_ALIGN(16);
static u8 px_height[TS * TS] K64_ALIGN(16), px_pal[TS * TS] K64_ALIGN(16);
static k64_tex_t t_checker, t_mip, t_leaf, t_dots, t_height, t_env, t_band, t_pal, t_glow, t_waves;
static const k64_tex_t *tex_table[K64MAT_NTEX];

static k64_tex_t tex16(const u16 *px, u32 fmt) {
  return (k64_tex_t){ .width = TS, .height = TS, .fmt = (u8)fmt, .siz = K64_SIZ_16, .line_bytes = TS * 2, .tmem_line = TS * 2 / 8,
                      .pixels = px };
}

static u16 box_px(const u16 *src, u32 x, u32 y, u32 n) {       // 2x2 average of one level into the next
  u32 r = 0, g = 0, b = 0;
  for (u32 k = 0; k < 4; k++) {
    u16 p = src[(y * 2 + (k >> 1)) * n + x * 2 + (k & 1)];
    r += (p >> 11) & 31; g += (p >> 6) & 31; b += (p >> 1) & 31;
  }
  return (u16)((r / 4) << 11 | (g / 4) << 6 | (b / 4) << 1 | 1);
}

static void build_textures(void) {
  for (int y = 0; y < TS; y++)
    for (int x = 0; x < TS; x++) {
      bool c = ((x >> 2) ^ (y >> 2)) & 1, c2 = ((x >> 1) ^ (y >> 1)) & 1;
      px_checker[y * TS + x] = c ? k64_rgba16(230, 200, 120, 255) : k64_rgba16(90, 60, 40, 255);
      px_mip[y * TS + x] = c2 ? k64_rgba16(250, 250, 250, 255) : k64_rgba16(20, 20, 30, 255);
      float dx = x - 15.5f, dy = y - 15.5f, r2 = dx * dx + dy * dy;
      px_leaf[y * TS + x] = (r2 < 13.f * 13.f && (x + y) % 9 != 0) ? k64_rgba16(60, (u8)(150 + (x * 3) % 60), 50, 255) : 0;
      dx = (x & 15) - 7.5f; dy = (y & 15) - 7.5f;
      px_dots[y * TS + x] = dx * dx + dy * dy < 20.f ? k64_rgba16(220, 40, 40, 255) : k64_rgba16(240, 240, 235, 255);
      // toon matcap: three bands of N.L, light from the upper left, cool shadow
      float nx = (x - 15.5f) / 16.f, ny = (15.5f - y) / 16.f, nz2 = 1.f - nx * nx - ny * ny;
      float nz = nz2 > 0.f ? k64_sqrtf(nz2) : 0.f, nl = nx * -0.5f + ny * 0.6f + nz * 0.62f;
      px_band[y * TS + x] = nl > 0.55f ? k64_rgba16(255, 120, 90, 255) : nl > 0.1f ? k64_rgba16(200, 70, 60, 255)
                                                                                    : k64_rgba16(90, 50, 110, 255);
      // glow: IA16 radial falloff (translucent / additive); waves: tileable IA16 stripes
      float d = k64_sqrtf(r2) / 16.f, a = d < 1.f ? (1.f - d) : 0.f;
      px_glow[y * TS + x] = (u16)((200 + (u32)(55.f * a)) << 8 | (u32)(255.f * a * a));
      float wv = 0.5f + 0.5f * k64_sinf((float)y * (2.f * K64_PI / 16.f) + 2.f * k64_sinf((float)x * (2.f * K64_PI / 32.f)));
      px_waves[y * TS + x] = (u16)((120 + (u32)(120.f * wv)) << 8 | (u32)(90.f + 90.f * wv));
      px_pal[y * TS + x] = (u8)((x * 4 + y * 3 + ((x * y) >> 3)) & 255);
    }
  for (u32 y = 0; y < 16; y++)
    for (u32 x = 0; x < 16; x++) px_mip[TS * TS + y * 16 + x] = box_px(px_mip, x, y, TS);
  for (int i = 0; i < 256; i++)
    pal_tlut[i] = k64_rgba16((u8)(128 + 127 * k64_sinf(i * 0.049f)), (u8)(128 + 127 * k64_sinf(i * 0.031f + 2.f)),
                             (u8)(128 + 127 * k64_sinf(i * 0.021f + 4.f)), 255);
  k64_emboss_bricks(px_height, &t_height, TS, TS, 16, 8, 2, true, 777);
  k64_shine_env(px_env, &t_env, true);
  t_checker = tex16(px_checker, K64_FMT_RGBA);
  t_mip = tex16(px_mip, K64_FMT_RGBA);
  t_mip.levels = 2;
  t_leaf = tex16(px_leaf, K64_FMT_RGBA);
  t_dots = tex16(px_dots, K64_FMT_RGBA);
  t_band = tex16(px_band, K64_FMT_RGBA);
  t_glow = tex16(px_glow, K64_FMT_IA);
  t_waves = tex16(px_waves, K64_FMT_IA);
  t_pal = (k64_tex_t){ .width = TS, .height = TS, .fmt = K64_FMT_CI, .siz = K64_SIZ_8, .tlut_count = 256, .line_bytes = TS,
                       .tmem_line = TS / 8, .pixels = px_pal, .tlut = pal_tlut };
  k64_dcache_writeback(px_checker, sizeof px_checker); k64_dcache_writeback(px_mip, sizeof px_mip);
  k64_dcache_writeback(px_leaf, sizeof px_leaf); k64_dcache_writeback(px_dots, sizeof px_dots);
  k64_dcache_writeback(px_band, sizeof px_band); k64_dcache_writeback(px_glow, sizeof px_glow);
  k64_dcache_writeback(px_waves, sizeof px_waves); k64_dcache_writeback(px_pal, sizeof px_pal);
  k64_dcache_writeback(pal_tlut, sizeof pal_tlut);
  tex_table[K64MAT_TEX_CHECKER] = &t_checker; tex_table[K64MAT_TEX_MIPCHK] = &t_mip;
  tex_table[K64MAT_TEX_LEAF] = &t_leaf; tex_table[K64MAT_TEX_DOTS] = &t_dots;
  tex_table[K64MAT_TEX_HEIGHT] = &t_height; tex_table[K64MAT_TEX_ENV] = &t_env;
  tex_table[K64MAT_TEX_BAND] = &t_band; tex_table[K64MAT_TEX_PAL] = &t_pal;
  tex_table[K64MAT_TEX_GLOW] = &t_glow; tex_table[K64MAT_TEX_WAVES] = &t_waves;
}

// ---- models ------------------------------------------------------------------------------------
#define V(x, y, z) ((k64_vec3_t){ x, y, z })
#define NRING 8
#define NSEG  12
static k64_geo_t box_g, vbox_g, ball_g, hull_g;
static k64_vtx_t box_v[4 * 6] K64_ALIGN(16), vbox_v[4 * 6] K64_ALIGN(16);
static k64_vtx_t ball_v[4 * NRING * NSEG] K64_ALIGN(16), hull_v[4 * NRING * NSEG] K64_ALIGN(16);

// UV sphere with smooth normals (no uv: toon / shine use texgen), quads counter-clockwise from outside.
static void sphere(k64_geo_t *g, float r) {
  for (int i = 0; i < NRING; i++)
    for (int j = 0; j < NSEG; j++) {
      k64_vtx_t *v = &g->v[g->nq++ * 4];
      static const int di[4] = { 1, 1, 0, 0 }, dj[4] = { 0, 1, 1, 0 };
      for (int k = 0; k < 4; k++) {
        float th = K64_PI * (float)(i + di[k]) / NRING, ph = 2.f * K64_PI * (float)(j + dj[k]) / NSEG, st = k64_sinf(th);
        k64_vec3_t n = V(st * k64_cosf(ph), k64_cosf(th), -st * k64_sinf(ph));
        v[k] = (k64_vtx_t){ (s16)(n.x * r * g->unit), (s16)(n.y * r * g->unit), (s16)(n.z * r * g->unit),
                            k64_kgfx_pack_normal(n.x, n.y, n.z), g->r, g->g, g->b, 255, 0, 0 };
      }
    }
}

static void build_models(void) {
  k64_geo_init(&box_g, box_v, 6, UNIT);
  k64_geo_tex(&box_g, TS, TS);
  k64_geo_color(&box_g, 255, 255, 255);
  k64_geo_box(&box_g, V(-0.4f, -0.4f, -0.4f), V(0.4f, 0.4f, 0.4f), 0.4f, 0.4f, K64_GEO_ALL);
  k64_geo_init(&vbox_g, vbox_v, 6, UNIT);
  k64_geo_color(&vbox_g, 240, 140, 40);
  k64_geo_box(&vbox_g, V(-0.4f, -0.4f, -0.4f), V(0.4f, 0.4f, 0.4f), 0.4f, 0.4f, K64_GEO_ALL);
  k64_geo_init(&ball_g, ball_v, NRING * NSEG, UNIT);
  k64_geo_color(&ball_g, 255, 255, 255);
  sphere(&ball_g, 0.46f);
  k64_geo_init(&hull_g, hull_v, NRING * NSEG, UNIT);
  k64_geo_color(&hull_g, 15, 10, 25);
  sphere(&hull_g, 0.46f * 1.07f);
  k64_dcache_writeback(box_v, sizeof box_v); k64_dcache_writeback(vbox_v, sizeof vbox_v);
  k64_dcache_writeback(ball_v, sizeof ball_v); k64_dcache_writeback(hull_v, sizeof hull_v);
}

// ---- scene -------------------------------------------------------------------------------------
enum { M_OPAQUE, M_XLU };                    // draw pass
typedef struct { const char *label; int mat, pass; } cell_t;
static const cell_t cells[NOBJ] = {
  { "plain", K64MAT_PLAIN, M_OPAQUE },         { "mip", K64MAT_PLAIN_MIP, M_OPAQUE },
  { "fog", K64MAT_FOG, M_OPAQUE },             { "unlit", K64MAT_UNLIT, M_OPAQUE },
  { "palette", K64MAT_PALETTE, M_OPAQUE },
  { "vcolor", K64MAT_VCOLOR, M_OPAQUE },       { "cutout", K64MAT_CUTOUT, M_OPAQUE },
  { "xlu", K64MAT_XLU, M_XLU },                { "add", K64MAT_ADD, M_XLU },
  { "water", K64MAT_WATER, M_XLU },
  { "decal", K64MAT_DECAL_BASE, M_OPAQUE },    { "tint", K64MAT_TINT, M_OPAQUE },
  { "emboss", K64MAT_EMBOSS, M_OPAQUE },       { "shine", K64MAT_METAL_BASE, M_OPAQUE },
  { "toon+ink", K64MAT_TOON, M_OPAQUE },
};

static k64_matset_t set;
static k64_mat_t mat_store[K64MAT_COUNT] K64_ALIGN(16);
static k64_matinfo_t info_store[K64MAT_COUNT];
static k64_mtxfx_t mtx[NOBJ] K64_ALIGN(16);
static k64_kgfx_lights_t lts[NOBJ];
static k64_kgfx_texgen_t tgs[NOBJ];
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[4096] K64_ALIGN(16);
static u64 emboss_cmds[64] K64_ALIGN(16);
static int label_x[NOBJ], label_y[NOBJ];
static bool frozen;
static u32 bind_cycles;

static void basis(k64_mat4_t *m, k64_vec3_t pos, k64_vec3_t ax, k64_vec3_t ay, k64_vec3_t az) {
  k64_mat4_identity(m);
  m->m[0][0] = ax.x; m->m[0][1] = ax.y; m->m[0][2] = ax.z;
  m->m[1][0] = ay.x; m->m[1][1] = ay.y; m->m[1][2] = ay.z;
  m->m[2][0] = az.x; m->m[2][1] = az.y; m->m[2][2] = az.z;
  m->m[3][0] = pos.x; m->m[3][1] = pos.y; m->m[3][2] = pos.z;
}

static k64_vec3_t cell_pos(int i) { return V(((i % COLS) - 2) * 1.3f, (1 - i / COLS) * 1.3f, i == 2 ? -1.f : 0.f); }

static u32 timed_bind(k64_kgfx_list_t *l, const k64_mat_t *m) {
  u32 t = k64_count();
  u32 w = k64_material_bind(l, m);
  bind_cycles += k64_count() - t;
  return w;
}

static void draw(const k64_mat4_t *viewproj, const k64_mat4_t *view, float spin) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_material_begin();
  bind_cycles = 0;
  const k64_kgfx_light_t lt[2] = { { V(0.45f, 0.75f, 0.5f), 230, 225, 215 }, { V(-0.6f, 0.2f, 0.4f), 70, 80, 110 } };
  k64_mat4_t model[NOBJ];
  for (int i = 0; i < NOBJ; i++) {
    float a = spin * 0.9f + (float)i * 0.45f, c = k64_cosf(a), s = k64_sinf(a);
    basis(&model[i], cell_pos(i), V(c, 0, -s), V(0, 1, 0), V(s, 0, c));
    k64_mat4_t sc, m, mvp;
    k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
    k64_mat4_mul(&m, &model[i], &sc);
    k64_mat4_mul(&mvp, viewproj, &m);
    k64_mtx_to_fixed(&mtx[i], &mvp);
    k64_kgfx_lights_set(&lts[i], lt, 2, 60, 60, 70, &model[i]);
    k64_vec3_t lp;
    label_x[i] = -1000;
    if (k64_project(&lp, viewproj, V(cell_pos(i).x, cell_pos(i).y - 0.62f, cell_pos(i).z), 0, 0, W, H)) {
      label_x[i] = (int)lp.x; label_y[i] = (int)lp.y;
    }
  }
  const k64_mat_t *M = set.mat;
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < NOBJ; i++) {
      const cell_t *c = &cells[i];
      if (c->pass != pass) continue;
      k64_kgfx_mtx(&l, &mtx[i]);
      k64_kgfx_lights(&l, &lts[i]);
      const k64_mat_t *m = &M[c->mat];
      if (c->mat == K64MAT_FOG) k64_kgfx_fog(&l, 5, 8);
      timed_bind(&l, m);
      if (c->mat == K64MAT_EMBOSS) {
        // light in the cube's own space: the world light carried through the rotation
        k64_vec3_t L = k64_vec3_normalize(V(lt[0].dir.x, lt[0].dir.y, lt[0].dir.z));
        k64_vec3_t ll = V(k64_vec3_dot(L, V(model[i].m[0][0], model[i].m[0][1], model[i].m[0][2])),
                          k64_vec3_dot(L, V(model[i].m[1][0], model[i].m[1][1], model[i].m[1][2])),
                          k64_vec3_dot(L, V(model[i].m[2][0], model[i].m[2][1], model[i].m[2][2])));
        k64_mat_emboss_draw(&l, m, box_g.v, box_g.nq, ll, emboss_cmds, K64_ARRAY_LEN(emboss_cmds));
        k64_material_begin();                       // the face blocks changed tile sizes / colours behind the cache
      } else if (c->mat == K64MAT_METAL_BASE || c->mat == K64MAT_TOON) {
        k64_mat4_t mv;
        k64_mat4_mul(&mv, view, &model[i]);
        if (c->mat == K64MAT_TOON) {
          k64_kgfx_texgen_set(&tgs[i], &mv, TS, TS);
          k64_dcache_writeback(&tgs[i], sizeof tgs[i]);
          k64_kgfx_texgen(&l, &tgs[i]);
          timed_bind(&l, m);
          k64_geo_draw(&l, ball_g.v, ball_g.nq);
          timed_bind(&l, k64_matset_find(&set, "ink"));
          k64_geo_draw(&l, hull_g.v, hull_g.nq);
        } else {
          k64_geo_draw(&l, ball_g.v, ball_g.nq);
          const k64_mat_t *sh = k64_matset_pass2(&set, m);
          k64_mat_shine_texgen(&tgs[i], sh, &mv);
          k64_kgfx_texgen(&l, &tgs[i]);
          timed_bind(&l, sh);
          k64_geo_draw(&l, ball_g.v, ball_g.nq);
        }
      } else if (c->mat == K64MAT_VCOLOR) {
        k64_geo_draw(&l, vbox_g.v, vbox_g.nq);
      } else {
        k64_geo_draw(&l, box_g.v, box_g.nq);
        if (c->mat == K64MAT_DECAL_BASE) {          // same vertices again in z decal mode
          timed_bind(&l, &M[K64MAT_DECAL]);
          k64_geo_draw(&l, box_g.v, box_g.nq);
        }
      }
      if (c->mat == K64MAT_FOG) k64_kgfx_fog_off(&l);
    }
  k64_kgfx_end(&l);
  k64_dcache_writeback(mtx, sizeof mtx);
  k64_dcache_writeback(lts, sizeof lts);
  k64_dcache_writeback(emboss_cmds, sizeof emboss_cmds);
  k64_kgfx_run(&l);
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[93] FAIL " __VA_ARGS__); } } while (0)

// The baked material `name` must equal `ref` word for word (SET_FOG_COLOR words, which the
// reference does not carry, are skipped): count, words, geometry mode, flags, texture.
static void same_as(const char *name, const k64_mat_t *ref) {
  const k64_mat_t *m = k64_matset_find(&set, name);
  CHECK(m != 0, "%s missing\n", name);
  if (!m) return;
  u32 j = 0, bad = 0;
  for (u32 i = 0; i < m->n; i++) {
    if ((m->rdp[i] >> 56) == 0x38) continue;
    if (j >= ref->n || m->rdp[i] != ref->rdp[j]) bad++;
    j++;
  }
  CHECK(j == ref->n && !bad, "%s words: %u vs %u, %u differ\n", name, j, ref->n, bad);
  CHECK(m->tri == ref->tri && m->tile == ref->tile && m->cull == ref->cull, "%s geom %x/%x/%x vs %x/%x/%x\n", name, m->tri,
        m->tile, m->cull, ref->tri, ref->tile, ref->cull);
  CHECK(m->flags == ref->flags && m->tex == ref->tex && m->gain == ref->gain, "%s flags %x vs %x\n", name, m->flags, ref->flags);
  CHECK(m->ntex == ref->ntex, "%s ntex %u vs %u\n", name, m->ntex, ref->ntex);
}

static void selftest_cpu(void) {
  static k64_mat_t r;
  const u32 W1 = K64_MAT_WRAP;
  k64_mat_init(&r, &t_checker, W1); same_as("plain", &r);
  k64_mat_init(&r, &t_mip, W1); same_as("plain_mip", &r);
  k64_mat_init(&r, &t_checker, W1 | K64_MAT_FOG); same_as("fog", &r);
  k64_mat_init(&r, &t_checker, W1 | K64_MAT_UNLIT); same_as("unlit", &r);
  k64_mat_init(&r, &t_pal, W1); same_as("palette", &r);
  k64_mat_init(&r, 0, 0); same_as("vcolor", &r);
  k64_mat_init(&r, &t_leaf, W1 | K64_MAT_CUTOUT | K64_MAT_TWO); same_as("cutout", &r);
  k64_mat_init(&r, &t_glow, K64_MAT_XLU); same_as("xlu", &r);
  k64_mat_init(&r, &t_glow, K64_MAT_ADD); same_as("add", &r);
  k64_mat_init(&r, &t_waves, W1 | K64_MAT_XLU); same_as("water", &r);
  k64_mat_init(&r, &t_checker, W1); same_as("decal_base", &r);
  k64_mat_init(&r, &t_dots, W1 | K64_MAT_ZREAD);            // decal: the same, z decal mode on top
  for (u32 i = 0; i < r.n; i++)
    if ((r.rdp[i] >> 56) == 0x2F) r.rdp[i] |= K64_OM_Z_MODE(3);
  same_as("decal", &r);
  // tint: texture x PRIM, written by hand (load words from k64_mat_init, then prim colour, modes, combiner)
  k64_mat_init(&r, &t_checker, W1 | K64_MAT_UNLIT);
  r.n = r.ntex;
  r.rdp[r.n++] = k64_rdpc_prim_color(0xFFA028FFu, 0, 0);
  r.rdp[r.n++] = k64_rdpc_other_modes(K64_OM_1C_OPAQUE | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR | K64_OM_ZBUF);
  r.rdp[r.n++] = k64_rdpc_combine(K64_CC_TEX_PRIM);
  r.tri = K64_TRI_TEX | K64_TRI_Z;
  same_as("tint", &r);
  k64_mat_init_emboss(&r, &t_height, 0, 0xC89678FFu, 90); same_as("emboss", &r);
  k64_mat_init_shine(&r, &t_env, 0, 0xB0B0A0FFu); same_as("shine", &r);
  k64_mat_init(&r, 0, 0); same_as("metal_base", &r);
  k64_mat_init(&r, &t_band, K64_MAT_UNLIT); r.cull |= K64_KGFX_TEXGEN; r.flags |= K64_MAT_TOON; same_as("toon", &r);
  k64_mat_init(&r, 0, K64_MAT_UNLIT); r.cull = K64_KGFX_CULL_FRONT; r.flags |= K64_MAT_INK; same_as("ink", &r);
  CHECK(k64_matset_pass2(&set, k64_matset_find(&set, "metal_base")) == k64_matset_find(&set, "shine"), "pass2\n");
  CHECK(k64_matset_pass2(&set, k64_matset_find(&set, "plain")) == 0, "pass2 none\n");

  // a redundant bind emits nothing: same material twice, and a bit-identical copy
  static u64 buf[512] K64_ALIGN(16);
  static k64_mat_t copy K64_ALIGN(16);
  for (u32 i = 0; i < set.count; i++) {
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, buf, K64_ARRAY_LEN(buf));
    k64_material_begin();
    u32 first = k64_material_bind(&l, &set.mat[i]), again = k64_material_bind(&l, &set.mat[i]);
    copy = set.mat[i];
    u32 same = k64_material_bind(&l, &copy);
    CHECK(first > 0 && again == 0 && same == 0, "redundant bind %u: %u / %u / %u words\n", i, first, again, same);
  }
  // delta: same texture, different modes (plain -> fog -> unlit) sends fewer words than a full bind
  {
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, buf, K64_ARRAY_LEN(buf));
    k64_material_begin();
    k64_material_bind(&l, k64_matset_find(&set, "plain"));
    u32 w = k64_material_bind(&l, k64_matset_find(&set, "unlit"));
    CHECK(w > 0 && w < 6, "plain -> unlit sent %u words\n", w);
  }
}

static void check_frame(const k64_surface_t *fb) {
  static u16 seen[64];
  u32 n = 0;
  for (int y = 20; y < 220; y += 2)
    for (int x = 10; x < W - 10; x += 2) {
      u16 p = ((const u16 *)fb->pixels)[y * fb->width + x];
      u32 k;
      for (k = 0; k < n; k++) if (seen[k] == p) break;
      if (k == n && n < 64) seen[n++] = p;
    }
  CHECK(n >= 40, "frame has %u distinct colours\n", n);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_dcache_writeback(&vp, sizeof vp);

  build_textures();
  build_models();
  bool ok = k64_matset_init(&set, mats, mat_store, info_store, K64MAT_COUNT, tex_table, K64MAT_NTEX);
  CHECK(ok && set.count == K64MAT_COUNT, "material set did not resolve\n");
  selftest_cpu();
  k64_printf("[93] self-test cpu: %u failures / %u checks\n", fails, checks);

  const float dt = 1.f / 30;
  float orbit = 0.f, dist = 6.6f, spin = 0.f, time = 0.f;
  u32 cpu_us = 0, rsp_us = 0, tot_binds = 0, tot_words = 0, tot_cyc = 0, nfr = 0;
  k64_view_t view = { 0 };
  const k64_surface_t *prev_fb = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    float sx = (float)pad->x / 80.f, sy = (float)pad->y / 80.f;
    if (sx * sx + sy * sy > 0.01f) { orbit += sx * dt; dist -= sy * 4.f * dt; }
    if (dist < 4.f) dist = 4.f;
    if (dist > 12.f) dist = 12.f;
    if (pad->pressed & K64_PAD_A) frozen = !frozen;
    if (!frozen) spin += dt;
    time += dt;
    view.eye = V(dist * k64_sinf(orbit), 0.4f, dist * k64_cosf(orbit));
    view.at = V(0, 0.1f, 0);
    view.up = V(0, 1, 0);
    view.fov = 50.f * K64_PI / 180.f;
    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, NEAR, FAR);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);
      k64_tex_tmem_forget();
      k64_rmode_forget();
      if (st) k64_printf("[93] kgfx status %x\n", st);
      if (frame == 1) {
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_fb->pixels, prev_fb->stride * prev_fb->height);
        check_frame(prev_fb);
        k64_printf("[93] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }
      k64_text_printf(8, 6, 0xFFFFFFFF, "kestrel64-sdk  93 materials  %s", fails ? "FAIL" : "PASS");
      for (int i = 0; i < NOBJ; i++)
        if (label_x[i] > -500) k64_text_printf(label_x[i] - (int)k64_strnlen(cells[i].label, 16) * 4, label_y[i], 0xFFE040FF, "%s", cells[i].label);
      u32 binds, words;
      k64_material_stats(&binds, &words);
      k64_text_printf(8, 228, 0xA0FFA0FF, "binds %u words %u  cpu %u us  rsp %u us", binds, words, cpu_us, rsp_us);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    k64_matset_animate(&set, time);          // water: uv scroll (edits the tile words before the list is built)

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(150, 170, 200, 255) * 0x10001u, true);
    draw(&viewproj, &vmx, spin);
    {
      u32 binds, words;
      k64_material_stats(&binds, &words);
      if (frame >= 2) { tot_binds += binds; tot_words += words; tot_cyc += bind_cycles; nfr++; }
      if (frame == 120) {
        u32 us100 = tot_binds ? K64_US((u64)tot_cyc * 100u) / tot_binds : 0;
        k64_printf("[93] bind us=%u.%02u words=%u.%02u (%u binds/frame)\n", us100 / 100, us100 % 100,
                   tot_words / tot_binds, (tot_words * 100u / tot_binds) % 100, tot_binds / nfr);
      }
    }
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);
    prev_fb = fb;
  }
}
