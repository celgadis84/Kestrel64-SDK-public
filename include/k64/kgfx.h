// kestrel64-sdk — kgfx: RSP geometry microcode, CPU side.
//
// The CPU records a command list (8-byte commands) in RDRAM; k64_kgfx_run() hands it to the
// RSP, which DMAs it in 256-byte chunks, transforms vertices into its DMEM vertex cache
// (32 entries) and emits RDP commands. Command encoding and formats: docs/KGFX.md.
//
// Rules: the list, matrices, viewports and vertex arrays must be 8-byte aligned (16 for
// vertices is best: one D$ line each) and stay untouched until k64_kgfx_wait() returns.
// k64_kgfx_run() writes the list back from D$; the data it points to must already be
// written back (k64_dcache_writeback) — or live in a buffer the CPU never caches.
#pragma once
#include "hw.h"
#include "fmath.h"
#include "debug.h"

#define K64_KGFX_VCACHE 32
#define K64_KGFX_CLIP_POOL 12    // entries after the cache: vertices made by the last clipped TRI

// s15.16 matrix, column-major m[col][row]: integer halves then fraction halves (64 bytes).
typedef struct K64_ALIGN(8) { s16 i[4][4]; u16 f[4][4]; } k64_mtxfx_t;

// Input vertex, 16 bytes. Position in model units (s16: scale through the matrix), color
// 8-bit RGBA, texture coordinates s10.5 texels. `norm` is the packed model-space normal
// (k64_kgfx_pack_normal), used when lighting is on; the color then is the material color.
typedef struct K64_ALIGN(8) { s16 x, y, z; u16 norm; u8 r, g, b, a; s16 s, t; } k64_vtx_t;

// Viewport: screen = trans + NDC * scale, per component (x, y, z) twice. x/y in s13.2
// pixels (so 4x the pixel values), z in 0..0x7FFE. Lane 3 holds the W normalize factor
// K = scale[3] + trans[3] / 65536 (k64_viewport_wnorm).
typedef struct K64_ALIGN(8) { s16 scale[8], trans[8]; } k64_viewport_t;

// Vertex cache entry as the microcode stores it (40 bytes, read back for debugging/tests).
typedef struct {
  s16 clip_i[4]; u16 clip_f[4];     // clip x, y, z, w (s15.16)
  s16 sx, sy, sz, invw_i;           // screen s13.2 / z / 1/w integer
  u16 invw_f, flags; u32 pad;       // 1/w fraction, K64_KGFX_CLIP_*
  u8 r, g, b, a; s16 s, t;
} k64_kgfx_vcache_t;
// Piece SCRTRI: n triangles already in screen space, 3 vertices each in the cache layout
// (8-aligned, written back; flags 0, clipped to the guard band by the caller). Of each vertex
// the setup reads W, sx, sy, sz, 1/W, rgba, s, t. Vertex cache untouched. Modes as for TRI
// (k64_kgfx_geommode, RDP state).
#define k64_kgfx_scrtri(l, v, n) k64_kgfx_cmd((l), (u32)K64_KGFX_OP_SCRTRI << 24 | (n), K64_PHYS(v))
// Clip flags: outside a frustum plane (x, y, z against +-w) or the guard band (x, y against
// +-4w). A vertex behind the eye (w <= 0) is always outside the near or the far plane.
enum {
  K64_KGFX_CLIP_NX = 0x01, K64_KGFX_CLIP_NY = 0x02, K64_KGFX_CLIP_NEAR = 0x04,
  K64_KGFX_CLIP_PX = 0x100, K64_KGFX_CLIP_PY = 0x200, K64_KGFX_CLIP_FAR = 0x400,
  K64_KGFX_GUARD_NX = 0x10, K64_KGFX_GUARD_NY = 0x20,
  K64_KGFX_GUARD_PX = 0x1000, K64_KGFX_GUARD_PY = 0x2000,
  K64_KGFX_CLIP_REJECT = 0x707,   // all three vertices share one of these: triangle dropped
  K64_KGFX_CLIP_CUT = 0x3434,     // any vertex has one of these: triangle clipped on the RSP
                                  // (0x3034 under K64_KGFX_NO_FAR_CLIP)
};

// Command list being recorded.
typedef struct { u64 *base, *cur, *end; } k64_kgfx_list_t;

enum {
  K64_KGFX_OP_PARTICLES = 0x10,
  K64_KGFX_OP_SCRTRI = 0x10,   // libraries with the SCRTRI piece only (no PARTICLES there)
  K64_KGFX_OP_MTX = 0x11, K64_KGFX_OP_VTX = 0x12, K64_KGFX_OP_TRI = 0x13,
  K64_KGFX_OP_VIEWPORT = 0x14, K64_KGFX_OP_GEOMMODE = 0x15, K64_KGFX_OP_LIGHT = 0x16,
  K64_KGFX_OP_TEXGEN = 0x17, K64_KGFX_OP_CULL = 0x18,
  K64_KGFX_OP_RAWRUN = 0x17,   // libraries with the RAWRUN piece only: n raw RDP commands in the next n slots (w0 bits 7..0 = n <= 16); TEXGEN is then a no-op
  K64_KGFX_OP_CALL = 0x19, K64_KGFX_OP_RET = 0x1A, K64_KGFX_OP_AUDIO = 0x1B, K64_KGFX_OP_ADPCM = 0x1C,
  K64_KGFX_OP_FOG = 0x1D,
  K64_KGFX_OP_RDP = 0x1E,
  K64_KGFX_OP_END = 0x1F,
};

// Float matrix to the microcode's s15.16 layout; elements beyond +-32768 saturate.
void k64_mtx_to_fixed(k64_mtxfx_t *out, const k64_mat4_t *m);
// Full-screen viewport for a w x h surface, depth mapped to 0..0x7FFE. W normalize K = 1.
void k64_viewport_set(k64_viewport_t *vp, u32 w, u32 h);
// W normalize for a perspective with planes near / far (as libultra's perspNorm): the
// microcode scales the clip-space vertex by K = 2 / (near + far) before the perspective
// divide, so that W sits around 1. Its 1/W is s15.16: for an unscaled W of thousands it
// keeps only a few bits, and every screen x / y / z then carries an error of several percent
// that differs per vertex (polygons cross each other as the camera moves). Any projection
// whose far plane is beyond a few hundred units needs it. NDC, clipping and fog (still
// given in the projection's units) are unchanged.
void k64_viewport_wnorm(k64_viewport_t *vp, float near, float far);

