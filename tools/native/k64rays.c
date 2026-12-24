/* k64rays.c: first triangle hit along many rays (host tool, k64world.py draw PVS). Plain Moller-Trumbore over every
 * triangle, with a per-ray running nearest distance; built once by k64world.py with the host C compiler and called through
 * ctypes. Doubles, as numpy: the same answers as first_hits() in k64world.py (det > 1e-9, t > 1e-3). */
#include <math.h>
void k64_first_hits(const double *o, const double *d, int n, const double *v0, const double *e1, const double *e2, int m, int *out) {
  for (int r = 0; r < n; r++) {
    const double ox = o[3 * r], oy = o[3 * r + 1], oz = o[3 * r + 2], dx = d[3 * r], dy = d[3 * r + 1], dz = d[3 * r + 2];
    double best = INFINITY;
    int hit = -1;
    for (int k = 0; k < m; k++) {
      const double ax = e1[3 * k], ay = e1[3 * k + 1], az = e1[3 * k + 2], bx = e2[3 * k], by = e2[3 * k + 1], bz = e2[3 * k + 2];
      const double px = dy * bz - dz * by, py = dz * bx - dx * bz, pz = dx * by - dy * bx;
      const double det = px * ax + py * ay + pz * az;
      if (fabs(det) <= 1e-9) continue;
      const double inv = 1.0 / det;
      const double sx = ox - v0[3 * k], sy = oy - v0[3 * k + 1], sz = oz - v0[3 * k + 2];
      const double u = (sx * px + sy * py + sz * pz) * inv;
      if (u < 0.0 || u > 1.0) continue;
      const double qx = sy * az - sz * ay, qy = sz * ax - sx * az, qz = sx * ay - sy * ax;
      const double v = (dx * qx + dy * qy + dz * qz) * inv;
      if (v < 0.0 || u + v > 1.0) continue;
      const double t = (bx * qx + by * qy + bz * qz) * inv;
      if (t > 1e-3 && t < best) { best = t; hit = k; }
    }
    out[r] = hit;
  }
}

/* Is some segment eye -> target (every pair) cut by none of the m triangles? 1 = a clear line (the draw is seen). Same
 * predicate as cuts() in k64world.py (t in (1e-3, 0.98) of the segment). */
int k64_any_clear(const double *eyes, int ne, const double *tg, int nt, const double *v0, const double *e1, const double *e2, int m) {
  for (int a = 0; a < ne; a++)
    for (int b = 0; b < nt; b++) {
      const double ox = eyes[3 * a], oy = eyes[3 * a + 1], oz = eyes[3 * a + 2];
      const double dx = tg[3 * b] - ox, dy = tg[3 * b + 1] - oy, dz = tg[3 * b + 2] - oz;
      int cut = 0;
      for (int k = 0; k < m && !cut; k++) {
        const double ax = e1[3 * k], ay = e1[3 * k + 1], az = e1[3 * k + 2], bx = e2[3 * k], by = e2[3 * k + 1], bz = e2[3 * k + 2];
        const double px = dy * bz - dz * by, py = dz * bx - dx * bz, pz = dx * by - dy * bx;
        const double det = px * ax + py * ay + pz * az;
        if (fabs(det) <= 1e-9) continue;
        const double inv = 1.0 / det;
        const double sx = ox - v0[3 * k], sy = oy - v0[3 * k + 1], sz = oz - v0[3 * k + 2];
        const double u = (sx * px + sy * py + sz * pz) * inv;
        if (u < 0.0 || u > 1.0) continue;
        const double qx = sy * az - sz * ay, qy = sz * ax - sx * az, qz = sx * ay - sy * ax;
        const double v = (dx * qx + dy * qy + dz * qz) * inv;
        if (v < 0.0 || u + v > 1.0) continue;
        const double t = (bx * qx + by * qy + bz * qz) * inv;
        cut = t > 1e-3 && t < 0.98;
      }
      if (!cut) return 1;
    }
  return 0;
}
