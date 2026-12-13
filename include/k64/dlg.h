// kestrel64-sdk — baked dialogues (.k64d, made by `k64bake.py dlg` / k64_add_rom DIALOGUES, see
// docs/TEXTBOX.md). A dialogue is a graph of nodes: who speaks, the text (pages), the choices
// the player can pick and where each one leads. Loading is pointer setup over the blob; nothing
// is parsed at run time. The blob is big-endian like the CPU, so the tables are read in place:
// keep it resident while the dialogue is in use.
//
//   k64_dlg_t d;
//   k64_dlg_load(&d, dialogue_blob);
//   const k64_dlg_node_t *n = k64_dlg_node_at(&d, 0);          // the start node
//   const char *text = k64_dlg_str(&d, n->text);
//   n = k64_dlg_follow(&d, n, picked);                          // picked choice, or -1 = n->next
#pragma once
#include "hw.h"

// One node (20 bytes in the blob). String fields are offsets into the string pool (0 = none):
// read them with k64_dlg_str. `next` / `flag` / choice `next` are node / flag indices, -1 = none.
typedef struct {
  u32 speaker;                  // name shown on the tab
  u32 portrait;                 // portrait name, the game maps it to a picture
  u32 text;                     // pages separated by '\f', lines by '\n'
  u16 first_choice, nchoices;   // choices of this node: k64_dlg_choice(d, n, i)
  s16 next;                     // node after the text when there are no choices
  s16 flag;                     // flag set when the node is entered
} k64_dlg_node_t;

// One choice (8 bytes in the blob).
typedef struct {
  u32 text;                     // pool offset
  s16 next;                     // node it leads to (-1 = the dialogue ends)
  s16 flag;                     // flag set when it is picked
} k64_dlg_choice_t;

typedef struct {
  const u8 *base;               // blob start
  const u32 *hash;              // [nnodes * 2]: id hash, node index, ascending by hash
  const k64_dlg_node_t *nodes;
  const k64_dlg_choice_t *choices;
  const u32 *flags;             // [nflags]: pool offset of each flag name
  const char *pool;             // string pool (UTF-8, NUL terminated strings)
  u16 nnodes, nchoices, nflags;
  bool indexed;                 // speaker / text / choice text are u16 glyph indices (k64_dlg_idx), baked with a font
} k64_dlg_t;

// Sets the pointers up over a resident .k64d blob (4-byte aligned). false on a bad header.
bool k64_dlg_load(k64_dlg_t *d, const void *blob);
// 32-bit FNV-1a hash of a node id, the one the baker stores.
u32 k64_dlg_hash(const char *id);
// Node by id (binary search over the baked hashes); NULL when there is none.
const k64_dlg_node_t *k64_dlg_node(const k64_dlg_t *d, const char *id);
// Node by hash, for ids hashed once and kept.
const k64_dlg_node_t *k64_dlg_node_h(const k64_dlg_t *d, u32 hash);
// Node by index (0 = the start node); NULL when out of range or negative.
const k64_dlg_node_t *k64_dlg_node_at(const k64_dlg_t *d, int index);
// Index of a node pointer.
K64_INLINE int k64_dlg_index(const k64_dlg_t *d, const k64_dlg_node_t *n) { return (int)(n - d->nodes); }
// String of a pool offset ("" for 0).
K64_INLINE const char *k64_dlg_str(const k64_dlg_t *d, u32 off) { return d->pool + off; }
// Index string (END terminated u16, k64/font.h) of a pool offset, for an `indexed` dialogue.
K64_INLINE const u16 *k64_dlg_idx(const k64_dlg_t *d, u32 off) { return (const u16 *)(const void *)(d->pool + off); }
// Choice i of a node.
K64_INLINE const k64_dlg_choice_t *k64_dlg_choice(const k64_dlg_t *d, const k64_dlg_node_t *n, u32 i) {
  return &d->choices[n->first_choice + i];
}
// Node that follows `n` once its text was read: choice `picked` of the node (>= 0) or, with
// picked < 0, `n->next`. NULL at the end of the dialogue.
const k64_dlg_node_t *k64_dlg_follow(const k64_dlg_t *d, const k64_dlg_node_t *n, int picked);
// Index of a flag by name (-1 when the dialogue has no such flag).
int k64_dlg_flag_index(const k64_dlg_t *d, const char *name);

// Up to 64 dialogue flags (choices made, things said). The baker numbers each flag name.
typedef struct { u32 bits[2]; } k64_dlg_flags_t;
K64_INLINE void k64_dlg_flag_set(k64_dlg_flags_t *f, int i) { if (i >= 0 && i < 64) f->bits[i >> 5] |= 1u << (i & 31); }
K64_INLINE bool k64_dlg_flag_get(const k64_dlg_flags_t *f, int i) { return i >= 0 && i < 64 && (f->bits[i >> 5] >> (i & 31) & 1); }
// Applies what entering node `n` sets (its flag) and what picking choice `picked` sets (-1 = none).
void k64_dlg_apply(const k64_dlg_t *d, const k64_dlg_node_t *n, int picked, k64_dlg_flags_t *f);
