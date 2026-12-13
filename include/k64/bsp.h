// kestrel64-sdk — BSP levels from Doom-format maps (.k64b, baked by `k64bake.py bsp`).
//
//   k64_bsp_load(&b, blob);                          // relocates in place, once
//   k64_bsp_view(&b, &viewproj, eye);                // per frame: eye leaf -> cluster PVS + frustum
//   k64_bsp_draw(&b, &list);                         // per material: TMEM load + CALL per cluster
//   k64_bsp_move(&b, &pos, dx, dy, &body, &hit);     // walk with Doom-style collision
//
// The baker turns the map (walls per seg, floors / ceilings per subsector, sector light in the
// vertex colours) into kgfx sublists grouped in clusters: subtrees of the node tree. Drawing is
// the one of k64/world.h (the clusters are its sectors): the CPU walks the node tree only to find
// the eye's leaf, then tests the clusters the REJECT-based PVS lets through against the frustum
// and CALLs their sublists; the RSP transforms everything and makes the RDP commands.
//
// Two coordinate systems: the map's (x, y on the ground, z up, Doom units) for the collision and
// game calls, and the world's for drawing: world (x, y, z) = map (x, z, -y).
#pragma once
#include "world.h"
#include "raster.h"

// Blob header ('K6B1', big-endian, offsets from the blob's start).
typedef struct {
  char fourcc[4];
  u16 nverts, nlines, nsectors, nnodes, nleaves, nthings;
  u32 bmap_words;                         // BLOCKMAP lump, s16 words
  u32 off_verts, off_lines, off_sectors, off_nodes, off_leaves, off_things, off_bmap, off_world, world_size;
  u32 off_lod, lod_size;                  // far version of the world (0: none)
  u32 nsegs, off_segs;
  u32 off_sky, sky_size;                  // sky texture, CI8 (0: none)
  u32 nmovers, off_movers, off_mparents;  // movers and their parent clusters (u16 each)
  u32 off_sprites;                        // things drawn as sprites (k64_bsp_sprites_t; 0: none)
  u32 off_lights;                         // sectors whose light changes (k64_bsp_lights_t; 0: none)
  u32 off_anims;                          // animated textures (u16 count, u16 0, k64_bsp_anim_t[]; 0: none)
  u32 off_nav;                            // navigation grid (k64_bsp_nav_t + cells; 0: none)
} k64_bsp_hdr_t;

// Sectors whose light changes (Doom's sector specials 1, 2, 3, 4, 8, 12, 13, 17): the light
// curve (level -> vertex colour, as the baker lit the vertices), then `n` records. Each sector's
// floors, ceilings and walls are one cluster of their own (of both versions).
typedef struct { u16 n, pad; u8 curve[256]; } k64_bsp_lights_t;
typedef struct { u16 sector, cluster; u8 special, lo, hi, pad; } k64_bsp_light_t;
// A light sector at run time: its timer, level, glow direction, and its vertices.
typedef struct { s16 count; u8 level, up; u16 first_span, nspans; u32 first_vert; } k64_bsp_lstate_t;
typedef struct { k64_vtx_t *v; u32 n; } k64_bsp_vspan_t;
// One animated material: version (0 near, 1 far), frames, tics per frame, the frame its own
// texture is, the material, and the blob offset of the frames' texture offsets (u32 each).
typedef struct { u8 world, nframes, tics, phase; u16 mat, pad; u32 off_frames; } k64_bsp_anim_t;

// ---- things: the map's THINGS the baker found sprites for, each a billboard parallel to the
// view plane (Doom's way). Images are cut in bands of rows that fit TMEM as CI8 (a quad each).
typedef struct {
  u16 nthings, nkinds, nimages, nbands;
  u32 off_things, off_kinds, off_views, off_images, off_bands, off_light;   // from the blob's start
} k64_bsp_sprites_t;
#define K64_BSP_HANG 1                    // thing flag: hangs from the ceiling
#define K64_BSP_HIDDEN 0x100              // thing flag (set by the game): not drawn (picked up, taken over)
// A drawn thing: map position, facing (degrees), kind, the leaf under it, K64_BSP_HANG.
typedef struct { s16 x, y; u16 angle, kind, leaf, flags; } k64_bsp_sthing_t;
// Kind: nframes x nrot views from first_view (nrot 8: picked by the angle it is seen from),
// each frame shown `tics` tics (35 Hz).
typedef struct { u16 first_view, nframes; u8 nrot, tics; u16 flags; } k64_bsp_kind_t;
#define K64_BSP_VIEW_FLIP 0x8000          // view: image index | this when drawn mirrored
// Image: size, Doom offsets (left of the origin / above the feet), its bands.
typedef struct { u16 w, h; s16 left, top; u16 nbands, first_band; } k64_bsp_image_t;
// Band: rows [y0, y0 + h) of an image as a CI8 texture blob.
typedef struct { u16 y0, h; u32 off_tex; } k64_bsp_band_t;

