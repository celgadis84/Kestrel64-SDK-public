// kestrel64-sdk — RDP cycle types as a per-object choice (docs/RDP-MODES.md).
//
// FLAT (1-cycle, PRIM colour, no Z, painter's order) is the cheap path for far or small
// geometry; 1-cycle Gouraud and textured (with Z) for what is close. These helpers give each
// mode its RDP setup and kgfx triangle flags, pick a mode per object from its size on screen,
// and order objects so that every mode is drawn as one batch: FLAT batch first, far to near
// (painter); the Z modes after it, near to far (Z rejects hidden pixels early).
//
// FILL cycle type is for rectangles only (clears): triangles in FILL hang the RDP on real
// hardware (demo 42, tiny FILL triangles). Flat triangles go through 1 cycle with K64_CC_PRIM.
//
// Typical frame (kgfx list, objects with a depth, a world radius and a flat colour):
//   k64_rmode_batch(&b, order, depth, mode, n);
//   for (m in FLAT, GOURAUD, TEX): k64_rmode_kgfx(&l, cmds, m, ...); draw b.order[b.first[m] ..]
// FLAT needs a SET_PRIM_COLOR per colour change (k64_rmode_flat_cmds); the RDP state tracking
// of rdp.h does not see commands sent through kgfx, so invalidate it after k64_kgfx_wait
// (k64_rmode_forget).
#pragma once
#include "rdp.h"
#include "kgfx.h"
#include "tri.h"
#include "tex.h"
#include "vi.h"

typedef enum { K64_RM_FLAT, K64_RM_GOURAUD, K64_RM_TEX, K64_RM_2C, K64_RM_MIP, K64_RM_COUNT } k64_rmode_t;
// Short name of a mode ("?" when out of range).
const char *k64_rmode_name(k64_rmode_t m);

// Setup of one mode. FLAT: 1-cycle, combiner = PRIM, no triangle coefficients (edges only). GOURAUD:
// 1-cycle + Z, shade. TEX: 1-cycle + Z, perspective bilinear texture * shade. 2C: the same
// through the 2-cycle fog blender (fog ramp set by k64_rmode_kgfx). MIP: trilinear mipmapped
// texture * shade (2 cycles; pass tile | K64_KGFX_LEVELS(n), tex.h).
typedef struct { u64 om, cc; u32 tri_flags; bool z, fog; } k64_rmode_cfg_t;
const k64_rmode_cfg_t *k64_rmode_cfg(k64_rmode_t m);

// Raw RDP commands that switch to mode m: SYNC_PIPE, SET_OTHER_MODES, SET_COMBINE and, for
// 2C, SET_FOG_COLOR. Writes at most K64_RMODE_CMDS words, returns the count.
// Send them with k64_kgfx_rdp (the buffer must be written back and stay put until the list
// is done) or k64_rdp_put.
#define K64_RMODE_CMDS 4
// Writes the switch to mode m into `out` (K64_RMODE_CMDS words); fog_rgba is used by K64_RM_2C.
u32 k64_rmode_cmds(u64 *out, k64_rmode_t m, u32 fog_rgba);
// Mode switch + k64_kgfx_geommode for a kgfx list in one call. `cull` = K64_KGFX_CULL_* |
// K64_KGFX_LIGHTING; `cmds` receives the raw commands (K64_RMODE_CMDS words, written back
// here). 2C also sets the fog ramp (start, end in the projection's units).
void k64_rmode_kgfx(k64_kgfx_list_t *l, u64 *cmds, k64_rmode_t m, u32 tile, u32 cull, u32 fog_rgba,
                    s32 fog_start, s32 fog_end);
