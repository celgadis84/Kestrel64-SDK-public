// kestrel64-sdk — 2.5D path (k64/ctl/path.h). Polyline on x / z with arc-length distances, a
// frame blended across corners, nearest-point projection and the side camera in path space.
#include <k64/k64.h>
#include <k64/ctl/path.h>

void k64_path_init(k64_path_t *p, const k64_vec3_t *pts, u16 n, float round, float *cum) {
  K64_ASSERT(n >= 2);                        // a path is at least one segment
  p->pts = pts;
  p->cum = cum;
  p->n = n;
  p->round = round;
  cum[0] = 0.f;
  for (u16 i = 1; i < n; i++) {
    float dx = pts[i].x - pts[i - 1].x, dz = pts[i].z - pts[i - 1].z;
    cum[i] = cum[i - 1] + k64_sqrtf(dx * dx + dz * dz);
  }
  p->len = cum[n - 1];
}

u16 k64_path_seg(const k64_path_t *p, float s) {
  u16 lo = 0, hi = p->n - 2;                 // last segment whose start is <= s
  while (lo < hi) {
    u16 mid = (u16)((lo + hi + 1) >> 1);
    if (p->cum[mid] <= s) lo = mid;
    else hi = mid - 1;
  }
  return lo;
}

static float seg_len(const k64_path_t *p, u16 i) { return p->cum[i + 1] - p->cum[i]; }

// Unit direction of segment i (x, z in a vec3, y = 0).
static k64_vec3_t seg_dir(const k64_path_t *p, u16 i) {
  float l = seg_len(p, i), inv = l > 0.f ? 1.f / l : 0.f;   // duplicated points: zero direction, no NaN
  return (k64_vec3_t){ (p->pts[i + 1].x - p->pts[i].x) * inv, 0.f, (p->pts[i + 1].z - p->pts[i].z) * inv };
}

k64_vec3_t k64_path_pos(const k64_path_t *p, float s) {
  u16 i = k64_path_seg(p, s);
  k64_vec3_t d = seg_dir(p, i);
  float f = s - p->cum[i];
  return (k64_vec3_t){ p->pts[i].x + d.x * f, 0.f, p->pts[i].z + d.z * f };
}

// Tangent blended across corner k (between segments k-1 and k), at distance off from it.
static k64_vec3_t corner_blend(const k64_path_t *p, u16 k, float off, float r) {
  k64_vec3_t a = seg_dir(p, k - 1), b = seg_dir(p, k);
  float u = 0.5f + off / (2.f * r);
  k64_vec3_t t = k64_vec3_lerp(a, b, u);
  float l2 = t.x * t.x + t.z * t.z;
  return l2 > 1e-6f ? k64_vec3_scale(t, k64_rsqrtf(l2)) : (u < 0.5f ? a : b);
}

// Blend radius at corner k: round, at most half of either neighbouring segment.
static float corner_r(const k64_path_t *p, u16 k) {
  float r = p->round, a = 0.5f * seg_len(p, k - 1), b = 0.5f * seg_len(p, k);
  if (r > a) r = a;
  if (r > b) r = b;
  return r;
}

void k64_path_frame(const k64_path_t *p, float s, k64_vec3_t *t, k64_vec3_t *n) {
  u16 i = k64_path_seg(p, s);
  k64_vec3_t d = seg_dir(p, i);
  if (p->round > 0.f) {
    float from = s - p->cum[i], to = p->cum[i + 1] - s, r;
    if (i > 0 && from < (r = corner_r(p, i)) && from > -r) d = corner_blend(p, i, from, r);
    else if (i + 2 < p->n && to < (r = corner_r(p, (u16)(i + 1)))) d = corner_blend(p, (u16)(i + 1), -to, r);
  }
  *t = d;
  *n = (k64_vec3_t){ -d.z, 0.f, d.x };
}

k64_vec3_t k64_path_to_world(const k64_path_t *p, k64_vec3_t q) {
  k64_vec3_t pos = k64_path_pos(p, q.x), t, n;
  k64_path_frame(p, q.x, &t, &n);
  return (k64_vec3_t){ pos.x + n.x * q.z, q.y, pos.z + n.z * q.z };
}

float k64_path_project(const k64_path_t *p, k64_vec3_t pos, s32 hint, float *lat) {
  s32 last = p->n - 2, a = 0, b = last;
  if (hint >= 0) {
    a = hint - 2 < 0 ? 0 : hint - 2;
    b = hint + 2 > last ? last : hint + 2;
  }
  float best = 3.4e38f, bs = 0.f;
  for (s32 i = a; i <= b; i++) {
    k64_vec3_t d = seg_dir(p, (u16)i);
    float L = seg_len(p, (u16)i);
    float f = (pos.x - p->pts[i].x) * d.x + (pos.z - p->pts[i].z) * d.z;
    if (f < 0.f && i > 0) f = 0.f;           // the end segments extend past the ends
    if (f > L && i < last) f = L;
    float ex = p->pts[i].x + d.x * f - pos.x, ez = p->pts[i].z + d.z * f - pos.z, e2 = ex * ex + ez * ez;
    if (e2 < best) {
      best = e2;
      bs = p->cum[i] + f;
    }
  }
  if (lat) {
    k64_vec3_t c = k64_path_pos(p, bs), t, n;
    k64_path_frame(p, bs, &t, &n);
    *lat = (pos.x - c.x) * n.x + (pos.z - c.z) * n.z;
  }
  return bs;
}

void k64_path_cam_side(const k64_path_t *p, k64_cam_side_t *c, k64_vec3_t q, float vel_s, float dt, k64_view_t *out) {
  k64_cam_side_update(c, q, vel_s, dt, out);   // x = s, z = lat: the eye sits on the +lat side
  out->eye = k64_path_to_world(p, out->eye);
  out->at = k64_path_to_world(p, out->at);
}
