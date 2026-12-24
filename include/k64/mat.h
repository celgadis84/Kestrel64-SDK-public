// kestrel64-sdk — materials for kgfx lists: a prebuilt RDP block (SYNC_PIPE, TMEM load, other
// modes, combiner) plus the kgfx geometry mode, so one list can switch textures between draws
// (k64_kgfx_rdp). Built once at load time, bound per batch:
//
//   k64_mat_t brick;                                  // static / heap: the RSP reads it
//   k64_mat_init(&brick, &tex_brick, K64_MAT_WRAP | K64_MAT_FOG);
//   ...
//   k64_mat_bind(&l, &brick);                         // RDP block + geometry mode
//   k64_kgfx_vtx(...); k64_kgfx_tri2(...);
//
// Every texture loads at TMEM 0, tile 0: call k64_tex_tmem_forget() after k64_kgfx_wait() if
// the CPU loads textures too, and k64_rmode_forget() (rdpmode.h) if the CPU then sets RDP modes
// or colours (text, HUD). Fog (K64_MAT_FOG) needs a kgfx FOG command in the list and the
// fog colour (k64_mat_fog_color / k64_rdp_set_fog_color); textures with a mip chain use the
// trilinear modes. Lighting is on unless K64_MAT_UNLIT (the vertex colour is then the colour).
#pragma once
#include "hw.h"
#include "kgfx.h"
#include "tex.h"

enum {
  K64_MAT_WRAP   = 1,     // repeat (power-of-two texture); else clamp
  K64_MAT_FOG    = 2,     // fog blender (vertex alpha = fog factor): 1-cycle, 2-cycle with mips
  K64_MAT_UNLIT  = 4,     // no lighting: vertex colours as given
  K64_MAT_TWO    = 8,     // two-sided (no back-face culling)
  K64_MAT_CUTOUT = 16,    // alpha test: texels with alpha < 50% are not drawn (leaves, fences)
  K64_MAT_NOZ    = 32,    // no depth test / write (sky, backgrounds drawn first)
  K64_MAT_ZREAD  = 64,    // depth test, no write (decals over the ground)
  K64_MAT_POINT  = 128,   // point sampling instead of bilinear
  // Translucent (1-cycle, depth test without write, no fog; draw after the opaque world):
  K64_MAT_ADD    = 256,   // bounded "screen": fb = colour * a + fb * (1 - a), a = texel intensity (I / IA) x shade alpha (light pools, glows, flares)
  K64_MAT_XLU    = 512,   // alpha blend: colour * alpha + framebuffer * (1 - alpha) (glass, smoke)
  // Set by k64_mat_init_emboss (not a k64_mat_init flag):
  K64_MAT_EMBOSS = 1024,  // emboss bump: `tex` is a height map, draw with k64_mat_emboss_draw
  // Set by k64_mat_init_shine:
  K64_MAT_SHINE  = 2048,  // texgen shine layer: `tex` is the env image, a second pass over a surface
  // Set by k64_mat_init_fur:
  K64_MAT_FUR    = 4096,  // fur / grass shells (k64/fx/fur.h): `tex` is the strand map
  // Set by the fx kit on the materials it builds (technique tags for an engine's dispatch; the
  // RDP block is that of the other flags):
  K64_MAT_TOON   = 8192,  // k64/fx/toon.h matcap: `tex` is the band image, texgen per object
  K64_MAT_INK    = 16384, // k64/fx/toon.h ink: inverted hull, front faces culled
  K64_MAT_WATER  = 32768, // k64/fx/water.h: `tex` is the ripple map, drawn by k64_water_draw
  // Depth write without the test: the first opaque layer of a frame (a flat ground drawn right after
  // the Z clear, before any other depth geometry, with no self-overlap on screen). Same image, and
  // on the console the cheapest depth mode (no Z read: ~25 clk per scanline instead of ~49).
  K64_MAT_ZFIRST = 65536,
};

#define K64_MAT_WORDS (K64_TEX_LOAD_CMDS_MIP + 5)

