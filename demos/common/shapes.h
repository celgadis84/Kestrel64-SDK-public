// Shared by demos 41 and 42: procedural meshes (cube, sphere, torus, cylinder) recorded as one
// kgfx sub-list each, and a procedural mipmapped texture.
//
// A mesh is rows of SEGS + 1 vertices; band r (rows r-1 and r) is two triangles per segment.
// The two vertex rows of a band alternate between the halves of the kgfx vertex cache, so every
// vertex is transformed (and lit) once. The cube is 24 vertices (face normals) in one load.
#pragma once
#include <k64/k64.h>

#define UNIT       256                      // model units per world unit
#define SEGS       15
#define MAX_ROWS   16
#define TEX_SIZE   32

enum { SHAPE_CUBE, SHAPE_SPHERE, SHAPE_TORUS, SHAPE_CYLINDER, SHAPE_COUNT };
static const char *const shape_name[SHAPE_COUNT] = { "cube", "sphere", "torus", "cylinder" };

typedef struct {
  k64_vtx_t v[MAX_ROWS][SEGS + 1] K64_ALIGN(16);
  u64 list[MAX_ROWS * (SEGS + 2) + 8] K64_ALIGN(16);   // VTX / TRI2 ..., RET: run with k64_kgfx_call
  u32 tris;                                    // triangles in the list (before culling)
  u32 rows;
  int shape;
} shape_t;

static shape_t g_shape;

static void shape_vertex(k64_vtx_t *v, float px, float py, float pz, float nx, float ny, float nz, u8 r, u8 g, u8 b,
                         float su, float sv) {
  float l = k64_sqrtf(nx * nx + ny * ny + nz * nz);
  if (l > 0) { nx /= l; ny /= l; nz /= l; }
  *v = (k64_vtx_t){ (s16)(px * UNIT), (s16)(py * UNIT), (s16)(pz * UNIT), k64_kgfx_pack_normal(nx, ny, nz),
                    r, g, b, 255, (s16)(su * 32.f), (s16)(sv * 32.f) };   // s, t: texels in s10.5
}

// Rebuilds g_shape as `shape` with `rows` vertex rows (4..MAX_ROWS; the cube ignores it).
static void shape_build(int shape, u32 rows) {
  shape_t *S = &g_shape;
  S->shape = shape;
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, S->list, K64_ARRAY_LEN(S->list));
  if (shape == SHAPE_CUBE) {
    static const s8 corner[8][3] = { {-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1}, {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1} };
    static const u8 face[6][4] = { {0,3,2,1}, {4,5,6,7}, {0,1,5,4}, {3,7,6,2}, {0,4,7,3}, {1,2,6,5} };
    static const s8 n[6][3] = { {0,0,-1}, {0,0,1}, {0,-1,0}, {0,1,0}, {-1,0,0}, {1,0,0} };
    static const u8 col[6][3] = { {230,90,80}, {80,200,100}, {90,130,240}, {240,210,80}, {225,225,225}, {210,100,220} };
    static const u8 uv[4][2] = { {0,0}, {1,0}, {1,1}, {0,1} };
    k64_vtx_t *o = &S->v[0][0];
    for (int f = 0; f < 6; f++)
      for (int c = 0; c < 4; c++) {
        const s8 *p = corner[face[f][c]];
        shape_vertex(&o[f * 4 + c], p[0] * 0.78f, p[1] * 0.78f, p[2] * 0.78f, n[f][0], n[f][1], n[f][2],
                     col[f][0], col[f][1], col[f][2], uv[c][0] * 2.f * TEX_SIZE, uv[c][1] * 2.f * TEX_SIZE);
      }
    k64_kgfx_vtx(&l, o, 24, 0);
    for (int f = 0; f < 6; f++) k64_kgfx_tri2(&l, f * 4, f * 4 + 1, f * 4 + 2, f * 4, f * 4 + 2, f * 4 + 3);
    S->tris = 12; S->rows = 1;
  } else {
    if (rows < 4) rows = 4;
    if (shape == SHAPE_CYLINDER) rows = 6;
    if (rows > MAX_ROWS) rows = MAX_ROWS;
    for (u32 r = 0; r < rows; r++) {
      float v = (float)r / (rows - 1);
      for (u32 i = 0; i <= SEGS; i++) {
        float u = (float)i / SEGS, ph = 2 * K64_PI * u, cp = k64_cosf(ph), sp = k64_sinf(ph);
        u8 shade = (u8)(170 + 70 * ((r + i) & 1));
        k64_vtx_t *o = &S->v[r][i];
        float su = u * 2.f * TEX_SIZE, sv = v * TEX_SIZE;
        switch (shape) {
          case SHAPE_SPHERE: {
            float th = K64_PI * v, s = k64_sinf(th), c = k64_cosf(th);
            shape_vertex(o, s * cp, c, s * sp, s * cp, c, s * sp, 235, shade, 190, su, sv);
            break;
          }
          case SHAPE_TORUS: {                // rows go around the ring, segments around the tube
            float th = 2 * K64_PI * v, ct = k64_cosf(th), st = k64_sinf(th), d = 0.68f + 0.32f * cp;
            shape_vertex(o, d * ct, 0.32f * sp, d * st, cp * ct, sp, cp * st, shade, 205, 245, su, v * 2.f * TEX_SIZE);
            break;
          }
          default: {                         // cylinder: top cap (centre, edge), side (top, bottom), bottom cap
            static const float rad[6] = { 0, 0.85f, 0.85f, 0.85f, 0.85f, 0 };
            static const float y[6] = { 0.9f, 0.9f, 0.9f, -0.9f, -0.9f, -0.9f };
            bool cap = r < 2 || r > 3;
            float nx = cap ? 0 : cp, ny = r < 2 ? 1.f : (r > 3 ? -1.f : 0), nz = cap ? 0 : sp;
            shape_vertex(o, rad[r] * cp, y[r], rad[r] * sp, nx, ny, nz, 230, shade, 120, su, cap ? 0.3f * TEX_SIZE * (rad[r] > 0) : sv);
            break;
          }
        }
      }
    }
    k64_dcache_writeback(S->v, sizeof S->v);
    k64_kgfx_vtx(&l, S->v[0], SEGS + 1, 0);
    u32 tris = 0;
    for (u32 r = 1; r < rows; r++) {
      u32 cur = (r & 1) * 16, prev = 16 - cur;
      k64_kgfx_vtx(&l, S->v[r], SEGS + 1, cur);
      if (shape == SHAPE_CYLINDER && (r == 2 || r == 4)) continue;   // same ring, new normal: no band
      for (u32 i = 0; i < SEGS; i++)
        k64_kgfx_tri2(&l, prev + i, cur + i + 1, cur + i, prev + i, prev + i + 1, cur + i + 1);
      tris += 2 * SEGS;
    }
    S->tris = tris; S->rows = rows;
  }
  k64_kgfx_ret(&l);
  k64_dcache_writeback(S->v, sizeof S->v);
  k64_dcache_writeback(S->list, (u32)(l.cur - l.base) * 8);
}

