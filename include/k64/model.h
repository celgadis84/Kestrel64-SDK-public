// kestrel64-sdk — skinned, animated models baked by `k64bake.py model` (tools/k64model.py).
//
// The blob carries a prebaked kgfx command list (MTX / LIGHT / VTX / TRI ... RET), the vertex
// buffer it loads, the skeleton, the sampled animation and a CI atlas texture. Skinning is
// done per "virtual bone": a pair of joints with a quantized weight (q/4 of joint a, the rest
// of joint b). Each frame the CPU poses the skeleton, then builds one matrix and one light
// block per virtual bone; the RSP transforms every vertex with its group's matrix.
//
//   k64_model_load(&m, blob);                 // once: patches the command list in place
//   k64_model_pose(&m, frame);                // animation frame of clip 0 (fractional, wraps)
//   k64_model_pose_clip(&m, clip, frame);     // same for any clip (k64_model_clip_find by name)
//   k64_model_pose_blend(&m, a, fa, b, fb, w);// cross-fade two clips before skinning
//   k64_model_joint(&m, j);                   // joint matrix after a pose, to attach props
//   k64_model_prepare(&m, &viewproj, &world, lights, nlights, ar, ag, ab);
//   k64_rdp_load_tex(0, 0, &m.tex, ...);      // CI: other modes need K64_OM_TLUT
//   k64_model_draw(&list, &m);                // CALL into the baked list
//
// Model space is centred on the skeleton root, Y up, about +-4096 units (hdr->lo / hi give
// the box over every frame); scale it through `world`. The matrices, light blocks and command
// list are double-buffered: each prepare fills the set the previous draw did not use, so the
// CPU can pose and prepare frame N+1 while the RSP draws frame N. It must not run while the
// RSP may still read the draw before that (one prepare/draw in flight at most).
#pragma once
#include "hw.h"
#include "fmath.h"
#include "kgfx.h"
#include "tex.h"

typedef struct {
  char fourcc[4];                          // 'K6M2'
  u16 njoints, nvb, nframes, fps;
  u32 ncmds, off_cmds, off_verts, nverts;
  u32 off_parent, off_invbind, off_root, off_vb, off_anim;
  float tscale;                           // animation translation = s16 * tscale
  u32 off_tex, ntris;
  float lo[3], hi[3];                     // model-space bounds over all frames
  u32 nlods, off_lods;                    // levels of detail (k64_model_lod_t[nlods], 0 = LOD 0)
  u32 off_clips;                          // k64_model_clips_t, 0 = single clip (older blobs)
} k64_model_hdr_t;

// Animation clips: one per glTF animation, frames of all clips are stored back to back in
// the animation array (clip 0 first, so nframes / off_anim of the header describe clip 0).
// The table starts with the clip count and the offset of the joint-name hash table.
typedef struct { u32 name_hash, first_frame, nframes; } k64_model_clip_t;
typedef struct { u32 nclips, off_jhash; k64_model_clip_t clip[1]; } k64_model_clips_t;

// Level of detail: its own vertices and command list (same skeleton, bones and atlas).
typedef struct { u32 ncmds, off_cmds, off_verts, nverts, ntris; } k64_model_lod_t;

#define K64_MODEL_LODS 4

// Multi-material models (`k64bake.py model --materials`, blob 'K6M3'): no atlas. hdr->off_tex
// points to a material table instead; each entry is one batch (every primitive with the same
// texture; all untextured materials are one flat batch, their colour is in the vertex colours)
// with its own command list per LOD, a range inside the LOD's command array. k64_model_draw*
// then emits, per batch: SYNC_PIPE + TMEM load + other modes + combiner (raw RDP commands in
// the list), the geometry mode, and a CALL. Textures are loaded at TMEM 0 one after another:
// call k64_tex_tmem_forget() after k64_kgfx_wait(). Textures with transparent texels
// (K64_TEX_ALPHA) are drawn as cutouts: alpha compare against blend colour alpha 0x80.
typedef struct { u32 off_tex, flags, first[K64_MODEL_LODS], count[K64_MODEL_LODS]; } k64_model_mat_t;
typedef struct { u32 nmats; k64_model_mat_t mat[1]; } k64_model_mats_t;
// WRAP: repeat (power-of-two texture). EXTERN (`--ext-tex`): the texture is not in the blob,
// off_tex is the FNV-1a hash of the material name (k64_model_hash); bind one with
// k64_model_bind_tex before drawing.
enum { K64_MODEL_MAT_TEXTURED = 1, K64_MODEL_MAT_WRAP = 2, K64_MODEL_MAT_EXTERN = 4 };