// Records into buf (words u64 commands; 8-byte aligned, KSEG0). The last word of buf is
// reserved for the terminator: the list holds words - 1 commands plus its END / RET. A command
// that does not fit is dropped whole (never written in part, never past the list), counted
// (k64_kgfx_overflow_count) and logged once. Every command builder below appends one command.
K64_INLINE void k64_kgfx_begin(k64_kgfx_list_t *l, u64 *buf, u32 words) {
  l->base = l->cur = buf; l->end = buf + words - 1;   // end = the reserved terminator word
}
// Commands dropped for lack of list space since boot (sticky; 0 = no list ever overflowed).
u32 k64_kgfx_overflow_count(void);
// Slow path of k64_kgfx_cmd / bulk writers: counts one dropped command, logs the first.
void k64_kgfx_overflow(void);
// Appends one raw command word (hi:lo). Prefer the typed builders below. A raw opcode 0xC0..0xFF goes to
// the RDP as it is: never SYNC_FULL (0xE9) this way, it must go through k64_kgfx_rdp, which makes the
// microcode wait it out before the next DPC_START / END (convention: the raw path does not track it).
K64_INLINE void k64_kgfx_cmd(k64_kgfx_list_t *l, u32 hi, u32 lo) {
  if (K64_UNLIKELY(l->cur >= l->end)) { k64_kgfx_overflow(); return; }
  *l->cur++ = ((u64)hi << 32) | lo;
}
// Appends a list terminator (END / RET). Always lands inside the list: at cur, which never goes
// past the reserved word (cur <= end), so a full list still ends where the commands stopped.
K64_INLINE void k64_kgfx_term(k64_kgfx_list_t *l, u32 hi) {
  u64 *p = l->cur <= l->end ? l->cur : l->end;
  *p = (u64)hi << 32;
  l->cur = p + 1;
}
// Loads the matrix that VTX applies (the whole model-view-projection: no stack).
K64_INLINE void k64_kgfx_mtx(k64_kgfx_list_t *l, const k64_mtxfx_t *m) {
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_MTX << 24, K64_PHYS(m));
}
// Loads the viewport block (scale / translate, see k64_viewport_set); it must stay valid until
// k64_kgfx_wait.
K64_INLINE void k64_kgfx_viewport(k64_kgfx_list_t *l, const k64_viewport_t *vp) {
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_VIEWPORT << 24, K64_PHYS(vp));
}
// Loads `n` vertices into cache slots dest..dest+n-1. The microcode ignores a VTX with dest + n > 32 (and
// leaves the status 0x100 | K64_KGFX_OP_VTX for k64_kgfx_wait), so a baked list cannot overrun its DMEM.
K64_INLINE void k64_kgfx_vtx(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 n, u32 dest) {
  K64_ASSERT(n && dest + n <= K64_KGFX_VCACHE);
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VTX << 24) | (dest << 16) | (n << 8), K64_PHYS(v));
}
// Indexed vertex colours: each vertex's rgba is replaced by the word at byte offset `a` of
// the colour table, loaded by k64_kgfx_col from `offset` past the colour base (the base is the
// one of the CALL that runs the list, k64_kgfx_call_col; 0 outside any). The load starts at
// (base + offset) & ~7, so a vertex's `a` is ((base + offset) & 7) + 4 * colour index, up to
// 252. The table lives in cache slots 25..31 (K64_KGFX_COLTAB_SLOT): vertices loaded there
// overwrite it.
#define K64_KGFX_COLTAB_SLOT 25
// Like k64_kgfx_vtx, but each vertex's rgba is replaced by its table colour (see above);
// dest + n must stay below K64_KGFX_COLTAB_SLOT.
K64_INLINE void k64_kgfx_vtx_colidx(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 n, u32 dest) {
  K64_ASSERT(n && dest + n <= K64_KGFX_COLTAB_SLOT);
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VTX << 24) | (dest << 16) | (n << 8) | 1, K64_PHYS(v));
}
// Interleaved vertex pair, 32 bytes: two k64_vtx_t with their fields grouped (positions and
// normals, then colours, then texture coordinates), the layout tiny3d-style packed vertex
// buffers already have. VTX reads it as is (k64_kgfx_vtx_ilv): no CPU unpacking.
typedef struct K64_ALIGN(8) {
  s16 xa, ya, za; u16 norma;        // vertex A position, packed normal
  s16 xb, yb, zb; u16 normb;        // vertex B
  u8 ra, ga, ba, aa, rb, gb, bb, ab; // colours A, B
  s16 sa, ta, sb, tb;               // texture coordinates A, B
} k64_vtx_pair_t;
// Loads `n` vertices from interleaved pairs (vertex 2i is pair i's A, 2i+1 its B) into slots
// dest..dest+n-1, with the same result as k64_kgfx_vtx on the unpacked vertices. The RSP
// de-interleaves in DMEM (about a dozen cycles per pair). An odd `n` reads the whole last pair
// (its B is not stored). Not combinable with VTX_COLIDX.
K64_INLINE void k64_kgfx_vtx_ilv(k64_kgfx_list_t *l, const k64_vtx_pair_t *p, u32 n, u32 dest) {
  K64_ASSERT(n && dest + n <= K64_KGFX_VCACHE);
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VTX << 24) | (dest << 16) | (n << 8) | 2, K64_PHYS(p));
}
// Loads the colour table read by k64_kgfx_vtx_colidx (see above).
K64_INLINE void k64_kgfx_col(k64_kgfx_list_t *l, u32 offset) {
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_VTX << 24, offset);
}
// Triangle mode: K64_TRI_* flags (tri.h), render tile, K64_KGFX_CULL_* (0 = draw both),
// K64_KGFX_LIGHTING. Screen y grows down; a back face has its vertices clockwise on screen.
// With K64_KGFX_LIGHTING, VTX lights the vertices with the last LIGHT block; with
// K64_KGFX_TEXGEN it replaces their s, t from the normal with the last TEXGEN block.
// K64_KGFX_FLAT (with K64_TRI_SHADE) gives each triangle the colour of its first vertex (the
// first slot of k64_kgfx_tri, before any reordering) instead of interpolating the three.
// `tile` may carry K64_KGFX_LEVELS(n) for a mipmapped texture (n tiles from the render tile on).
// K64_KGFX_NO_FAR_CLIP keeps triangles crossing the far plane whole (still rejected when all
// three vertices are past it): the depth buffer clamps the far part instead of the RSP cutting
// a clip fan, as most N64 microcodes do. Fewer triangles when the scene reaches the far plane.
enum { K64_KGFX_CULL_BACK = 0x100, K64_KGFX_CULL_FRONT = 0x200, K64_KGFX_LIGHTING = 0x400,
       K64_KGFX_TEXGEN = 0x800, K64_KGFX_FLAT = 0x2000, K64_KGFX_NO_FAR_CLIP = 0x4000 };
#define K64_KGFX_LEVELS(n) ((((u32)(n) - 1) & 7) << 3)
// Records the mode above: tri_flags uses its low 3 bits, `tile` its low 6 (tile + LEVELS), `cull`
// is K64_KGFX_CULL_* | K64_KGFX_LIGHTING | ... flags.
K64_INLINE void k64_kgfx_geommode(k64_kgfx_list_t *l, u32 tri_flags, u32 tile, u32 cull) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_GEOMMODE << 24) | (tile & 0x3F), (tri_flags & 7) | cull);
}

// ---- lighting ----
// color = vertex color * (ambient + sum over lights of max(N . L, 0) * light color), per
// channel, saturating at 2x the vertex color; alpha unchanged. N is the vertex normal in
// model space, L the light direction moved into model space by k64_kgfx_lights_set.
#define K64_KGFX_LIGHTS 4
typedef struct { k64_vec3_t dir; u8 r, g, b; } k64_kgfx_light_t;   // dir: towards the light, world space
// Microcode layout (160 bytes): light directions as columns (x, y, z of lights 0..3, twice,
// Q14), light colors (r, g, b, 0, Q15, twice), ambient (r, g, b, 1.0, Q14, twice), normal
// decode constants; nmask lanes 3 and 7 hold the gain: lit color = color * light * gain / 2
// (k64_kgfx_lights_set writes 2; a larger power of two with smaller colors lights past 2x).
typedef struct K64_ALIGN(16) {
  s16 dir[3][8];
  s16 col[K64_KGFX_LIGHTS][8];
  s16 amb[8];
  u16 nshift[8], nmask[8];
} k64_kgfx_lights_t;

// Packs a unit normal as 5.6.5 bits (x 15..11, y 10..5, z 4..0; tiny3d's encoding).
u16 k64_kgfx_pack_normal(float x, float y, float z);
// Builds a light block for one object: `n` lights (<= K64_KGFX_LIGHTS), ambient color,
// and the object's model matrix (rotation + uniform scale; NULL = identity).
void k64_kgfx_lights_set(k64_kgfx_lights_t *out, const k64_kgfx_light_t *lights, u32 n,
                         u8 amb_r, u8 amb_g, u8 amb_b, const k64_mat4_t *model);
// Rewrites only the light directions of a block made by k64_kgfx_lights_set (same n): for
// many objects under the same lights, copy one block and move just the directions.
void k64_kgfx_lights_dir(k64_kgfx_lights_t *out, const k64_vec3_t *dirs, u32 n,
                         const k64_mat4_t *model);
// k64_kgfx_lights_dir for a model matrix that is a rotation times a uniform scale (checked by the
// caller): the first direction is normalised as there, the others reuse its length, so one square
// root per block instead of one per light. `ratio[i]` = |dirs[0]| / |dirs[i]| (ratio[0] unused).
// Writes only the first n directions; the others keep what the block holds.
void k64_kgfx_lights_dir_uni(k64_kgfx_lights_t *out, const k64_vec3_t *dirs, const float *ratio, u32 n,
                             const k64_mat4_t *model);