typedef struct K64_ALIGN(16) {
  u64 rdp[K64_MAT_WORDS];
  u32 n;                  // words used in rdp
  u32 tri, tile, cull;    // k64_kgfx_geommode arguments
  const k64_tex_t *tex;   // NULL = flat (shade only)
  u32 flags;
  u8 gain;                // K64_MAT_EMBOSS: bump gain (0..255)
  u8 ntex;                // words of rdp that load the texture (0: k64_mat_bind_tex binds all)
  float bump_texels;      // K64_MAT_EMBOSS: light offset length in texels (default 1)
  u32 root, tip;          // K64_MAT_FUR: PRIM of the skin and of the outermost shell
  u8 shells;              // K64_MAT_FUR: shells at full detail
} k64_mat_t;

// Builds the block for texture `tex` (NULL = flat colour) with K64_MAT_* flags; writes it back
// to RDRAM. The texture must stay where it is.
void k64_mat_init(k64_mat_t *m, const k64_tex_t *tex, u32 flags);
// Scrolls the texture: the image is offset by (s, t) texels of level 0 (smaller levels by the
// same distance in their own texels), by moving SL / TL of the tile sizes in the block, so it
// costs nothing per vertex. Pass the absolute offset (accumulate speed x time); it is wrapped
// to the texture size. Needs K64_MAT_WRAP (a clamped tile would slide its clamp edge too).
// Writes the block back; the change shows in lists built after the call (a list the RSP is
// running may see either offset).
void k64_mat_scroll(k64_mat_t *m, float s, float t);
// Emboss bump material (docs/EMBOSS.md): `height` is an I4 / I8 power-of-two texture without
// mips, the surface colour is `albedo` (RGBA8888) x the vertex colour, lit. `flags`: FOG, TWO,
// NOZ, ZREAD (others ignored; it always wraps). Fog works (blender cycle 0, the combiner keeps
// both cycles for the bump). Bind and draw it with k64_mat_emboss_draw, not k64_mat_bind.
// `height`: I4 / I8 (flat `albedo` colour) or RGBA32 from k64_emboss_rgba32 (textured, `albedo`
// unused).
void k64_mat_init_emboss(k64_mat_t *m, const k64_tex_t *height, u32 flags, u32 albedo, u8 gain);
// Binds an emboss material and draws k64_geo quads (4 vertices each, planar). Per quad it takes
// the tangent frame from the positions and s, t, offsets the second height tile towards the
// light and scales the gain by max(N.L, 0); quads in a row with the same offset share one
// 3-word RDP block. `light`: unit vector towards the light in the vertices' space. `cmds`:
// RDRAM the RSP reads until the list is done (cap words, 3 per run; quads past it are drawn
// with the last offset). Returns the words used. Also binds a plain material (no bumps).
u32 k64_mat_emboss_draw(k64_kgfx_list_t *l, const k64_mat_t *m, const k64_vtx_t *v, u32 nq, k64_vec3_t light,
                        u64 *cmds, u32 cap);