// Render state of the batches. `om` / `cc_tex` / `cc_flat`: other modes without TLUT bits (added
// per texture) and the combiner of textured / flat batches; `om_mip` / `cc_mip` replace them for
// textures with a mip chain (the geometry mode then carries the level count). `tri_flags`
// (K64_TRI_*) and `cull` (K64_KGFX_CULL_* | K64_KGFX_LIGHTING) go to k64_kgfx_geommode; flat
// batches drop K64_TRI_TEX.
typedef struct { u64 om, cc_tex, cc_flat, om_mip, cc_mip; u32 tri_flags, cull; } k64_model_matmode_t;

typedef struct k64_model {
  const k64_model_hdr_t *hdr;
  u64 *cmds[K64_MODEL_LODS][2];           // per LOD: the blob's list and a copy, one per buffer set
  u32 nlods;
  const s8 *parent;                       // per joint: parent joint, -1 = root
  const k64_mat4_t *invbind, *root;
  const u8 *vb;                           // per virtual bone: joint a, joint b, q (0..4), 0
  const s16 *anim;                        // [frame][joint]: qx qy qz qw (Q15), tx ty tz, 0
  const k64_model_clip_t *clips;          // per clip: name hash, first frame, frame count
  u32 nclips;
  const u32 *jhash;                       // per joint: name hash (0 = no names baked)
  k64_model_clip_t clip0;                 // implicit clip of blobs without a clip table
  k64_mat4_t *joint;                      // per joint, model space, no inverse bind (k64_model_joint)
  k64_tex_t tex;
  k64_mat4_t *skin;                       // per joint, model space: joint x inverse bind, built lazily
                                          // by the draw path (only joints some vertex uses)
  u8 *skuse;                              // per joint: 1 = a virtual bone reads its skin
  u32 skgen;                              // pose_gen the skin matrices were built from
  k64_kgfx_mtxlights_t *bones[2];         // per virtual bone (k64_model_prepare)
  // Skinned models (njoints > 1): the RSP makes the bone blocks (K64_KGFX_MS_BONES, sent by the
  // first draw after a prepare); the CPU gives it the skin in fixed point.
  k64_mtxfx_t *sfx[2];                    // per virtual bone and buffer set: skin (blended)
  k64_kgfx_bones_t *bblk;                 // per buffer set: the BONES block
  u32 sgen[2];                            // pose_gen each sfx set was built from
  const struct k64_model *psrc;           // k64_model_pose_copy: model whose pose this one copied
  u32 psrc_gen;                           // psrc's pose_gen at the copy
  u32 bpend;                              // BONES of set cur not sent yet
  float bsmax;                            // max |skin entry| of the last converted pose (prepare: the BONES shift)
  k64_mat4_t *scratch;                        // 2 per joint: pose / prepare scratch
  u32 cur;                                // buffer set of the last prepare
  // k64_model_prepare caches (set up by k64_model_load): world x skin per joint (scratch) is
  // rebuilt only when the world or the pose changed, a buffer set's light block only when its
  // directions (or the lights) changed.
  k64_mat4_t wlast;                       // world of the last prepare
  u32 pose_gen, a_gen;                    // bumped by every pose / pose the scratch was built from
  u32 stamp, lstamp[2];                   // light-direction state / the state each set holds
  u32 lgen, lcol[2];                      // lights seen last / lights whose colours each set holds
  bool wuni;                              // world and root: rotation x uniform scale
  const s16 *pkey[2];                     // keys and blend factor (bits) of the last k64_model_pose_clip
  u32 pu;
  u32 nmats;                              // batches of a 'K6M3' model (0 = atlas model, `tex`)
  const k64_model_mat_t *mats;
  k64_tex_t *mtex;                        // per batch (flat batches: zeroed)
  u64 *mrdp;                              // per batch: its RDP block (K64_MODEL_MAT_RDP_WORDS words)
  u32 *mrdp_n;                            // per batch: words used in its block (bits 0-7) + flags
  u32 *mdraw[K64_MODEL_LODS];             // per LOD: batches with triangles (index | chain flags)
  u32 mdraw_n[K64_MODEL_LODS];
  k64_model_matmode_t mode;
  u8 heap;                                // buffers from k64_malloc (k64_model_load_heap)
  // Rigid instancing (k64_model_rigid): per LOD the command list without its MTX / LIGHT
  // commands, and one list drawing every batch of it (RDP blocks, geometry modes, CALLs, RET).
  u8 rigid;                               // 1 = k64_model_rigid built the lists below
  bool rskin_id;                          // the joint's skin is the identity (k64_model_inst_draw)
  u32 rskin_gen;                          // pose_gen rskin_id was taken at
  u64 *rcmds[K64_MODEL_LODS];
  u64 *rbody[K64_MODEL_LODS];             // cold entry: sends every batch's state
  const u64 *rwarm[K64_MODEL_LODS];       // entry when this body was the last thing drawn
} k64_model_t;

