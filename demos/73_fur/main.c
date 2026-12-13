// Demo 73 — fur and grass with shell texturing (k64/fx/fur.h): a patch of grass blowing in the
// wind, a striped bumblebee hovering over it and an animal (fox, squirrel or tabby cat) in it. Each surface is drawn as its skin plus N shells
// pushed out along the normals; an I8 strand texture, alpha-compared against a threshold that
// rises shell by shell, keeps only the texels whose strand reaches that height. The grass shells
// are rebuilt every frame with a wind droop, the bee's once, the animal's when it changes (each
// animal is 8-11 furry ellipsoids plus bare eyes and nose, its tail with longer fur).
//
// A toggles the fur (off = skin only), and it flips by itself every 128 frames so a headless run
// logs both costs; B switches the animal, and it changes by itself every 256 frames.
#include <k64/k64.h>
#include <k64/fx/fur.h>
#include <k64/mat.h>

#define UNIT  256                         // model units per world unit
#define GR    12                          // grass: grid quads per side
#define GSH   8                           //        shells
#define GTEX  16                          //        strand texels per quad
#define BJ    16                          // bee: segments round the body
#define BN    8                           //      and pole to pole
#define BSH   6                           //      shells
#define BTEX  8                           //      strand texels per quad
#define STR   32                          // strand texture size

static k64_vtx_t grass_v[(GR + 1) * (GR + 1)] K64_ALIGN(16);
static k64_vtx_t grass_sh[(GR + 1) * (GR + 1) * GSH] K64_ALIGN(16);
static k64_vtx_t bee_v[(BJ + 1) * (BN + 1)] K64_ALIGN(16);
static k64_vtx_t bee_sh[(BJ + 1) * (BN + 1) * BSH] K64_ALIGN(16);
static u8 grass_px[STR * STR] K64_ALIGN(8), bee_px[STR * STR] K64_ALIGN(8), fox_px[STR * STR] K64_ALIGN(8);
static k64_tex_t grass_tex, bee_tex, fox_tex;
static k64_mat_t grass_mat, bee_mat, fox_mat;       // K64_MAT_FUR
static k64_mtxfx_t mtx[3] K64_ALIGN(16);
static k64_kgfx_lights_t lights[3] K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[16384] K64_ALIGN(16);