// Loads a light block (must stay valid until k64_kgfx_wait; written back like a matrix).
K64_INLINE void k64_kgfx_lights(k64_kgfx_list_t *l, const k64_kgfx_lights_t *lt) {
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_LIGHT << 24, K64_PHYS(lt));
}
// A matrix followed by its light block: one MTX command (flag K64_KGFX_MTX_LIGHTS) loads both,
// as k64_kgfx_mtx + k64_kgfx_lights would, for one dispatch less.
typedef struct K64_ALIGN(16) { k64_mtxfx_t mtx; k64_kgfx_lights_t lights; } k64_kgfx_mtxlights_t;
enum { K64_KGFX_MTX_LIGHTS = 1 };
K64_INLINE void k64_kgfx_mtx_lights(k64_kgfx_list_t *l, const k64_kgfx_mtxlights_t *ml) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_MTX << 24) | K64_KGFX_MTX_LIGHTS, K64_PHYS(ml));
}
// ---- point lights ----
// With K64_KGFX_LIGHTING | K64_KGFX_POINTLIGHTS, VTX also adds up to K64_KGFX_PLIGHTS point
// lights from the block whose address the last k64_kgfx_plights_set stored in the light block.
// Per light: color += max(N . L, 0) * min(1, radius / d)^2 * light color, d the distance from
// the vertex, L the unit vector towards the light: full brightness inside `radius`, then 1 / d^2
// (radius 0 = off). Point light colors go up to 2.0 (255 = 1.0). The lighting runs in an RSP
// overlay: over directional-only lighting each VTX command costs two overlay loads and the
// block DMA (~300 RSP cycles) plus ~45 cycles per vertex (demo 44); lights 4..7 (set 1) run a
// second pass over each vertex pair (about as much again).
enum { K64_KGFX_POINTLIGHTS = 0x1000 };
#define K64_KGFX_PLIGHTS 8
#define K64_KGFX_PLSET   4      // lights per set
// flat: ignore the normal (max(N . L, 0) taken as 1)
typedef struct { k64_vec3_t pos; float radius; u8 r, g, b, flat; } k64_kgfx_plight_t;   // world space
// Microcode layout, two sets of 160 bytes (lights 0..3, 4..7): positions (x, y, z of the set's
// lights, twice; model space, s16), radius / 2, the normal fix (32/31 - 1, 64/63 - 1, 32/31 - 1,
// 0, Q15, twice; set 0 lane 3 != 0: set 1 in use), colors (r, g, b, 0, Q14, twice), flat mask
// (0x7FFF per flat light). Model-space distances must stay below 32767 (they are halved to s16).
typedef struct K64_ALIGN(16) {
  s16 pos[3][8];
  s16 rad[8];
  s16 nfix[8];
  s16 col[K64_KGFX_PLSET][8];
  s16 flat[8];
} k64_kgfx_plset_t;
typedef struct K64_ALIGN(16) { k64_kgfx_plset_t set[2]; } k64_kgfx_plights_t;
// Builds a point light block for one object (`model`: vertex coordinates to world space, with
// any scale applied to the vertices, NULL =
// identity; any affine matrix, the radius scales with its x axis) and links it from `lt`
// (call after k64_kgfx_lights_set / k64_kgfx_lights_dir, then load lt with k64_kgfx_lights).
// `out` must stay valid until k64_kgfx_wait and be written back (k64_dcache_writeback).
void k64_kgfx_plights_set(k64_kgfx_plights_t *out, k64_kgfx_lights_t *lt,
                          const k64_kgfx_plight_t *pl, u32 n, const k64_mat4_t *model);