#define K64_MODEL_MAT_MAX 512            // a texture cut with +split takes one batch per tile
#define K64_MODEL_MAT_RDP_WORDS (K64_TEX_LOAD_CMDS_MIP + 4)
// Kgfx list words k64_model_draw_mats needs: 5 per batch (RDP block, geometry mode, CALL).
#define K64_MODEL_MAT_LIST_WORDS(n) (5 * (n) + 1)   // + the skinned model's BONES

// The default state: 1-cycle opaque, Z, perspective, bilinear; textured x shade; flat shade;
// mip chains with the RDP trilinear modes; back-face culling with lighting.
void k64_model_matmode_default(k64_model_matmode_t *mode);
// Rebuilds the batches' RDP blocks for `mode` (NULL = the default; k64_model_load did that
// already). Do it only while no list that draws the model is pending.
void k64_model_set_matmode(k64_model_t *m, const k64_model_matmode_t *mode);
// Draws every batch of LOD `lod`. Needs the viewport set in the list and K64_MODEL_MAT_LIST_WORDS(
// m->nmats) free words; leaves the geometry mode of the last batch set.
void k64_model_draw_mats(k64_kgfx_list_t *l, const k64_model_t *m, u32 lod);
// The geometry of LOD `lod` alone (bones + the batches' vertex / triangle lists): no texture, modes
// or geometry mode are sent, the caller sets them. For a second pass over a drawn model (environment
// map with K64_KGFX_TEXGEN, decal).
void k64_model_draw_geom(k64_kgfx_list_t *l, const k64_model_t *m, u32 lod);
// RDP state left by the batches drawn with k64_model_draw_batch: the last load and modes words
// sent, the last geometry mode. Reset it at the start of a list (and after anything else that
// changes TMEM, other modes or the geometry mode).
typedef struct { const u64 *load, *modes; u32 nload, nmodes, tri, tile, cull; } k64_model_batchstate_t;
// Forgets the state: the next k64_model_draw_batch sends everything.
K64_INLINE void k64_model_batch_reset(k64_model_batchstate_t *s) { s->load = s->modes = 0; s->nload = s->nmodes = 0; s->tri = s->tile = s->cull = ~0u; }
// ---- shared material blocks, for static geometry drawn without a k64_model_t --------------------
// (a level with thousands of pieces: one RDP block per texture instead of one per batch, and no
// per-model buffers; the caller loads its own matrix and CALLs the baked batch list).
// Builds the RDP block of a material into c (room for K64_MODEL_MAT_RDP_WORDS words, written back
// from D$): `matflags` = K64_MODEL_MAT_TEXTURED | _WRAP, `t` = its texture (NULL = none). Returns
// the block's info word; bits 0-7 are the words used, bits 8-15 the words of the texture load.
u32 k64_model_mat_block(u64 *c, const k64_model_matmode_t *md, const k64_tex_t *t, u32 matflags);
// Sends a block and the geometry mode where they differ from `s`, as k64_model_draw_batch does.
void k64_model_block_draw(k64_kgfx_list_t *l, const k64_model_matmode_t *md, const u64 *c, u32 info,
                          u32 matflags, const k64_tex_t *t, k64_model_batchstate_t *s);