// Animals (fox, squirrel, cat; B or every 256 frames switches): ellipsoids (segments round x
// rings pole to pole, poles on y) placed in model space, one shell set per part (the tail's fur
// is longer); eyes and nose are bare skin. Only the shown animal is built.
#define FSH   5                           // animal shells
#define FVMAX 1280
#define FPMAX 16
enum { F_FUR, F_BELLY, F_EAR, F_LEG, F_TAIL, F_BARE };
typedef struct { float x, y, z, rx, ry, rz, len; u8 seg, rings, kind; } fox_part_t;
typedef struct {
  const char *name;
  const fox_part_t *parts;
  u8 n;
  u8 coat[3], cream[3], dark[3];
  u8 socks, tail_tip, stripes;            // dark lower legs, cream tail end, tabby bands
  float droop;                            // tail fur droop (world units, -y)
  float scale;                            // drawn size (the squirrel is shown larger than life)
} animal_t;
static const fox_part_t fox_parts[] = {
  {  0.00f, 0.42f,  0.00f, 0.15f, 0.14f, 0.30f, 0.035f, 10, 6, F_BELLY },   // body
  {  0.00f, 0.53f,  0.26f, 0.11f, 0.14f, 0.11f, 0.035f, 8, 5, F_BELLY },   // neck
  {  0.00f, 0.67f,  0.38f, 0.11f, 0.10f, 0.11f, 0.030f, 8, 5, F_BELLY },   // head
  {  0.00f, 0.63f,  0.50f, 0.05f, 0.045f, 0.09f, 0.018f, 6, 4, F_BELLY },  // snout
  {  0.065f, 0.80f, 0.36f, 0.04f, 0.08f, 0.02f, 0.012f, 6, 3, F_EAR },      // ears
  { -0.065f, 0.80f, 0.36f, 0.04f, 0.08f, 0.02f, 0.012f, 6, 3, F_EAR },
  {  0.09f, 0.17f,  0.19f, 0.04f, 0.17f, 0.04f, 0.015f, 6, 3, F_LEG },      // legs
  { -0.09f, 0.17f,  0.19f, 0.04f, 0.17f, 0.04f, 0.015f, 6, 3, F_LEG },
  {  0.09f, 0.17f, -0.19f, 0.045f, 0.17f, 0.045f, 0.015f, 6, 3, F_LEG },
  { -0.09f, 0.17f, -0.19f, 0.045f, 0.17f, 0.045f, 0.015f, 6, 3, F_LEG },
  {  0.00f, 0.36f, -0.50f, 0.09f, 0.09f, 0.26f, 0.060f, 10, 6, F_TAIL },    // tail
  {  0.05f, 0.69f,  0.48f, 0.018f, 0.018f, 0.012f, 0, 5, 3, F_BARE },       // eyes
  { -0.05f, 0.69f,  0.48f, 0.018f, 0.018f, 0.012f, 0, 5, 3, F_BARE },
  {  0.00f, 0.635f, 0.59f, 0.022f, 0.018f, 0.015f, 0, 5, 3, F_BARE },       // nose
};
// Squirrel sitting up on its haunches, the bushy tail standing behind its back.
static const fox_part_t squirrel_parts[] = {
  {  0.00f, 0.22f,  0.00f, 0.10f, 0.15f, 0.10f, 0.030f, 10, 6, F_BELLY },   // body
  {  0.00f, 0.42f,  0.06f, 0.08f, 0.075f, 0.085f, 0.025f, 8, 5, F_BELLY },  // head
  {  0.00f, 0.40f,  0.14f, 0.04f, 0.035f, 0.05f, 0.015f, 6, 4, F_BELLY },   // snout
  {  0.045f, 0.51f, 0.04f, 0.022f, 0.045f, 0.012f, 0.012f, 6, 3, F_EAR },   // ears
  { -0.045f, 0.51f, 0.04f, 0.022f, 0.045f, 0.012f, 0.012f, 6, 3, F_EAR },
  {  0.05f, 0.25f,  0.10f, 0.025f, 0.06f, 0.025f, 0.012f, 6, 3, F_LEG },    // front paws
  { -0.05f, 0.25f,  0.10f, 0.025f, 0.06f, 0.025f, 0.012f, 6, 3, F_LEG },
  {  0.08f, 0.08f, -0.01f, 0.05f, 0.08f, 0.09f, 0.020f, 6, 3, F_LEG },      // haunches
  { -0.08f, 0.08f, -0.01f, 0.05f, 0.08f, 0.09f, 0.020f, 6, 3, F_LEG },
  {  0.00f, 0.36f, -0.17f, 0.08f, 0.24f, 0.08f, 0.070f, 10, 6, F_TAIL },    // tail
  {  0.04f, 0.44f,  0.12f, 0.014f, 0.014f, 0.010f, 0, 5, 3, F_BARE },       // eyes
  { -0.04f, 0.44f,  0.12f, 0.014f, 0.014f, 0.010f, 0, 5, 3, F_BARE },
  {  0.00f, 0.405f, 0.19f, 0.014f, 0.012f, 0.010f, 0, 5, 3, F_BARE },       // nose
};
// Tabby cat, tail up.
static const fox_part_t cat_parts[] = {
  {  0.00f, 0.36f,  0.00f, 0.12f, 0.12f, 0.26f, 0.025f, 10, 6, F_BELLY },   // body
  {  0.00f, 0.45f,  0.22f, 0.09f, 0.11f, 0.09f, 0.025f, 8, 5, F_BELLY },    // neck
  {  0.00f, 0.58f,  0.32f, 0.10f, 0.09f, 0.09f, 0.020f, 8, 5, F_BELLY },    // head
  {  0.00f, 0.55f,  0.40f, 0.045f, 0.035f, 0.04f, 0.012f, 6, 4, F_BELLY },  // muzzle
  {  0.06f, 0.68f,  0.31f, 0.035f, 0.05f, 0.015f, 0.008f, 6, 3, F_EAR },    // ears
  { -0.06f, 0.68f,  0.31f, 0.035f, 0.05f, 0.015f, 0.008f, 6, 3, F_EAR },
  {  0.07f, 0.15f,  0.16f, 0.035f, 0.15f, 0.035f, 0.012f, 6, 3, F_LEG },    // legs
  { -0.07f, 0.15f,  0.16f, 0.035f, 0.15f, 0.035f, 0.012f, 6, 3, F_LEG },
  {  0.07f, 0.15f, -0.16f, 0.04f, 0.15f, 0.04f, 0.012f, 6, 3, F_LEG },
  { -0.07f, 0.15f, -0.16f, 0.04f, 0.15f, 0.04f, 0.012f, 6, 3, F_LEG },
  {  0.00f, 0.50f, -0.30f, 0.035f, 0.20f, 0.035f, 0.020f, 8, 5, F_TAIL },   // tail
  {  0.04f, 0.60f,  0.40f, 0.016f, 0.016f, 0.010f, 0, 5, 3, F_BARE },       // eyes
  { -0.04f, 0.60f,  0.40f, 0.016f, 0.016f, 0.010f, 0, 5, 3, F_BARE },
  {  0.00f, 0.565f, 0.44f, 0.012f, 0.010f, 0.008f, 0, 5, 3, F_BARE },       // nose
};
static const animal_t animals[] = {
  { "fox", fox_parts, K64_ARRAY_LEN(fox_parts), { 214, 104, 34 }, { 238, 226, 204 }, { 34, 26, 22 },
    1, 1, 0, 0.02f, 1.f },
  { "squirrel", squirrel_parts, K64_ARRAY_LEN(squirrel_parts), { 156, 80, 36 }, { 232, 216, 188 },
    { 60, 36, 22 }, 0, 0, 0, -0.01f, 1.7f },
  { "cat", cat_parts, K64_ARRAY_LEN(cat_parts), { 160, 156, 148 }, { 236, 232, 224 }, { 40, 40, 42 },
    0, 0, 1, 0, 1.2f },
};
static u32 animal;
static k64_vtx_t fox_v[FVMAX] K64_ALIGN(16);
static k64_vtx_t fox_sh[FVMAX * FSH] K64_ALIGN(16);
static u16 fox_off[FPMAX];
static u64 rdp_cmds[(GSH + 1 + BSH + 1 + FSH + 1) * K64_FUR_SHELL_CMDS] K64_ALIGN(16);
static k64_mat4_t view;

