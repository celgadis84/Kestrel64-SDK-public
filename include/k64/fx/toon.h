// kestrel64-sdk — fx kit: cel shading (toon) and ink outlines.
//
// Toon lighting runs on the RSP for free: a small RGBA16 "matcap" is regenerated on the CPU
// whenever the light moves in view space (hard bands: a lit tone, a cool shadow tone, an
// optional mid band, a highlight spot and a lit rim), and kgfx's texgen picks each vertex's
// texel from its view-space normal. The vertex colour is the object's colour (unlit), so the
// RDP multiplies colour x band. Smooth normals give the classic round cel bands; flat-shaded
// geo (k64/geo.h boxes) gives one band per face.
//
// Outlines use the inverted hull: a copy of the mesh pushed out along its (position-averaged)
// normals, drawn in the ink colour with front faces culled, so only its rim around the object
// shows. Build it once at load with k64_toon_hull.
//
//   k64_toon_t toon;  k64_toon_init(&toon, K64_MAT_FOG);
//   ...per frame:     k64_toon_update(&toon, &view, light_dir);     // world direction to the light
//   ...per object:    k64_toon_bind(&l, &toon, &tg[i], &modelview); // view x model (no projection)
//                     k64_geo_draw(&l, verts, nq);
//                     k64_toon_ink(&l, &toon);  k64_geo_draw(&l, hull, nq);
#pragma once
#include "../hw.h"
#include "../fmath.h"
#include "../kgfx.h"
#include "../tex.h"
#include "../mat.h"

#define K64_TOON_TEX 32                   // matcap side (texels)

typedef struct {
  // tones as 0..1 multipliers of the vertex colour: lit, mid (used when mid_at < lit_at), shadow
  float lit[3], mid[3], shadow[3], spec[3], rim[3];
  float lit_at, mid_at;                   // N.L thresholds: lit above lit_at, mid above mid_at
  float spec_size;                        // highlight: N.H above 1 - spec_size (0 = none)
  float rim_size;                         // rim on the lit side where N.V is below it (0 = none)
} k64_toon_style_t;

typedef struct {
  k64_toon_style_t style;
  k64_toon_style_t base;                  // k64_toon_tint scales these tones into `style`
  u16 *pix[2];                            // double buffered: the RDP may still read last frame's
  k64_tex_t tex[2];
  k64_mat_t mat[2], ink;
  u32 cur;
  k64_vec3_t lv;                          // light in view space of the current matcap
  bool valid;
} k64_toon_t;

// Default style (two tones, cool shadows, small highlight, lit rim). `mat_flags`: extra
// K64_MAT_* flags for the toon and ink materials (K64_MAT_FOG). Ink colour = vertex colour.
void k64_toon_init(k64_toon_t *t, u32 mat_flags);
// Regenerates the matcap when the light direction (world, towards the light) moved in view
// space; `view` is the view matrix (world to eye, no projection).
void k64_toon_update(k64_toon_t *t, const k64_mat4_t *view, k64_vec3_t light_dir);
// Forces a rebuild on the next update (after changing t->style).
K64_INLINE void k64_toon_restyle(k64_toon_t *t) { t->valid = false; }
// Follows the light colour (e.g. the fx sky's key and amb, 0..255): lit tones scale with key +
// ambient, shadow tones with the ambient, both relative to a white noon (key ~250, amb ~86),
// so the bands dim and warm with the time of day. Rebuilds only when a tone moved visibly.
void k64_toon_tint(k64_toon_t *t, const u8 key[3], const u8 amb[3]);
// Binds the toon material and the object's texgen (modelview = view x model: rotation, uniform
// scale, translation). `tg` must stay in RDRAM until the list ran.
void k64_toon_bind(k64_kgfx_list_t *l, const k64_toon_t *t, k64_kgfx_texgen_t *tg, const k64_mat4_t *modelview);
// Like k64_toon_bind, for the next object when only the ink (or other untextured materials) was
// bound since the last k64_toon_bind of this frame: the matcap is still in TMEM, so it is not
// loaded again (k64_mat_bind_modes).
void k64_toon_rebind(k64_kgfx_list_t *l, const k64_toon_t *t, k64_kgfx_texgen_t *tg, const k64_mat4_t *modelview);
// Binds the ink material (flat, unlit, front faces culled).
K64_INLINE void k64_toon_ink(k64_kgfx_list_t *l, const k64_toon_t *t) { k64_mat_bind(l, &t->ink); }
// Inverted hull of `nv` vertices (quads of 4, as k64/geo.h writes them): each vertex pushed
// `thick` model units along the average normal of every vertex at the same position, colour
// r, g, b. Load time only (quadratic in nv). Write `dst` back before drawing.
void k64_toon_hull(k64_vtx_t *dst, const k64_vtx_t *src, u32 nv, float thick, u8 r, u8 g, u8 b);
// Packed kgfx normal back to a vector (not normalised: about unit length).
k64_vec3_t k64_kgfx_unpack_normal(u16 n);
