// kestrel64-sdk — 2D tile collision (platformers, top-down 2D): an axis-aligned box moved
// through a tilemap with solid tiles, one-way platforms and 45-degree slopes.
//
// Screen convention: x right, y DOWN, units = pixels (or anything, tile_size says). Tiles are
// row-major, row 0 at the top. The mover is a box given by its centre and half extents.
// Moves are split in steps of at most half a tile, so fast movers do not tunnel.
#pragma once
#include "core.h"

enum {
  K64_TILE_EMPTY = 0,
  K64_TILE_SOLID,
  K64_TILE_ONEWAY,               // solid only from above, and only while not dropping
  K64_TILE_SLOPE_R,              // floor rising to the right: /
  K64_TILE_SLOPE_L,              // floor rising to the left:  \  (slopes are walkable floor only)
};

typedef struct {
  const u8 *tiles;               // w x h tile ids
  const u8 *kinds;               // tile id -> K64_TILE_*; NULL: the id is the kind
  u16 w, h;
  float tile_size;
} k64_tile2d_map_t;

typedef struct {
  bool ground, ceiling, wall_l, wall_r;
  u8 ground_kind;                // K64_TILE_* stood on (when ground)
} k64_tile2d_result_t;

// Kind at tile (tx, ty); outside the map counts as SOLID (closed level).
u8 k64_tile2d_kind(const k64_tile2d_map_t *m, s32 tx, s32 ty);
// Floor height (y) of a slope tile at world x, for tile (tx, ty).
float k64_tile2d_slope_y(const k64_tile2d_map_t *m, u8 kind, s32 tx, s32 ty, float x);
// Moves the box (centre *x, *y, half extents hw, hh) by (dx, dy). `drop` falls through
// one-way platforms. `snap` keeps a grounded box glued to the floor going down slopes / steps
// up to that distance (0 = off; pass ~tile_size / 2 while the mover was grounded last frame).
void k64_tile2d_move(const k64_tile2d_map_t *m, float *x, float *y, float hw, float hh, float dx, float dy,
                     bool drop, float snap, k64_tile2d_result_t *res);
// Segment (x0, y0) -> (x1, y1) against SOLID tiles (grid walk): fraction and tile hit.
bool k64_tile2d_ray(const k64_tile2d_map_t *m, float x0, float y0, float x1, float y1, float *t, s32 *tx, s32 *ty);
