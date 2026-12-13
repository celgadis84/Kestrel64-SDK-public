// kestrel64-sdk — block worlds: chunk storage, greedy meshing, culling, ray picking (see k64/blocks.h).
#include <stddef.h>
#include <k64/blocks.h>
#include <k64/geo.h>
#include <k64/heap.h>
#include <k64/cpu.h>
#include <k64/debug.h>

extern void *memset(void *, int, size_t);
extern void *memcpy(void *, const void *, size_t);

#define CH K64_BLOCKS_CHUNK
#define GROW 64                                 // quads added per mesh buffer growth
#define PADW (CH + 2)                             // padded chunk side

void k64_blocks_init(k64_blocks_t *w, u8 *cells, k64_blocks_chunk_t *chunks, u32 cx, u32 cy, u32 cz,
                     const k64_block_type_t *types, u32 ntypes, u32 tex_texels) {
  K64_ASSERT(cx * CH <= 1023 && cy * CH <= 1023 && cz * CH <= 1023);
  w->cells = cells;
  w->cx = cx; w->cy = cy; w->cz = cz;
  w->sx = cx * CH; w->sy = cy * CH; w->sz = cz * CH;
  w->types = types;
  w->ntypes = ntypes;
  w->tex_texels = tex_texels;
  w->chunks = chunks;
  memset(cells, 0, w->sx * w->sy * w->sz);
  for (u32 i = 0; i < cx * cy * cz; i++) chunks[i] = (k64_blocks_chunk_t){ 0 };
  k64_blocks_dirty_all(w);
}

void k64_blocks_dirty_all(k64_blocks_t *w) {
  for (u32 i = 0; i < w->cx * w->cy * w->cz; i++) w->chunks[i].dirty = 1;
}

static void dirty(k64_blocks_t *w, s32 x, s32 y, s32 z) {
  if ((u32)x >= w->cx || (u32)y >= w->cy || (u32)z >= w->cz) return;
  w->chunks[((u32)y * w->cz + (u32)z) * w->cx + (u32)x].dirty = 1;
}

void k64_blocks_set(k64_blocks_t *w, s32 x, s32 y, s32 z, u32 id) {
  if ((u32)x >= w->sx || (u32)y >= w->sy || (u32)z >= w->sz) return;
  u8 *c = &w->cells[((u32)y * w->sz + (u32)z) * w->sx + (u32)x];
  if (*c == id) return;
  *c = (u8)id;
  s32 kx = x / CH, ky = y / CH, kz = z / CH, lx = x % CH, ly = y % CH, lz = z % CH;
  dirty(w, kx, ky, kz);
  // a face on the chunk border belongs to the neighbour's mesh too (its culling changes)
  if (lx == 0) dirty(w, kx - 1, ky, kz);
  if (lx == CH - 1) dirty(w, kx + 1, ky, kz);
  if (ly == 0) dirty(w, kx, ky - 1, kz);
  if (ly == CH - 1) dirty(w, kx, ky + 1, kz);
  if (lz == 0) dirty(w, kx, ky, kz - 1);
  if (lz == CH - 1) dirty(w, kx, ky, kz + 1);
}

// Shade per face direction (2 * axis + negative): +x, -x, +y (top), -y (bottom), +z, -z.
static const u8 face_shade[6] = { 204, 204, 255, 128, 166, 166 };

static bool grow(k64_blocks_chunk_t *c) {
  if (c->cap >= K64_BLOCKS_MAX_QUADS) return false;
  u32 cap = c->cap + GROW > K64_BLOCKS_MAX_QUADS ? K64_BLOCKS_MAX_QUADS : c->cap + GROW;
  k64_vtx_t *v = k64_realloc(c->v, cap * 4 * sizeof(k64_vtx_t));
  if (!v) return false;
  c->v = v;
  c->cap = (u16)cap;
  return true;
}