// Shine material (docs/EMBOSS.md "Shine", texgen variant): the metallic / wet layer for curved
// meshes. `env` is a power-of-two env image (k64_shine_env), added to memory as env * `rgba`
// (tint x strength) in z decal mode over the surface drawn just before with the same vertices.
// `flags`: TWO (others ignored). Per pass: k64_mat_shine_texgen, then k64_kgfx_texgen and
// k64_mat_bind, then load the vertices again (texgen runs at vertex load) and draw.
void k64_mat_init_shine(k64_mat_t *m, const k64_tex_t *env, u32 flags, u32 rgba);
// Texgen block for a shine material under `modelview` (rotation + uniform scale), written back
// to RDRAM. Same lifetime rule as a light block.
K64_INLINE void k64_mat_shine_texgen(k64_kgfx_texgen_t *tg, const k64_mat_t *m, const k64_mat4_t *modelview) {
  k64_kgfx_texgen_set(tg, modelview, m->tex->width, m->tex->height);
  k64_dcache_writeback(tg, sizeof *tg);
}
// Fur / grass material (k64/fx/fur.h): `strands` from k64_fur_strands, `shells` shells at full
// detail, PRIM from `root` (skin) to `tip` (outermost shell), lit. `flags`: TWO, UNLIT (others
// ignored). Draw: k64_mat_bind, then for k = 0..shells (k64_mat_fur_lod for a far object)
// k64_mat_fur_shell and the skin (k = 0) or shell k's vertices from k64_fur_shells.
void k64_mat_init_fur(k64_mat_t *m, const k64_tex_t *strands, u32 flags, u32 shells, u32 root, u32 tip);
// Shell k of `shells` of a fur material: its RDP block (K64_FUR_SHELL_CMDS words into `cmds`,
// RDRAM the RSP reads until the list is done; write it back before the list runs) added to the
// list. Returns the words used.
u32 k64_mat_fur_shell(k64_kgfx_list_t *l, const k64_mat_t *m, u32 k, u32 shells, u64 *cmds);
// Distance LOD of the shell count: all shells up to `near`, none (skin only) from `far` on,
// linear in between. Fur is fill-bound, so far objects drop their shells first. Draw shell k
// of the result from shell vertices built for that count (k64_fur_shells with it), or the
// strands of the outer shells thin out.
u32 k64_mat_fur_lod(const k64_mat_t *m, float dist, float near, float far);
// Binds it: the RDP block and the geometry mode.
K64_INLINE void k64_mat_bind(k64_kgfx_list_t *l, const k64_mat_t *m) {
  // a material block never holds a SYNC_FULL: up to 256 bytes go as one RDP command unscanned
  if (m->n && m->n <= 32) k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | (m->n * 8 - 1), K64_PHYS(m->rdp));
  else k64_kgfx_rdp(l, m->rdp, m->n * sizeof(u64));
  k64_kgfx_geommode(l, m->tri, m->tile, m->cull);
}
// Binds only the texture load of `m`: the other modes, combiner and geometry mode stay those of
// the material bound before it in the list, which must have been built with the same flags and
// texture format (e.g. per-page materials of one megatexture). Saves the mode commands and their
// pipe sync per bind.
K64_INLINE void k64_mat_bind_tex(k64_kgfx_list_t *l, const k64_mat_t *m) {
  if (!m->ntex) { k64_mat_bind(l, m); return; }
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | (m->ntex * 8 - 1), K64_PHYS(m->rdp));
}
// Binds `m` after `prev`, the material bound last in this list (NULL = none: a full bind), and
// emits only what differs: same texture (load + tiles) = no TMEM load, only the modes behind a
// SYNC_PIPE; same modes = only the load (k64_mat_bind_tex); same geometry mode = no GEOMMODE.
// Nothing between the two binds may change TMEM, tiles or modes (a sublist that binds its own
// materials, k64_kgfx_rdp). Sort draws by texture, then modes, to get the most out of it.
void k64_mat_bind_delta(k64_kgfx_list_t *l, const k64_mat_t *m, const k64_mat_t *prev);
// Binds `m` without its texture: SYNC_PIPE, its modes and geometry mode. TMEM and the tiles must
// still hold what `m` loads (e.g. `m` bound, then only untextured materials, which load nothing).
void k64_mat_bind_modes(k64_kgfx_list_t *l, const k64_mat_t *m);
// Draw-order key (ascending): class in bits 28-31, then texture address, so equal keys share
// the TMEM load (k64_mat_bind_delta). Classes: 0 opaque 1-cycle, 1 opaque 2-cycle (trilinear,
// bump), 2 cutout, 3 translucent / additive (blender reads the framebuffer). Draw opaque
// classes front to back inside a key (fewer Z writes), translucent ones back to front.
K64_INLINE u32 k64_mat_sort_key(const k64_mat_t *m) {
  u32 cls = (m->flags & (K64_MAT_XLU | K64_MAT_ADD)) ? 3 : (m->flags & K64_MAT_CUTOUT) ? 2 :
            (m->n && (m->rdp[m->n - 2] & K64_OM_CYCLE_2) && (m->rdp[m->n - 2] >> 56) == 0x2F) ? 1 : 0;
  return cls << 28 | ((m->tex ? K64_PHYS(m->tex->pixels) : 0) >> 3 & 0x0FFFFFFF);
}