static u32 rng = 7;
static u32 rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 16; }

// Grass: GR x GR quads over 4 x 4 units at y = 0, normals up, green with a little variation.
static void build_grass(void) {
  for (int i = 0; i <= GR; i++)
    for (int j = 0; j <= GR; j++) {
      u32 v = rnd() % 40;
      grass_v[i * (GR + 1) + j] = (k64_vtx_t){ (s16)((j * 4.f / GR - 2.f) * UNIT), 0, (s16)((2.f - i * 4.f / GR) * UNIT),
                                              k64_kgfx_pack_normal(0.f, 1.f, 0.f), (u8)(60 + v), (u8)(150 + v), (u8)(40 + v / 2), 255,
                                              (s16)(j * GTEX * 32), (s16)(i * GTEX * 32) };
    }
}

// Bee: ellipsoid along y (radius 0.3 round, 0.5 long; the model turns it on its side), black
// and yellow bands along y, a black head end.
static void build_bee(void) {
  for (int i = 0; i <= BJ; i++)
    for (int j = 0; j <= BN; j++) {
      float a = 2.f * K64_PI * i / BJ, b = K64_PI * j / BN - K64_PI / 2;
      float cx = k64_cosf(b) * k64_cosf(a), cy = k64_sinf(b), cz = k64_cosf(b) * k64_sinf(a);
      k64_vec3_t n = k64_vec3_normalize((k64_vec3_t){ cx / 0.3f, cy / 0.5f, cz / 0.3f });
      bool black = j <= 1 || j == 4 || j == 6;
      bee_v[i * (BN + 1) + j] = (k64_vtx_t){ (s16)(0.3f * cx * UNIT), (s16)(0.5f * cy * UNIT), (s16)(0.3f * cz * UNIT),
                                            k64_kgfx_pack_normal(n.x, n.y, n.z),
                                            black ? 40 : 250, black ? 34 : 196, black ? 30 : 40, 255,
                                            (s16)(i * BTEX * 32), (s16)(j * BTEX * 32) };
    }
}

