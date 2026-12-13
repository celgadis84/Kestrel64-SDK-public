// kestrel64-sdk — fx kit: fur and grass (shell texturing).
//
// The surface is drawn again N times, each copy ("shell") pushed out a little further along the
// vertex normals. One small I8 strand texture says, per texel, how long the strand standing on
// it is (0 = bare). Shell k of N keeps only the texels whose strand reaches its height: the RDP
// alpha-compares the texel against the blend colour's alpha, set to k / (N + 1) per shell, so
// a strand is a column of texels that thins out towards the tip. The colour is the lit vertex
// colour times PRIM, which goes from `root` (dark, in the undercoat's shadow) to `tip` over the
// shells. Opaque, z buffered, drawn base first then inside out: no sorting, no blending.
//
// The shells are vertex copies built on the CPU (k64_fur_shells): `droop` bends them (gravity,
// wind; quadratic in the height, so the roots stay put). Rebuild every frame for moving wind,
// or once for still fur. Cost: N times the surface on the RSP and RDP, so keep N small (4-10)
// and the furry mesh coarse; the strand texture does the detail.
//
//   k64_fur_strands(strand_px, &strands, 32, 110, 1234);                 // once
//   k64_fur_shells(shell_v, body_v, nv, 8, 0.12f * UNIT, droop);          // per frame (wind)
//   n = k64_fur_cmds(cmds, &strands, 0);                                  // texture + modes
//   for (k = 0; k <= 8; k++) {                                            // 0 = the skin itself
//     n += k64_fur_shell_cmds(cmds + n, k, 8, root, tip, 0);
//     k64_kgfx_rdp(&l, ...); k64_geo_draw(&l, k ? shell_v + (k - 1) * nv : body_v, nv / 4);
//   }
// As a material (k64/mat.h, K64_MAT_FUR): k64_mat_init_fur once, then k64_mat_bind and per shell
// k64_mat_fur_shell; k64_mat_fur_lod drops shells with distance.
#pragma once
#include "../hw.h"
#include "../fmath.h"
#include "../kgfx.h"
#include "../tex.h"
#include "../rdp.h"

// colour = SHADE x PRIM, alpha = TEX0 (I8: alpha = intensity = strand length)
#define K64_CC_FUR K64_CC_1CYC(CC_SHADE,CC_ZERO,CC_PRIM,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_TEX0)
#define K64_OM_FUR (K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_PERSP_TEX)

// I8 strand map, size x size (power of two, wrapping): a fraction density / 256 of the texels
// carry a strand of random length 96..255, the rest are bare. out: size * size bytes, written
// back to RDRAM here.
void k64_fur_strands(u8 *out, k64_tex_t *tex, u32 size, u32 density, u32 seed);

// Shell vertices: for k = 1..shells, out[(k - 1) * n + i] = src[i] moved by
// normal * length * k / shells + droop * (k / shells)^2 (model units; the normal is the packed
// one). Colours, alpha and texture coordinates are copied. out: n * shells vertices, written
// back to RDRAM here.
void k64_fur_shells(k64_vtx_t *out, const k64_vtx_t *src, u32 n, u32 shells, float length, k64_vec3_t droop);

// Loads the strand texture (`tile`, TMEM 0, wrapping, point sampled) and sets the combiner.
// Writes the texture load plus SET_COMBINE (K64_CC_FUR); returns the word count (<= K64_FUR_CMDS).
#define K64_FUR_CMDS (K64_TEX_LOAD_CMDS + 1)
// Writes the commands above into `out`; returns the word count.
u32 k64_fur_cmds(u64 *out, const k64_tex_t *strands, u32 tile);

// Shell k of `shells` (0 = the skin: no alpha test; shells 0 = fur off): SYNC_PIPE,
// SET_OTHER_MODES (K64_OM_FUR | om_extra, alpha compare from shell 1 on), BLEND_COLOR
// (threshold), PRIM (root..tip, RGBA). Writes K64_FUR_SHELL_CMDS words and returns that count;
// root / tip are RGBA colours blended by k / shells; om_extra is OR-ed into the other modes.
//
// Cost is fill: every shell is another z-buffered pass over the surface's screen area. Demo 73
// (grass 4 x 4 units filling ~2/3 of the screen with 8 shells + bee with 6), kestrel64: RDP
// 1.73 M clocks with fur, 0.30 M without, ~100 k per grass shell. Give the shells to what is
// near the camera only (skin alone farther out) and keep the count low.
#define K64_FUR_SHELL_CMDS 4
// Writes the shell commands above into `out`; returns the word count (K64_FUR_SHELL_CMDS).
u32 k64_fur_shell_cmds(u64 *out, u32 k, u32 shells, u32 root, u32 tip, u64 om_extra);
