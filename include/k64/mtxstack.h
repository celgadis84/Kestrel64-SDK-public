// kestrel64-sdk — CPU matrix stack for hierarchies (scene graphs, skeletons, turrets on tanks).
//
//   k64_mtxstack_t s;
//   k64_mtxstack_init(&s);
//   k64_mtxstack_translate(&s, x, y, z);        // top = top * T
//   k64_mtxstack_push(&s);                      // child inherits the parent transform
//   k64_mtxstack_rotate_y(&s, a);
//   k64_mtxstack_to_fixed(&mtx, &s, &viewproj, 1.f / 4096.f);   // emit for kgfx
//   k64_kgfx_mtx(&list, &mtx);                  // ... draw ...
//   k64_mtxstack_pop(&s);
//
// Operations post-multiply (top = top * M), like glTranslate / glRotate: the last call is applied
// to the vertices first. The stack is fixed size; nothing allocates.
#pragma once
#include "hw.h"
#include "fmath.h"
#include "kgfx.h"

#define K64_MTXSTACK_DEPTH 16

typedef struct {
  k64_mat4_t m[K64_MTXSTACK_DEPTH];
  u32 top;                                  // index of the current matrix
} k64_mtxstack_t;

void k64_mtxstack_init(k64_mtxstack_t *s);                 // one level, identity
// Duplicates the top. Returns 0 (and does nothing) when the stack is full.
int k64_mtxstack_push(k64_mtxstack_t *s);
// Drops the top. Returns 0 (and does nothing) when only the base level is left.
int k64_mtxstack_pop(k64_mtxstack_t *s);
K64_INLINE k64_mat4_t *k64_mtxstack_top(k64_mtxstack_t *s) { return &s->m[s->top]; }
K64_INLINE u32 k64_mtxstack_depth(const k64_mtxstack_t *s) { return s->top + 1; }
void k64_mtxstack_load(k64_mtxstack_t *s, const k64_mat4_t *m);   // top = m
void k64_mtxstack_mul(k64_mtxstack_t *s, const k64_mat4_t *m);    // top = top * m
void k64_mtxstack_translate(k64_mtxstack_t *s, float x, float y, float z);
void k64_mtxstack_scale(k64_mtxstack_t *s, float x, float y, float z);
void k64_mtxstack_rotate_x(k64_mtxstack_t *s, float a);
void k64_mtxstack_rotate_y(k64_mtxstack_t *s, float a);
void k64_mtxstack_rotate_z(k64_mtxstack_t *s, float a);

// kgfx matrix for the current top: fixed(viewproj * top * scale(model_scale)). Baked models and
// kgfx vertex data are in s16 model units, so pass 1 / unit (see demos/05_kgfx_cube) as
// model_scale, or 1 for vertices already in world units. Pass an identity viewproj to get the
// bare top.
void k64_mtxstack_to_fixed(k64_mtxfx_t *out, const k64_mtxstack_t *s, const k64_mat4_t *viewproj, float model_scale);