// One merged face: corners (i, j) .. (i + du, j + dv) in the slice at plane k of axis d.
static void emit(const k64_blocks_t *w, k64_blocks_chunk_t *c, const s32 org[3], u32 d, s32 k, s32 i, s32 j,
                 s32 du, s32 dv, u32 id, bool neg) {
  if (c->nq >= c->cap && !grow(c)) { c->full = 1; return; }
  const u32 u = (d + 1) % 3, vv = (d + 2) % 3, dir = d * 2 + neg;
  const k64_block_type_t *t = &w->types[id];
  u32 rgba = d == 1 ? (neg ? t->bottom : t->top) : t->side, sh = face_shade[dir];
  u8 r = (u8)((rgba >> 24) * sh / 255), g = (u8)((rgba >> 16 & 255) * sh / 255), b = (u8)((rgba >> 8 & 255) * sh / 255);
  float n[3] = { 0, 0, 0 };
  n[d] = neg ? -1.f : 1.f;
  u16 norm = k64_kgfx_pack_normal(n[0], n[1], n[2]);
  // corner order: counter-clockwise seen from the face's outside (u x v = +d)
  static const u8 cu[2][4] = { { 0, 1, 1, 0 }, { 0, 0, 1, 1 } }, cv[2][4] = { { 0, 0, 1, 1 }, { 0, 1, 1, 0 } };
  const s32 st = (s32)w->tex_texels * 32;
  k64_vtx_t *o = c->v + c->nq * 4;
  for (u32 q = 0; q < 4; q++) {
    s32 a = i + cu[neg][q] * du, bb = j + cv[neg][q] * dv, p[3];
    p[d] = k; p[u] = a; p[vv] = bb;
    o[q] = (k64_vtx_t){ .x = (s16)((org[0] + p[0]) * K64_BLOCKS_UNIT), .y = (s16)((org[1] + p[1]) * K64_BLOCKS_UNIT),
                        .z = (s16)((org[2] + p[2]) * K64_BLOCKS_UNIT), .norm = norm, .r = r, .g = g, .b = b, .a = 255,
                        .s = (s16)(a * st), .t = (s16)(bb * st) };
  }
  c->nq++;
}

u32 k64_blocks_mesh(k64_blocks_t *w, u32 ci) {
  k64_blocks_chunk_t *c = &w->chunks[ci];
  const s32 org[3] = { (s32)(ci % w->cx) * CH, (s32)(ci / (w->cx * w->cz)) * CH, (s32)(ci / w->cx % w->cz) * CH };
  // The chunk plus a one block border, [y][z][x], so the slice loops index without bounds checks.
  static u8 pad[PADW * PADW * PADW];
  for (s32 y = 0; y < PADW; y++)
    for (s32 z = 0; z < PADW; z++) {
      u8 *o = &pad[(y * PADW + z) * PADW];
      s32 wy = org[1] + y - 1, wz = org[2] + z - 1;
      if ((u32)wy >= w->sy || (u32)wz >= w->sz) { memset(o, 0, PADW); continue; }
      const u8 *src = &w->cells[((u32)wy * w->sz + (u32)wz) * w->sx + (u32)org[0]];
      o[0] = org[0] > 0 ? src[-1] : 0;
      memcpy(o + 1, src, CH);
      o[PADW - 1] = (u32)org[0] + CH < w->sx ? src[CH] : 0;
    }
  static const s32 stride[3] = { 1, PADW * PADW, PADW };          // x, y, z
  c->nq = 0;
  c->full = 0;
  c->dirty = 0;
  // Per axis, one sweep over the planes fills the masks of both face directions; then a greedy
  // pass per direction (2 * axis + negative), so the quads come out grouped by direction and
  // k64_blocks_draw can skip the groups that face away from the eye.
  static u8 masks[2][CH + 1][CH * CH] K64_ALIGN(8);        // [negative][plane]: block id owning the face, 0 = none
  u8 any[2][CH + 1];
  for (u32 d = 0; d < 3; d++) {
    const s32 sd = stride[d], su = stride[(d + 1) % 3], sv = stride[(d + 2) % 3];
    for (s32 k = 0; k <= CH; k++) {             // plane between layers k - 1 and k
      u32 anyp = 0, anyn = 0;
      const u8 *row = pad + (k + 1) * sd + su + sv;   // b = cell at layer k, a = row[-sd]
      u8 *mp = masks[0][k], *mn = masks[1][k];  // mask index = v * CH + u
      for (s32 j = 0; j < CH; j++, row += sv) {
        const u8 *pb = row;
        for (s32 i = 0; i < CH; i++, pb += su, mp++, mn++) {
          u32 b = pb[0], a = pb[-sd];
          u32 p = b ? 0 : a, q = a ? 0 : b;     // + face of a, - face of b
          *mp = (u8)p; *mn = (u8)q;
          anyp |= p; anyn |= q;
        }
      }
      any[0][k] = k > 0 && anyp;                // a face of layer -1 / CH belongs to the neighbour
      any[1][k] = k < CH && anyn;
    }
    for (u32 neg = 0; neg < 2; neg++) {
      c->start[d * 2 + neg] = c->nq;
      for (s32 k = 0; k <= CH; k++) {
        if (!any[neg][k]) continue;
        u8 *mask = masks[neg][k];
        for (s32 j = 0; j < CH; j++)              // greedy: widest run along u, then as many rows along v
          for (s32 i = 0; i < CH;) {
            if (!(i & 3) && !*(const u32 *)(const void *)&mask[j * CH + i]) { i += 4; continue; }   // 4 empty cells
            u32 m = mask[j * CH + i];
            if (!m) { i++; continue; }
            s32 du = 1, dv = 1;
            while (i + du < CH && mask[j * CH + i + du] == m) du++;
            for (; j + dv < CH; dv++) {
              s32 x = 0;
              while (x < du && mask[(j + dv) * CH + i + x] == m) x++;
              if (x < du) break;
            }
            for (s32 y = 0; y < dv; y++)
              for (s32 x = 0; x < du; x++) mask[(j + y) * CH + i + x] = 0;
            emit(w, c, org, d, k, i, j, du, dv, m, neg);
            i += du;
          }
      }
    }
  }
  c->start[6] = c->nq;
  if (c->nq) k64_dcache_writeback(c->v, c->nq * 4 * sizeof(k64_vtx_t));
  return c->nq;
}