// FLAT colour change as one raw command: SET_PRIM_COLOR (latched per primitive, no sync).
// `rgba` = 0xRRGGBBAA, see k64_flat_color_lit.
K64_INLINE u32 k64_rmode_flat_cmds(u64 *out, u32 rgba) {
  out[0] = k64_rdpc_prim_color(rgba, 0, 0);
  return 1;
}
// RGB (0..255) as the 16 bpp FILL pattern (two identical pixels), for fill rectangles.
K64_INLINE u32 k64_fill_color(u8 r, u8 g, u8 b) { return (u32)k64_rgba16(r, g, b, 255) * 0x10001u; }
// RGB (0..255) scaled by `k` (0..1+) as a FLAT colour (0xRRGGBBFF).
K64_INLINE u32 k64_flat_color_lit(u8 r, u8 g, u8 b, float k) {
  float fr = r * k, fg = g * k, fb = b * k;
  u32 cr = fr > 255.f ? 255 : (u32)fr, cg = fg > 255.f ? 255 : (u32)fg, cb = fb > 255.f ? 255 : (u32)fb;
  return cr << 24 | cg << 16 | cb << 8 | 0xFF;
}
// After a kgfx list that sent colour / mode commands: forget the CPU-tracked colours and modes.
K64_INLINE void k64_rmode_forget(void) {
  k64_rdps.fill_color = k64_rdps.prim_color = k64_rdps.fog_color = 0xDEADBEEF;
  k64_rdps.env_color = k64_rdps.blend_color = 0xDEADBEEF;   // material blocks set these too
  k64_rdps.other_modes = k64_rdps.combine = ~0ull;
}

// ---- high-resolution texture presets (tex.h k64_hq_t, docs/TEXTURE-HQ.md) ------------------
// Shared 2-cycle texturing blender (pixel passes through). Combiners: cycle 0 mixes the two
// textures, cycle 1 multiplies by SHADE. 1-cycle luminance modes use TEX0 * SHADE / TEX0 * PRIM.
#define K64_OM_2C_TEX \
  (K64_OM_BASE | K64_OM_CYCLE_2 | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR | \
   K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA))
// SUB: (TEX0 - TEX1) * K5 (SET_CONVERT K5 = 255 ~ 1.0), * SHADE. TEX1 is tile + 1, no LOD.
#define K64_CC_HQ_SUB_SHADE K64_CC(CC_TEX0,CC_TEX1,CC_K5,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE, \
                                   CC_COMB,CC_ZERO,CC_SHADE,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_COMB)
// DETAIL: (TEX0 - TEX1) * PRIM_LOD_FRAC + TEX1 = lerp(colour TEX1, intensity TEX0), * SHADE.
// Needs K64_OM_TEX_LOD | K64_OM_DETAIL_TEX: TEXEL0 / TEXEL1 are tile / tile + 1 while magnified.
#define K64_CC_HQ_DETAIL_SHADE K64_CC(CC_TEX0,CC_TEX1,CC_PRIM_LOD_FRAC,CC_TEX1, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE, \
                                      CC_COMB,CC_ZERO,CC_SHADE,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_COMB)
// 1 cycle: intensity texture (I4 / I8: the texel is grey, alpha = intensity) * SHADE or * PRIM.
#define K64_CC_HQ_LUM_SHADE K64_CC_1CYC(CC_TEX0,CC_ZERO,CC_SHADE,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE)
#define K64_CC_HQ_LUM_PRIM  K64_CC_1CYC(CC_TEX0,CC_ZERO,CC_PRIM,CC_D_ZERO,  CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE)

// ---- bounded "screen" glow (flashes, sparks, halos, flares) --------------------------------------
// The RDP blender has no clamp: P*A + M*1 (B_ONE) wraps past 255, and a flash over a bright pixel
// turns blue / purple / green. Bounded: K64_OM_1C_SCREEN, P*A + M*(1-A), P = the effect colour and
// A = the texel intensity (I4 / I8 / IA: alpha = intensity) x the effect alpha. Black = transparent,
// white = full colour, never above 255. The RGB is NOT multiplied by the intensity as well (it
// would come out dark). 1 cycle, same cost as the additive mode.
//   SCREEN_PRIM: colour = PRIM, alpha = TEX0 alpha x PRIM alpha (particles, glows, flares)
//   SCREEN_SHADE: colour = SHADE, alpha = TEX0 alpha x SHADE alpha (K64_MAT_ADD materials)
//   SCREEN_ENV_PRIM: colour = ENV + (PRIM - ENV) x TEX0 intensity: bright core PRIM, coloured edge ENV
#define K64_CC_SCREEN_PRIM  K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM,  CA_TEX0,CA_ZERO,CA_PRIM,CA_ZERO)
#define K64_CC_SCREEN_SHADE K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_SHADE, CA_TEX0,CA_ZERO,CA_SHADE,CA_ZERO)
#define K64_CC_SCREEN_ENV_PRIM K64_CC_1CYC(CC_PRIM,CC_ENV,CC_TEX0,CC_ENV,   CA_TEX0,CA_ZERO,CA_PRIM,CA_ZERO)
#define K64_OM_1C_SCREEN (K64_OM_BASE | K64_OM_CYCLE_1 | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ | \
                          K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA, 0, 0, 0, 0))

