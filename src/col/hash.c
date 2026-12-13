// kestrel64-sdk — dynamic spatial hash (see k64/col/hash.h).
#include <k64/col/hash.h>
#include <k64/debug.h>

u32 k64_hash_mem_size(u16 nbucket, u16 cap) {
  return 4u + (u32)cap * (sizeof(k64_vec3_t) + sizeof(float) + 4u + 2u + 2u) + (u32)nbucket * 2u;
}

void k64_hash_init(k64_hash_t *h, float cell, u16 nbucket, u16 cap, void *mem) {
  K64_ASSERT(nbucket && (nbucket & (nbucket - 1)) == 0 && cell > 0.f);
  h->cell = cell;
  h->inv_cell = 1.f / cell;
  h->nbucket = nbucket;
  h->cap = cap;
  u8 *p = (u8 *)(((uintptr_t)mem + 3u) & ~(uintptr_t)3u);
  h->pos = (k64_vec3_t *)p; p += (u32)cap * sizeof(k64_vec3_t);
  h->rad = (float *)p;      p += (u32)cap * sizeof(float);
  h->key = (u32 *)p;        p += (u32)cap * 4u;
  h->head = (u16 *)p;       p += (u32)nbucket * 2u;
  h->next = (u16 *)p;       p += (u32)cap * 2u;
  h->id = (u16 *)p;
  k64_hash_clear(h);
}

void k64_hash_clear(k64_hash_t *h) {
  for (u32 i = 0; i < h->nbucket; i++) h->head[i] = K64_HASH_NONE;
  h->n = 0;
}

// Cell key (x, z packed as two 16-bit halves) and its bucket.
static u32 key_of(const k64_hash_t *h, k64_vec3_t p) {
  return ((u32)k64_floori(p.x * h->inv_cell) & 0xFFFFu) | ((u32)k64_floori(p.z * h->inv_cell) << 16);
}

static u32 bucket(const k64_hash_t *h, u32 key) { return ((key * 2654435761u) >> 16) & (u32)(h->nbucket - 1); }

static u32 key_add(u32 key, s32 dx, s32 dz) {
  return ((key + (u32)dx) & 0xFFFFu) | ((key & 0xFFFF0000u) + ((u32)dz << 16));
}

bool k64_hash_insert(k64_hash_t *h, u16 id, k64_vec3_t pos, float radius) {
  if (h->n >= h->cap) return false;
  u16 e = h->n++;
  u32 k = key_of(h, pos), b = bucket(h, k);
  h->pos[e] = pos;
  h->rad[e] = radius;
  h->key[e] = k;
  h->id[e] = id;
  h->next[e] = h->head[b];
  h->head[b] = e;
  return true;
}

static bool touch(k64_vec3_t a, float ra, k64_vec3_t b, float rb) {
  float dx = a.x - b.x, dz = a.z - b.z, r = ra + rb;
  return dx * dx + dz * dz < r * r;
}

u32 k64_hash_query(const k64_hash_t *h, k64_vec3_t pos, float radius, u16 skip, u16 *out, u32 max) {
  u32 k0 = key_of(h, pos), n = 0;
  for (s32 dz = -1; dz <= 1; dz++)
    for (s32 dx = -1; dx <= 1; dx++) {
      u32 k = key_add(k0, dx, dz);
      for (u16 e = h->head[bucket(h, k)]; e != K64_HASH_NONE; e = h->next[e]) {
        if (h->key[e] != k || h->id[e] == skip || !touch(pos, radius, h->pos[e], h->rad[e])) continue;
        if (n < max) out[n++] = h->id[e];
      }
    }
  return n;
}

u32 k64_hash_pairs(const k64_hash_t *h, k64_hash_pair_fn fn, void *user) {
  // half neighbourhood: own cell (later entries only) + 4 cells ahead, so each pair comes once
  static const s8 off[5][2] = { { 0, 0 }, { 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 } };
  u32 pairs = 0;
  for (u16 e = 0; e < h->n; e++) {
    k64_vec3_t p = h->pos[e];
    float r = h->rad[e];
    for (u32 o = 0; o < 5; o++) {
      u32 k = key_add(h->key[e], off[o][0], off[o][1]);
      for (u16 f = h->head[bucket(h, k)]; f != K64_HASH_NONE; f = h->next[f]) {
        if (h->key[f] != k || (o == 0 && f <= e) || !touch(p, r, h->pos[f], h->rad[f])) continue;
        fn(user, h->id[e], h->id[f]);
        pairs++;
      }
    }
  }
  return pairs;
}

u32 k64_hash_cross(const k64_hash_t *a, const k64_hash_t *b, k64_hash_pair_fn fn, void *user) {
  K64_ASSERT(a->cell == b->cell);
  u32 pairs = 0;
  for (u16 e = 0; e < b->n; e++) {
    k64_vec3_t p = b->pos[e];
    float r = b->rad[e];
    for (s32 dz = -1; dz <= 1; dz++)
      for (s32 dx = -1; dx <= 1; dx++) {
        u32 k = key_add(b->key[e], dx, dz);
        for (u16 f = a->head[bucket(a, k)]; f != K64_HASH_NONE; f = a->next[f]) {
          if (a->key[f] != k || !touch(p, r, a->pos[f], a->rad[f])) continue;
          fn(user, a->id[f], b->id[e]);
          pairs++;
        }
      }
  }
  return pairs;
}
