// kestrel64-sdk — megatextures: one large unique texture (a terrain's ground) streamed from ROM
// in TMEM-sized pages (docs/MEGATEX.md).
//
// The baker (`k64bake.py megatex`, CMake MEGATEX name=img.png:opts) cuts a square image into a
// mip pyramid of pages: (tile + 1)^2 texels each (one gutter row / column from the neighbour, so
// bilinear filtering is seamless), RGBA16 or CI4 / CI8 with a palette per page, every page a
// self-contained texture that fits TMEM. At run time a fixed pool of page slots in RDRAM holds
// the pages the camera needs; the rest stay in ROM.
//
// The texture lies on a flat grid of nodes (a quadtree): node (level, x, y) covers
// tile << level texels of level 0 and shows page (level, x, y). k64_megatex_update walks the
// tree from the top, culls against the frustum, refines a node while its texels would cover
// more than `lod_bias` pixels, and emits the result in mt->nodes. A node whose page is not
// resident is drawn with the nearest resident ancestor page (a sub-rectangle of it, s0/t0/size),
// so nothing is ever missing: the top `pin_levels` levels stay resident from init on. Missing
// pages are queued for PI DMA (k64/piq.h) by priority (largest gap between wanted and shown
// level first, then distance), up to `dma_budget` bytes per update, into free or
// least-recently-used slots. A slot used by the current or the previous update is never
// evicted, so the update may run while the previous frame still renders.
//
//   extern u8 ground[];                         // MEGATEX ground=terrain.png:--tile 32 --fmt ci4
//   static k64_megatex_t mt;
//   k64_megatex_init(&mt, ground, &(k64_megatex_cfg_t){
//       .slots = 192, .dma_budget = 16 * 1024, .max_nodes = 256,
//       .origin = { -12288, 0, -12288 }, .texel = 12.f, .y_lo = -100, .y_hi = 2500,
//       .mat_flags = K64_MAT_UNLIT | K64_MAT_FOG });
//   for (;;) {
//     k64_megatex_update(&mt, &viewproj, eye, k64_megatex_focal(fov, 240));
//     for (u32 i = 0; i < mt.nnodes; i++) {
//       const k64_megatex_node_t *n = &mt.nodes[i];
//       k64_megatex_bind(&l, &mt, n);                     // the page's material
//       ... vertices over the node's square: s = n->s0 + n->size * u, t = n->t0 + n->size * v
//     }
//   }
//
// Texture coordinates are s10.5 (k64_vtx_t): a node's square spans `size` units of its bound page
// from (s0, t0). The mapping to world space is x = origin.x + texel * s (level-0 texels), z likewise;
// y is the caller's (y_lo..y_hi bound every node for culling). k64_megatex_level_at gives the level
// of the node drawn over a level-0 tile: geometry built per node can bend the vertices of an edge
// shared with a coarser neighbour onto that neighbour's edge (no cracks; demo 68).
// Materials: one per slot (k64/mat.h, TMEM 0, tile 0, clamped, `mat_flags` added), built at init;
// with K64_MAT_FOG the list needs a kgfx FOG command. Call k64_tex_tmem_forget() after
// k64_kgfx_wait() like any material list.
#pragma once
#include "hw.h"
#include "fmath.h"
#include "kgfx.h"
#include "mat.h"
#include "piq.h"

#define K64_MEGATEX_LEVELS 12      // up to 2^11 pages per side
#define K64_MEGATEX_NONE   0xFFFFu
#define K64_MEGATEX_QUEUE  16      // DMA requests in flight

typedef struct {
  u32 slots;            // RDRAM page slots (budget = slots x page_bytes); >= pinned pages + 8
  u32 dma_budget;       // bytes queued for DMA per update (at least one page; 0 = 16 KB)
  u32 max_nodes;        // nodes per update (0 = 256): past it, nodes stop being refined
  u32 pin_levels;       // coarsest levels kept resident (0 = 2; the top level always is)
  float lod_bias;       // refine while a texel covers more than this many pixels (0 = 1.5)
  // > 0: adaptive bias, starting at lod_bias: an update that ran out of nodes (or slots) raises
  // it by 2^(1/32), one with room (nodes < 3/4 max_nodes, no page waiting for a slot) lowers it by
  // 2^(-1/128), never below lod_min. Keeps the sharpest picture the budgets allow.
  float lod_min;
  k64_vec3_t origin;    // world position of level-0 texel (0, 0); x grows with s, z with t
  float texel;          // world units per level-0 texel
  float y_lo, y_hi;     // height range of the surface (culling, distances)
  u32 mat_flags;        // K64_MAT_* added to every page material (clamped, never WRAP)
  // Page source other than the ROM (a file on the SD card, k64/sd.h): reads len bytes at
  // offset off of the blob into dst (16-byte aligned) and returns false on an error. Reads are
  // synchronous: pages are resident as soon as `update` returns, `dma_budget` bounds the
  // bytes read per update. NULL: PI DMA from the ROM blob.
  bool (*read)(void *ctx, void *dst, u32 off, u32 len);
  void *read_ctx;
} k64_megatex_cfg_t;