// RDP setup of a baked mode: other modes + combiner, and the triangle flags / mip levels the
// geometry needs (no Z: these presets draw a textured surface; OR in K64_TRI_Z and
// K64_OM_ZBUF for a Z-buffered object).
typedef struct { u64 om, cc; u32 tri_flags, levels; } k64_hq_cfg_t;
k64_hq_cfg_t k64_hq_cfg(const k64_hq_t *h);
// Raw commands: SYNC_PIPE, SET_OTHER_MODES, SET_COMBINE and the mode's registers: SET_CONVERT
// (SUB, K5), SET_PRIM_COLOR (DETAIL: PRIM_LOD_FRAC = param; LUM x PRIM: tint). K64_HQ_CMDS words max.
#define K64_HQ_CMDS 5
// Writes the commands above for `h` into `out` (K64_HQ_CMDS words max); returns the count.
u32 k64_hq_cmds(u64 *out, const k64_hq_t *h);
// Texture load + mode + geometry mode for a kgfx list in one call: `cmds` (K64_HQ_ALL_CMDS words,
// written back here) holds the raw commands. `tile`: render tile (textures on tile, tile + 1),
// `tmem`: byte address. After the list's k64_kgfx_wait: k64_rmode_forget() + k64_tex_tmem_forget().
#define K64_HQ_ALL_CMDS (K64_HQ_LOAD_CMDS + K64_HQ_CMDS)
// Records the load + mode + geometry mode for `h` into list `l` (see above); `wrap` is the
// K64_TEX_* wrap mode of the textures, `cull` the K64_KGFX_CULL_* flags.
void k64_hq_kgfx(k64_kgfx_list_t *l, u64 *cmds, const k64_hq_t *h, u32 tile, u32 tmem, u32 wrap, u32 cull);

// ---- emboss bump mapping (docs/EMBOSS.md) -------------------------------------------------
// bump = height(s, t) - height(s + ds, t + dt), (ds, dt) = the light direction in texture space
// times a length in texels. 2-cycle combiner: cycle 0 = (TEX0 - TEX1) * PRIM + SHADE (PRIM = bump
// gain, SHADE = vertex lighting), cycle 1 = COMB * ENV (ENV = surface colour). TEX0 and TEX1
// sample the same height texture (I4 / I8, power-of-two size, loaded with K64_TEX_WRAP on
// `tile`): tile + 1 describes the same TMEM, shifted through its SL / TL. Both tiles share one
// s, t per pixel, so the shift is per draw: per planar face, or per patch of a curved mesh
// whose light offset is about constant.
#define K64_CC_EMBOSS K64_CC(CC_TEX0,CC_TEX1,CC_PRIM,CC_SHADE, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE, \
                             CC_COMB,CC_ZERO,CC_ENV,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_COMB)
// Textured emboss: the height texture is RGBA32, colour in RGB and height in alpha (see
// k64_emboss_rgba32). Cycle 0 = TEX0 * SHADE, alpha (TEX0a - TEX1a) * PRIMa + ENVa (ENVa =
// K64_EMBOSS_BIAS); cycle 1 = COMB * COMBa + COMB, the lit colour times 1 + (bias + bump) / 256.
// The texture's colour is stored divided by 1 + bias / 256, so a flat texel keeps its colour and
// the bump scales with it (k64_emboss_cmds picks this combiner for an RGBA32 texture).
#define K64_EMBOSS_BIAS 128
#define K64_CC_EMBOSS_TEX K64_CC(CC_TEX0,CC_ZERO,CC_SHADE,CC_D_ZERO, CA_TEX0,CA_TEX1,CA_PRIM,CA_ENV, \
                                 CC_COMB,CC_ZERO,CC_COMB_A,CC_COMB, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE)
