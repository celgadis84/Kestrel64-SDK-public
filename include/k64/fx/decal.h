// kestrel64-sdk — fx kit: marks on surfaces (docs/DECAL.md).
//
// A pool of translucent quads laid on a surface and lifted a little along its normal: blob
// shadows under characters and cars (rebuilt every frame), lasting decals (scorch marks,
// bullet holes, puddles; a ring that recycles the oldest and fades them out at the end of
// their life) and trails (skid marks, footprints in a line: a strip that grows as its emitter
// moves). Drawn alpha-blended, depth tested without write, after the opaque world, with a
// generated 32x32 I8 soft blob (or the caller's texture). Vertex colour = mark colour, alpha =
// strength: black at alpha 0.5 is a shadow.
//
//   k64_decal_t shadows, skids;
//   k64_decal_init(&shadows, 64, UNIT, 0.f, 0);          // per frame: reset + add each frame
//   k64_decal_init(&skids, 256, UNIT, 20.f, 0);          // ring, marks fade over 20 s
//   ...per frame: k64_decal_reset(&shadows);
//   k64_decal_add(&shadows, ground, up, fwd, 1.1f, 2.6f, 0x0000008C);
//   k64_decal_trail(&skids, &wheel_trail, wheel_ground, up, 0.12f, 0x1A1A1AA0, sliding);
//   k64_decal_update(&skids, dt);
//   ...in the list after the opaque world, world matrix loaded (fog off):
//   k64_decal_draw(&l, &shadows); k64_decal_draw(&l, &skids);
#pragma once
#include "../hw.h"
#include "../fmath.h"
#include "../geo.h"
#include "../mat.h"

typedef struct {
  k64_geo_t g;                 // the quads (vertex buffer from K64_ZONE_HEAP)
  k64_mat_t mat;               // XLU | ZREAD | UNLIT | TWO, clamped texture
  float *age;                  // per quad, seconds
  u8 *alpha;                   // per quad, alpha it was added with
  u32 next, count;             // ring head, quads in use
  float life;                  // seconds a mark lasts (0: until reset / overwritten, no fade)
  float fade;                  // fraction of life spent fading out (default 0.3)
  float lift;                  // metres along the normal (default 0.03)
  float seg;                   // trail segment length in metres (default 0.5)
} k64_decal_t;

// One trail emitter (a wheel, a foot): its last laid point.
typedef struct {
  k64_vec3_t p, side;
  bool on;
} k64_decal_trail_t;

// `cap` quads (<= 4096) in model units `unit` per metre; `tex` NULL = the built-in soft blob
// (shared, generated on first use). The material is built here; the texture must stay put.
void k64_decal_init(k64_decal_t *d, u32 cap, float unit, float life, const k64_tex_t *tex);
// The built-in blob texture (32x32 I8, zero border).
const k64_tex_t *k64_decal_blob_tex(void);
K64_INLINE void k64_decal_reset(k64_decal_t *d) { d->next = d->count = 0; d->g.nq = 0; }
// A mark centred at `pos` on the surface with normal `n`, its length along `fwd` (projected
// onto the surface), half width `hw` across, half length `hl` along, colour RGBA.
void k64_decal_add(k64_decal_t *d, k64_vec3_t pos, k64_vec3_t n, k64_vec3_t fwd, float hw, float hl, u32 rgba);
// Trail: while `on`, lays a segment from the emitter's last point to `pos` each time it has
// moved `seg` metres (texture across the width, so the blob's profile softens the edges).
// Turning `on` off ends the strip; the next `on` starts a new one.
void k64_decal_trail(k64_decal_t *d, k64_decal_trail_t *t, k64_vec3_t pos, k64_vec3_t n, float hw, u32 rgba, bool on);
// Ages the marks, fades the ones near the end of their life (no-op when life is 0).
void k64_decal_update(k64_decal_t *d, float dt);
// Writes the vertices back and draws (material bound here). Nothing when empty.
void k64_decal_draw(k64_kgfx_list_t *l, k64_decal_t *d);