u32 k64_blocks_update(k64_blocks_t *w, u32 max) {
  u32 n = 0;
  for (u32 i = 0; i < w->cx * w->cy * w->cz && (!max || n < max); i++)
    if (w->chunks[i].dirty) { k64_blocks_mesh(w, i); n++; }
  return n;
}

u32 k64_blocks_draw(const k64_blocks_t *w, k64_kgfx_list_t *l, const k64_frustum_t *f, const k64_vec3_t *eye,
                    u32 *quads) {
  const float e[3] = { eye ? eye->x : 0.f, eye ? eye->y : 0.f, eye ? eye->z : 0.f };
  u32 n = 0, q = 0, i = 0;
  for (u32 y = 0; y < w->cy; y++)
    for (u32 z = 0; z < w->cz; z++)
      for (u32 x = 0; x < w->cx; x++, i++) {
        const k64_blocks_chunk_t *c = &w->chunks[i];
        if (!c->nq) continue;
        if (f) {
          k64_vec3_t lo = { (float)(x * CH), (float)(y * CH), (float)(z * CH) };
          k64_vec3_t hi = { lo.x + CH, lo.y + CH, lo.z + CH };
          if (!k64_frustum_aabb(f, lo, hi)) continue;
        }
        if (!eye) {
          k64_geo_draw(l, c->v, c->nq);
          q += c->nq;
        } else {
          // + faces lie on planes org + 1 .. org + CH and face the eye only from above the plane;
          // - faces on org .. org + CH - 1, only from below. Merge adjacent visible groups.
          const float lo[3] = { (float)(x * CH), (float)(y * CH), (float)(z * CH) };
          u32 run = 0, end = 0;
          for (u32 dir = 0; dir < 6; dir++) {
            u32 a = dir >> 1;
            bool vis = dir & 1 ? e[a] < lo[a] + (CH - 1) : e[a] > lo[a] + 1;
            u32 s0 = c->start[dir], s1 = c->start[dir + 1];
            if (!vis || s0 == s1) continue;
            if (s0 != end) {
              if (end > run) k64_geo_draw(l, c->v + run * 4, end - run);
              run = s0;
            }
            end = s1;
            q += s1 - s0;
          }
          if (end > run) k64_geo_draw(l, c->v + run * 4, end - run);
        }
        n++;
      }
  if (quads) *quads = q;
  return n;
}

bool k64_blocks_raycast(const k64_blocks_t *w, k64_vec3_t o, k64_vec3_t d, float max_t, s32 hit[3], s32 prev[3]) {
  // grid walk (Amanatides & Woo): step into whichever cell boundary the ray reaches first
  const float od[3] = { o.x, o.y, o.z }, dd[3] = { d.x, d.y, d.z };
  s32 c[3], step[3];
  float tmax[3], tdel[3];
  for (u32 a = 0; a < 3; a++) {
    c[a] = k64_floori(od[a]);
    if (dd[a] > 0.f) { step[a] = 1; tdel[a] = 1.f / dd[a]; tmax[a] = ((float)c[a] + 1.f - od[a]) * tdel[a]; }
    else if (dd[a] < 0.f) { step[a] = -1; tdel[a] = -1.f / dd[a]; tmax[a] = (od[a] - (float)c[a]) * tdel[a]; }
    else { step[a] = 0; tdel[a] = tmax[a] = 1e30f; }
  }
  s32 p[3] = { c[0], c[1], c[2] };
  for (;;) {
    if (k64_blocks_get(w, c[0], c[1], c[2])) {
      for (u32 a = 0; a < 3; a++) { hit[a] = c[a]; prev[a] = p[a]; }
      return true;
    }
    u32 a = tmax[0] < tmax[1] ? (tmax[0] < tmax[2] ? 0 : 2) : (tmax[1] < tmax[2] ? 1 : 2);
    if (tmax[a] > max_t) return false;
    p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
    c[a] += step[a];
    tmax[a] += tdel[a];
  }
}

void k64_blocks_free(k64_blocks_t *w) {
  for (u32 i = 0; i < w->cx * w->cy * w->cz; i++) {
    k64_free(w->chunks[i].v);
    w->chunks[i] = (k64_blocks_chunk_t){ .dirty = 1 };
  }
}