// Mode setup after the height texture's load: SYNC_PIPE, SYNC_TILE, SET_OTHER_MODES
// (K64_OM_2C_TEX | om_extra, e.g. K64_OM_ZBUF), SET_COMBINE, SET_ENV_COLOR (albedo, RGBA8888),
// SET_TILE of tile + 1. Draw with K64_TRI_SHADE | K64_TRI_TEX (| K64_TRI_Z) and lighting on.
// `h` I4 / I8: K64_CC_EMBOSS with `albedo`; RGBA32: K64_CC_EMBOSS_TEX, `albedo` unused.
#define K64_EMBOSS_CMDS 6
// Writes the setup above into `out` (K64_EMBOSS_CMDS words max); returns the count.
u32 k64_emboss_cmds(u64 *out, const k64_tex_t *h, u32 tile, u32 tmem, u64 om_extra, u32 albedo);
// Vertex-gain emboss (after SpookyIluha's N64 bump material): the gain comes from the vertex
// alpha instead of PRIM, so it varies smoothly over a curved mesh (k64_emboss_vertex_gain writes
// gain * max(N.L, 0) into each vertex) and a face block changes only with the offset: on a
// curved mesh neighbouring quads mostly round to the same quarter-texel offset and share one.
// The vertex alpha then is not free for fog. Same commands as k64_emboss_cmds, other combiners;
// k64_emboss_face_cmds' `gain` is unused (pass 0).
#define K64_CC_EMBOSS_VA K64_CC(CC_TEX0,CC_TEX1,CC_SHADE_A,CC_SHADE, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE, \
                                CC_COMB,CC_ZERO,CC_ENV,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE)
#define K64_CC_EMBOSS_TEX_VA K64_CC(CC_TEX0,CC_ZERO,CC_SHADE,CC_D_ZERO, CA_TEX0,CA_TEX1,CA_SHADE,CA_ENV, \
                                    CC_COMB,CC_ZERO,CC_COMB_A,CC_COMB, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE)
// k64_emboss_cmds with the vertex-gain combiners (K64_CC_EMBOSS_VA / K64_CC_EMBOSS_TEX_VA).
u32 k64_emboss_va_cmds(u64 *out, const k64_tex_t *h, u32 tile, u32 tmem, u64 om_extra, u32 albedo);
// Vertex alpha = gain * max(N.L, 0) from each vertex's packed normal; `light` a unit vector in
// the vertices' space. Write the vertices back before the list runs.
void k64_emboss_vertex_gain(k64_vtx_t *v, u32 n, k64_vec3_t light, u8 gain);

// ---- shine: env-map specular layer (docs/EMBOSS.md "Shine") ---------------------------------
// Wet / polished / metal look: a second pass over a surface already drawn (plain, emboss, ...)
// adds env(s + es, t + et) * gloss(s, t) * PRIM. The environment image scrolls in texture space
// by a per-face offset taken from the face's view-space normal (k64_shine_offset), a piecewise
// sphere map that keeps the mesh UVs free for the gloss mask (no texgen). 2-cycle combiner:
// cycle 0 = TEX1 * TEX0 (env * gloss), cycle 1 = COMB * PRIM (PRIM = tint * strength, per face:
// Fresnel, highlight). Blender: cycle 1 adds to memory (clamped); z decal mode (equal depth,
// same vertices as the first pass), no z write.
#define K64_CC_SHINE K64_CC(CC_TEX1,CC_ZERO,CC_TEX0,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE, \
                            CC_COMB,CC_ZERO,CC_PRIM,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE)
#define K64_OM_2C_SHINE (K64_OM_BASE | K64_OM_CYCLE_2 | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ | \
                         K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR | K64_OM_Z_COMPARE | K64_OM_Z_MODE(3) | \
                         K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, \
                                      K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_ONE))
