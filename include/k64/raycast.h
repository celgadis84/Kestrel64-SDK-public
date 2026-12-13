// kestrel64-sdk — raycaster (docs/RAYCAST.md): grid maps drawn as screen columns, the classic
// "2.5D" first-person view. The CPU casts one ray per column (DDA over the grid) and writes a
// 16-byte record per wall / billboard column; the krc microcode (src/rsp/krc.S) turns the
// records into RDP commands (texture column load + one upright texture rectangle each, loads
// shared by neighbouring columns, shading by PRIM colour). The CPU never writes the per-column
// RDP commands itself.
//
// Art: one CI8 atlas, 64-byte rows (K64_RC_TH texels), one shared 256-entry RGBA5551 palette
// (index whose alpha is 0 is transparent: billboards). Row r of the atlas is one texture column
// from top to bottom, so the atlas is the textures transposed and stacked: wall texture i owns
// rows [i * tex_w, (i + 1) * tex_w); billboard frames own any run of rows. Bake it offline (a
// transposed PNG through k64bake ci8): nothing is converted at run time.
//
//   static k64_rc_col_t recs[1024] K64_ALIGN(16);  static u64 list[8192] K64_ALIGN(16);
//   static float depth[320];
//   k64_rc_init(&rc, &map, &art, recs, 1024, list, 8192, depth, 0, 0, 320, 240);
//   // per frame, after k64_rdp_attach, the RDP done with the last frame's list:
//   k64_rc_begin(&rc, &cam);               // floor / ceiling bands + walls
//   k64_rc_sprites(&rc, sprites, n);       // billboards, clipped by the walls' depth
//   k64_rc_end(&rc);                       // RSP expands, the list goes to the RDP
//
// Backends: K64_RC_COLUMNS (this one). K64_RC_WORLD (the same map baked to k64/world.h sectors,
// real 3D with kgfx) is planned on the same map format.
#pragma once
#include "hw.h"
#include "plane.h"

#define K64_RC_TH 64          // texels per texture column (atlas row width in bytes)

// Grid map: w x h cells, row-major; 0 = empty, k (1..63) = wall with texture k - 1.
// K64_RC_DOOR | k = a door / thin wall with texture k - 1, standing in the middle of its cell:
// across x (plane x = cell + 0.5, blocks moves along x) with K64_RC_DOOR_X, across y otherwise.
// `open` (optional, per cell, 0 shut .. 255 gone; the game animates it) slides it sideways:
// the visible part moves with it. `jamb` (optional, texture + 1) is drawn on the walls beside
// a door. `sky` (optional, per cell, nonzero = open to the sky) puts the sky (k64_rc_t.sky_*)
// instead of the ceiling over those cells.
typedef struct {
  const u8 *cells;
  u16 w, h;
  const u8 *open;
  const u8 *sky;
  u8 jamb;
} k64_rc_map_t;
#define K64_RC_DOOR   0x80
#define K64_RC_DOOR_X 0x40
#define K64_RC_TEX    0x3F  // texture + 1 bits of a cell

// Art: atlas (KSEG0, 16-aligned, rows of K64_RC_TH CI8 texels, one per texture column), its
// palette (8-aligned, 256 entries), columns per wall texture.
typedef struct {
  const u8 *atlas;
  const u16 *tlut;
  u16 tex_w;
} k64_rc_art_t;

// Camera: position in cells, view angle (radians, 0 = +x, pi/2 = +y), eye height (0 floor ..
// 1 ceiling, 0.5 middle), tan(horizontal fov / 2).
typedef struct {
  float x, y, angle, z, fov_tan;
} k64_rc_cam_t;

// One column record (the krc input): screen x0 .. x1, y0 .. y1 (exclusive, clipped), first
// texel at y0 (s10.5), texels per pixel (s5.10), atlas row (physical) | shade index (0..15).
typedef struct {
  s16 x0, x1, y0, y1;
  u16 s0, step;
  u32 tex;
} k64_rc_col_t;

// A billboard: position (cells), size (cells, its height; width = cols / K64_RC_TH of it), lift
// above the floor (cells), atlas rows first .. first + cols - 1 (left to right), flags
// (K64_RC_BRIGHT: no distance shading, e.g. fire, magic).
typedef struct {
  float x, y, size, lift;
  u16 first, cols;
  u16 flags, pad;
} k64_rc_sprite_t;
#define K64_RC_BRIGHT 1   // no distance shading
#define K64_RC_FLIP   2   // mirrored left to right

