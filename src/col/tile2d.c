// kestrel64-sdk — 2D tile collision (see k64/col/tile2d.h).
//
// Each step moves x then y. Slope tiles are floor only: the x pass ignores them and the y
// pass puts the box's bottom centre on the slope line. A solid tile at the bottom row whose
// top is within the step height of the box's bottom is climbed (stairs, slope tops).
#include <k64/col/tile2d.h>

#define EPS 1e-3f

static s32 cell(float v, float ts) { return k64_floori(v / ts); }

u8 k64_tile2d_kind(const k64_tile2d_map_t *m, s32 tx, s32 ty) {
  if (tx < 0 || ty < 0 || tx >= m->w || ty >= m->h) return K64_TILE_SOLID;
  u8 id = m->tiles[ty * m->w + tx];
  return m->kinds ? m->kinds[id] : id;
}

static bool is_slope(u8 k) { return k == K64_TILE_SLOPE_R || k == K64_TILE_SLOPE_L; }

float k64_tile2d_slope_y(const k64_tile2d_map_t *m, u8 kind, s32 tx, s32 ty, float x) {
  float ts = m->tile_size, f = k64_clampf((x - tx * ts) / ts, 0.f, 1.f);
  return ty * ts + ts * (kind == K64_TILE_SLOPE_R ? 1.f - f : f);
}

// True when any SOLID tile overlaps the box (slopes and one-way ignored).
static bool box_blocked(const k64_tile2d_map_t *m, float x, float y, float hw, float hh) {
  float ts = m->tile_size;
  s32 c0 = cell(x - hw, ts), c1 = cell(x + hw - EPS, ts), r0 = cell(y - hh, ts), r1 = cell(y + hh - EPS, ts);
  for (s32 r = r0; r <= r1; r++)
    for (s32 c = c0; c <= c1; c++)
      if (k64_tile2d_kind(m, c, r) == K64_TILE_SOLID) return true;
  return false;
}

static void move_x(const k64_tile2d_map_t *m, float *x, float *y, float hw, float hh, float s, float step,
                   k64_tile2d_result_t *res) {
  if (s == 0.f) return;
  float ts = m->tile_size, nx = *x + s;
  s32 col = s > 0.f ? cell(nx + hw - EPS, ts) : cell(nx - hw, ts);
  s32 r0 = cell(*y - hh, ts), r1 = cell(*y + hh - EPS, ts);
  for (s32 r = r0; r <= r1; r++) {
    if (k64_tile2d_kind(m, col, r) != K64_TILE_SOLID) continue;
    float top = r * ts, lift = *y + hh - top;
    if (r == r1 && step > 0.f && lift <= step && !box_blocked(m, nx, top - hh, hw, hh)) {
      *y = top - hh;                       // climb: stair or the top of a slope
      res->ground = true;
      res->ground_kind = K64_TILE_SOLID;
      break;
    }
    nx = s > 0.f ? col * ts - hw : (col + 1) * ts + hw;   // flush against the wall
    if (s > 0.f) res->wall_r = true; else res->wall_l = true;
    break;
  }
  *x = nx;
}

// Floor under the box's bottom row, or a large value. prev_bottom: for one-way platforms.
static float floor_y(const k64_tile2d_map_t *m, float x, float bottom, float hw, float prev_bottom, bool drop, u8 *kind) {
  float ts = m->tile_size;
  s32 row = cell(bottom, ts), cc = cell(x, ts);
  u8 ka = k64_tile2d_kind(m, cc, row - 1);
  if (is_slope(ka)) {                      // walking onto a slope from its foot: climb a little
    float sy = k64_tile2d_slope_y(m, ka, cc, row - 1, x);
    if (bottom - sy <= ts * 0.5f) {
      *kind = ka;
      return sy;
    }
  }
  u8 kc = k64_tile2d_kind(m, cc, row);
  if (is_slope(kc)) {                      // centre over a slope: the slope alone is the floor
    *kind = kc;
    return k64_tile2d_slope_y(m, kc, cc, row, x);
  }
  float best = 3.4e38f;
  s32 c0 = cell(x - hw, ts), c1 = cell(x + hw - EPS, ts);
  for (s32 c = c0; c <= c1; c++) {
    u8 k = k64_tile2d_kind(m, c, row);
    float top = row * ts;
    if (k == K64_TILE_SOLID || (k == K64_TILE_ONEWAY && !drop && prev_bottom <= top + EPS)) {
      if (top < best) { best = top; *kind = k; }
    }
  }
  return best;
}