// ---- matrix stack (RSP) ----
// The RSP keeps the model stack in an RDRAM block and loads MTX = vp x top after every op
// (vp: view-projection, top: the model matrix), so the CPU only records the ops. The block is
// 1024 bytes, 1024-aligned: vp, then K64_KGFX_MSTACK_DEPTH levels (no overflow check). It is
// written by the RSP: keep it out of the CPU's D$ while lists run (the CPU only writes it in
// k64_kgfx_mstack_init). Ops are VIEWPORT commands with a sub-op (w0 bits 23..16); each one
// costs the cold overlay load plus the next VTX's reload (docs/KGFX.md). The stack pointer
// lives in DMEM: start every k64_kgfx_run with k64_kgfx_mstack_init.
#define K64_KGFX_MSTACK_DEPTH 15
typedef struct K64_ALIGN(1024) { k64_mtxfx_t vp; k64_mtxfx_t m[K64_KGFX_MSTACK_DEPTH]; } k64_kgfx_mstack_t;
enum { K64_KGFX_MS_INIT = 1, K64_KGFX_MS_LOAD = 2, K64_KGFX_MS_MUL = 3, K64_KGFX_MS_POP = 4 };
// Sets block->vp, block->m[0] = identity (written back from D$) and records INIT: MTX = vp.
void k64_kgfx_mstack_init(k64_kgfx_list_t *l, k64_kgfx_mstack_t *block, const k64_mtxfx_t *vp);
// top = m (push: on a new level). m must stay valid until k64_kgfx_wait.
K64_INLINE void k64_kgfx_mstack_load(k64_kgfx_list_t *l, const k64_mtxfx_t *m, int push) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VIEWPORT << 24) | (K64_KGFX_MS_LOAD << 16) | (push ? 1 : 0), K64_PHYS(m));
}
// top = top x m (push: the result goes on a new level, the parent stays below).
K64_INLINE void k64_kgfx_mstack_mul(k64_kgfx_list_t *l, const k64_mtxfx_t *m, int push) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VIEWPORT << 24) | (K64_KGFX_MS_MUL << 16) | (push ? 1 : 0), K64_PHYS(m));
}
// Drops n levels (1..K64_KGFX_MSTACK_DEPTH). The depth itself lives in the RSP's DMEM across lists
// and CALLs, so the CPU cannot check pushes or the total: the caller keeps push - pop within
// 0..K64_KGFX_MSTACK_DEPTH - 1 (a deeper PUSH or an extra POP leaves the 1024-byte block).
K64_INLINE void k64_kgfx_mstack_pop(k64_kgfx_list_t *l, u32 n) {
  K64_ASSERT(n >= 1 && n <= K64_KGFX_MSTACK_DEPTH);
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VIEWPORT << 24) | (K64_KGFX_MS_POP << 16) | (n & 0xFF), 0);
}
// New view-projection (sub-op 7): block->vp = vp, the levels and the top stay; MTX = vp x top
// (and the LIGHTV directions are redone). A projection change needs no new block: one block
// per k64_kgfx_run is enough. The RSP writes block->vp. vp must stay valid until
// k64_kgfx_wait. Needs k64_kgfx_mstack_init first. Costs as a LOAD.
enum { K64_KGFX_MS_SETVP = 7 };
K64_INLINE void k64_kgfx_mstack_setvp(k64_kgfx_list_t *l, const k64_mtxfx_t *vp) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VIEWPORT << 24) | (K64_KGFX_MS_SETVP << 16) | 0x3FE, K64_PHYS(vp));
}
// View-space directional lights (sub-op 6): lt is a lights block (colours, ambient, normal
// decode as k64_kgfx_lights_set) whose dir holds Q14 unit directions in view space, before
// the 5/6-bit normal compensation (k64_kgfx_lights_view_dirs fills it). The RSP loads it and,
// after this and every later stack op, sets the directional part of the lights to the
// directions in the top's model space (rotation part assumed affine), as k64_kgfx_lights_dir
// does on the CPU, so model changes need no CPU light work. NULL turns it off; send that before
// any plain k64_kgfx_lights, which does not. Off at the start of every k64_kgfx_run. Needs
// k64_kgfx_mstack_init first. lt must stay valid until k64_kgfx_wait.
enum { K64_KGFX_MS_LIGHTV = 6 };
K64_INLINE void k64_kgfx_lights_view(k64_kgfx_list_t *l, const k64_kgfx_lights_t *lt) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VIEWPORT << 24) | (K64_KGFX_MS_LIGHTV << 16), lt ? K64_PHYS(lt) : 0);
}
// Fills out->dir with n view-space unit directions (Q14, both halves; the rest 0) for
// k64_kgfx_lights_view.
void k64_kgfx_lights_view_dirs(k64_kgfx_lights_t *out, const k64_vec3_t *dirs, u32 n);
// Copies the RSP's current lights (DMEM) to out (16-byte aligned) after k64_kgfx_wait: tests.
void k64_kgfx_read_lights(k64_kgfx_lights_t *out);
// Skinned model matrices on the RSP (sub-op 8, the bones overlay, docs/KGFX.md): per bone i
// < nvb, dst[i].mtx = (m x src[i]) >> s (k64_mtxfx_t products; kshift = 65536 >> s, s 1..16:
// m carries 2^s more precision, so a small object -> clip matrix keeps its low bits) and, with len
// 111, dst[i].lights.dir = k64_kgfx_lights_dir of dir with src[i] as the model matrix (dir is
// object space, in the k64_kgfx_lights_view_dirs format); len 63 writes the matrices only.
// Colours / ambient of dst stay (the CPU fills them). Not a stack op: MTX, MSPTR and the
// lights stay. Send it before the first MTX that loads dst; the block, src and dst must stay
// valid until k64_kgfx_wait; dst is written by the RSP (no CPU writes to dst[i]'s first 112
// bytes after the list is built).
typedef struct K64_ALIGN(16) {
  u32 dst;                // K64_PHYS of k64_kgfx_mtxlights_t[nvb] (16-aligned)
  u32 src;                // K64_PHYS of k64_mtxfx_t[nvb] (8-aligned)
  u32 nvb;                // > 0
  u16 kshift;             // 65536 >> s, s 1..16: the result is shifted right by s
  u16 len;                // 63 (matrices) or 111 (matrices + light directions)
  k64_mtxfx_t m;          // object space -> clip space, times 2^s
  s16 dir[3][8];          // object-space light directions (Q14 unit, lanes 0..3 = lights, twice)
} k64_kgfx_bones_t;
enum { K64_KGFX_MS_BONES = 8 };
K64_INLINE void k64_kgfx_bones(k64_kgfx_list_t *l, const k64_kgfx_bones_t *b) {
  K64_ASSERT(b->nvb > 0 && (b->len == 63 || b->len == 111));   // nvb = 0 would run the RSP loop 2^32 times
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VIEWPORT << 24) | (K64_KGFX_MS_BONES << 16), K64_PHYS(b));
}
// Vertex animation by key frames on the RSP (sub-op 9, the morph overlay, docs/KGFX.md), a batch
// per command (one overlay load): for each entry writes bytes 0..7 (x y z + the normal / flag
// word) of the vertices (k64_vtx_t) at dst, lane by lane
//   r = A + (B - A) x w (Q15, rounded);  r = m < 0 ? r : B
// (lanes 0..3 one vertex, 4..7 the next). A frame (8-aligned) is ns sources of 8 bytes: s16 x y z,
// u16 normal word. The vertices go in chunks of up to 32 (k64_kgfx_morph_chunk_t, table
// 8-aligned): a window of cnt (<= 100) sources from lo and map[i] = the window index of vertex i.
// a = 0 takes A from dst's current bytes (an entry after one for the same dst: a three-frame
// tween). Normal words are packed bits: give them weight 0 and pick A's or B's whole word with
// the mask (k64_kgfx_morph_set). Send it before the VTXs that load the vertices; the batch, the
// tables and the frames must stay valid until k64_kgfx_wait, and the CPU must not write the
// vertices' first 8 bytes meanwhile. Clobbers the vertex cache (a following TRI must have its VTX
// after it).
typedef struct {
  u16 lo, cnt;            // window: first source, count (<= 100)
  u16 nv, pad;            // vertices (1..32)
  u8 map[32];             // vertex -> window index
} k64_kgfx_morph_chunk_t;
typedef struct K64_ALIGN(16) {
  u32 dst;                // K64_PHYS of vertex 0 (8-aligned, 16-byte stride)
  u32 a, b;               // K64_PHYS of the frames (8-aligned); a = 0: A = dst's current bytes
  u32 chunks;             // K64_PHYS of k64_kgfx_morph_chunk_t[n] (8-aligned)
  u16 n, pad16;           // chunk count > 0
  u32 pad[3];
  s16 w[8];               // weight of b per lane (0..0x7FFF)
  s16 m[8];               // -1: keep the blend, 0: take b's word
} k64_kgfx_morph_t;
// Batch header: count entries (k64_kgfx_morph_t) follow it in memory; count 0 does nothing.
typedef struct K64_ALIGN(16) {
  u32 count, pad[3];
} k64_kgfx_morph_hdr_t;
enum { K64_KGFX_MS_MORPH = 9 };
K64_INLINE void k64_kgfx_morph(k64_kgfx_list_t *l, const k64_kgfx_morph_hdr_t *h) {
  // The RSP checks nothing: n = 0 chunks loops 2^32 times, cnt > 100 and nv > 32 overwrite its DMEM.
  // The entries' chunk counts always (one load each); the chunk tables only with K64_DEBUG.
  const k64_kgfx_morph_t *me = (const k64_kgfx_morph_t *)(h + 1);
  for (u32 i = 0; i < h->count; i++) {
    K64_ASSERT(me[i].n > 0);
#ifdef K64_DEBUG
    const k64_kgfx_morph_chunk_t *mc = (const k64_kgfx_morph_chunk_t *)K64_KSEG0(me[i].chunks);
    for (u32 j = 0; j < me[i].n; j++) K64_ASSERT(mc[j].cnt <= 100 && mc[j].nv >= 1 && mc[j].nv <= 32);
#endif
  }
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VIEWPORT << 24) | (K64_KGFX_MS_MORPH << 16), K64_PHYS(h));
}
// Fills m's lane vectors: position weight t of b (0..1); the normal / flag word from b if nb,
// else from a. The caller writes the addresses and counts.
void k64_kgfx_morph_set(k64_kgfx_morph_t *m, float t, bool nb);

// ---- texture coordinate generation ----
// Spherical environment mapping: s, t = the vertex normal's view-space x and -y, mapped from
// -1..1 to 0..tex_w / 0..tex_h texels. k64_kgfx_texgen_set takes the modelview matrix
// (view x model, rotation + uniform scale) and stores the view axes in model space, so the
// RSP works on the model-space normal. 112 bytes, 16-byte aligned.
typedef struct K64_ALIGN(16) { s16 dir[3][8]; s16 scale[8], off[8]; u16 nshift[8], nmask[8]; } k64_kgfx_texgen_t;
void k64_kgfx_texgen_set(k64_kgfx_texgen_t *out, const k64_mat4_t *modelview, u32 tex_w, u32 tex_h);
// Loads a texgen block (same lifetime rule as a light block).
K64_INLINE void k64_kgfx_texgen(k64_kgfx_list_t *l, const k64_kgfx_texgen_t *tg) {
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_TEXGEN << 24, K64_PHYS(tg));
}

