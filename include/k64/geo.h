// kestrel64-sdk — procedural geometry: textured quads built at load time into a caller vertex
// buffer (4 k64_vtx_t per quad), drawn with k64_geo_draw. Shapes for worlds and props without a
// modelling tool: tiled walls, boxes, gable roofs, cylinders / cones, crossed billboards, a sky
// dome, and car-like hulls extruded from a side profile.
//
//   static k64_vtx_t wall_v[4 * 256];
//   k64_geo_t g;
//   k64_geo_init(&g, wall_v, 256, 64.f);           // 64 model units per metre
//   k64_geo_tex(&g, 32, 32);                        // UVs for a 32x32 texture
//   k64_geo_place(&g, (k64_vec3_t){ 10, 0, 4 }, 0.5f);
//   k64_geo_box(&g, lo, hi, 4.f, 3.f, K64_GEO_SIDES);   // one texture every 4 m x 3 m
//   ...
//   k64_mat_bind(&l, &brick); k64_geo_draw(&l, g.v, g.nq);
//
// One geo = one material (one batch); build each material's quads into its own geo. Points are
// in metres, placed by the current placement (yaw about +y, then translation) and scaled by
// `unit` into s16 model units: keep the world within +-32767 / unit metres. Texture coordinates
// are s10.5 texels, at most 1023: with a 32-texel texture that is 31 repeats per quad, longer
// quads are clamped (split long walls). Normals are per quad (flat) except cylinders and domes.
// Front faces are counter-clockwise seen from the front (kgfx).
#pragma once
#include "hw.h"
#include "fmath.h"
#include "kgfx.h"

typedef struct {
  k64_vtx_t *v;
  u32 nq, cap;                 // quads used / capacity
  float unit;                  // model units per metre
  float tw, th;                // texture size in texels (0: no texture coordinates)
  k64_vec3_t org;              // placement
  k64_vec3_t ax, ay, az;       // placement basis: where local x, y, z go
  u8 r, g, b, a;               // colour of the next quads (material colour when lit)
  bool full;                   // a quad did not fit
} k64_geo_t;

enum { K64_GEO_PX = 1, K64_GEO_NX = 2, K64_GEO_PY = 4, K64_GEO_NY = 8, K64_GEO_PZ = 16, K64_GEO_NZ = 32,
       K64_GEO_SIDES = 1 | 2 | 16 | 32, K64_GEO_ALL = 63 };

// Empty geo over `buf` (4 * cap_quads vertices, caller owned); unit = model units per metre.
// Starts with no texture size, identity placement and colour white.
void k64_geo_init(k64_geo_t *g, k64_vtx_t *buf, u32 cap_quads, float unit);
// Texture size in texels for the UVs of the next quads (0 x 0 = no texture coordinates).
K64_INLINE void k64_geo_tex(k64_geo_t *g, u32 w, u32 h) { g->tw = (float)w; g->th = (float)h; }
// Colour of the next quads (alpha is set to 255).
K64_INLINE void k64_geo_color(k64_geo_t *g, u8 r, u8 gg, u8 b) { g->r = r; g->g = gg; g->b = b; g->a = 255; }
// Placement of the next shapes: rotate by `yaw` about +y (radians, +x towards -z), then move to
// `org` (metres).
void k64_geo_place(k64_geo_t *g, k64_vec3_t org, float yaw);
// General placement: local x, y, z map to ax, ay, az (orthonormal, right-handed keeps the
// winding), then move to `org`. E.g. a cylinder lying along z: ax = +x, ay = +z, az = -y.
void k64_geo_place_basis(k64_geo_t *g, k64_vec3_t org, k64_vec3_t ax, k64_vec3_t ay, k64_vec3_t az);

// One quad: p[0] bottom-left, p[1] bottom-right, p[2] top-right, p[3] top-left seen from the front;
// uv in texture repeats (0..1 = the texture once; v = 0 at the top). `col` NULL = the current
// colour, `n` NULL = the face normal.
void k64_geo_quad_ex(k64_geo_t *g, const k64_vec3_t p[4], const float uv[4][2], const u8 (*col)[4],
                     const k64_vec3_t *n);
// Quad with the texture tiled every `tu` metres along p0->p1 and `tv` along p0->p3 (0 = once),
// anchored at the bottom-left corner (v counts down from the top so whole repeats line up with
// the top edge of a quad whose height is a multiple of tv).
void k64_geo_quad(k64_geo_t *g, k64_vec3_t p0, k64_vec3_t p1, k64_vec3_t p2, k64_vec3_t p3, float tu, float tv);
// Axis-aligned box (in placement space), faces by K64_GEO_* mask; sides tiled tu x tv, top and
// bottom tiled tu x tu.
void k64_geo_box(k64_geo_t *g, k64_vec3_t lo, k64_vec3_t hi, float tu, float tv, u32 faces);
// Gable roof over the box lo..hi (x/z), eaves at lo.y, ridge `h` higher, running along x when
// `along_x`; overhang `ov` metres. Two slopes plus the two gable triangles.
void k64_geo_gable(k64_geo_t *g, k64_vec3_t lo, k64_vec3_t hi, float h, float ov, bool along_x, float tu, float tv);
// Cylinder / cone / frustum about +y: base centre `c`, radii r0 (bottom) r1 (top, 0 = cone),
// height h, `sides` faces (3..32), smooth normals; texture wraps once around (`tu` repeats).
// `caps` closes the ends with the same texture mapped as a disc.
void k64_geo_cyl(k64_geo_t *g, k64_vec3_t c, float r0, float r1, float h, u32 sides, float tu, float tv, bool caps);
// Flat disc in the x/z plane (centre c, radius r, `sides` 3..32) facing +y (or -y when !up),
// texture mapped once over it (wheel hubs, manholes, lamp glows).
void k64_geo_disc(k64_geo_t *g, k64_vec3_t c, float r, u32 sides, bool up);
// Two crossed vertical quads (trees, grass, fences): centre of the base `c`, width w, height h.
// Use a two-sided cutout material.
void k64_geo_cross(k64_geo_t *g, k64_vec3_t c, float w, float h);
// Inside-facing dome (sky) of radius r around c: `rings` bands from the horizon (y = c.y - drop
// metres below it, so the fogged ground meets it) up to the zenith, `segs` around; vertex colours
// blend from `horizon` to `zenith` (RGB). Unlit material, no depth.
void k64_geo_dome(k64_geo_t *g, k64_vec3_t c, float r, float drop, u32 rings, u32 segs, const u8 horizon[3],
                  const u8 zenith[3]);