// Navigation grid: square cells of `cell` map units, the first one at map (x, y), w * h of them
// row by row (y up) after this header, one byte each: K64_BSP_NAV_STAND when a body stands at
// its centre, K64_BSP_NAV_E/N/W/S when it can walk from there to the next cell that way (walls,
// steps over 24 and openings under 56 cut it; doors count as open), and in K64_BSP_NAV_DOOR the
// kind of door on or next to it: k64_bsp_flood looks at those doors as they stand and only
// passes a shut one it could open (by hand, or with the key in k64_bsp_t.keys).
typedef struct { s16 x, y; u16 w, h, cell, pad; } k64_bsp_nav_t;
#define K64_BSP_NAV_E 1
#define K64_BSP_NAV_N 2
#define K64_BSP_NAV_W 4
#define K64_BSP_NAV_S 8
#define K64_BSP_NAV_DOOR 0x70             // >> 4: 0 none, 1 by hand, 2-4 blue/yellow/red key, 5 remote
#define K64_BSP_NAV_STAND 0x80
typedef struct { s16 x, y; } k64_bsp_vert_t;
// Line flags (Doom's linedef flags).
#define K64_BSP_LINE_BLOCKING 0x0001      // blocks walkers even if two-sided
#define K64_BSP_LINE_MONSTERS 0x0002      // blocks monsters only
#define K64_BSP_LINE_TWOSIDED 0x0004
typedef struct { u16 v1, v2, flags, special, tag; s16 front, back; u16 pad; } k64_bsp_line_t;   // back -1: one-sided
typedef struct { s16 floor, ceil; u8 light, sky; u16 special, tag, pad; } k64_bsp_sector_t;
// Node: partition line (x, y) + t (dx, dy); child[0] is the right (front) side; bit 15 = leaf.
typedef struct { s16 x, y, dx, dy; s16 bbox[2][4]; u16 child[2]; } k64_bsp_node_t;
// Leaf (subsector): its sector, its cluster (0xFFFF: nothing to draw) and its segs.
typedef struct { u16 sector, cluster, nsegs, firstseg; } k64_bsp_leaf_t;
// Seg: the piece of a line bounding a leaf, seen from side 0 (the line's front) or 1.
typedef struct { u16 v1, v2, line; u8 side, pad; } k64_bsp_seg_t;
typedef struct { s16 x, y, angle, type, flags; } k64_bsp_thing_t;
// Mover: a sector whose floor (lift) or ceiling (door) line specials move between lo and hi.
// Its moving geometry is world cluster `cluster`, baked at height `base` and drawn shifted by
// the sector's height minus base; it is drawn when one of its parent clusters is.
#define K64_BSP_FLOOR 0
#define K64_BSP_CEIL 1
typedef struct { u16 sector, cluster; u8 plane, pad; s16 lo, hi, base; u16 nparents, first; } k64_bsp_mover_t;
// Run-time state of a mover (k64_bsp_tick).
#define K64_BSP_IDLE 0
#define K64_BSP_UP 1
#define K64_BSP_WAIT 2
#define K64_BSP_DOWN 3
typedef struct { u8 state, after; u16 timer; s16 speed, pad; } k64_bsp_motion_t;
#define K64_BSP_PARTS 12                  // most heap blocks k64_bsp_load_rom splits a level in
// Keys (b->keys, b->locked): Doom's card or skull of each colour opens that colour's doors.
#define K64_BSP_KEY_BLUE 1
#define K64_BSP_KEY_YELLOW 2
#define K64_BSP_KEY_RED 4