// One or two triangles from vertex cache slots. The command carries each vertex as its DMEM
// address / 8 (0x20 + slot * 5: the cache is at 0x100, 40 bytes a slot), which the RSP turns
// into an address with one shift and a mask.
#define K64_KGFX_VREF(slot) (0x20u + (u32)(slot) * 5)
#if !(defined(K64_KGFX_VTX12) && defined(K64_KGFX_TRI4))   // VTX12 + TRI4: after k64_kgfx_tri4
// One triangle from vertex cache slots a, b, c (counter-clockwise = front).
K64_INLINE void k64_kgfx_tri(k64_kgfx_list_t *l, u32 a, u32 b, u32 c) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_TRI << 24) | (K64_KGFX_VREF(a) << 16) | (K64_KGFX_VREF(b) << 8) | K64_KGFX_VREF(c),
               0);
}
// Two triangles in one command: (a, b, c) and (d, e, f).
K64_INLINE void k64_kgfx_tri2(k64_kgfx_list_t *l, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_TRI << 24) | (K64_KGFX_VREF(a) << 16) | (K64_KGFX_VREF(b) << 8) | K64_KGFX_VREF(c),
               (1u << 24) | (K64_KGFX_VREF(d) << 16) | (K64_KGFX_VREF(e) << 8) | K64_KGFX_VREF(f));
}
#endif
#if defined(K64_KGFX_TRI4)
// TRI4 variant (K64_KGFX_TRI4): opcode of the four-triangle command (CULL's, unused there).
#define K64_KGFX_OP_TRI4 K64_KGFX_OP_CULL
// Up to four triangles in one command, vertex cache slots 0..15: t[i] = { x, y, z } of
// triangle i (counter-clockwise = front). A triangle whose three slots are 0 is skipped, so
// unused entries are { 0, 0, 0 }.
K64_INLINE void k64_kgfx_tri4(k64_kgfx_list_t *l, const u8 t[4][3]) {
  u32 w0 = (u32)K64_KGFX_OP_TRI4 << 24, w1 = 0;
  for (u32 i = 0; i < 4; i++) {
    w0 |= (u32)(t[i][2] & 15) << (4 * i);
    w1 |= (u32)(t[i][0] & 15) << (8 * i) | (u32)(t[i][1] & 15) << (8 * i + 4);
  }
  k64_kgfx_cmd(l, w0, w1);
}
#if defined(K64_KGFX_VTX12)
// VTX12 + TRI4: TRI's opcode is TEX (k64_kgfx_texture), so one or two
// triangles go out as TRI4 (slots 0..15).
K64_INLINE void k64_kgfx_tri(k64_kgfx_list_t *l, u32 a, u32 b, u32 c) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_TRI4 << 24) | (c & 15), (a & 15) | (b & 15) << 4);
}
// Two triangles (a, b, c) and (d, e, f) in one TRI4 command (slots 0..15).
K64_INLINE void k64_kgfx_tri2(k64_kgfx_list_t *l, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_TRI4 << 24) | (c & 15) | (f & 15) << 4,
               (a & 15) | (b & 15) << 4 | (d & 15) << 8 | (e & 15) << 12);
}
#endif
#endif
// Skip the commands up to k64_kgfx_cull_end when every vertex cache slot in `slots` (bit
// mask, loaded by earlier VTX commands) lies outside one and the same frustum plane. The
// skipped commands must only draw inside the hull of those vertices and change no state that
// later commands rely on. Typical: a bounding box or the corners of a planar patch, or the
// two vertex rows of a band.
K64_INLINE u64 *k64_kgfx_cull(k64_kgfx_list_t *l, u32 slots) {
  u64 *c = l->cur;
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_CULL << 24, slots);
  return c;
}
// Closes the skip range of the CULL command that k64_kgfx_cull returned.
K64_INLINE void k64_kgfx_cull_end(k64_kgfx_list_t *l, u64 *cull) {
  if (K64_UNLIKELY(cull >= l->end)) return;   // the CULL command itself was dropped on overflow
  u32 n = (u32)(l->cur - cull - 1);
  K64_ASSERT(n < (1u << 24));
  *cull |= (u64)n << 32;
}
// Run the command list at `sub` (KSEG0, 8-byte aligned, written back, ending with RET), then
// continue here. Three levels: lists may nest CALLs three deep below the top list. A fourth level, or a
// RET with no CALL, is ignored by the microcode (the call stack is never corrupted) and k64_kgfx_wait
// returns 0x100 | the opcode.
K64_INLINE void k64_kgfx_call(k64_kgfx_list_t *l, const u64 *sub) {
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_CALL << 24, K64_PHYS(sub));
}
// CALL with a colour base for the k64_kgfx_col loads of the called list (KSEG0 or physical).
K64_INLINE void k64_kgfx_call_col(k64_kgfx_list_t *l, const u64 *sub, const void *colbase) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_CALL << 24) | (K64_PHYS(colbase) & 0xFFFFFF), K64_PHYS(sub));
}
// Continue in the list at `sub` without coming back here (a GBI branch): its RET returns to
// whatever called this list. No k64_kgfx_col may follow in `sub` (the colour base is spoilt).
K64_INLINE void k64_kgfx_jump(k64_kgfx_list_t *l, const u64 *sub) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_CALL << 24) | 0x800000u, K64_PHYS(sub));
}
// Ends a list run by CALL.
K64_INLINE void k64_kgfx_ret(k64_kgfx_list_t *l) { k64_kgfx_term(l, (u32)K64_KGFX_OP_RET << 24); }
// Fog: VTX (after this command, until the end of the list) replaces each vertex alpha with
// a fog factor, 0 at eye distance `start` rising linearly to 255 at `end` (the integer part
// of clip w, in the projection's units, -32768..32767; a start behind the eye fogs from the
// first unit). start > end gives the falling ramp (255 up to `end`, 0 from `start` on), for
// a blender that keeps the pixel by alpha (libdragon's FOG_STANDARD). The blender mixes
// FOG_COLOR in by it (K64_OM_2C_FOG_SHADE, rdp.h). Every list starts with fog off, which
// keeps the vertex alpha. k64_kgfx_fog_max stops the ramp at `max` (1..255) instead: the
// factor reaches it at `end` and stays there.
void k64_kgfx_fog_max(k64_kgfx_list_t *l, s32 start, s32 end, u32 max);
K64_INLINE void k64_kgfx_fog(k64_kgfx_list_t *l, s32 start, s32 end) { k64_kgfx_fog_max(l, start, end, 255); }
K64_INLINE void k64_kgfx_fog_off(k64_kgfx_list_t *l) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_FOG << 24) | (0xFFu << 16), 0);
}
// Raw RDP commands (KSEG0, 8-byte aligned, written back, untouched until k64_kgfx_wait)
// sent in list order: mode / texture / rectangle commands between triangles. Up to 256 bytes
// per command; longer runs are split. The commands are not seen by the CPU's sync tracking
// (k64_rdps): they carry their own syncs.
// Longer runs are split only between RDP commands: each piece may land in another ring block
// (new DPC_START), and real hardware hangs on a command cut across two DPC buffers.
K64_INLINE u32 k64_rdp_cmd_bytes(u32 op) {
  if (op >= 0x08 && op <= 0x0F)          // triangle: edges + shade/tex/z coefficients
    return 32 + ((op & 4) ? 64 : 0) + ((op & 2) ? 64 : 0) + ((op & 1) ? 16 : 0);
  return (op == 0x24 || op == 0x25) ? 16 : 8;   // TEXRECT / TEXRECT_FLIP: two words
}
// Sends `bytes` of RDP commands at `cmds` (see above for alignment, splitting, SYNC_FULL).
K64_INLINE void k64_kgfx_rdp(k64_kgfx_list_t *l, const void *cmds, u32 bytes) {
  const u8 *p = (const u8 *)cmds;
  while (bytes) {
    u32 n = bytes;
    if (n > 256) {
      n = 0;
      for (u32 c; n < bytes && n + (c = k64_rdp_cmd_bytes(p[n] & 0x3F)) <= 256; ) n += c;
      if (n > bytes) n = bytes;          // run cut mid-command by the caller: send it as is
    }
    // A SYNC_FULL ends the piece: the microcode hands it to the RDP and holds every later
    // DPC_START / DPC_END until it is done (k64_rdp_ring_t.syncf). Nothing may follow it in
    // the same publish: any command after it sets CMD_BUSY again, and the wait never ends.
    u32 sf = 0;
    for (u32 o = 0; o < n; o += k64_rdp_cmd_bytes(p[o] & 0x3F))
      if ((p[o] & 0x3F) == 0x29) { sf = 0x100; n = o + 8; break; }
    k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | sf | (n - 1), K64_PHYS(p));
    p += n; bytes -= n;
  }
}

// k64_kgfx_rdp for a block known to hold only 8-byte commands and no SYNC_FULL (texture loads, tile and mode setup):
// the same list words without walking the commands (256-byte pieces).
K64_INLINE void k64_kgfx_rdp8(k64_kgfx_list_t *l, const void *cmds, u32 bytes) {
  const u8 *p = (const u8 *)cmds;
  while (bytes) {
    u32 n = bytes > 256 ? 256 : bytes;
    k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | (n - 1), K64_PHYS(p));
    p += n; bytes -= n;
  }
}

