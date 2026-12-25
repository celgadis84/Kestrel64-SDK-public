// kestrel64-sdk — static worlds by sectors (.k64w, baked by `k64bake.py world`).
//
//   k64_world_load(&w, blob);                       // relocates in place, once
//   k64_world_view(&w, &viewproj, eye);             // per frame: picks the sectors, matrices
//   k64_world_draw(&w, &list);                      // per material: TMEM load + CALL per sector
//
// The baker cuts the scene into an XZ grid: each sector has a bounding box and one kgfx sublist
// per material, and may carry a baked visibility set (PVS). The runtime does no translation:
// it tests boxes, writes one matrix per visible sector and CALLs sublists from the blob, sorted
// by material so each texture is loaded once per frame.
#pragma once
#include "frustum.h"
#include "hw.h"
#include "kgfx.h"
#include "model.h"
#include "tex.h"

// Blob header ('K6W1', big-endian, offsets from the blob's start).
typedef struct {
  char fourcc[4];
  u16 nmats, nsectors;
  u32 ndraws, ncmds;
  u16 grid_w, grid_h, pvs_bytes, flags;   // pvs_bytes: per sector row of the bit matrix, 0 = no PVS; flags: K64_WORLD_HDR_*
  float x0, z0, cell, scale;              // grid origin, sector side, lattice step
  u32 off_mats, off_sectors, off_draws, off_cmds, off_verts, off_grid, off_pvs, flush_end;
} k64_world_hdr_t;

// Lightmap extension of the header ('K6W2' blobs only, right after k64_world_hdr_t): docs/LIGHTMAPS.md.
// A world has npages pages: CI4 textures of one size (a K6T1 blob each, own 16-colour palette), one in
// TMEM at a time. A page is read at the base texture's coordinates scaled by 2^-shift; each surface
// patch (one chart of a page) sets its own shift and offset with a SET_TILE + SET_TILE_SIZE baked into
// the sublists. Draws are sorted by (material, page, sector) and carry their page; k64_world_draw
// loads a page only when it changes.
typedef struct {
  u32 off_lm;                             // table of npages u32: offset of each page blob
  s8 shift_s, shift_t;                    // default log2 of base texels per lightmap texel (page tile before a patch sets its own)
  u16 lm_tmem;                            // TMEM byte address of the page (must be < 0x800: CI texels are fetched only from the lower 2 KB)
  u16 base_tmem;                          // TMEM byte address of the base texture (also < 0x800; palettes 0/1 sit at 0x800/0x880)
  u16 npages;
  u32 off_dpvs;                           // draw PVS: per sector a row of ndraws bits (0 = none); with the sector PVS
  // (baked with --draw-pvs)
} k64_world_lm_t;
#define K64_WORLD_NOPAGE 0xFFFF
// Header flag (k64_world_hdr_t.flags; baker `--draw-box`): a k64_world_dbox_t per draw right after the draw table, then
// a palette of 256 facing normals (s8 x y z x127 + pad; entry 0 unused). Flags bits 4..7: the box unit, 2^k lattice steps.
#define K64_WORLD_HDR_DBOX 1
#define K64_WORLD_HDR_DBOX_SHIFT(f) (((f) >> 4) & 15)
// Header flag (baker `--lm-rawrun`): every lightmap patch's raw RDP state (SYNC_TILE, SET_TILE, SET_TILE_SIZE) is one
// K64_KGFX_OP_RAWRUN command followed by its n raw slots (one RSP dispatch per patch). Such a blob needs a libk64 whose
// kgfx has the RAWRUN piece (K64_KGFX_RAWRUN): k64_world_load / k64_world_load_rom refuse it otherwise.
#define K64_WORLD_HDR_RAWRUN 2
// Header flag (baker `--lm-duo`): lightmapped materials use no palettes, so base + page share the 4 KB of TMEM. Page =
// RGBA16 at lm_tmem, base = I4 (two tones) or RGBA16 at base_tmem (0x800); the 16 bytes before each such base blob are
// {u32 lo, u32 hi, 0, 0} (RGBA8). Combiner: lo + texel * (hi - lo), then * lightmap (lm_env is not used: the x2 is baked).
#define K64_WORLD_HDR_DUO 4
// Per draw: the box of its vertices in units of 2^k lattice steps from its sector's origin (lo rounded down, hi up; the
// VTX loads hold lattice steps: world = origin + v * scale) and, when all its triangles face one way, the palette index of
// that normal (front side; 0 = several facings). k64_world_draw skips a draw whose box is outside the view frustum, or
// whose triangles all face away from the eye.
typedef struct { s8 lo[3], hi[3]; u8 n, pad; } k64_world_dbox_t;
// Material flag (k64_world_mat_t.flags, with K64_MODEL_MAT_*): drawn with the lightmap in two cycles.
// Its base texture must be CI4 (palette 0). The RDP's own mip LOD is unusable there (TEXEL1 is the
// lightmap on tile 1, and LOD would turn it into the next level of the base), so a baked mip chain
// (`--lm-mips`) is used by level selection per sector: see k64_world_t.lod_dist.
#define K64_WORLD_MAT_LIGHTMAP 8
// Translucent lightmapped material (the baker sets it on glTF materials named XLU_*): drawn after
// all the opaque ones, in `xlu_om` (z compare without update, blended with the framebuffer by the
// alpha of FOG_COLOR, which the program sets).
#define K64_WORLD_MAT_XLU 16