// ---- procedural texture: 32x32 RGBA16 checker + stripe, with a box-filtered mip chain ----
#define TEX_LEVELS 6
static u16 tex_px[1536] K64_ALIGN(16);
static k64_tex_t g_tex;

static void tex_build(void) {
  u8 rgb[TEX_SIZE][TEX_SIZE][3], nxt[TEX_SIZE][TEX_SIZE][3];
  for (int y = 0; y < TEX_SIZE; y++)
    for (int x = 0; x < TEX_SIZE; x++) {
      bool a = ((x >> 3) + (y >> 3)) & 1;
      u8 *p = rgb[y][x];
      p[0] = a ? 240 : 70; p[1] = a ? 235 : 110; p[2] = a ? 220 : 210;
      if (((x + y) & 15) < 2) { p[0] = 30; p[1] = 30; p[2] = 60; }
    }
  u16 *dst = tex_px;
  u32 w = TEX_SIZE;
  for (u32 lv = 0; lv < TEX_LEVELS; lv++) {
    u32 line = w * 2 < 8 ? 8 : w * 2;                     // bytes per row, 8-byte padded
    for (u32 y = 0; y < w; y++) {
      for (u32 x = 0; x < line / 2; x++)
        dst[y * (line / 2) + x] = x < w ? k64_rgba16(rgb[y][x][0], rgb[y][x][1], rgb[y][x][2], 255) : 0;
    }
    dst += w * (line / 2);
    u32 h = w / 2 ? w / 2 : 1;
    for (u32 y = 0; y < h; y++)
      for (u32 x = 0; x < h; x++)
        for (int c = 0; c < 3; c++) {
          u32 sy = y * 2, sx = x * 2;
          nxt[y][x][c] = (u8)((rgb[sy][sx][c] + rgb[sy][sx + 1][c] + rgb[sy + 1][sx][c] + rgb[sy + 1][sx + 1][c]) / 4);
        }
    for (u32 y = 0; y < h; y++)
      for (u32 x = 0; x < h; x++)
        for (int c = 0; c < 3; c++) rgb[y][x][c] = nxt[y][x][c];
    w = h;
  }
  k64_dcache_writeback(tex_px, sizeof tex_px);
  g_tex = (k64_tex_t){ .width = TEX_SIZE, .height = TEX_SIZE, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                       .line_bytes = TEX_SIZE * 2, .tmem_line = TEX_SIZE * 2 / 8, .pixels = tex_px,
                       .levels = TEX_LEVELS };
}