// Loads `gloss` (I4 / I8 mask on the mesh UVs, wrapping, `tile` at TMEM 0) and `env` (RGBA16 /
// I, power of two, wrapping, tile + 1 at `env_tmem` bytes), then SYNC_PIPE, SET_OTHER_MODES
// (K64_OM_2C_SHINE), SET_COMBINE. Both must fit TMEM together (64x64 I4 + 32x32 RGBA16 = 4 KB).
// `env_shift`: the mesh UVs are shifted right by it on the env tile, so one face spans about as
// many env texels as its normal turns (sphere map density; 0 = env texel = gloss texel).
#define K64_SHINE_CMDS (2 * K64_TEX_LOAD_CMDS + 3)
// Writes the shine setup above into `out` (K64_SHINE_CMDS words max); returns the count.
u32 k64_shine_cmds(u64 *out, const k64_tex_t *gloss, const k64_tex_t *env, u32 tile, u32 env_tmem, u32 env_shift);
// Per face: SYNC_TILE, SET_TILE_SIZE of tile + 1 shifted by (es4, et4) quarter texels,
// SET_PRIM_COLOR = rgba (tint x strength, 0 = no shine).
#define K64_SHINE_FACE_CMDS 3
// Writes the per-face commands above into `out` (K64_SHINE_FACE_CMDS words); returns the count.
u32 k64_shine_face_cmds(u64 *out, const k64_tex_t *env, u32 tile, s32 es4, s32 et4, u32 rgba);
// Env offset for a face: its centre (mesh UV `sc`, `tc`, in env texels = texels >> env_shift)
// lands on the env texel the view-space unit normal points at, the env centre for a face that
// faces the camera and `texels` (= env width / 2) further at the silhouette: a sphere map placed
// per face, interpolated by the mesh UVs inside it.
K64_INLINE void k64_shine_offset(k64_vec3_t nview, float texels, float sc, float tc, s32 *es4, s32 *et4) {
  float s = (texels + nview.x * texels - sc) * 4.f, t = (texels - nview.y * texels - tc) * 4.f;
  *es4 = (s32)(s < 0 ? s - 0.5f : s + 0.5f);
  *et4 = (s32)(t < 0 ? t - 0.5f : t + 0.5f);
}
// Texgen shine (curved meshes): the env image alone, s, t per vertex from kgfx texgen
// (K64_KGFX_TEXGEN + k64_kgfx_texgen_set: a true sphere map, smooth over the mesh). Both RDP
// tiles share the vertex s, t, so there is no gloss mask in this pass: env * PRIM, added to
// memory, z decal. Use the masked per-face shine on flat faces (floors, walls: there the
// per-face placement is exact), this one on rounded objects.
#define K64_CC_SHINE_TG K64_CC(CC_TEX0,CC_ZERO,CC_PRIM,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE, \
                               CC_TEX0,CC_ZERO,CC_PRIM,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_ONE)
#define K64_OM_1C_SHINE_TG (K64_OM_BASE | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ | K64_OM_PERSP_TEX | \
                            K64_OM_SAMPLE_BILINEAR | K64_OM_Z_COMPARE | K64_OM_Z_MODE(3) | \
                            K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_ONE, \
                                         K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_ONE))
// Mixed variant, picked when `env` is IA (k64_shine_env_ia): the blender adds with no clamp
// (memory + env wraps past 255: a bright paint turns cyan / yellow under a highlight), so here
// the highlight colour PRIM is blended over memory with alpha = env intensity * PRIM alpha
// (pix * a + mem * (1 - a)): never overflows, strength = PRIM alpha.
#define K64_CC_SHINE_MIX K64_CC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_ZERO,CA_PRIM,CA_ZERO, \
                                CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_ZERO,CA_PRIM,CA_ZERO)
#define K64_OM_1C_SHINE_MIX (K64_OM_BASE | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ | K64_OM_PERSP_TEX | \
                             K64_OM_SAMPLE_BILINEAR | K64_OM_Z_COMPARE | K64_OM_Z_MODE(3) | \
                             K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA, \
                                          K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA))
