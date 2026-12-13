// kestrel64-sdk — transformed background planes: the rotation / scaling / perspective planes of
// the 16-bit consoles (docs/K2D.md "Planes").
//
// Names: the SNES calls its single rotating background "mode 7" (an affine map per scanline,
// perspective faked by changing the matrix every line from HDMA); the Saturn's VDP2 has
// "rotation scroll" planes (RBG0 / RBG1) with a per-line coefficient table, which give a true
// perspective floor, and a "screen over" setting that repeats a character or the map past the
// map's edge, the plane going on to the horizon ("infinite plane"). Here it is a *plane*: a
// tile map seen through a 3 x 3 projective transform (a homography) of map texels to screen
// pixels. k64_plane_view_affine builds the mode 7 kind (rotation, zoom, shear: no
// perspective), k64_plane_view_floor the perspective floor seen from a camera, any matrix
// works too. The map's outside is K64_PLANE_OVER_* (Saturn's screen over): wrap, one tile, or
// nothing.
//
// Data: a 256-colour TLUT, a tileset of 32 x 32 CI8 tiles (1 KB each, one TMEM load) and the
// map: one u16 tile index per cell, at up to K64_PLANE_LODS levels of detail (level k: cells of
// 32 << k map texels, the tiles downsampled from 2^k x 2^k level-0 cells). tools/k64plane.py
// bakes it all from an image (dedup, quantize, levels) into one blob (k64_plane_from_blob).
//
// Drawing: the CPU walks the visible part of the map as a quadtree (each cell at the coarsest
// level whose texels are at most about a pixel on screen) and writes four vertices + one tile
// load per cell; kgfx (the homography as its matrix) transforms, clips against the near limit
// and sets up two perspective-correct textured triangles per cell. The RDP does the per-pixel
// division, so the floor is exact (the Saturn's per-line table) and any matrix (roll, pitch)
// works.
#pragma once
#include "rdp.h"

#define K64_PLANE_LODS 4
#define K64_PLANE_TILE 32           // tile size (texels)
#define K64_PLANE_TILE_BYTES 1024   // 32 x 32 CI8

// Outside of the map (k64_plane_t.over).
enum {
  K64_PLANE_OVER_WRAP = 0,   // the map repeats
  K64_PLANE_OVER_TILE = 1,   // one tile (over_tile[level]) everywhere outside, to the horizon
  K64_PLANE_OVER_NONE = 2,   // nothing is drawn outside
};

// A plane: tile map + tileset + TLUT. All pointers KSEG0, 8-aligned.
typedef struct {
  u16 w, h;                       // level-0 map size in cells (multiples of 2^(nlod - 1))
  u8  nlod, over;                 // levels in map[]; K64_PLANE_OVER_*
  u16 ntiles;                     // tiles in the tileset
  u16 over_tile[K64_PLANE_LODS];  // per level: the tile outside the map (K64_PLANE_OVER_TILE)
  const u16 *tlut;                // 256 RGBA16 entries
  const u8 *tiles;                // ntiles x 1024 bytes (32 x 32 CI8, rows of 32 bytes)
  const u16 *map[K64_PLANE_LODS]; // level k: (w >> k) x (h >> k) tile indices, row major
} k64_plane_t;

// Fills p from a blob of tools/k64plane.py (KSEG0, 8-aligned, kept in place). false: not one.
bool k64_plane_from_blob(k64_plane_t *p, const void *blob);

// A view: map texel (u, v) -> homogeneous screen (X, Y, W) = m * (u, v, 1); the pixel is
// (X / W, Y / W). Points with W < near are cut away (behind / too close), with W > far not
// drawn (the draw distance; W is the depth for a floor view, 1 for an affine one).
// Swell (optional heightfield): the plane's vertices are lifted by a sum of travelling sines
// plus a few round bumps, so the floor rises and falls (water). The heights ride in the vertices'
// z and the view matrix's z column, so the RSP does the lifting (the CPU only evaluates the
// height of each cell corner once per draw, cached on the 32-texel lattice). Wavelengths should
// be several cells (>= 128 texels). k64_swell_height gives the same surface for sprites
// (k64_plane_project with z = height).
#define K64_SWELL_WAVES 3
#define K64_SWELL_BUMPS 6
typedef struct {
  float amp;       // texels of height
  float wavelen;   // map texels
  float dir;       // travel direction on the map (radians, 0 = map -v, clockwise like the camera yaw)
  float speed;     // texels per second
} k64_swell_wave_t;
typedef struct { float u, v, radius, amp; } k64_swell_bump_t;   // smooth round hill (1 - d^2/r^2)^2 (amp may be negative)
typedef struct {
  u32 nwaves, nbumps;
  float t;         // time (seconds)
  float shade;     // 0..1: how dark the troughs are (vertex colour; 0: no shading)
  k64_swell_wave_t wave[K64_SWELL_WAVES];
  k64_swell_bump_t bump[K64_SWELL_BUMPS];
} k64_swell_t;

// Height (texels) of the swell at map point (u, v).
float k64_swell_height(const k64_swell_t *s, float u, float v);