// The current animal's parts into fox_v (coat, cream underside, dark ear tips / bare parts, plus
// the animal's socks, tail tip or tabby bands) and their shells into fox_sh (part p's shell k at
// fox_sh + fox_off[p] * FSH + (k - 1) * n). Called between frames (the RSP is idle).
static void build_animal(void) {
  const animal_t *an = &animals[animal];
  u32 o = 0;
  for (u32 p = 0; p < an->n; p++) {
    const fox_part_t *f = &an->parts[p];
    fox_off[p] = (u16)o;
    for (int i = 0; i <= f->seg; i++)
      for (int j = 0; j <= f->rings; j++) {
        float a = 2.f * K64_PI * i / f->seg, b = K64_PI * j / f->rings - K64_PI / 2;
        float cx = k64_cosf(b) * k64_cosf(a), cy = k64_sinf(b), cz = k64_cosf(b) * k64_sinf(a);
        k64_vec3_t n = k64_vec3_normalize((k64_vec3_t){ cx / f->rx, cy / f->ry, cz / f->rz });
        float px = f->x + f->rx * cx, py = f->y + f->ry * cy, pz = f->z + f->rz * cz;
        const u8 *c = an->coat;
        u8 band[3];
        if (an->stripes && f->kind != F_BARE && f->kind != F_EAR &&
            k64_sinf((f->kind == F_BELLY ? pz : py) * 45.f) > 0.45f) {
          for (u32 k = 0; k < 3; k++) band[k] = (u8)(an->coat[k] * 9 / 20);
          c = band;
        }
        if ((f->kind == F_BELLY && n.y < -0.35f) || (an->tail_tip && f->kind == F_TAIL && cz < -0.55f))
          c = an->cream;
        if ((f->kind == F_EAR && py > f->y + f->ry * 0.45f) || (an->socks && f->kind == F_LEG && py < 0.16f) ||
            f->kind == F_BARE)
          c = an->dark;
        u32 tx = f->seg >= 8 ? 8 : 5;                         // strand texels per quad
        float s = an->scale * UNIT;
        fox_v[o++] = (k64_vtx_t){ (s16)(px * s), (s16)(py * s), (s16)(pz * s),
                                  k64_kgfx_pack_normal(n.x, n.y, n.z), c[0], c[1], c[2], 255,
                                  (s16)(i * tx * 32), (s16)(j * tx * 32) };
      }
    u32 nv = o - fox_off[p];
    if (f->len > 0)
      k64_fur_shells(fox_sh + fox_off[p] * FSH, fox_v + fox_off[p], nv, FSH, f->len * an->scale * UNIT,
                     (k64_vec3_t){ 0, f->kind == F_TAIL ? -an->droop * an->scale * UNIT : 0, 0 });
  }
  k64_dcache_writeback(fox_v, o * sizeof fox_v[0]);
}