// Raycaster state.
typedef struct {
  const k64_rc_map_t *map;
  const k64_rc_art_t *art;
  k64_rc_col_t *rec;
  u32 n, cap;
  u64 *list, *lend, *lp;
  float *depth;                 // perpendicular distance per screen column (walls)
  s16 vx0, vy0, vx1, vy1;       // view (exclusive)
  u8 colw;                      // screen pixels per ray (1 or 2)
  bool over;                    // something did not fit (records or list)
  u32 pal[16];                  // PRIM colour per shade index
  u32 ceil[2], floor[2];        // gradients: far (horizon) and near colour, RGBA8888
  float fog;                    // distance (cells) at which the shade reaches index 7 / 15
  float cx, cy, dx, dy, px, py; // camera: position, direction, plane (= fov_tan * right)
  float proj, horizon;          // pixels per cell at distance 1, horizon y
  float eyez, ang;
  u16 sky_first, sky_cols;      // sky panorama: atlas rows sky_first .. + sky_cols - 1 over 360
                                // degrees (left to right = increasing angle), top .. horizon
  // Textured floor / ceiling (NULL: the gradient bands): k64/plane.h planes of the map, one
  // 32 x 32 tile per cell (plane texel = 1/32 cell), drawn by kgfx under the walls with the
  // walls' distance shading (pal[0..7]). The ceiling plane is seen mirrored about the horizon.
  // Only the cells the rays crossed are drawn (vis: w * h bytes, allocated on first use).
  // They run on the RSP while the CPU goes on: with planes set, no other RDP / RSP use
  // between k64_rc_begin and k64_rc_end (which waits for them).
  const k64_plane_t *floor_plane, *ceil_plane;
  u8 *vis;
} k64_rc_t;

// Sets up rc: records (16-aligned, cap of them), the RDP list (16-aligned, `words` u64; written
// back + invalidated here), the depth buffer (x1 - x0 floats) and the view (x0, y0) - (x1, y1).
// Default shading: 8 steps to black by distance, the y-facing side one step darker; flat grey
// gradients (k64_rc_colors).
void k64_rc_init(k64_rc_t *rc, const k64_rc_map_t *map, const k64_rc_art_t *art, k64_rc_col_t *rec,
                 u32 cap, u64 *list, u32 words, float *depth, int x0, int y0, int x1, int y1);
// Ceiling and floor gradients (horizon colour, edge colour; RGBA8888) and the fog distance.
void k64_rc_colors(k64_rc_t *rc, u32 ceil_far, u32 ceil_near, u32 floor_far, u32 floor_near, float fog);
// Starts a frame: writes the frame state + floor / ceiling into the list and casts the walls.
void k64_rc_begin(k64_rc_t *rc, const k64_rc_cam_t *cam);
// Adds billboards (any order: sorted far to near here; the array is reordered).
void k64_rc_sprites(k64_rc_t *rc, k64_rc_sprite_t *s, u32 n);
// Screen-space image, no depth test (weapon view, HUD): atlas rows first .. first + cols - 1
// stretched over (x, y) - (x + w, y + h), shade index `shade` (0: full colour). One row over a
// wide rectangle is a solid bar. Drawn in call order after everything added before it.
void k64_rc_overlay(k64_rc_t *rc, int x, int y, int w, int h, u32 first, u32 cols, u32 shade);
// Expands the records on the RSP (krc) and sends the list to the RDP. Leaves the RDP state
// unknown to the CPU trackers (rdpmode). Returns false when something did not fit.
bool k64_rc_end(k64_rc_t *rc);

// Cell at (x, y) (outside the map = 1, a wall).
K64_INLINE u8 k64_rc_cell(const k64_rc_map_t *m, int x, int y) {
  return ((unsigned)x < m->w && (unsigned)y < m->h) ? m->cells[y * m->w + x] : 1;
}
// Whether a body can stand in cell (x, y): empty, or a door slid open (open >= 224).
K64_INLINE bool k64_rc_free(const k64_rc_map_t *m, int x, int y) {
  u8 c = k64_rc_cell(m, x, y);
  return !c || ((c & K64_RC_DOOR) && m->open && m->open[y * m->w + x] >= 224);
}
// Distance to the first wall or shut door part from (x, y) along angle a (cells; max when
// nothing is hit).
float k64_rc_trace(const k64_rc_map_t *m, float x, float y, float a, float max);