typedef struct {
  const k64_bsp_hdr_t *hdr;
  const k64_bsp_vert_t *verts;
  k64_bsp_line_t *lines;                  // writable: one-shot specials are cleared once used
  k64_bsp_sector_t *sectors;              // writable: movers change the heights
  const k64_bsp_node_t *nodes;
  const k64_bsp_leaf_t *leaves;
  const k64_bsp_thing_t *things;
  const k64_bsp_seg_t *segs;
  const s16 *bmap;                        // ox, oy, cols, rows, offsets[cols * rows], lists
  u16 *stamp;                             // per line: last query that tested it
  u16 query;
  k64_world_t world;                      // the clusters as world sectors
  k64_world_t lod;                        // the same clusters with the far textures (hdr NULL: none)
  float lod_dist;                         // clusters farther than this (world units) draw from lod
  u16 leaf;                               // the eye's leaf at the last view
  u16 nnear, nfar;                        // clusters drawn from each version at the last view
  bool occlude;                           // walk the tree front to back and drop hidden clusters (default on)
  u16 nleaves_seen;                       // leaves the walk reached at the last view
  u8 *seen;                               // per cluster: some leaf of it reached at the last view
  u8 *csky;                               // per cluster: it holds a leaf of a sector with a sky ceiling
  bool sky_walk;                          // the occlusion walk reached a leaf of a sky-ceiling sector
  bool sky_vis;                           // a cluster with sky was drawn at the last view (k64_bsp_sky_visible)
  k64_tex_t sky_tex;                      // the map's sky (pixels NULL: none)
  k64_raster_src_t sky;                   // the same as a raster layer
  const k64_bsp_mover_t *movers;
  const u16 *mparents;
  k64_bsp_motion_t *motion;               // per mover
  s16 *mover_of;                          // per sector: its mover, -1 none
  float *lift;                            // per cluster: the movers' shift (both versions)
  // things (spr NULL: none)
  const k64_bsp_sprites_t *spr;
  k64_bsp_sthing_t *sthings;              // writable: the game may set K64_BSP_HIDDEN
  const k64_bsp_kind_t *kinds;
  const u16 *views;
  const k64_bsp_image_t *images;
  const k64_bsp_band_t *bands;
  const u8 *light;                        // sector light level -> vertex colour
  u64 *band_cmds;                         // per band: its TMEM load (K64_TEX_LOAD_CMDS words)
  u8 *band_ncmds;
  u32 spr_band;                           // band whose load is in TMEM while k64_bsp_things appends (~0: none)
  u64 spr_mode[4];                        // render state of the sprites
  u64 ovl_mode[4];                        // the same without the z buffer (k64_bsp_overlay)
  u64 rect_mode[4];                       // rectangles: prim depth, TEX x PRIM, no perspective
  const k64_viewport_t *rect_vp;          // k64_bsp_things_rects: the list's viewport, 0 = triangles
  bool rect_ok;                           // no mirrored views in the blob (rectangles cannot flip)
  u32 spr_mode_n, max_quads;             // max_quads: bands of all things at their biggest + actors
  u32 things_quads, image_quads;          // of which the map's things; most bands of one image
  k64_vtx_t *spr_vtx[2];                  // quads: one set in use by the RSP, one being filled
  k64_mtxfx_t *spr_mtx;                   // [4]: view and overlay, per buffer
  u8 spr_cur;
  u16 nthings_drawn, nquads;              // at the last k64_bsp_things (+ k64_bsp_overlay)
  k64_mat4_t vp;                          // k64_bsp_view's view-projection and eye
  k64_vec3_t eye;
  // light sectors (nlights 0: none)
  const k64_bsp_lights_t *lights_hdr;
  const k64_bsp_light_t *lights;
  u16 nlights;
  k64_bsp_lstate_t *lstate;
  k64_bsp_vspan_t *vspans;                // their vertices in the world blobs
  s8 *vdelta;                             // per vertex: the baker's light offset (wall direction)
  // animated textures (nanims 0: none)
  const k64_bsp_anim_t *anims;
  u16 nanims;
  u64 *anim_cmds;                         // per frame of each: its material block
  u8 *anim_n;                             // per frame: words used
  u16 *anim_first;                        // per animation: its first frame in anim_cmds
  u8 *anim_cur;                           // per animation: frame shown
  u32 tics, rng;                          // k64_bsp_tick calls; random state of the flickers
  u8 keys;                                // K64_BSP_KEY_*: the keys the user holds (the game sets them)
  u8 locked;                              // the key the last k64_bsp_use found missing (0: none)
  // navigation (k64_bsp_flood / k64_bsp_route): the baked grid and the last flood
  const k64_bsp_nav_t *nav;
  const u8 *nav_cells;                    // per cell: K64_BSP_NAV_* bits
  u8 *nav_from;                           // per cell: 0 not reached, else the K64_BSP_NAV_ dir it was entered by (0x80: start)
  u16 *nav_queue;
  s32 nav_start;                          // cell the last flood started from (-1: none)
  // k64_bsp_load_rom's heap blocks: blob bytes [part_off, part_off + part_len) at part[i]
  u32 nparts;
  u8 *part[K64_BSP_PARTS];
  u32 part_off[K64_BSP_PARTS], part_len[K64_BSP_PARTS];
} k64_bsp_t;