// Grid of rows x cols quads: rows of cols + 1 vertices, two rows per vertex load.
static void draw_grid(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 rows, u32 cols) {
  for (u32 i = 0; i < rows; i++) {
    k64_kgfx_vtx(l, v + i * (cols + 1), 2 * (cols + 1), 0);
    for (u32 j = 0; j < cols; j++) {
      u32 a = j, b = j + 1, c = cols + 2 + j, d = cols + 1 + j;
      k64_kgfx_tri2(l, a, b, c, a, c, d);
    }
  }
}

static u32 fur_object(k64_kgfx_list_t *l, u32 n, const k64_mat4_t *viewproj, const k64_mat4_t *model, u32 o,
                      const k64_mat_t *mat, const k64_vtx_t *skin, const k64_vtx_t *sh, u32 rows, u32 cols,
                      u32 shells) {
  k64_mat4_t sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, model, &sc);
  k64_mat4_mul(&sc, viewproj, &m);
  k64_mtx_to_fixed(&mtx[o], &sc);
  k64_kgfx_mtx(l, &mtx[o]);
  k64_kgfx_light_t dl = { k64_vec3_normalize((k64_vec3_t){ 0.4f, 0.8f, 0.5f }), 200, 195, 180 };
  k64_kgfx_lights_set(&lights[o], &dl, 1, 70, 72, 80, model);
  k64_kgfx_lights(l, &lights[o]);
  k64_mat_bind(l, mat);
  u32 nv = (rows + 1) * (cols + 1);
  for (u32 k = 0; k <= shells; k++) {
    n += k64_mat_fur_shell(l, mat, k, shells, rdp_cmds + n);
    draw_grid(l, k ? sh + (k - 1) * nv : skin, rows, cols);
  }
  return n;
}

