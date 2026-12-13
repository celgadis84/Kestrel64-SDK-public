// kestrel64-sdk — fx kit: glows, halos and light pools.
//
// Light sources seen at night (headlights, tail lights, street lamps, the sun's disc) drawn as
// additive, camera-facing squares: kgfx particles textured from a generated 64x64 I8 atlas of
// four 32x32 sprites (soft glow, ring, vertical streak, four-point star). Depth-tested with the
// particle's own depth, never written, so a glow behind a wall is hidden and glows add up.
// The same kit generates the soft disc used for light pools on the ground (headlight beams,
// lamp pools): bind it as a K64_MAT_ADD material and draw quads with vertex colour = light.
//
//   k64_glow_t glow;          k64_glow_init(&glow, 256.f);          // model units per metre
//   k64_glow_batch_t halos;   k64_glow_batch_init(&halos, 64);
//   ...per frame: k64_glow_batch_clear(&halos);
//   k64_glow_add(&halos, &glow, pos, 0.6f, 0xFFF0D0FF, K64_GLOW_SOFT);
//   ...in the list after the opaque world (world matrix loaded):
//   k64_glow_draw(&l, &glow, &halos, &mvp, &vp, true);
#pragma once
#include "../hw.h"
#include "../fmath.h"
#include "../kgfx.h"
#include "../tex.h"

enum { K64_GLOW_SOFT, K64_GLOW_RING, K64_GLOW_STREAK, K64_GLOW_STAR };

#define K64_GLOW_RDP_WORDS (K64_TEX_LOAD_CMDS + 4)

struct k64_glow {
  k64_tex_t atlas;          // 64x64 I8, sprites at (0,0) (32,0) (0,32) (32,32)
  k64_tex_t pool;           // 32x32 I8 soft disc, for K64_MAT_ADD light pools (clamp)
  float unit;               // model units per metre
  u64 rdp[2][K64_GLOW_RDP_WORDS] K64_ALIGN(16);   // modes + atlas load: [0] no depth, [1] depth test
  u32 nrdp[2];
};
typedef struct k64_glow k64_glow_t;

typedef struct {
  k64_particles_t *blk;
  u32 cap;
} k64_glow_batch_t;

// Builds the 64x64 glow atlas and the 32x32 light-pool disc (from K64_ZONE_TEX, once) and the
// RDP mode lists. unit: model units per metre.
void k64_glow_init(k64_glow_t *g, float unit);
// Switches the glow's modes between additive (default) and plain alpha blending. The RDP blender
// does not saturate: additive glows over bright pixels wrap round (dark / off-colour fringes), so
// large or strong sprites that cross a bright sky look better alpha blended. A copy of an inited
// k64_glow_t shares the atlas: `k64_glow_t solid = glow; k64_glow_set_alpha(&solid, true);`.
void k64_glow_set_alpha(k64_glow_t *g, bool alpha);
// A batch of up to `cap` glows (<= 4096), from K64_ZONE_TEX. Not shared by two lists in flight.
void k64_glow_batch_init(k64_glow_batch_t *b, u32 cap);
K64_INLINE void k64_glow_batch_clear(k64_glow_batch_t *b) { b->blk->count = 0; }
// One glow at `pos` (metres, the space of the matrix the batch is drawn with), half size in
// metres, colour RGBA (alpha = strength), sprite K64_GLOW_*. Dropped when the batch is full.
void k64_glow_add(k64_glow_batch_t *b, const k64_glow_t *g, k64_vec3_t pos, float size, u32 rgba, u32 sprite);
// Draws the batch (writes it back first). `mvp` = the loaded matrix in float, for the scale.
void k64_glow_draw(k64_kgfx_list_t *l, const k64_glow_t *g, k64_glow_batch_t *b, const k64_mat4_t *mvp,
                   const k64_viewport_t *vp, bool depth);
// Scales an RGBA colour's RGB by k (0..1+), saturating; alpha kept.
u32 k64_glow_scale(u32 rgba, float k);
