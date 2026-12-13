// kestrel64-sdk — palette lighting (docs/PALLIGHT.md): per-pixel diffuse + specular through the
// TLUT. A CI8 texture holds, per texel, the index of its quantised tangent-space normal (256
// directions over the hemisphere); every frame the CPU lights the 256 directions for the current
// light / eye and writes the colours as the palette. The RDP then shows the lit surface with one
// TLUT lookup per texel (bilinear filtering blends the lit colours).
//
// The palette is per tangent frame: one per planar face (or per patch of a curved mesh), lit
// with the light and eye moved into that frame (k64_pal_tangent). 512 bytes and one LOAD_TLUT
// per face.
#pragma once
#include "rdp.h"
#include "tex.h"
#include "fmath.h"
#include "vi.h"

#define K64_PAL_ENTRIES 256

// Normal index: octahedral map of the upper hemisphere (z >= 0; below is folded onto z = 0) on a
// 16 x 16 grid. Tangent space: x = +s, y = +t, z = out of the surface.
u8 k64_pal_normal_index(k64_vec3_t n);
k64_vec3_t k64_pal_normal(u32 index);   // centre direction of an index, unit

// CI8 indices from a height texture (wrapping): normal = normalize(-dh/ds * depth, -dh/dt * depth, 1),
// central differences, heights 0..255 = 0..1 texel * depth.
void k64_pal_from_height(u8 *ci, const u8 *height, u32 w, u32 h, float depth);

typedef struct {
  k64_vec3_t light;    // unit, towards the light, tangent space
  k64_vec3_t view;     // unit, towards the eye, tangent space (specular half vector)
  u32 albedo;          // 0xRRGGBBxx surface colour
  u32 ambient;         // 0xRRGGBBxx, times albedo
  u32 diffuse;         // 0xRRGGBBxx light colour, times albedo
  u32 specular;        // 0xRRGGBBxx, added (not times albedo)
  u8  shine;           // specular exponent = 2^shine (1..7), 0 = no specular
} k64_pal_light_t;
// colour = albedo * (ambient + max(N.L, 0) * diffuse) + specular * max(N.H, 0)^(2^shine), per
// index, as RGBA5551 (alpha 1). N.L <= 0 gets no specular.
void k64_pal_light(u16 *tlut, const k64_pal_light_t *p);

// A vector (object space) in the tangent frame of a face: tangent = +s, bitangent = +t, normal.
K64_INLINE k64_vec3_t k64_pal_tangent(k64_vec3_t v, k64_vec3_t tangent, k64_vec3_t bitangent, k64_vec3_t normal) {
  return (k64_vec3_t){ k64_vec3_dot(v, tangent), k64_vec3_dot(v, bitangent), k64_vec3_dot(v, normal) };
}

// Mode: SYNC_PIPE, SET_OTHER_MODES (1-cycle, perspective, bilinear, TLUT | om_extra), SET_COMBINE
// (TEX0). Load the CI8 texture first (k64_tex_load_cmds, tlut_count 256: that also loads the
// first palette). Draw with K64_TRI_TEX (| K64_TRI_Z), lighting off.
#define K64_PAL_MODE_CMDS 3
// Writes the mode commands above to `out` (K64_PAL_MODE_CMDS words); om_extra is OR-ed into the
// other modes. Returns the word count.
u32 k64_pal_mode_cmds(u64 *out, u64 om_extra);
// Palette switch for the next face: SYNC_LOAD, SYNC_TILE, SET_TEXTURE_IMAGE, SET_TILE (load
// tile 7), LOAD_TLUT. `tlut`: KSEG0, 8-byte aligned, written back.
#define K64_PAL_TLUT_CMDS 5
// Writes the palette switch to `out` (K64_PAL_TLUT_CMDS words; loads K64_PAL_ENTRIES entries of
// `tlut`). Returns the word count.
u32 k64_pal_tlut_cmds(u64 *out, const u16 *tlut);
