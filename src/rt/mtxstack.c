// kestrel64-sdk — CPU matrix stack.
#include <k64/mtxstack.h>

void k64_mtxstack_init(k64_mtxstack_t *s) {
  s->top = 0;
  k64_mat4_identity(&s->m[0]);
}

int k64_mtxstack_push(k64_mtxstack_t *s) {
  if (s->top + 1 >= K64_MTXSTACK_DEPTH) return 0;
  s->m[s->top + 1] = s->m[s->top];
  s->top++;
  return 1;
}

int k64_mtxstack_pop(k64_mtxstack_t *s) {
  if (!s->top) return 0;
  s->top--;
  return 1;
}

void k64_mtxstack_load(k64_mtxstack_t *s, const k64_mat4_t *m) { s->m[s->top] = *m; }

void k64_mtxstack_mul(k64_mtxstack_t *s, const k64_mat4_t *m) {
  k64_mat4_mul(&s->m[s->top], &s->m[s->top], m);
}

void k64_mtxstack_translate(k64_mtxstack_t *s, float x, float y, float z) {
  // top * T only changes the translation column: t' = t + R * (x, y, z)
  k64_mat4_t *t = &s->m[s->top];
  for (int r = 0; r < 4; r++) t->m[3][r] += t->m[0][r] * x + t->m[1][r] * y + t->m[2][r] * z;
}

void k64_mtxstack_scale(k64_mtxstack_t *s, float x, float y, float z) {
  k64_mat4_t *t = &s->m[s->top];
  for (int r = 0; r < 4; r++) { t->m[0][r] *= x; t->m[1][r] *= y; t->m[2][r] *= z; }
}

void k64_mtxstack_rotate_x(k64_mtxstack_t *s, float a) {
  k64_mat4_t r;
  k64_mat4_rotate_x(&r, a);
  k64_mtxstack_mul(s, &r);
}

void k64_mtxstack_rotate_y(k64_mtxstack_t *s, float a) {
  k64_mat4_t r;
  k64_mat4_rotate_y(&r, a);
  k64_mtxstack_mul(s, &r);
}

void k64_mtxstack_rotate_z(k64_mtxstack_t *s, float a) {
  k64_mat4_t r;
  k64_mat4_rotate_z(&r, a);
  k64_mtxstack_mul(s, &r);
}

void k64_mtxstack_to_fixed(k64_mtxfx_t *out, const k64_mtxstack_t *s, const k64_mat4_t *viewproj, float model_scale) {
  k64_mat4_t m = s->m[s->top];
  for (int c = 0; c < 3; c++) for (int r = 0; r < 4; r++) m.m[c][r] *= model_scale;
  k64_mat4_mul(&m, viewproj, &m);
  k64_mtx_to_fixed(out, &m);
}