// One material: its texture (off_tex 0 = flat colour) and its span of the draw table.
typedef struct { u32 off_tex, flags, first_draw, ndraws; } k64_world_mat_t;
// One sector: bounding box and the world position of the sublists' origin.
typedef struct { float lo[3], hi[3], origin[3]; } k64_world_sector_t;
// One sublist; the blob holds offsets, k64_world_load leaves pointers.
typedef struct { u32 cmds; u16 sector, page; } k64_world_draw_t;   // page: lightmap page or K64_WORLD_NOPAGE

// Most ground materials of k64_world_set_base.
#define K64_WORLD_MAX_BASE 4

typedef struct {
  const k64_world_hdr_t *hdr;
  const k64_world_mat_t *mats;
  const k64_world_sector_t *sectors;
  const k64_world_draw_t *draws;
  const u16 *grid;                        // cell -> sector the eye counts as being in
  const u8 *pvs;                          // bit matrix, NULL = no PVS in the blob
  const u8 *dpvs;                         // draw PVS: nsectors rows of (ndraws + 7) / 8 bytes, NULL = none
  const u8 *drow;                         // the row of the eye sector at the last view (NULL: all draws)
  const k64_world_lm_t *lmh;              // lightmap header of a 'K6W2' blob, NULL otherwise
  k64_tex_t *lmp;                         // the lightmap pages (npages)
  u64 *lm_blk;                            // per page: its TMEM load (K64_LM_LOAD_CMDS words)
  u32 *lm_n;                              // per page: words used
  u64 lm_om;                              // other modes of lightmapped materials (default: 2-cycle opaque, z-buffered)
  u64 xlu_om;                             // other modes of K64_WORLD_MAT_XLU materials (default: 2-cycle, memory blend by FOG_COLOR alpha)
  u32 lm_env;                             // ENV colour of the combiner: 0 = lightmap x1, 0xFFFFFFFF = x2 overbright
  k64_tex_t *tex;                         // per material
  u64 *rdp;                               // per material: RDP block (K64_MODEL_MAT_RDP_WORDS words)
  u32 *rdp_n;                             // per material: words used
  const u64 **rdp_at;                     // per material: block drawn (its own or k64_world_mat_use's)
  u32 *at_n;                              // per material: words of that block
  k64_mtxfx_t *mtx[8];                    // per sector: sets rotated by every view (the RSP reads older ones): nsets in use, see k64_world_views
  u32 nsets;
  u8 *vis;                                // per sector: drawn this frame
  const float *lift;                      // per sector: moved up by this much (NULL: none; movers)
  u32 cur;
  bool use_ymin;                          // views skip the sectors whose top is below ymin (reflection passes)
  float ymin;
  bool use_rad;                           // views skip the sectors farther than rad (XZ, box to eye) from the eye
  float rad;
  bool no_far_clip;                       // draws keep triangles crossing the far plane whole (K64_KGFX_NO_FAR_CLIP)
  bool cull_flip;                         // draw with the cull side swapped (a reflected view flips the winding)
  float lod_dist;                         // lightmapped materials with a mip chain: level = log2(dist / lod_dist) of the sector's box centre
                                          // (<= lod_dist: level 0; 0 = always level 0). Set before k64_world_view; no trilinear
  u8 *lod;                                // per sector: the level chosen by the last view
  u64 *lv_rdp;                            // per material with a chain: K64_TEX_LOAD_CMDS words per level >= 1 (level 0 is the material block)
  u8 *nlv;                                // per material: levels (1 = no chain in use)
  u8 pass_mask;                           // bit 0 draws the opaque materials, bit 1 the K64_WORLD_MAT_XLU ones (default 3)
  u8 nbase;                               // ground materials (k64_world_set_base), 0 = none
  u16 base[K64_WORLD_MAX_BASE];
  bool use_pvs;                           // false = frustum only (default true)
  k64_model_matmode_t mode;               // render state of the materials
  u16 sector;                             // the eye's sector at the last view
  u16 nvisible;                           // sectors passing PVS and frustum at the last view
  u16 npvs;                               // sectors passing the PVS alone at the last view
  u16 ndrawn, nloads;                     // sublists and texture loads of the last draw
  u16 npageloads;                         // lightmap page loads of the last draw
  struct k64_world_stream *st;             // streamed world (k64_world_load_rom), NULL = whole blob in RAM
  u32 vframe;                             // views so far (stream: a sublist used by one of the last 4 views stays)
  u16 nsloads;                            // stream: sublists read from ROM by the last draw
  u16 nsfail;                             // stream: sublists not drawn by the last draw (cache full of in-flight ones)
  struct k64_world_dl *dl;                // draws of the eye sector's draw-PVS row by material (built once per sector change)
  const k64_world_dbox_t *dbox;           // per draw box + facing (K64_WORLD_HDR_DBOX), NULL = none
  const s8 (*dnorm)[4];                   // the facing palette after the boxes
  u8 *smask;                              // per sector: frustum planes its box straddles at the last view (the draws test only those)
  k64_frustum_t fr;                       // frustum of the last view (world space)
  k64_vec3_t eye;                         // eye of the last view
  u16 nboxcull, nfacecull;                // draws skipped by the last draw: box outside the frustum / facing away
  bool sort_near;                         // opaque materials nearest first, by where they were at the last draw: what the near
                                          // ones hide fails Z and is not written (RDP); the picture is the same. Default off
  float *mkey;                            // sort_near scratch: per material its distance key, then the order (u16)
  u16 *dsel;                              // k64_world_draw: scratch (the drawn draws of one material), then the sector of every draw
  float *spl;                             // per sector (DBOX): its frustum planes and the eye in box units at the last view (28 floats)
} k64_world_t;