// Number of batches with triangles at LOD `lod`.
K64_INLINE u32 k64_model_batch_count(const k64_model_t *m, u32 lod) { return m->mdraw_n[lod < m->nlods ? lod : m->nlods - 1]; }
// Batch index (into mats / mtex) of the j-th batch with triangles at LOD `lod`.
K64_INLINE u32 k64_model_batch_index(const k64_model_t *m, u32 lod, u32 j) { return m->mdraw[lod < m->nlods ? lod : m->nlods - 1][j] & 0xFFFF; }
// Draws batch i (a k64_model_batch_index) of LOD `lod` on its own, so batches of several models
// can be interleaved (each batch list loads its model's matrix): sends the TMEM load / modes /
// geometry mode only where they differ from `s` (compared by content, so a texture shared by
// two models is loaded once). Needs the viewport set (after k64_model_prepare of the model) and
// K64_MODEL_MAT_LIST_WORDS(1) free words.
void k64_model_draw_batch(k64_kgfx_list_t *l, const k64_model_t *m, u32 lod, u32 i, k64_model_batchstate_t *s);
// Name hash of batch i's texture (K64_MODEL_MAT_EXTERN batches; 0 for the others).
K64_INLINE u32 k64_model_mat_ext(const k64_model_t *m, u32 i) {
  return (m->mats[i].flags & K64_MODEL_MAT_EXTERN) ? m->mats[i].off_tex : 0;
}
// Binds texture `t` (copied) to batch i and rebuilds the RDP blocks: same size and format as
// the one the model was baked with. Only while no list that draws the model is pending.
void k64_model_bind_tex(k64_model_t *m, u32 i, const k64_tex_t *t);

// `blob` must be in RAM, 16-byte aligned and stay there (it is patched in place and the RSP
// reads its vertices and commands). Allocates the per-frame buffers and the second command
// list from K64_ZONE_HEAP.
bool k64_model_load(k64_model_t *m, void *blob);
// Same, but the per-model buffers come from the k64_malloc heap, so the model can be dropped
// again (streamed level pieces): false also when the heap is full (nothing stays allocated).
bool k64_model_load_heap(k64_model_t *m, void *blob);
// Frees the buffers of a k64_model_load_heap model (not the blob) once no pending list draws
// it. No-op for k64_model_load models.
void k64_model_free(k64_model_t *m);
// Poses the skeleton at `frame` of clip 0 (= k64_model_pose_clip(m, 0, frame)).
void k64_model_pose(k64_model_t *m, float frame);

// FNV-1a 32 of a name: what the baker stores for clip and joint names.
u32 k64_model_hash(const char *name);
// Number of clips; index of the clip / joint called `name` (-1 if absent); frames of a clip.
K64_INLINE u32 k64_model_clip_count(const k64_model_t *m) { return m->nclips; }
int k64_model_clip_find(const k64_model_t *m, const char *name);
int k64_model_joint_find(const k64_model_t *m, const char *name);
K64_INLINE u32 k64_model_clip_frames(const k64_model_t *m, u32 clip) { return m->clips[clip].nframes; }
// Poses the skeleton at `frame` of `clip` (fractional, wraps inside the clip; an invalid clip
// index is clip 0).
void k64_model_pose_clip(k64_model_t *m, u32 clip, float frame);
// Cross-fade: per joint nlerp of the rotations and lerp of the translations of clip a at frame
// fa and clip b at frame fb, weight w (0 = a, 1 = b), then the skin matrices as usual. w <= 0 or
// w >= 1 is the single-clip pose (same result, one clip's keys).
void k64_model_pose_blend(k64_model_t *m, u32 clip_a, float frame_a, u32 clip_b, float frame_b, float w);
// Gives `dst` the pose `src` has now (same blob layout: a copy of one model, k64_model_load of
// the same baked file): copies the joint matrices instead of interpolating. When `src` was
// prepared since that pose (drawn earlier in the frame), dst's prepare also copies its
// fixed-point skins instead of building them, so many instances in one pose (a crowd idling on
// a shared clock) pay one skeleton. Call it instead of posing dst.
void k64_model_pose_copy(k64_model_t *dst, const k64_model_t *src);
// Joint j (baker order, parents first) in model space after the last pose, without the inverse
// bind: its origin is the joint position and its axes the joint orientation, in the glTF's
// units scaled by the root. Multiply `world` by it and by a local offset to attach a prop.
K64_INLINE const k64_mat4_t *k64_model_joint(const k64_model_t *m, u32 j) { return &m->joint[j]; }
void k64_model_prepare(k64_model_t *m, const k64_mat4_t *viewproj, const k64_mat4_t *world,
                       const k64_kgfx_light_t *lights, u32 nlights, u8 amb_r, u8 amb_g, u8 amb_b);