typedef struct {
  u16 x, y;             // node index at its level
  u8 level;             // node level: covers tile << level level-0 texels per side
  u8 page_level;        // level of the bound page (> level: a coarser page stands in)
  u16 slot;             // slot of the bound page (k64_megatex_bind)
  s16 s0, t0, size;     // the node's square in the bound page, s10.5 texels
  u16 dist;             // distance from the eye to the node's box, world units (saturated)
  u16 surf;             // k64_megatex_update_surfs: index of the surface (0 for the terrain)
} k64_megatex_node_t;

// A flat surface textured by a rectangle-bounded part of the texture (surface mode: the
// texture is an atlas of the images of a scene's walls, floors, ...). (s, t) are level-0 texels;
// the world point of texel (s, t) is o + s * ds + t * dt. `n` is the front normal (any length;
// zero: seen from both sides). Only nodes overlapping the rectangle s0..s1 x t0..t1 are visited:
// the caller draws its own polygons clipped to each node's square.
typedef struct {
  k64_vec3_t o, ds, dt;
  k64_vec3_t n;
  float s0, t0, s1, t1;
} k64_megatex_surf_t;

typedef struct {
  u32 nodes;            // nodes emitted by the last update
  u32 fallback;         // ... of which drawn with a coarser page
  u32 culled;           // tree nodes rejected by the frustum
  u32 capped;           // refinements refused by max_nodes (last update)
  float lod;            // lod_bias used by the last update
  u32 visited;          // tree nodes tested
  u32 resident;         // slots holding a page (pinned included)
  u32 loading;          // DMA requests in flight
  u32 requests;         // pages wanted but not resident (last update)
  u32 issued;           // DMA requests started by the last update
  u32 dma_bytes;        // bytes queued by the last update
  u32 evictions;        // pages dropped to reuse their slot (total)
  u32 starved;          // updates that wanted a slot and found none evictable (total)
  u32 reads;            // source reads by the last update (synchronous sources: one per
                        // run of consecutive pages; PI DMA: one per page)
  u32 read_errors;      // pages the cfg.read hook failed to read (total)
  u64 dma_total;        // bytes read from ROM since init (pinned pages included)
} k64_megatex_stats_t;

typedef struct {
  u32 page;             // page index (K64_MEGATEX_NONE as u32: free)
  u32 last_use;         // update counter of the last node that bound it
  u8 state;             // 0 free, 1 loading, 2 resident
  u8 pinned;
} k64_megatex_slot_t;

typedef struct {
  // format (from the blob header)
  u16 width, tile, stored;
  u8 fmt, siz, levels, pin_levels;
  u16 tlut_count, line_bytes;
  u32 pix_bytes, page_bytes, npages;
  u32 rom;                                // PI address of page 0
  u32 *ptab;                              // packed blob: npages + 1 page addresses, else 0
  u8 *stage;                              // packed blob: page_bytes of read buffer
  u8 *run;                                // synchronous source: run_bytes of read buffer
  u32 run_bytes;                          // dma_budget (at least a page), 16-byte multiple
  u16 tiles[K64_MEGATEX_LEVELS];         // pages per side at each level
  u32 base[K64_MEGATEX_LEVELS];          // index of the level's first page
  k64_megatex_cfg_t cfg;
  // cache
  u32 nslots;
  u8 *mem;                                // nslots x page_bytes, K64_ZONE_TEX
  k64_megatex_slot_t *slot;
  k64_tex_t *tex;                         // per slot
  k64_mat_t *mat;                         // per slot
  u16 *slot_of;                           // per page: its slot or K64_MEGATEX_NONE
  k64_piq_t q;
  k64_piq_req_t qreq[K64_MEGATEX_QUEUE];
  u16 qslot[K64_MEGATEX_QUEUE];           // slot of each queued ticket (ring, ticket % QUEUE)
  u32 retired;                            // tickets already marked resident
  u32 frame;                              // update counter
  // selection
  k64_megatex_node_t *nodes;
  u32 nnodes;
  u8 *cell;                               // per level-0 tile: level of the node over it
  u32 *req;                               // wanted pages of the update: (key, page) pairs
  u32 nreq;
  float focal;                            // of the running update
  float lod;                              // current lod_bias (adaptive with cfg.lod_min)
  k64_megatex_stats_t st;
} k64_megatex_t;

