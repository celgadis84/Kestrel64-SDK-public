// kestrel64-sdk — projected texture shadows (docs/SHADOW.md). The occluder is drawn from the
// light (orthographic, flat colour on white) into a small RGBA16 image; receivers then sample it
// as a texture through s, t projected from their world positions and multiply their shading by
// it. Bilinear filtering softens the edge. One map per occluder or group (it covers a sphere).
//
// Frame:
//   k64_shadow_aim(&sh, light_dir, centre, radius);
//   k64_shadow_begin(&sh, 0x606878FF);                 // attach map, clear white, flat mode
//   kgfx list: viewport sh.vp, mtx = sh.viewproj x model, geommode(0, 0, 0), occluder triangles
//   k64_kgfx_run / wait, then k64_shadow_end()         // map in RDRAM
//   attach the screen; receivers: k64_shadow_st per vertex, k64_shadow_cmds via k64_kgfx_rdp,
//   geommode(K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z, tile, ...)
#pragma once
#include "rdp.h"
#include "tex.h"
#include "kgfx.h"
#include "fmath.h"

typedef struct {
  k64_viewport_t vp;           // map viewport (written back by init)
  k64_mat4_t viewproj;         // world -> map clip space (orthographic)
  k64_tex_t tex;               // the map as a texture
  u16 *buf;                    // w x h RGBA5551, KSEG0, 64-byte aligned
  u16 w, h;
} k64_shadow_t;

// w * h * 2 <= 4096 (one TMEM load), w * 2 a multiple of 8 (e.g. 44 x 44, 64 x 32, 32 x 32).
void k64_shadow_init(k64_shadow_t *s, void *buf, u32 w, u32 h);
// Light direction (towards the light, world), and the sphere the map covers; one texel stays
// white all around so clamped lookups outside are lit.
void k64_shadow_aim(k64_shadow_t *s, k64_vec3_t light_dir, k64_vec3_t centre, float radius);
// Attaches the map, clears it white, sets 1-cycle flat PRIM = shadow colour (the receiver's
// shading is multiplied by it). Leaves the RDP attached to the map.
void k64_shadow_begin(k64_shadow_t *s, u32 shadow_rgba);
// Waits until the RDP has written the map (SYNC_FULL), before receivers use it.
void k64_shadow_end(void);
// Map texture coordinates (s10.5 texels, as k64_vtx_t s, t) of a world position.
void k64_shadow_st(const k64_shadow_t *s, k64_vec3_t p, s16 *st, s16 *tt);
// Receiver setup: map load (clamped) on `tile`, SYNC_PIPE, SET_OTHER_MODES (1-cycle, perspective,
// bilinear | om_extra), SET_COMBINE TEX0 * SHADE.
#define K64_SHADOW_CMDS (K64_TEX_LOAD_CMDS + 3)
// Writes the receiver setup above into `out` (K64_SHADOW_CMDS words max); returns the count.
u32 k64_shadow_cmds(u64 *out, const k64_shadow_t *s, u32 tile, u32 tmem, u64 om_extra);