// Kgfx list words k64_world_draw needs at most.
#define K64_WORLD_LIST_WORDS(w) ((2 + ((w)->lmh ? 2 : 0)) * (w)->hdr->ndraws + 5 * (w)->hdr->nmats)

// Views of this world drawn per frame at most (split screen, reflections): 1 or 2 need nothing, 3 or 4 allocate matrix sets and
// keep streamed sublists longer. Call after loading. False: no memory (the world stays usable with 2).
bool k64_world_views(k64_world_t *w, u32 per_frame);

// Default state of worlds: like k64_model_matmode_default without lighting: the vertex colours
// carry the light baked into the scene.
void k64_world_matmode_default(k64_model_matmode_t *mode);
// Applies the lightmap-specific fields `lm_om` / `lm_env` of the world (set them after k64_world_load)
// to the lightmapped materials: same call as k64_world_set_matmode(w, NULL) with the current mode.
void k64_world_lm_apply(k64_world_t *w);
// Sets up the world from its blob, loaded in writable RDRAM on a 16-byte boundary, and takes
// its working memory from the heap. Patches the blob, so call it once per blob. False: not a
// world blob, or no memory.
bool k64_world_load(k64_world_t *w, void *blob);
// Streamed world: the blob stays in ROM (`rom` = PI address of the blob, `size` its bytes, 2-byte aligned).
// Only the sublists and their vertices stream: each draw (its commands + its own vertices, as `k64bake.py world`
// lays them out) is read by PI into a cache of `cache_bytes` the first time a view draws it and stays until the
// cache needs room (least recently drawn first; never one of the last 4 views, which lists may still be reading).
// Everything else (tables, textures, lightmap pages) is loaded in RAM. k64_world_free frees it all. False: not
// a world blob, a layout that cannot stream (vertex formats other than k64_vtx_t), or no memory.
bool k64_world_load_rom(k64_world_t *w, u32 rom, u32 size, u32 cache_bytes);
// Streamed world: queues reads ahead for up to `max_draws` sublists the eye's sector can see (its draw / sector PVS)
// that are not in the cache yet, only into free cache room (never evicts) and only while the PI queue has room:
// turning around or walking on then finds them loaded instead of reading them inside a later draw. Call once per
// frame after the view; cheap once the PVS of the sector is in (one scan per sector change). Returns the sublists
// queued (0 for a world in RAM).
u32 k64_world_prefetch(k64_world_t *w, u32 max_draws);
// Streamed world: draws are read through a PI queue (no CPU wait): k64_world_draw / k64_world_prefetch hand out the
// cache slot at once and queue the reads; the queue advances only when polled. Call k64_world_stream_poll often
// (between other work: it retires finished reads and starts the next one; returns the draws still in flight) and
// k64_world_stream_sync before running a list that draws the world (waits for the reads still queued and patches them).
// No-ops for a world in RAM.
u32 k64_world_stream_poll(k64_world_t *w);
void k64_world_stream_sync(k64_world_t *w);
// Applies `mode` (NULL = k64_world_matmode_default) to every material; not while a list that
// draws the world is pending.
void k64_world_set_matmode(k64_world_t *w, const k64_model_matmode_t *mode);
// Writes into `out` (K64_MODEL_MAT_RDP_WORDS words, 8-byte aligned, written back) the RDP block
// of material `mat` in the current mode with texture `t` in place of its own (same format and
// size): an animation frame. Returns the words used.
u32 k64_world_mat_build(const k64_world_t *w, u32 mat, const k64_tex_t *t, u64 *out);
// Draws material `mat` with the block `cmds` (`n` words, from k64_world_mat_build; it must stay
// valid while lists draw it) from the next k64_world_draw on; NULL = its own block again.
// k64_world_set_matmode puts every material back on its own block.
void k64_world_mat_use(k64_world_t *w, u32 mat, const u64 *cmds, u32 n);
// Ground materials (at most K64_WORLD_MAX_BASE, in this order): drawn first, with Z written but
// not compared, which saves the Z read of their pixels. Only for opaque materials that never
// cover each other on screen (flat floors seen from above, back faces culled, each later one in
// front of the earlier ones), drawn before any other Z geometry of the frame. Rebuilds the
// material blocks like k64_world_set_matmode; n = 0 turns it off.
void k64_world_set_base(k64_world_t *w, const u16 *mats, u32 n);
// Frees the working memory of the world (the blob stays yours).
void k64_world_free(k64_world_t *w);
// Picks the sectors for this frame (PVS of the eye's sector, then frustum) and writes their
// matrices. Call once per frame, before k64_world_draw, while no list drawing this world from
// the same matrix set is pending: two sets alternate, so one frame in flight is fine.
void k64_world_view(k64_world_t *w, const k64_mat4_t *viewproj, k64_vec3_t eye);
// Like k64_world_view with the eye's sector given (an engine that knows it better than the grid,
// such as a BSP lookup). A sector out of range means no PVS row: frustum culling only.
void k64_world_view_at(k64_world_t *w, const k64_mat4_t *viewproj, k64_vec3_t eye, u32 sector);
// Appends the world to the list: needs the viewport set and K64_WORLD_LIST_WORDS(w) free words.
// Leaves the geometry mode of the last material set.
void k64_world_draw(k64_world_t *w, k64_kgfx_list_t *l);