// Particles (docs/PARTICLES.md): screen-aligned squares around points sent through the
// current matrix, one RDP rectangle each, sized by perspective. 16 bytes per particle:
// center in model units, half extent `size` in model units (<= 32767), color (sent as
// PRIM_COLOR with K64_PART_COLOR), s, t = top-left texel of its texture square (s10.5).
typedef struct K64_ALIGN(8) { s16 x, y, z; u16 size; u8 r, g, b, a; s16 s, t; } k64_particle_t;
enum {
  K64_PART_TEX = 1,     // TEXRECT of the 2^tex_shift texel square at (s, t) on `tile`;
                        // else FILL_RECT (1-cycle: the combiner's color, e.g. PRIM)
  K64_PART_Z = 2,       // PRIM_DEPTH = the center's z (other modes: K64_OM_Z_SOURCE_PRIM)
  K64_PART_COLOR = 4,   // PRIM_COLOR = the particle's rgba (sent only when it changes)
  K64_PART_K = 8,       // with TEX: the square spans `tex_k` >> 12 texels (any width, not 2^tex_shift)
};
// Block header (32 bytes, 16-aligned) followed by `count` particles.
typedef struct K64_ALIGN(16) {
  s16 scale[8];         // set by k64_particles_set_scale (the RSP loads it as two vectors)
  u16 count;
  u8 flags, tile, tex_shift, pad[3];
  u32 tex_k;            // K64_PART_K: texels across the square << 12
  u8 pad2[4];
  k64_particle_t p[];
} k64_particles_t;
// Half extent scales, s15.16 model units -> s13.2 pixels at W = 1 (k64_kgfx_particles_scale),
// one for x and one for y: sx == sy draws squares, else rectangles. The texture step of a
// textured rectangle follows x (dtdy = dsdx).
K64_INLINE void k64_particles_set_scale(k64_particles_t *b, s32 sx, s32 sy) {
  b->scale[0] = b->scale[2] = b->scale[3] = (s16)(sx >> 16);
  b->scale[1] = (s16)(sy >> 16);
  b->scale[4] = b->scale[6] = b->scale[7] = (s16)sx;
  b->scale[5] = (s16)sy;
}
// `scale` for a model-view-projection matrix and the viewport the list uses (after
// k64_viewport_wnorm): the matrix's x scale times the viewport's.
s32 k64_kgfx_particles_scale(const k64_mat4_t *mvp, const k64_viewport_t *vp);
// Draws a block (KSEG0, written back, untouched until k64_kgfx_wait). Loads an IMEM overlay
// over the VTX code, so group particle blocks after the geometry when possible.
K64_INLINE void k64_kgfx_particles(k64_kgfx_list_t *l, const k64_particles_t *b) {
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_PARTICLES << 24, K64_PHYS(b));
}

// ---- sprite batches (RSP) ----
// Textured rectangles for 2D sprites, emitted by the RSP from a list in RDRAM, like particles.
// Pairs with k64_2d_sprites_begin / k64_2d_sprites (sprite.h), the same maths on the CPU: the
// RDP command stream is bit-identical. One texture per batch (an atlas: s, t, w, h pick the
// sprite), loaded by the CPU on `tile` before the list (k64_2d_sprites_begin does it).
// Axis-aligned: scale (uniform, either axis flipped). Rotated: batch flag K64_SPR_ROT, below.
// 16 bytes per sprite:
//   x, y     top-left corner, pixels (s16; after clipping 0..1023)
//   scale    8.8 fixed point, 256 = 1:1 (9..16383), step = round(2^18 / scale) (texels per pixel
//            * 1024, the dsdx the RDP gets); both come from k64_kgfx_sprite()
//   s, t     first sampled texel (the far edge when flipped), bits 9..0; colour index bits 13..10
//            (palette entry, K64_SPR_COLOR); flip X / Y bit 15
//   w7, h7   source size in texels << 7 (w, h <= 255; 0 = no sprite)
// Drawn size W = (scale * w + 128) >> 8 (likewise H) and the rectangle is cut to the batch's
// clip rectangle; the texel coordinates follow the cut (point sampled at the pixel centres).
typedef struct K64_ALIGN(16) { s16 x, y; u16 scale, step, s, t, w7, h7; } k64_kgfx_sprite_t;
enum {
  K64_SPR_FLIPX = 1, K64_SPR_FLIPY = 2,   // k64_kgfx_sprite flags
  K64_SPR_COLOR = 1,                      // batch flag: PRIM_COLOR = pal[colour index], sent when it changes
  K64_SPR_COPY = 2,                       // batch flag: COPY mode (4 px/clk; k64_2d_sprites_begin_copy):
                                          // inclusive end, dsdx x 4. Every sprite unscaled (256) and not
                                          // flipped in X (flip Y is fine); the clip rectangle >= 0
  K64_SPR_ROT = 4,                        // batch flag: k64_kgfx_sprite_rot_t records, two textured
                                          // triangles each (not with COPY)
};
// Block header (80 bytes, 16-aligned) followed by `count` sprites.
typedef struct K64_ALIGN(16) {
  u16 count;
  u8 tile, flags;       // RDP tile of the loaded texture, K64_SPR_COLOR | K64_SPR_COPY
  s16 clip[4];          // x0, y0, x1, y1: pixels, x1 / y1 exclusive, 0..1023
  u8 pad[4];
  u32 pal[16];          // PRIM_COLOR words (rgba), with K64_SPR_COLOR
  k64_kgfx_sprite_t spr[];
} k64_kgfx_sprites_t;
// Packs a sprite: source rectangle (s, t, w, h) of the texture (s + w, t + h <= 1023, w, h
// <= 255), scale 8.8, K64_SPR_FLIP*, palette index 0..15.
K64_INLINE k64_kgfx_sprite_t k64_kgfx_sprite(int x, int y, u32 scale, u32 s, u32 t, u32 w, u32 h,
                                              u32 flags, u32 color) {
  k64_kgfx_sprite_t r;
  // The RSP multiplies scale, step = 2^18 / scale, w << 7 as signed s16: always checked (two instructions)
  K64_ASSERT(scale - 9u <= 16383u - 9u);
#ifdef K64_DEBUG
  K64_ASSERT(s + w <= 1023 && t + h <= 1023 && w <= 255 && h <= 255);
#endif
  r.x = (s16)x; r.y = (s16)y; r.scale = (u16)scale;
  r.step = (u16)((262144u + (scale >> 1)) / scale);
  r.s = (u16)(((flags & K64_SPR_FLIPX ? s + w : s) & 0x3FF) | (color & 15) << 10 | (flags & K64_SPR_FLIPX ? 0x8000u : 0));
  r.t = (u16)(((flags & K64_SPR_FLIPY ? t + h : t) & 0x3FF) | (flags & K64_SPR_FLIPY ? 0x8000u : 0));
  r.w7 = (u16)(w << 7); r.h7 = (u16)(h << 7);
  return r;
}
// Rotated sprite (batch flag K64_SPR_ROT, 40 bytes): the CPU turns the quad, the RSP sets up
// triangles 0 1 2 and 0 2 3. Corners x, y in s13.2 screen units (pixel centres: the corner
// minus half a pixel), s, t in s10.5 texels of the loaded tile; colour = palette index.
typedef struct { s16 x, y, s, t; } k64_kgfx_corner_t;
typedef struct K64_ALIGN(8) { k64_kgfx_corner_t c[4]; u16 color, pad[3]; } k64_kgfx_sprite_rot_t;
// The records of a K64_SPR_ROT batch (in place of spr[]).
K64_INLINE k64_kgfx_sprite_rot_t *k64_kgfx_sprites_rot(k64_kgfx_sprites_t *b) {
  return (k64_kgfx_sprite_rot_t *)(void *)b->spr;
}
// Packs a rotated sprite: centre (x, y) in pixels, scales sx, sy (negative flips that axis),
// angle in radians (clockwise on screen), source rectangle s, t, w, h, palette index. Returns
// false (and fills nothing useful) when it lies outside `clip` (x0, y0, x1, y1 pixels, the
// batch's clip, or NULL for none): leave such a sprite out of the batch. Keep the corners
// within +-2047 pixels. sprite.c.
bool k64_kgfx_sprite_rot(k64_kgfx_sprite_rot_t *r, float x, float y, float sx, float sy, float angle,
                         u32 s, u32 t, u32 w, u32 h, u32 color, const s16 *clip);
// Draws a batch (KSEG0, written back from D$, untouched until k64_kgfx_wait). The RDP must be
// in the state k64_2d_sprites_begin sets (other modes, combiner, the texture on `tile`).
// Loads an IMEM overlay over the VTX code (~170 RSP cycles to switch back to VTX), so keep
// sprites together after the geometry. VIEWPORT sub-op 5. With K64_SPR_COLOR the CPU's PRIM_COLOR
// cache is invalidated (the RSP leaves the last colour it sent in the RDP).
enum { K64_KGFX_MS_SPRITES = 5 };
void k64_kgfx_sprites(k64_kgfx_list_t *l, const k64_kgfx_sprites_t *b);