// A walker: radius, height, and the highest step it climbs (Doom's player: 16, 56, 24).
typedef struct { float radius, height, step; } k64_bsp_body_t;
// Where a move ended: the floor and ceiling over the body's whole footprint, its sector, and
// whether a blocking line stopped part of the move.
typedef struct { float floor, ceil; u16 sector; bool blocked; } k64_bsp_contact_t;

// Kgfx list words k64_bsp_draw needs at most.
#define K64_BSP_LIST_WORDS(b) \
  (K64_WORLD_LIST_WORDS(&(b)->world) + ((b)->lod.hdr ? K64_WORLD_LIST_WORDS(&(b)->lod) : 0) + \
   K64_BSP_THINGS_WORDS(b))
// Of which k64_bsp_things and k64_bsp_overlay need at most this many.
#define K64_BSP_THINGS_WORDS(b) (3 * (b)->max_quads + 16)

// ---- actors: sprites the game moves itself (monsters, missiles, effects). Their kinds come
// first in the kind table, in the order of the baker's actor list (`--actors`); map things of
// the types listed there are left to the game (not drawn as things; b->things has them all).
#define K64_BSP_BRIGHT 1                  // actor flag: full light (missiles, flashes)
// An actor: feet at map (x, y, z), facing `angle` (degrees, as things), the kind's frame shown.
typedef struct { float x, y, z; u16 angle, kind; u8 frame, flags; u16 pad; } k64_bsp_actor_t;

// Sets up the level from its blob, loaded in writable RDRAM on a 16-byte boundary, and takes its
// working memory from the heap. Patches the blob, so call it once per blob. False: not a level
// blob, or no memory.
bool k64_bsp_load(k64_bsp_t *b, void *blob);
// Reads the level blob of `size` bytes at ROM address `rom` in several heap blocks instead of
// one (game data, near world, far world, and the things + sky + lights + animations in chunks
// of up to 512 KB), so a level bigger than the largest free block loads when its parts fit. The far world is left
// out when there is no room for it (the near one then draws every cluster). k64_bsp_free
// frees the blocks too. False: not a level blob, or no memory.
bool k64_bsp_load_rom(k64_bsp_t *b, u32 rom, u32 size);
// Frees the working memory (a blob given to k64_bsp_load stays yours).
void k64_bsp_free(k64_bsp_t *b);
// The leaf (subsector) holding the map point (x, y).
u32 k64_bsp_leaf(const k64_bsp_t *b, float x, float y);
// The sector holding the map point (x, y).
K64_INLINE const k64_bsp_sector_t *k64_bsp_sector_at(const k64_bsp_t *b, float x, float y) {
  return &b->sectors[b->leaves[k64_bsp_leaf(b, x, y)].sector];
}
// Picks the clusters for this frame and writes their matrices (eye in world coordinates). Same
// rules as k64_world_view: once per frame, before k64_bsp_draw. A Doom wall texture does not fit
// TMEM whole, so the near version cuts walls in strips of rows; clusters farther than
// b->lod_dist (default 640) draw from the far version instead: textures shrunk to one load,
// two triangles per wall.
void k64_bsp_view(k64_bsp_t *b, const k64_mat4_t *viewproj, k64_vec3_t eye);
// Appends the level to the list: needs the viewport set and K64_BSP_LIST_WORDS(b) free words.
void k64_bsp_draw(k64_bsp_t *b, k64_kgfx_list_t *l);
// Room for `n` actors drawn at once (each at its kind's biggest image): grows the quad buffers
// and K64_BSP_LIST_WORDS. Call before drawing. False: no memory.
bool k64_bsp_reserve(k64_bsp_t *b, u32 n);
// Appends the things and the `n` actors in the clusters drawn this frame (after k64_bsp_draw,
// same list: the z buffer sorts them against the walls). `yaw` is the view's map angle
// (radians), `tic` the time in 35 Hz tics (the things' animations; actors show their own frame).
// Monsters show the rotation they are seen from; things stand on their sector's floor (hanging
// ones under its ceiling, both follow movers); both take the sector's light. Actors past the
// reserved room are left out. Sets the TMEM: call k64_tex_tmem_forget() after the list's
// k64_kgfx_wait().
void k64_bsp_things(k64_bsp_t *b, k64_kgfx_list_t *l, float yaw, u32 tic, const k64_bsp_actor_t *a, u32 n);
// Draws the things as screen rectangles instead of triangles: each TMEM band is one TEXRECT
// at its centre's depth (PRIM_DEPTH) built by kgfx's PARTICLES overlay, half the RDP lines of
// the two Z triangles and no triangle setup. Exact for a yaw-only camera with square pixels
// (the sprites stand parallel to the view plane). `vp` = the viewport of the lists that draw
// them (kept by pointer), 0 = back to triangles. Needs a blob without mirrored views
// (k64bake.py bsp bakes them mirrored); otherwise it stays on triangles. Returns whether on.
bool k64_bsp_things_rects(k64_bsp_t *b, const k64_viewport_t *vp);
// Appends one frame of a kind (first rotation) flat on the screen, with no depth test: a weapon
// or a HUD picture. The image's Doom offsets put its origin at pixel (x, y) of a `w` x `h`
// screen; `shade` scales its colour (255: as is). After k64_bsp_things in the same frame, and
// counts against the reserved room (one actor).
void k64_bsp_overlay(k64_bsp_t *b, k64_kgfx_list_t *l, u32 kind, u32 frame, float x, float y, u32 w, u32 h, u8 shade);
// Draws the sky as a raster layer over lines [y0, y1) of r's view, Doom's way: no perspective,
// scrolled sideways by the view's yaw (map angle, radians) so a full turn shows the texture a
// whole number of times, as near as possible to the scene's own speed for a horizontal field of
// view `hfov` (radians) over `width` pixels; texture row 0 on line y0, the last row repeated
// below. The world leaves sky ceilings out, so draw it first (after the clear). No sky: does
// nothing. Returns false if the level has no sky.
bool k64_bsp_sky(const k64_bsp_t *b, k64_raster_t *r, float yaw, float hfov, u32 width, int y0, int y1);
// After k64_bsp_view: true when a cluster with a sky ceiling is among those drawn. Otherwise no
// pixel of the view can show the sky layer and it can be left out (an indoor view).
bool k64_bsp_sky_visible(const k64_bsp_t *b);
// Moves a body standing at map (pos.x, pos.y) with its feet at pos.z by (dx, dy), sliding along
// what blocks it: one-sided and blocking lines, openings lower than the body, and steps higher
// than body->step over pos.z. pos.x / pos.y are updated; pos.z is not (gravity is the caller's:
// `out->floor` is the floor to land on). `out` may be NULL.
void k64_bsp_move(k64_bsp_t *b, k64_vec3_t *pos, float dx, float dy, const k64_bsp_body_t *body,
                  k64_bsp_contact_t *out);