// Loads `env` (tile, TMEM 0, wrapping), SYNC_PIPE, SET_OTHER_MODES, SET_COMBINE, PRIM = rgba
// (an IA env selects the mixed variant above).
#define K64_SHINE_TG_CMDS (K64_TEX_LOAD_CMDS + 4)
// Writes the texgen shine setup above into `out` (K64_SHINE_TG_CMDS words max); returns the count.
u32 k64_shine_tg_cmds(u64 *out, const k64_tex_t *env, u32 tile, u32 rgba);
// Procedural 32 x 32 RGBA16 environment (wrapping): `studio` = dark room with two soft lights
// and a bright strip (metal), else sky gradient, bright horizon and dark ground (wet). Write
// `out` back before use.
void k64_shine_env(u16 *out, k64_tex_t *tex, bool studio);
// The same environments as IA16 (intensity = alpha, the room's dark floor taken out) for the
// mixed texgen shine: only the lights show, as PRIM blended over the surface.
void k64_shine_env_ia(u16 *out, k64_tex_t *tex, bool studio);
// I4 gloss mask from an I8 map (`src`, w x h): high stays glossy; `lo`..`hi` remaps it
// (texels below lo are dull). out: w * h / 2 bytes. Write `out` back before use.
void k64_shine_gloss_i4(u8 *out, k64_tex_t *tex, const u8 *src, u32 w, u32 h, u8 lo, u8 hi);
// Per face / patch: SYNC_TILE, SET_TILE_SIZE of tile + 1 shifted by (ds4, dt4) quarter texels,
// SET_PRIM_COLOR = gain in all four channels (0..255, 0 = no bump; scale it by max(N.L, 0) so
// faces turned away from the light lose their bumps).
#define K64_EMBOSS_FACE_CMDS 3
// Writes the per-face commands above into `out` (K64_EMBOSS_FACE_CMDS words); returns the count.
u32 k64_emboss_face_cmds(u64 *out, const k64_tex_t *h, u32 tile, s32 ds4, s32 dt4, u8 gain);
// Texture-space light offset in quarter texels: light, tangent (+s) and bitangent (+t) are unit
// vectors in one space (e.g. the object's), `texels` the offset length (about 1).
K64_INLINE void k64_emboss_offset(k64_vec3_t light, k64_vec3_t tangent, k64_vec3_t bitangent, float texels,
                                  s32 *ds4, s32 *dt4) {
  float s = k64_vec3_dot(light, tangent) * texels * 4.f, t = k64_vec3_dot(light, bitangent) * texels * 4.f;
  *ds4 = (s32)(s < 0 ? s - 0.5f : s + 0.5f);
  *dt4 = (s32)(t < 0 ? t - 0.5f : t + 0.5f);
}

// Procedural I8 height map of a bond pattern (bricks, concrete blocks, tiles): w x h texels,
// courses of bw x bh texels with every other course shifted by bw / 2 (`stagger` false: grid),
// faces 210 with +-8 grain, edges bevelled over `bevel` texels down to 40 (mortar). w, h
// multiples of bw, 2 * bh. Fills `tex` (I8, no mips) around `out`; write `out` back before use.
void k64_emboss_bricks(u8 *out, k64_tex_t *tex, u32 w, u32 h, u32 bw, u32 bh, u32 bevel, bool stagger, u32 seed);
// Textured emboss texture from a colour texture `src` (RGBA16, level 0): RGBA32 into `out`
// (width * height words), colour scaled by 256 / (256 + K64_EMBOSS_BIAS), alpha = `height` (I8,
// same size) or, `height` NULL, the colour's luminance stretched to 0..255, inverted with
// `invert` (light mortar between dark bricks). 32 x 32 fills TMEM. Write `out` back before use.
void k64_emboss_rgba32(u32 *out, k64_tex_t *tex, const k64_tex_t *src, const u8 *height, bool invert);

// ---- mode per object ----------------------------------------------------------------
// By projected radius in pixels: >= tex_px TEX, >= gouraud_px GOURAUD, else FLAT.
typedef struct { float tex_px, gouraud_px; } k64_rmode_policy_t;
// Projected radius of a sphere of world radius r at view depth `depth` (> 0) for a camera with
// focal length focal_px = 0.5 * height / tan(fovy / 2).
K64_INLINE float k64_rmode_screen_radius(float r, float depth, float focal_px) {
  return depth > 0.01f ? r * focal_px / depth : 1.0e6f;
}
// Mode for an object of projected radius `radius_px` under policy p (see above).
K64_INLINE k64_rmode_t k64_rmode_select(const k64_rmode_policy_t *p, float radius_px) {
  return radius_px >= p->tex_px ? K64_RM_TEX : radius_px >= p->gouraud_px ? K64_RM_GOURAUD : K64_RM_FLAT;
}

// ---- depth order and batches --------------------------------------------------------
#define K64_RMODE_MAX_OBJECTS 1024
// order[0..n) = object indices, nearest first (radix sort on the float's top 16 bits: ~1/128
// relative depth resolution; depth <= 0 counts as 0). n <= K64_RMODE_MAX_OBJECTS.
void k64_sort_depth(u16 *order, const float *depth, u32 n);

// Splits objects by mode into batches over one index array: order[first[m] .. + count[m]).
// FLAT: farthest first (painter, no Z); the others: nearest first. mode[i] is k64_rmode_t.
typedef struct { u16 first[K64_RM_COUNT], count[K64_RM_COUNT]; } k64_rmode_batches_t;
void k64_rmode_batch(k64_rmode_batches_t *b, u16 *order, const float *depth, const u8 *mode, u32 n);