typedef struct {
  float m[3][3];
  float near, far;
  s16 clip[4];      // screen rectangle drawn (x0, y0, x1, y1; x1, y1 exclusive)
  float detail;     // pixels per tile texel above which a cell is split to the finer level (default 1.5)
  u32 flags;        // K64_PLANE_*
  float up[2];      // homogeneous screen (X, Y) per texel of height above the plane (sprites)
  float unit;       // pixels per map texel at W = 1 (k64_plane_project's scale)
  // K64_PLANE_CUE: depth cueing. Each vertex gets the colour cue[W / cue_w] (RGBA8, linearly
  // between entries, the last one beyond) and the texels are multiplied by it (fog to dark,
  // the raycaster's distance shading).
  const u32 *cue;
  u32 ncue;
  float cue_w;
  // Visibility (optional, NULL: everything in view): level-0 cell (x, y) is drawn only when
  // vis[y * w + x] & vis_bits (a coarser cell when any of its cells is), e.g. the cells a
  // raycaster's rays crossed. Nothing is drawn outside the map then.
  const u8 *vis;
  u8 vis_bits;
  const k64_swell_t *swell;   // optional heightfield (NULL: flat plane, output unchanged)
  // K64_PLANE_FOG (with K64_PLANE_CUE): the cue entries' alpha is the fog factor (0 = none, 255 = all fog colour), the RGB still
  // multiplies; the blender mixes fog_color (RGBA8888) in by it (K64_OM_1C_FOG_SHADE): the far floor melts into that colour.
  u32 fog_color;
} k64_plane_view_t;

enum {
  K64_PLANE_FILTER = 1,   // bilinear texture filter (default: point sampled, as the consoles)
  K64_PLANE_CUE = 2,      // depth cueing (view cue / ncue / cue_w)
  K64_PLANE_ASYNC = 4,    // k64_plane_draw returns with its last list still running (k64_plane_wait)
  K64_PLANE_FOG = 8,      // fog by the cue alpha (needs K64_PLANE_CUE; view fog_color)
};

// Mode 7 kind: the map point (cu, cv) lands on the screen point (ox, oy), the map is turned by
// `angle` (radians, clockwise on screen) and scaled by sx, sy (screen pixels per map texel;
// negative flips). clip: screen rectangle (x0, y0, x1, y1).
void k64_plane_view_affine(k64_plane_view_t *v, float cu, float cv, float angle, float sx, float sy,
                           float ox, float oy, const s16 clip[4]);

// Perspective floor camera: eye above map point (x, y) at `height` texels, looking along
// `yaw` (radians; 0 = map -v, up the map image; increasing clockwise seen from above), level. The horizon is
// the screen line `horizon` (moving it is the 16-bit way of looking up / down: a shear, no
// pitch); `cx` the screen column of the view axis; `focal` in pixels (screen width / 2 / tan of
// half the horizontal field of view). `far`: draw distance in texels (depth).
typedef struct {
  float x, y, height, yaw;
  float focal, cx, horizon;
  float near, far;
  float roll;       // radians: turns the picture about (cx, horizon) (banking)
} k64_plane_cam_t;
// Perspective floor kind: the plane seen by camera c, drawn inside clip (x0, y0, x1, y1).
void k64_plane_view_floor(k64_plane_view_t *v, const k64_plane_cam_t *c, const s16 clip[4]);

// Projects map point (u, v) (at height `z` above the plane, texels; 0 = on it) through the view:
// screen position and the scale of a map texel there (pixels per texel: a sprite standing on
// the floor drawn at its world size). false when behind / nearer than v->near.
bool k64_plane_project(const k64_plane_view_t *v, float u, float vv, float z, float *sx, float *sy,
                       float *scale);
// Inverse: the map point under screen pixel (x, y). false: that pixel shows no plane (above
// the horizon).
bool k64_plane_unproject(const k64_plane_view_t *v, float x, float y, float *u, float *vv);

// Tile index at level-0 cell (cx, cy) with the plane's outside rule (-1: nothing).
int k64_plane_cell(const k64_plane_t *p, int level, int cx, int cy);

// Draw statistics of the last k64_plane_draw: cells drawn, triangles sent (before the RSP's
// clipping), tile loads, kgfx lists run, and the time the CPU waited for them (us).
typedef struct { u32 cells, tris, loads, lists, wait_us; } k64_plane_stats_t;
extern k64_plane_stats_t k64_plane_stats;

// Draws the plane. The CPU walks the visible cells (a quadtree over the levels) and records
// a kgfx list: per cell four vertices in map units (around an origin, s16), the tile load
// when the tile changes and two triangles; the view goes in as kgfx's matrix, so the RSP
// transforms, clips (near limit, guard band) and sets up the perspective-correct triangles.
// Returns when the RSP is done. Sets its own RDP modes (1-cycle, perspective, TLUT;
// K64_PLANE_FILTER) and loads TMEM: the TLUT at TMEM 0x800 and each tile at 0 on tile 0
// (tile 7 for loading). Pixels the plane does not cover are left as they are (draw the sky /
// backdrop first; a plane with K64_PLANE_OVER_NONE leaves holes).
// The RDP state goes in the draw's kgfx list, so draws follow each other without the CPU
// touching the RDP stream. With K64_PLANE_ASYNC the call returns while the RSP still runs the
// last list (the next draw's CPU walk overlaps it); the plane's tiles and TLUT must stay
// untouched until k64_plane_wait().
void k64_plane_draw(const k64_plane_t *p, const k64_plane_view_t *v);

// Waits for the last K64_PLANE_ASYNC draw. Call it before any other RDP or RSP use.
void k64_plane_wait(void);

// ---- 16-bit tricks on palettes ----
// Rotates TLUT entries [first, first + count) by `step` places (palette cycling: water,
// lava, conveyor belts, track arrows). The TLUT is reloaded by the next draw.
void k64_pal_cycle(u16 *tlut, u32 first, u32 count, int step);