// True when the segment between two map points at height z (eye height) crosses no wall that
// hides one from the other: one-sided lines and two-sided ones whose opening does not reach z.
bool k64_bsp_sight(k64_bsp_t *b, float x0, float y0, float x1, float y1, float z);

// ---- navigation (the baked grid; for bots and monsters that find their way)

// Floods the grid from map (x, y): every cell a walker reaches from there, by the shortest way.
// False: the level has no grid or (x, y) is on no cell to stand on.
bool k64_bsp_flood(k64_bsp_t *b, float x, float y);
// The way from the last flood's start to map (tx, ty): writes up to `max` waypoints (x, y pairs,
// cell centres, nearest the start first) to `pts` and returns the length of the whole way in
// cells (0: not reached; then nothing is written).
u32 k64_bsp_route(const k64_bsp_t *b, float tx, float ty, float *pts, u32 max);

// ---- movers (Doom's doors and lifts). Heights live in b->sectors: the drawing, the occlusion
// walk and the collision all follow them. Speeds in map units per tick, waits in ticks.

// The use key: the body at (x, y) facing `angle` (radians) presses the nearest line in front of
// it, up to `reach` away (Doom: 64), from the line's front side. Manual doors open (or close
// again while open); switch specials move every sector with the line's tag. True: something
// started. One-shot specials are cleared. A locked door (Doom's 26-28, 32-34, 99, 133-137)
// opens only when b->keys has its colour; otherwise b->locked says which key it wanted.
bool k64_bsp_use(k64_bsp_t *b, float x, float y, float angle, float reach);
// Walk-over specials of every line the move from (x0, y0) to (x1, y1) crossed (call after
// k64_bsp_move with the position before and after). True: something started.
bool k64_bsp_cross(k64_bsp_t *b, float x0, float y0, float x1, float y1);
// Starts a line special on a sector's mover by hand (Doom's numbers). False: not a mover special
// or the sector has no mover.
bool k64_bsp_trigger(k64_bsp_t *b, u32 special, u32 sector);
// Advances the level one tick (Doom: 35 a second): moving sectors, light changes, animated
// textures (frames swapped with k64_world_mat_use). A door closing onto the point (x, y) (the player)
// opens again.
void k64_bsp_tick(k64_bsp_t *b, float x, float y);