static void move_y(const k64_tile2d_map_t *m, float *x, float *y, float hw, float hh, float s, bool drop,
                   k64_tile2d_result_t *res) {
  float ts = m->tile_size, ny = *y + s;
  if (s < 0.f) {                           // rising: ceiling (slopes are solid from below)
    s32 row = cell(ny - hh, ts), c0 = cell(*x - hw, ts), c1 = cell(*x + hw - EPS, ts);
    for (s32 c = c0; c <= c1; c++) {
      u8 k = k64_tile2d_kind(m, c, row);
      if (k == K64_TILE_SOLID || is_slope(k)) {
        ny = (row + 1) * ts + hh;
        res->ceiling = true;
        break;
      }
    }
    *y = ny;
    return;
  }
  u8 kind = 0;
  float f = floor_y(m, *x, ny + hh, hw, *y + hh, drop, &kind);
  if (ny + hh >= f - EPS && f < 3.e38f) {
    ny = f - hh;
    res->ground = true;
    res->ground_kind = kind;
  }
  *y = ny;
}

void k64_tile2d_move(const k64_tile2d_map_t *m, float *x, float *y, float hw, float hh, float dx, float dy,
                     bool drop, float snap, k64_tile2d_result_t *res) {
  *res = (k64_tile2d_result_t){ 0 };
  float half = m->tile_size * 0.5f, big = k64_fabsf(dx) > k64_fabsf(dy) ? k64_fabsf(dx) : k64_fabsf(dy);
  s32 n = half > 0.f && big < 1024.f * half ? (s32)(big / half) + 1 : 1024;   // bounded: a teleport is not millions of steps
  float sx = dx / n, sy = dy / n;
  for (s32 i = 0; i < n; i++) {
    bool was = res->ground || (i == 0 && snap > 0.f);
    res->ground = false;
    move_x(m, x, y, hw, hh, sx, snap, res);
    move_y(m, x, y, hw, hh, sy, drop, res);
    if (!res->ground && was && snap > 0.f && sy >= 0.f) {   // stay glued going down slopes / steps
      float tx = *x, ty = *y;
      k64_tile2d_result_t r = { 0 };
      for (float d = 0.f; d < snap && !r.ground; d += half) {
        float s = snap - d < half ? snap - d : half;
        move_y(m, &tx, &ty, hw, hh, s, drop, &r);
      }
      if (r.ground) {
        *y = ty;
        res->ground = true;
        res->ground_kind = r.ground_kind;
      }
    }
  }
}

bool k64_tile2d_ray(const k64_tile2d_map_t *m, float x0, float y0, float x1, float y1, float *t, s32 *tx, s32 *ty) {
  float ts = m->tile_size, dx = x1 - x0, dy = y1 - y0;
  s32 cx = cell(x0, ts), cy = cell(y0, ts);
  s32 sx = dx > 0.f ? 1 : -1, sy = dy > 0.f ? 1 : -1;
  float idx = k64_fabsf(dx) > 1e-9f ? 1.f / k64_fabsf(dx) : 3.4e38f;
  float idy = k64_fabsf(dy) > 1e-9f ? 1.f / k64_fabsf(dy) : 3.4e38f;
  // fraction to the first vertical / horizontal grid line, and per tile
  float nx = ((sx > 0 ? (cx + 1) * ts : cx * ts) - x0) * (float)sx * idx;
  float ny = ((sy > 0 ? (cy + 1) * ts : cy * ts) - y0) * (float)sy * idy;
  float stx = ts * idx, sty = ts * idy, h = 0.f;
  for (s32 i = 0; i < (s32)(m->w + m->h) + 2; i++) {
    if (k64_tile2d_kind(m, cx, cy) == K64_TILE_SOLID) {
      *t = h;
      if (tx) *tx = cx;
      if (ty) *ty = cy;
      return true;
    }
    if (nx < ny) { h = nx; nx += stx; cx += sx; }
    else { h = ny; ny += sty; cy += sy; }
    if (h > 1.f) return false;
  }
  return false;
}