// The animal: one shell state per k for every part (bare parts only in the skin pass).
static u32 fox_object(k64_kgfx_list_t *l, u32 n, const k64_mat4_t *viewproj, const k64_mat4_t *model, u32 shells) {
  k64_mat4_t sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, model, &sc);
  k64_mat4_mul(&sc, viewproj, &m);
  k64_mtx_to_fixed(&mtx[2], &sc);
  k64_kgfx_mtx(l, &mtx[2]);
  k64_kgfx_light_t dl = { k64_vec3_normalize((k64_vec3_t){ 0.4f, 0.8f, 0.5f }), 200, 195, 180 };
  k64_kgfx_lights_set(&lights[2], &dl, 1, 70, 72, 80, model);
  k64_kgfx_lights(l, &lights[2]);
  k64_mat_bind(l, &fox_mat);
  for (u32 k = 0; k <= shells; k++) {
    n += k64_mat_fur_shell(l, &fox_mat, k, shells, rdp_cmds + n);
    for (u32 p = 0; p < animals[animal].n; p++) {
      const fox_part_t *f = &animals[animal].parts[p];
      if (k && f->len == 0) continue;
      u32 nv = (f->seg + 1) * (f->rings + 1);
      draw_grid(l, k ? fox_sh + fox_off[p] * FSH + (k - 1) * nv : fox_v + fox_off[p], f->seg, f->rings);
    }
  }
  return n;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_viewport_set(&vp, 320, 240);
  build_grass();
  build_bee();
  build_animal();
  k64_dcache_writeback(grass_v, sizeof grass_v);
  k64_dcache_writeback(bee_v, sizeof bee_v);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_fur_strands(grass_px, &grass_tex, STR, 120, 1234);
  k64_fur_strands(bee_px, &bee_tex, STR, 210, 99);
  k64_fur_shells(bee_sh, bee_v, K64_ARRAY_LEN(bee_v), BSH, 0.07f * UNIT, (k64_vec3_t){ 0, 0, 0 });
  k64_mat_init_fur(&grass_mat, &grass_tex, K64_MAT_TWO, GSH, 0x303830FF, 0xF0FFD0FF);
  k64_mat_init_fur(&bee_mat, &bee_tex, 0, BSH, 0x282828FF, 0xFFFFFFFF);
  k64_fur_strands(fox_px, &fox_tex, STR, 230, 4321);
  k64_mat_init_fur(&fox_mat, &fox_tex, 0, FSH, 0x302018FF, 0xFFFFFFFF);
  k64_printf("[73] fur lod %u %u %u\n", k64_mat_fur_lod(&bee_mat, 1.f, 2.f, 8.f),
             k64_mat_fur_lod(&bee_mat, 5.f, 2.f, 8.f), k64_mat_fur_lod(&bee_mat, 9.f, 2.f, 8.f));
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);

  k64_mat4_t proj, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 0.5f, 50.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 1.6f, 3.2f }, (k64_vec3_t){ 0, 0.3f, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  bool fur = true;
  u32 cpu_us = 0, rsp_us = 0, rdp_clk = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count(), c0 = k64_rdp_clock();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(120, 160, 210, 255) * 0x10001u, true);

    float t = frame * 0.03f;
    float gust = 0.10f + 0.07f * k64_sinf(t * 1.7f);
    k64_fur_shells(grass_sh, grass_v, K64_ARRAY_LEN(grass_v), GSH, 0.22f * UNIT,
                   (k64_vec3_t){ gust * UNIT, 0, 0.04f * k64_sinf(t * 2.3f) * UNIT });

    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_mat4_t id, ry, rz, tr, model;
    k64_mat4_identity(&id);
    u32 n = fur_object(&l, 0, &viewproj, &id, 0, &grass_mat, grass_v, grass_sh, GR, GR, fur ? GSH : 0);
    k64_mat4_rotate_z(&rz, K64_PI / 2);
    k64_mat4_rotate_y(&ry, t * 0.8f);
    k64_mat4_mul(&model, &ry, &rz);
    k64_mat4_translate(&tr, 0, 0.75f + 0.08f * k64_sinf(t * 3.f), 0);
    k64_mat4_mul(&model, &tr, &model);
    n = fur_object(&l, n, &viewproj, &model, 1, &bee_mat, bee_v, bee_sh, BJ, BN, fur ? BSH : 0);
    k64_mat4_rotate_y(&ry, 0.9f + 0.4f * k64_sinf(t * 0.5f));
    k64_mat4_translate(&tr, -0.75f, 0, 1.1f);
    k64_mat4_mul(&model, &tr, &ry);
    n = fox_object(&l, n, &viewproj, &model, fur ? FSH : 0);
    k64_kgfx_end(&l);
    k64_dcache_writeback(rdp_cmds, n * 8);
    k64_dcache_writeback(mtx, sizeof mtx);
    k64_dcache_writeback(lights, sizeof lights);
    k64_kgfx_run(&l);

    u32 t1 = k64_count();
    u32 st = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t1);
    cpu_us = K64_US(t1 - t0);
    k64_rmode_forget();
    k64_tex_tmem_forget();
    if (st) k64_printf("[73] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  73 fur %s  %s", fur ? "on" : "off",
                    animals[animal].name);
    k64_text_printf(8, 208, 0xFFE040FF, "cpu %5u us  rsp %5u us", cpu_us, rsp_us);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: fur  B: animal", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[73] frame %u %s fur %s cpu %u us rsp %u us rdp %u clk\n", frame, animals[animal].name,
                 fur ? "on" : "off", cpu_us, rsp_us, rdp_clk);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame & 127) == 127) fur = !fur;
    if ((k64_pads[0].pressed & K64_PAD_B) || (frame & 255) == 255) {   // the RSP is idle here
      animal = (animal + 1) % K64_ARRAY_LEN(animals);
      build_animal();
    }
  }
}