// ---- GBI state (lists baked from GBI display lists, or emitted by GBI-style code) ----
// The RSP keeps the state a GBI microcode changes in part: other modes, geometry mode
// (GEOMMODE fields), fog through a per-frame table. These commands use an IMEM overlay that
// replaces the SPRITES one: k64_kgfx_gbi_mode(true) before the run selects it (until then,
// and after false, sub-op 5 is SPRITES). Each switch to the overlay costs as a cold command.
// Other modes start undefined: set both words (len 32) before the first triangle.
void k64_kgfx_gbi_mode(bool on);
enum { K64_KGFX_GBI_OML = 1, K64_KGFX_GBI_OMH = 2, K64_KGFX_GBI_GEOM = 4, K64_KGFX_GBI_FOG = 5,
       K64_KGFX_GBI_FOGTAB = 6, K64_KGFX_GBI_LIGHTCOL = 7, K64_KGFX_GBI_COMBINE = 8 };
// `op` must be one the build's pieces implement (1, 2, 4..7 always; 3 with VTX12, 8 with GBICC,
// 9..13 with their piece): the overlay sends any other nibble (0, 14, 15, or a missing piece) to the
// "other modes" path, which stores over its own state. The helpers below are guarded by their piece.
#define K64_KGFX_GBI_W0(op) (((u32)K64_KGFX_OP_VIEWPORT << 24) | (K64_KGFX_MS_SPRITES << 16) | ((u32)(op) << 12))
#if defined(K64_KGFX_VTX12) && defined(K64_KGFX_TRI4)
// VTX12 + TRI4: TEX on TRI's opcode (GBI overlay, needs k64_kgfx_gbi_mode(true)), with the
// GBI texture command layout: w0 bits 13..11 = mip levels - 1, 10..8 = tile, 7..0 = on.
// Runs as GBI GEOM: tile / mip levels replaced, K_TEX (geommode bit 1) set or cleared. The
// scale (w1) is ignored. Lists walked by code that patches the level field keep working.
#define K64_KGFX_OP_TEX K64_KGFX_OP_TRI
// Texture on / off with `level` mip levels - 1 and render tile `tile` (layout above).
K64_INLINE void k64_kgfx_texture(k64_kgfx_list_t *l, u32 level, u32 tile, int on) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_TEX << 24) | (level & 7) << 11 | (tile & 7) << 8 | (on ? 1 : 0), 0xFFFFFFFFu);
}
#endif
// Other modes word (high: K64_KGFX_GBI_OMH, low: OML): bits [shift, shift + len) = value
// (the value already in place); then SET_OTHER_MODES with both words goes to the RDP.
// High word bits 31..30 are no RDP bits: an antialiasing override for every SET_OTHER_MODES
// after them (shift 30, len 2). K64_KGFX_GBI_AA_RA: no IM_RD unless FORCE_BL (reduced AA,
// coverage still feeds the VI filter, no framebuffer read on edges); K64_KGFX_GBI_AA_OFF:
// no AA_EN either.
#define K64_KGFX_GBI_AA_RA  0x40000000u
#define K64_KGFX_GBI_AA_OFF 0x80000000u
// Sets bits [shift, shift + len) of the high (hi != 0) or low other modes word to value.
K64_INLINE void k64_kgfx_gbi_othermode(k64_kgfx_list_t *l, u32 hi, u32 shift, u32 len, u32 value) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(hi ? K64_KGFX_GBI_OMH : K64_KGFX_GBI_OML) | (shift << 5) | (len - 1), value);
}
// Geometry mode: GEOMMODE's w1 bits `clear` off, `set` on; tile_mip >= 0 replaces GEOMMODE's
// w0 bits 5..0 (tile, mip levels - 1).
K64_INLINE void k64_kgfx_gbi_geom(k64_kgfx_list_t *l, u32 clear, u32 set, s32 tile_mip) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_GEOM) | (tile_mip >= 0 ? 0x40u | ((u32)tile_mip & 0x3F) : 0),
               clear << 16 | (set & 0xFFFF));
}
// Fog table: an RDRAM array of FOG commands (k64_kgfx_fog_words); K64_KGFX_GBI_FOG runs entry
// `ofs` (bytes) of the table set last.
K64_INLINE void k64_kgfx_gbi_fogtab(k64_kgfx_list_t *l, const void *tab) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_FOGTAB), K64_PHYS(tab));
}
// Runs the FOG command at byte offset `ofs` of the fog table (k64_kgfx_gbi_fogtab).
K64_INLINE void k64_kgfx_gbi_fog(k64_kgfx_list_t *l, u32 ofs) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_FOG), ofs);
}
// Light colour: the 16 bytes at `row` (as k64_kgfx_lights_t keeps them: colour n at byte offset
// 0x30 + 16 n, Q15; ambient at 0x70, Q14, lane 3 0x4000) replace that row of the lights.
K64_INLINE void k64_kgfx_gbi_lightcol(k64_kgfx_list_t *l, u32 ofs, const void *row) {
  K64_ASSERT(ofs <= 0x90 && !(ofs & 15));    // the lights block is 0xA0 bytes: more overwrites the DMEM after it
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_LIGHTCOL) | (ofs & 0xF0), K64_PHYS(row));
}
#if defined(K64_KGFX_GBIRAW) || defined(K64_KGFX_RAWRES)
// Raw RDP in the list (piece GBIRAW: GBI overlay, needs k64_kgfx_gbi_mode(true); piece RAWRES:
// resident, no overlay): GBI op 9 followed by the RDP command words themselves (n words, even,
// 2..64), which the RSP DMAs from the list into its output and skips. No RDP block elsewhere,
// so the words may be written in place into a list being built (a GBI TEXRECT's 3 slots: the
// op, then the 16-byte rectangle). The op's w1 = bytes of further slots skipped unsent
// (padding, multiple of 8; 0 here). Same ordering and SYNC_FULL rule as k64_kgfx_rdp.
#define K64_KGFX_GBI_RAW 9
#define K64_KGFX_GBI_RAW_W0(bytes) (K64_KGFX_GBI_W0(K64_KGFX_GBI_RAW) | ((u32)(bytes) - 1))
// Appends the op and the n words of `w` (n even).
K64_INLINE void k64_kgfx_gbi_raw(k64_kgfx_list_t *l, const u32 *w, u32 n) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_RAW_W0(4 * n), 0);
  for (u32 i = 0; i < n; i += 2) k64_kgfx_cmd(l, w[i], w[i + 1]);
}
#endif
#if defined(K64_KGFX_GBIVP)
#define K64_KGFX_GBI_VP 10   // GBI overlay sub-command: viewport / W normalize
// Viewport from a GBI Vp (piece GBIVP: GBI overlay, needs k64_kgfx_gbi_mode(true)): the RSP
// reads the 16-byte Vp (s16 scale[4], trans[4], x y in 1/4 pixel, y up) at `vp_phys` (< 16 MiB)
// when the command runs, flips y, scales z by 32 and sets W normalize to persp / 65536.
K64_INLINE void k64_kgfx_gbi_vp(k64_kgfx_list_t *l, u32 vp_phys, u32 persp) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_VP) | (persp & 0xFF), (vp_phys & 0xFFFFFF) | (persp >> 8) << 24);
}
// W normalize only (gSPPerspNormalize): the viewport set last is kept.
K64_INLINE void k64_kgfx_gbi_persp(k64_kgfx_list_t *l, u32 persp) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_VP) | 0x100, persp & 0xFFFF);
}
#endif
#if defined(K64_KGFX_VPONLY)
// Viewport only, W normalize kept (piece VPONLY): the form a static list can hold.
K64_INLINE void k64_kgfx_gbi_vp_only(k64_kgfx_list_t *l, u32 vp_phys) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_VP) | 0x200, vp_phys & 0xFFFFFF);
}
#endif
// Optional GBI ops 11-13 (pieces CULLDL, BRZ, MODVTX; GBI overlay, k64_kgfx_gbi_mode(true)).
#define K64_KGFX_GBI_CULLDL 11
#define K64_KGFX_GBI_BRZ 12
#define K64_KGFX_GBI_MODVTX 13
// Vertex cache field offsets MODVTX writes (docs/KGFX.md "Vertex cache"), in the cache's own
// format: screen x y (s13.2, word), z (0..0x7FFE, half), rgba (word), s t (word).
#define K64_KGFX_VC_XY 0x10
#define K64_KGFX_VC_Z 0x14
#define K64_KGFX_VC_RGBA 0x20
#define K64_KGFX_VC_ST 0x24
#if defined(K64_KGFX_CULLDL)
// gSPCullDisplayList: when the cached vertices first..last (slots) are all outside one and the
// same frustum plane, the rest of the list is dropped (a called list returns, the top one ends).
K64_INLINE void k64_kgfx_gbi_culldl(k64_kgfx_list_t *l, u32 first, u32 last) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_CULLDL) | (first & 0x1F), last & 0x1F);
}
#endif
#if defined(K64_KGFX_BRZ)
// gSPBranchLessZ: the next command (a k64_kgfx_jump or call) runs when the cached vertex's z
// (0..0x7FFE, GBI screen z * 32: a GBI 16.16 zval >> 11) is <= `z`, else it is skipped.
K64_INLINE void k64_kgfx_gbi_brz(k64_kgfx_list_t *l, u32 slot, u32 z) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_BRZ) | (slot & 0x1F), z);
}
#endif
#if defined(K64_KGFX_MODVTX)
// gSPModifyVertex: stores `value` into field `ofs` (K64_KGFX_VC_*) of cached vertex `slot`;
// K64_KGFX_VC_Z is a halfword store, the others words.
K64_INLINE void k64_kgfx_gbi_modvtx(k64_kgfx_list_t *l, u32 slot, u32 ofs, u32 value) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(K64_KGFX_GBI_MODVTX) | (ofs == K64_KGFX_VC_Z ? 0x800u : 0) |
                  (0x100 + slot * 40 + ofs), value);
}
#endif
#if defined(K64_KGFX_FOGZ)
// FOGZ piece (with GBIVTX): FOG takes the GBI fog factors instead of an eye-distance ramp.
// VTX sets each vertex alpha to clamp(fm * z + fo, 0, 255), z the NDC depth (-1..1) after
// the divide by w, as the GBI microcode does: fm = 128000 / (max - min), fo = (500 - min) *
// 256 / (max - min) for gSPFogPosition(min, max) (gSPFogFactor's words). k64_kgfx_fog_off
// still turns it off; k64_kgfx_fog / fog_max must not be used with this piece.
K64_INLINE void k64_kgfx_fogz(k64_kgfx_list_t *l, s32 fm, s32 fo) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_FOG << 24) | 0xFF, ((u32)fo << 16) | ((u32)fm & 0xFFFF));
}
// The same command as two words for a fog table (k64_kgfx_gbi_fogtab).
K64_INLINE void k64_kgfx_fogz_words(u32 out[2], s32 fm, s32 fo) {
  out[0] = ((u32)K64_KGFX_OP_FOG << 24) | 0xFF;
  out[1] = ((u32)fo << 16) | ((u32)fm & 0xFFFF);
}
#endif
#if defined(K64_KGFX_VTX12)
// VTX12 variant (K64_KGFX_VTX12, with GBIVTX + GBIRES): 12-byte colour-indexed vertices
// (k64_vtx12_t) and segmented addresses resolved by the RSP. 16 vertex cache slots only.
// COL12 takes PARTICLES' opcode (no particles in this variant).
#define K64_KGFX_OP_COL12 K64_KGFX_OP_PARTICLES
// x y z, flags, byte offset of its colour in the array set by COL12, s t (s10.5).
typedef struct { s16 x, y, z; u8 flags, col; s16 s, t; } k64_vtx12_t;
// Segmented address: segment 0..15 in bits 27..24, offset in bits 23..0.
#define K64_KGFX_SEGADDR(seg, ofs) (((u32)(seg) << 24) | ((u32)(ofs) & 0xFFFFFF))
// Segment `seg` = RDRAM base `base` (physical) for VTX12, COL12 and CALL addresses that
// follow in this run; segment 0 is 0 at the start of each run. GBI op 3.
K64_INLINE void k64_kgfx_gbi_segment(k64_kgfx_list_t *l, u32 seg, u32 base) {
  k64_kgfx_cmd(l, K64_KGFX_GBI_W0(3) | (seg & 15), base);
}
// Colour array (up to 64 rgba words, or s8 normals for lit vertices) at segmented `addr`;
// the next VTX waits for it.
K64_INLINE void k64_kgfx_col12(k64_kgfx_list_t *l, u32 addr) {
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_COL12 << 24, addr);
}
// `n` (1..16) k64_vtx12_t at segmented `addr` into cache slots dest..dest + n - 1.
K64_INLINE void k64_kgfx_vtx12(k64_kgfx_list_t *l, u32 addr, u32 n, u32 dest) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_VTX << 24) | ((n - 1) << 20) | ((dest & 15) << 16) | (n * 12), addr);
}
// Matrix stack LOAD / MUL (K64_KGFX_MS_LOAD / MS_MUL, push as k64_kgfx_mstack_load) with the
// matrix at segmented `addr`, on MTX's opcode (w0 bits 23..16 = the sub-op): code walking
// its lists for MTX finds them. Needs k64_kgfx_mstack_init in the run.
K64_INLINE void k64_kgfx_mtx_seg(k64_kgfx_list_t *l, u32 op, u32 addr, int push) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_MTX << 24) | ((op & 0xFF) << 16) | (push ? 1 : 0), addr);
}
#endif
// The FOG command k64_kgfx_fog_max would emit (max 0: fog off), as two words for a fog table.
void k64_kgfx_fog_words(u32 out[2], s32 start, s32 end, u32 max);
// Y-axis billboard (trees, lamps): fills v[0..3] with a quad standing on `base` (model
// units), `half_w` wide each side and `height` tall, turned around the vertical axis to face
// `eye` (model units). Corners: 0 bottom-left, 1 bottom-right, 2 top-right, 3 top-left as
// seen from `eye`; texture (s0, t0) top-left .. (s1, t1) bottom-right, s10.5. Draw with
// k64_kgfx_vtx + k64_kgfx_tri2(l, 0, 1, 2, 0, 2, 3) (front face counter-clockwise).
// Normal = toward the camera, so lighting works too.
void k64_kgfx_billboard_y(k64_vtx_t v[4], k64_vec3_t base, float half_w, float height, k64_vec3_t eye,
                          u32 rgba, s16 s0, s16 t0, s16 s1, s16 t1);
