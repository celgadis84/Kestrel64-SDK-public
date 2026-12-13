// kestrel64-sdk — engine material layer: a material is a technique + parameters, baked offline
// by tools/k64mat.py (docs/MATERIAL.md) into a compact record that holds the RDP mode words, the
// kgfx geometry mode and the K64_MAT_* flags. At load time k64_matset_init resolves the records
// once into k64_mat_t blocks (adding the texture load, which depends on the pixels); at run time
// k64_material_bind copies / CALLs those prebuilt words and emits only what changed since the
// last bound material. No mode word is ever translated or rebuilt per bind.
//
//   #include "mats.h"                                    // enum K64MAT_*, from k64mat.py --header
//   static k64_mat_t mat[K64MAT_COUNT]; static k64_matinfo_t info[K64MAT_COUNT];
//   static k64_matset_t set;
//   const k64_tex_t *tex[K64MAT_NTEX] = { [K64MAT_TEX_BRICK] = &t_brick, ... };
//   k64_matset_init(&set, mats_blob, mat, info, K64MAT_COUNT, tex, K64MAT_NTEX);
//   ...
//   k64_material_begin();                                // per list (after k64_kgfx_begin)
//   k64_material_bind(&l, &set.mat[K64MAT_BRICK]);       // 0 words if it is already bound
//
// Materials resolve to ordinary k64_mat_t: k64_mat_emboss_draw, k64_mat_shine_texgen,
// k64_mat_sort_key and k64_mat_bind_delta work on them.
#pragma once
#include "mat.h"

// Per material data kept next to the k64_mat_t (caller-provided storage, one per record).
typedef struct {
  u32 hash;              // FNV-1a of the material name (k64_matset_find)
  u16 pass2;             // index of the material drawn over this one (shine), 0xFFFF = none
  u8 tech;               // technique index (docs/MATERIAL.md)
  s16 scroll_s, scroll_t; // uv scroll speed, 8.8 texels per second (0 = none)
} k64_matinfo_t;

// A resolved set of materials.
typedef struct {
  k64_mat_t *mat;        // `count` resolved materials, in the order of the JSON file
  k64_matinfo_t *info;   // `count` infos
  u32 count;
} k64_matset_t;

// Hash used by k64_matset_find (FNV-1a of the string).
u32 k64_material_hash(const char *name);

// Resolves the baked blob `blob` (tools/k64mat.py output) into `mat` / `info` (capacity `cap`
// records each, must stay where they are: the RSP reads the blocks). `tex[i]` is texture id i of
// the JSON "textures" list (`ntex` entries; they must stay where they are and match what the
// record declares: paletted, RGBA32 emboss height, mip levels). Writes the blocks back to
// RDRAM. Returns false if the blob is wrong or does not fit.
bool k64_matset_init(k64_matset_t *set, const void *blob, k64_mat_t *mat, k64_matinfo_t *info, u32 cap,
                     const k64_tex_t *const *tex, u32 ntex);

// The material called `name` in the JSON file (hash lookup), or NULL.
const k64_mat_t *k64_matset_find(const k64_matset_t *set, const char *name);

// The material to draw over `m` (its "pass2", e.g. a shine layer), or NULL.
const k64_mat_t *k64_matset_pass2(const k64_matset_t *set, const k64_mat_t *m);

// Moves the uv scroll of every material with a "scroll" speed to `seconds` of run time
// (k64_mat_scroll: edits the tile words, so bind scrolling materials after calling it, before the
// list is built; they re-send their texture load, which holds the tile sizes).
void k64_matset_animate(const k64_matset_t *set, float seconds);

// Starts a list: forgets the last bound material and clears the counters of k64_material_stats.
// Call after k64_kgfx_begin (a list starts with no RDP state known to the cache).
void k64_material_begin(void);

// Binds `m` after the material bound last in this list: the same material (or the same words and
// geometry mode) emits nothing, the same words with another geometry mode only the GEOMMODE,
// otherwise k64_mat_bind_delta (texture load only if the texture differs, only the mode words that
// differ). Returns the kgfx words emitted. Nothing between two binds may change TMEM, tiles or RDP
// modes (a raw k64_kgfx_rdp, a sublist): call k64_material_begin again after it.
u32 k64_material_bind(k64_kgfx_list_t *l, const k64_mat_t *m);

// Binds and counts since k64_material_begin: `binds` calls, `words` kgfx words emitted by them.
void k64_material_stats(u32 *binds, u32 *words);