// ---- rigid instancing ----
// A rigid model (one joint, one bone block: a prop, a car body, a pickup) drawn many times
// shares one prepared list per LOD; each instance costs only its matrix + light block and two
// list words (MTX, CALL). k64_model_rigid builds the lists once (level lifetime, or the heap of
// a k64_model_load_heap model) and returns false for other models (draw them with
// k64_model_prepare + k64_model_draw*). A struct copy of a rigid model shares its lists, so
// copies need no blob of their own.
bool k64_model_rigid(k64_model_t *m);
// One instance's matrix and light block, written by k64_model_inst_draw: keep it valid until
// the list ran (k64_kgfx_wait), one per instance drawn in a list.
typedef struct K64_ALIGN(16) { k64_kgfx_mtxlights_t ml; u32 lgen; } k64_model_inst_t;
// Lights for the following k64_model_inst_draw calls (as k64_model_prepare's): call it before
// them in every list (cheap when unchanged).
void k64_model_inst_lights(const k64_kgfx_light_t *lights, u32 nlights, u8 amb_r, u8 amb_g, u8 amb_b);
// Draws rigid model m (k64_model_rigid) at `world`: viewproj x world into `in`, the light
// directions in model space, then MTX + CALL of the LOD's list. `last` (reset to NULL at the
// start of a list and after anything that changes TMEM, modes or the geometry mode) lets a
// repeat of a one-batch model skip its texture / modes. Needs the viewport set and 2 free words.
void k64_model_inst_draw(k64_kgfx_list_t *l, k64_model_t *m, k64_model_inst_t *in, const k64_mat4_t *viewproj,
                         const k64_mat4_t *world, u32 lod, const u64 **last);

// The BONES command of the last prepare of a skinned model, once (every draw calls it first).
K64_INLINE void k64_model_bones(k64_kgfx_list_t *l, const k64_model_t *m) {
  if (m->bpend) {
    k64_kgfx_bones(l, &m->bblk[m->cur]);
    ((k64_model_t*)m)->bpend = 0;
  }
}
// Records a CALL to the command list of the last prepare (a skinned model's first draw after
// it also its BONES). Uses all vertex cache slots and leaves the matrix and light block of its
// last group loaded.
// Multi-material models: see k64_model_draw_mats (texture and modes come with it).
K64_INLINE void k64_model_draw(k64_kgfx_list_t *l, const k64_model_t *m) {
  if (m->nmats) k64_model_draw_mats(l, m, 0);
  else { k64_model_bones(l, m); k64_kgfx_call(l, m->cmds[0][m->cur]); }
}
// Same with level of detail `lod` (0 = full; `k64bake.py model --lods`, m->nlods levels). The
// prepare is shared: every LOD reads the same matrices and light blocks.
K64_INLINE void k64_model_draw_lod(k64_kgfx_list_t *l, const k64_model_t *m, u32 lod) {
  if (m->nmats) k64_model_draw_mats(l, m, lod);
  else { k64_model_bones(l, m); k64_kgfx_call(l, m->cmds[lod < m->nlods ? lod : m->nlods - 1][m->cur]); }
}