K64_INLINE void k64_kgfx_end(k64_kgfx_list_t *l) { k64_kgfx_term(l, (u32)K64_KGFX_OP_END << 24); }

// Loads the microcode if needed and starts the list (asynchronous). Triangles go straight
// into the RDP command stream (rdp.h): the stream is flushed and handed to the RSP, and the
// CPU must not emit RDP commands until k64_kgfx_wait() returns.
void k64_kgfx_run(const k64_kgfx_list_t *l);
// Same, raising the SP interrupt when the list ends (k64_kgfx_wait still takes the stream back).
void k64_kgfx_run_intr(const k64_kgfx_list_t *l);
// Starts a list that draws nothing (audio mix, ADPCM decode: no TRI, RDP, sync or particle
// commands). The RDP stream stays with the CPU, which may go on emitting while the list runs,
// and k64_kgfx_wait takes nothing back: such a list can be started from an interrupt or another
// thread in the middle of the CPU's own RDP output. intr: raise the SP interrupt at the end.
void k64_kgfx_run_nordp(const k64_kgfx_list_t *l, bool intr);
// Waits for the end of the list and takes the RDP stream back. Returns the microcode status
// (0 = ok, 0x100|op = bad op).
u32 k64_kgfx_wait(void);
// Stats of the last list.
u32 k64_kgfx_tri_count(void);
u32 k64_kgfx_vtx_count(void);           // vertices transformed by VTX
u32 k64_kgfx_part_count(void);          // rectangles emitted by PARTICLES
// Copies vertex cache entries [first, first+n) to `out` (debug/tests; RSP must be idle).
// Entries K64_KGFX_VCACHE.. are the clip pool.
void k64_kgfx_read_vcache(k64_kgfx_vcache_t *out, u32 first, u32 n);
