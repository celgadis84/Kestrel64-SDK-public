// kestrel64-sdk — CPU view-frustum culling.
#include <k64/frustum.h>

void k64_frustum_from_matrix(k64_frustum_t *f, const k64_mat4_t *vp) {
  // With clip = M * p, a point is inside when -w <= x, y, z <= w, i.e. row3 +- row_i >= 0.
  // Row i of the column-major matrix is m[0][i], m[1][i], m[2][i], m[3][i].
  for (int i = 0; i < 6; i++) {
    int axis = i >> 1;
    float sg = (i & 1) ? -1.f : 1.f;          // 0: row3 + row, 1: row3 - row
    float a = vp->m[0][3] + sg * vp->m[0][axis];
    float b = vp->m[1][3] + sg * vp->m[1][axis];
    float c = vp->m[2][3] + sg * vp->m[2][axis];
    float d = vp->m[3][3] + sg * vp->m[3][axis];
    float l = k64_sqrtf(a * a + b * b + c * c);
    float il = l > 0.f ? 1.f / l : 0.f;
    f->p[i][0] = a * il; f->p[i][1] = b * il; f->p[i][2] = c * il; f->p[i][3] = d * il;
  }
}

int k64_frustum_aabb_xform(const k64_frustum_t *f, const k64_mat4_t *model, k64_vec3_t lo, k64_vec3_t hi) {
  // World-space box of the transformed box: centre moves like a point, half extents grow by
  // |column| * half.
  k64_vec3_t c = { (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f };
  k64_vec3_t h = { (hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f };
  k64_vec3_t wc = k64_mat4_mul_vec3(model, c);
  k64_vec3_t e;
  e.x = k64_fabsf(model->m[0][0]) * h.x + k64_fabsf(model->m[1][0]) * h.y + k64_fabsf(model->m[2][0]) * h.z;
  e.y = k64_fabsf(model->m[0][1]) * h.x + k64_fabsf(model->m[1][1]) * h.y + k64_fabsf(model->m[2][1]) * h.z;
  e.z = k64_fabsf(model->m[0][2]) * h.x + k64_fabsf(model->m[1][2]) * h.y + k64_fabsf(model->m[2][2]) * h.z;
  return k64_frustum_aabb(f, k64_vec3_sub(wc, e), k64_vec3_add(wc, e));
}
