// kestrel64-sdk — block worlds (Minecraft-like): u8 block grid, 16^3 chunks, greedy meshing.
//
// The world is a grid of block ids (0 = air), stored y-major ([y][z][x]), sized in whole chunks.
// Each chunk keeps its own quad mesh (4 k64_vtx_t per quad, k64_geo_draw order): only the faces
// between a solid block and air are emitted, and neighbouring faces of the same block type in a
// slice are merged into one rectangle (greedy meshing), so a flat field of grass is a handful
// of quads. Colours come from the block type (top / side / bottom) with a fixed per-direction
// shade baked in (no kgfx lighting needed); s, t are chunk-local, `tex_texels` texels per block,
// so one wrapping texture tiles every block face.
//
// Editing a block marks its chunk (and the neighbour across a chunk border) dirty;
// k64_blocks_update remeshes a bounded number of dirty chunks per frame. Meshes live on the
// default heap (k64_memalign): update between frames, after k64_kgfx_wait, never while a list
// that draws them is running. Positions are block * K64_BLOCKS_UNIT model units (s16: worlds up
// to 1023 blocks a side); draw with a model scale of 1 / K64_BLOCKS_UNIT so a world unit is one
// block.
//
//   k64_blocks_init(&w, cells, chunks, 4, 2, 4, types, NTYPES, 16);    // 64 x 32 x 64 blocks
//   ... k64_blocks_set(&w, x, y, z, STONE) ...
//   k64_blocks_update(&w, 0);                                          // mesh everything (0 = all)
//   per frame: k64_blocks_update(&w, 2);                               // a few edits' worth
//              k64_frustum_from_matrix(&f, &viewproj);                 // world = block units
//              k64_blocks_draw(&w, &l, &f, &eye, NULL);
#pragma once
#include "hw.h"
#include "fmath.h"
#include "kgfx.h"
#include "frustum.h"

#define K64_BLOCKS_CHUNK 16                 // chunk side in blocks
#define K64_BLOCKS_UNIT  32                 // model units per block
#define K64_BLOCKS_MAX_QUADS 4096           // per chunk mesh (a fuller chunk is cut off, see nq)

typedef struct { u32 top, side, bottom; } k64_block_type_t;    // RGBA8888 per face direction

typedef struct {
  k64_vtx_t *v;                 // nq quads (4 vertices each), NULL when empty
  u16 nq, cap;                  // quads used / allocated
  u16 start[7];                 // quads grouped by face direction (+x -x +y -y +z -z): [start[i], start[i+1])
  u8 dirty, full;               // full: the mesh hit K64_BLOCKS_MAX_QUADS
} k64_blocks_chunk_t;

typedef struct {
  u8 *cells;                    // sx * sy * sz block ids, [y][z][x]
  u32 cx, cy, cz;               // size in chunks
  u32 sx, sy, sz;               // size in blocks
  const k64_block_type_t *types;  // by id; types[0] unused (air)
  u32 ntypes;
  u32 tex_texels;               // texture texels per block face (s, t), 0 = s, t left at 0
  k64_blocks_chunk_t *chunks;   // cx * cy * cz, [y][z][x]
} k64_blocks_t;

// cells: (cx * cy * cz) << 12 bytes, chunks: cx * cy * cz entries. Clears the world to air and
// marks every chunk dirty.
void k64_blocks_init(k64_blocks_t *w, u8 *cells, k64_blocks_chunk_t *chunks, u32 cx, u32 cy, u32 cz,
                     const k64_block_type_t *types, u32 ntypes, u32 tex_texels);

// Block id at (x, y, z); 0 (air) outside the world.
K64_INLINE u32 k64_blocks_get(const k64_blocks_t *w, s32 x, s32 y, s32 z) {
  if ((u32)x >= w->sx || (u32)y >= w->sy || (u32)z >= w->sz) return 0;
  return w->cells[((u32)y * w->sz + (u32)z) * w->sx + (u32)x];
}

// Sets a block (ignored outside the world) and marks the chunks whose mesh it touches dirty.
void k64_blocks_set(k64_blocks_t *w, s32 x, s32 y, s32 z, u32 id);

// Fill without dirty tracking (world generation; call k64_blocks_dirty_all after).
K64_INLINE void k64_blocks_put(k64_blocks_t *w, u32 x, u32 y, u32 z, u32 id) {
  w->cells[(y * w->sz + z) * w->sx + x] = (u8)id;
}
// Marks every chunk dirty (all meshes rebuilt), after a fill with k64_blocks_put.
void k64_blocks_dirty_all(k64_blocks_t *w);

// Remeshes chunk ci now (index [y][z][x]). Returns its quad count.
u32 k64_blocks_mesh(k64_blocks_t *w, u32 ci);

// Remeshes up to `max` dirty chunks (0 = all). Returns how many were remeshed.
u32 k64_blocks_update(k64_blocks_t *w, u32 max);

// Draws the non-empty chunks whose box is in the frustum (planes in block units: from the
// view-projection with one world unit per block; NULL = no culling) with k64_geo_draw. With the
// eye (block units) it also skips each chunk's face groups that all face away from it (about
// half the quads, before the RSP transforms them; NULL = draw every group). The caller sets
// matrix, geometry mode (SHADE, optional TEX, Z, CULL_BACK) and RDP modes. Returns the chunks
// drawn; *quads (optional) gets the quads sent.
u32 k64_blocks_draw(const k64_blocks_t *w, k64_kgfx_list_t *l, const k64_frustum_t *f, const k64_vec3_t *eye,
                    u32 *quads);

// Steps through the blocks along o + t d (block units, d need not be normalised; t up to
// max_t) and stops at the first solid one: hit = its cell, prev = the cell before it (where a
// placed block goes). false = nothing within reach.
bool k64_blocks_raycast(const k64_blocks_t *w, k64_vec3_t o, k64_vec3_t d, float max_t, s32 hit[3], s32 prev[3]);

// Frees every chunk mesh.
void k64_blocks_free(k64_blocks_t *w);