// Parses the blob header (a ROM asset: the symbol is its PI address, or any 2-byte aligned PI
// address; with cfg->read, the blob's offset in that source, usually 0), allocates the slots
// (K64_ZONE_TEX) and tables (K64_ZONE_HEAP), builds the slot materials and loads the pinned
// levels synchronously. False on a bad header, a failed read or too few slots.
// A packed blob (k64bake.py megatex --pack: each page LZ4, ~0.4x for CI8 photos) keeps its
// offset table in K64_ZONE_HEAP (4 bytes a page) and loads pages synchronously: read of the
// packed bytes + k64_unpack, inside the dma_budget like the PI queue.
bool k64_megatex_init(k64_megatex_t *mt, const void *rom_blob, const k64_megatex_cfg_t *cfg);
// Focal length in pixels of a perspective of vertical field of view `fov` (radians) on a screen
// `h` pixels high: what k64_megatex_update compares the texel size against.
K64_INLINE float k64_megatex_focal(float fov, u32 h) {
  return (float)h * 0.5f * k64_cosf(fov * 0.5f) / k64_sinf(fov * 0.5f);
}
// One frame: retires finished DMAs, selects the nodes (mt->nodes, mt->nnodes) for the camera at
// `eye` with view-projection `viewproj`, then queues missing pages. Not reentrant.
void k64_megatex_update(k64_megatex_t *mt, const k64_mat4_t *viewproj, k64_vec3_t eye, float focal_px);
// Surface mode: the same for `count` surfaces taken in the order `order` (NULL: 0..count-1).
// Back-facing and culled surfaces emit nothing; the nodes of a surface are contiguous in
// mt->nodes and follow `order` (draw order without a Z buffer). The node's square is
// (x, y) * (tile << level) texels, side tile << level; the cell map is not maintained.
void k64_megatex_update_surfs(k64_megatex_t *mt, const k64_megatex_surf_t *surf, const u16 *order, u32 count,
                              const k64_mat4_t *viewproj, k64_vec3_t eye, float focal_px);
// Binds the material of the node's page (RDP block + geometry mode).
K64_INLINE void k64_megatex_bind(k64_kgfx_list_t *l, const k64_megatex_t *mt, const k64_megatex_node_t *n) {
  k64_mat_bind(l, &mt->mat[n->slot]);
}
// Same, when `prev` (a slot, or K64_MEGATEX_NONE) was the last material bound in the list: after
// another page only the TMEM load goes out, the modes stay.
K64_INLINE void k64_megatex_bind_after(k64_kgfx_list_t *l, const k64_megatex_t *mt, const k64_megatex_node_t *n, u32 prev) {
  if (prev == K64_MEGATEX_NONE) k64_mat_bind(l, &mt->mat[n->slot]);
  else k64_mat_bind_tex(l, &mt->mat[n->slot]);
}
// Level of the node the last update emitted (or culled) over level-0 tile (tx, ty); clamped to the
// map. Use it to stitch edges against coarser neighbours.
K64_INLINE u32 k64_megatex_level_at(const k64_megatex_t *mt, int tx, int ty) {
  int n = mt->tiles[0];
  tx = tx < 0 ? 0 : tx >= n ? n - 1 : tx;
  ty = ty < 0 ? 0 : ty >= n ? n - 1 : ty;
  return mt->cell[ty * n + tx];
}
// Best resident page for tile (x, y) of `level`: returns its slot (the texture is mt->tex[slot])
// and the tile's square in it (s10.5) through s0 / t0 / size (may be NULL). Marks the page used.
u32 k64_megatex_lookup(k64_megatex_t *mt, u32 level, u32 x, u32 y, s16 *s0, s16 *t0, s16 *size);
// Page index of (level, x, y).
K64_INLINE u32 k64_megatex_page(const k64_megatex_t *mt, u32 level, u32 x, u32 y) {
  return mt->base[level] + y * mt->tiles[level] + x;
}
// Source (PI) address of a page: from the page table when there is one (packed pages), else
// rom + page * page_bytes.
K64_INLINE u32 k64_megatex_page_rom(const k64_megatex_t *mt, u32 page) {
  return mt->ptab ? mt->ptab[page] : mt->rom + page * mt->page_bytes;
}
// Slot holding the page when it is resident (loaded), else K64_MEGATEX_NONE. Does not mark it used.
K64_INLINE u32 k64_megatex_slot_of(const k64_megatex_t *mt, u32 page) {
  u32 s = mt->slot_of[page];
  return s != K64_MEGATEX_NONE && mt->slot[s].state == 2 ? s : K64_MEGATEX_NONE;
}
// Advances the DMA queue: retires the finished page, starts the next. The PI moves one page at
// a time and the queue only moves when polled, so call it while the CPU waits (e.g. for the
// RSP: `while (!k64_rsp_wait(256)) k64_megatex_poll(&mt);`); update polls once on its own.
void k64_megatex_poll(k64_megatex_t *mt);
// Waits for every queued DMA and marks the pages resident (loading screens, tests).
void k64_megatex_flush(k64_megatex_t *mt);
// Drops every page that is not pinned (e.g. after a teleport, or to test streaming).
void k64_megatex_drop(k64_megatex_t *mt);