// Hull extruded across z from a side profile (cars, boats, bodies): points run from the back
// (-x) to the front (+x); each has its bottom y0, belt line y1 and top y2 heights, and the top's
// half width w2 (the body's half width is `hw` up to the belt line). Segment i joins points i and
// i+1; bit i of top_glass / side_glass sends its top quad / upper side quads to `glass` (window
// material) instead of `g`. Back and front faces close the ends.
typedef struct { float x, y0, y1, y2, w2; } k64_geo_prof_t;
void k64_geo_hull(k64_geo_t *g, k64_geo_t *glass, const k64_geo_prof_t *p, u32 n, float hw, u32 top_glass,
                  u32 side_glass);

// Draws quads (4 vertices each) in batches that fit the vertex cache. Needs the material bound
// (k64_mat_bind) and the matrix / lights loaded.
void k64_geo_draw(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 nq);

// Facing groups: back faces culled on the CPU a whole group at a time, so their vertices never
// reach the RSP (it transforms a vertex before it can reject the triangle). k64_geo_faces_build
// reorders the quads [first, first + n) of a static range (a world chunk of one material) into
// groups by the axis their flat face looks along (+x -x +y -y +z -z, then the rest), keeping for
// each axis group the plane nearest to the back side. k64_geo_faces_mask gives the groups that
// may face an eye (metres, the geo's space): a +x group is skipped when the eye is behind all
// of its planes. Axis-aligned levels lose about half their walls for six compares per range.
//
//   k64_geo_faces_build(&g, first, n, &f);                      // once, after building
//   u32 m = k64_geo_faces_mask(&f, eye);
//   for (u32 k = 0; k < K64_GEO_NFACE; k++)
//     if (m >> k & 1) k64_geo_draw(&l, g.v + f.start[k] * 4, f.start[k + 1] - f.start[k]);
#define K64_GEO_NFACE 7
typedef struct {
  u16 start[K64_GEO_NFACE + 1];   // quad index where each group starts; [NFACE] = the end
  float d[6];                     // +axis groups: lowest plane; -axis groups: highest (metres)
} k64_geo_faces_t;
// Reorders quads [first, first + n) of g in place into the facing groups (swaps whole quads, so
// draw order inside the range is lost), fills *f and writes the vertices back to RDRAM.
void k64_geo_faces_build(k64_geo_t *g, u32 first, u32 n, k64_geo_faces_t *f);
// Bit k of the result = group k may face `eye` (metres, the geo's space) and is not empty;
// bit 6 (quads not flat on an axis plane) is always set.
u32 k64_geo_faces_mask(const k64_geo_faces_t *f, k64_vec3_t eye);

// Frustum cells: a quad range split into runs of `per` consecutive quads, each with its bounds,
// so a range that wraps around the eye (sky dome, cloud cap, a ring of mountains) sends the RSP
// only the runs in view: it transforms every vertex of a quad before it can reject it.
// Lay the quads out so a run is compact in space (one azimuth sector of a ring, all its rings).
// k64_geo_cells_draw keeps the quad order (painter's order across runs holds).
//
//   k64_geo_cells_init(&c, v, nq, per);                   // once, after building
//   k64_frustum_from_matrix(&f, &mvp);                    // per frame, mvp = the range's matrix
//   k64_geo_cells_draw(&l, v, nq, &c, &f, K64_FRUSTUM_SIDES);
#define K64_GEO_MAXCELLS 32
typedef struct {
  u16 n, per;                                    // cells, quads per cell (the last may be short)
  float lo[K64_GEO_MAXCELLS][3], hi[K64_GEO_MAXCELLS][3];   // bounds in vertex units (model space)
} k64_geo_cells_t;
typedef struct k64_frustum k64_frustum_t;       // k64/frustum.h
#define K64_FRUSTUM_SIDES 0x0Fu                  // left, right, bottom, top: not near / far
#define K64_FRUSTUM_ALL   0x3Fu
// Cells of `per` quads over v[0 .. nq * 4); at most K64_GEO_MAXCELLS (per is raised to fit).
void k64_geo_cells_init(k64_geo_cells_t *c, const k64_vtx_t *v, u32 nq, u32 per);
// Draws the cells whose bounds meet the planes `planes` (bit i = plane i of k64_frustum_t) of `f`
// (built from the matrix the quads are drawn with), adjacent ones as one k64_geo_draw. Returns
// the quads sent.
u32 k64_geo_cells_draw(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 nq, const k64_geo_cells_t *c,
                       const k64_frustum_t *f, u32 planes);
