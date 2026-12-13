// kestrel64-sdk — megatextures: page cache and quadtree selection (see k64/megatex.h).
#include <k64/megatex.h>
#include <k64/frustum.h>
#include <k64/mem.h>
#include <k64/cpu.h>
#include <k64/debug.h>
#include <k64/pack.h>

enum { SLOT_FREE = 0, SLOT_LOADING = 1, SLOT_RESIDENT = 2 };

static u32 rd32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static u16 rd16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }

// Synchronous read from the page source: the cfg hook, else PI DMA. A hook may fill dst
// through the CPU, so the bytes go back to RDRAM for the RDP.
static bool src_read(const k64_megatex_cfg_t *c, void *dst, u32 addr, u32 len) {
  if (!c->read) {
    k64_pi_read(dst, addr, len);
    return true;
  }
  bool ok = c->read(c->read_ctx, dst, addr, len);
  k64_dcache_writeback(dst, len);
  return ok;
}

// Packed page (n bytes at src, 16-byte aligned) -> dst, written back for the RDP.
static bool unpack_page(k64_megatex_t *mt, u8 *dst, const u8 *src, u32 n) {
  const k64_pack_hdr_t *h = (const k64_pack_hdr_t *)src;
  if (h->fourcc != K64_PACK_FOURCC || h->raw_size != mt->page_bytes || h->packed_size + 16 > n) return false;
  k64_unpack(dst, src);
  k64_dcache_writeback(dst, mt->page_bytes);
  return true;
}

static u32 page_addr(const k64_megatex_t *mt, u32 page) {
  return mt->ptab ? mt->ptab[page] : k64_megatex_page_rom(mt, page);
}

// Synchronous load of one page into slot s: a raw page straight from the source, a packed one
// through the stage buffer and the LZ4 decoder.
static bool load_page(k64_megatex_t *mt, u32 s, u32 page) {
  u8 *dst = mt->mem + s * mt->page_bytes;
  if (!mt->ptab) return src_read(&mt->cfg, dst, k64_megatex_page_rom(mt, page), mt->page_bytes);
  u32 a = mt->ptab[page], n = mt->ptab[page + 1] - a;
  if (n == mt->page_bytes) return src_read(&mt->cfg, dst, a, n);
  if (n > mt->page_bytes || !src_read(&mt->cfg, mt->stage, a, n)) return false;
  return unpack_page(mt, dst, mt->stage, n);
}

// Synchronous load of n pages with consecutive indices (so consecutive bytes in the source):
// one read into the run buffer, then each page copied or unpacked into its slot. ent: n
// (slot, page) pairs, pages ascending. On a source with a high cost per read (the SD card) this
// is what makes neighbouring pages cheap.
static bool load_run(k64_megatex_t *mt, const u32 *ent, u32 n) {
  if (n == 1) return load_page(mt, ent[0], ent[1]);
  u32 a = page_addr(mt, ent[1]), end = mt->ptab ? mt->ptab[ent[(n - 1) * 2 + 1] + 1] : a + n * mt->page_bytes;
  if (end - a > mt->run_bytes || !src_read(&mt->cfg, mt->run, a, end - a)) return false;
  for (u32 i = 0; i < n; i++) {
    u32 page = ent[i * 2 + 1], pa = page_addr(mt, page);
    u32 len = mt->ptab ? mt->ptab[page + 1] - pa : mt->page_bytes;
    u8 *dst = mt->mem + ent[i * 2] * mt->page_bytes;
    const u8 *src = mt->run + (pa - a);
    if (len == mt->page_bytes) {
      __builtin_memcpy(dst, src, len);
      k64_dcache_writeback(dst, len);
      continue;
    }
    if (len > mt->page_bytes) return false;
    if ((u32)src & 15) {                // the decoder reads its header in words: aligned copy
      __builtin_memcpy(mt->stage, src, len);
      src = mt->stage;
    }
    if (!unpack_page(mt, dst, src, len)) return false;
  }
  return true;
}

bool k64_megatex_init(k64_megatex_t *mt, const void *rom_blob, const k64_megatex_cfg_t *cfg) {
  static u8 hdr[64] K64_ALIGN(16);
  u32 rom = (u32)rom_blob;
  if (!src_read(cfg, hdr, rom, sizeof hdr) || rd32(hdr) != 0x4B364D54) return false;  // 'K6MT'
  k64_mem_fill(mt, 0, sizeof *mt);
  mt->cfg = *cfg;
  if (!mt->cfg.dma_budget) mt->cfg.dma_budget = 16 * 1024;
  if (!mt->cfg.max_nodes) mt->cfg.max_nodes = 256;
  if (!mt->cfg.pin_levels) mt->cfg.pin_levels = 2;
  if (mt->cfg.lod_bias <= 0.f) mt->cfg.lod_bias = 1.5f;
  mt->lod = mt->cfg.lod_bias;
  mt->width = rd16(hdr + 4);
  mt->tile = rd16(hdr + 8);
  mt->stored = rd16(hdr + 10);
  mt->fmt = hdr[12]; mt->siz = hdr[13];
  mt->tlut_count = (u16)(hdr[14] * 16);
  mt->levels = hdr[15];
  mt->line_bytes = rd16(hdr + 16);
  mt->pix_bytes = rd32(hdr + 20);
  mt->page_bytes = rd32(hdr + 24);
  mt->npages = rd32(hdr + 28);
  mt->rom = rom + rd32(hdr + 32);
  if (!mt->levels || mt->levels > K64_MEGATEX_LEVELS || rd16(hdr + 6) != mt->width || (mt->page_bytes & 7)) return false;
  if (!mt->tile || mt->npages >= K64_MEGATEX_NONE) return false;   // tile divides; slot_of is u16 with a NONE sentinel
  u32 n0 = mt->width / mt->tile, total = 0;
  for (u32 l = 0; l < mt->levels; l++) {
    mt->tiles[l] = (u16)(n0 >> l ? n0 >> l : 1);
    mt->base[l] = total;
    total += (u32)mt->tiles[l] * mt->tiles[l];
  }
  if (total != mt->npages) return false;
  u32 pin = mt->cfg.pin_levels > mt->levels ? mt->levels : mt->cfg.pin_levels;
  mt->pin_levels = (u8)pin;
  u32 npin = mt->npages - mt->base[mt->levels - pin];
  if (cfg->slots < npin + 8 || cfg->slots >= K64_MEGATEX_NONE) return false;
  mt->nslots = cfg->slots;

  mt->mem = k64_mem_alloc(K64_ZONE_TEX, mt->nslots * mt->page_bytes, 16);
  mt->slot = k64_mem_alloc(K64_ZONE_HEAP, mt->nslots * sizeof *mt->slot, 8);
  mt->tex = k64_mem_alloc(K64_ZONE_HEAP, mt->nslots * sizeof *mt->tex, 8);
  mt->mat = k64_mem_alloc(K64_ZONE_HEAP, mt->nslots * sizeof *mt->mat, 16);
  mt->slot_of = k64_mem_alloc(K64_ZONE_HEAP, mt->npages * sizeof *mt->slot_of, 8);
  mt->nodes = k64_mem_alloc(K64_ZONE_HEAP, mt->cfg.max_nodes * sizeof *mt->nodes, 8);
  mt->req = k64_mem_alloc(K64_ZONE_HEAP, mt->cfg.max_nodes * 2 * sizeof *mt->req, 8);
  mt->cell = k64_mem_alloc(K64_ZONE_HEAP, n0 * n0, 8);
  K64_ASSERT(mt->mem && mt->slot && mt->tex && mt->mat && mt->slot_of && mt->nodes && mt->req && mt->cell);
  if (rd16(hdr + 18) & 2) {             // packed: offset table at data_off, made absolute
    u32 tab = ((mt->npages + 1) * 4 + 7) & ~7u;
    mt->ptab = k64_mem_alloc(K64_ZONE_HEAP, tab, 16);
    mt->stage = k64_mem_alloc(K64_ZONE_HEAP, mt->page_bytes, 16);
    K64_ASSERT(mt->ptab && mt->stage);
    if (!src_read(&mt->cfg, mt->ptab, mt->rom, tab)) return false;
    for (u32 i = 0; i <= mt->npages; i++) mt->ptab[i] += rom;
  }
  if (mt->cfg.read || mt->ptab) {       // synchronous source: runs of pages read at once
    u32 b = mt->cfg.dma_budget > mt->page_bytes ? mt->cfg.dma_budget : mt->page_bytes;
    mt->run_bytes = (b + 15) & ~15u;
    mt->run = k64_mem_alloc(K64_ZONE_HEAP, mt->run_bytes, 16);
    if (!mt->stage) mt->stage = k64_mem_alloc(K64_ZONE_HEAP, mt->page_bytes, 16);
    K64_ASSERT(mt->run && mt->stage);
  }
  k64_mem_fill(mt->slot_of, 0xFFFFFFFFu, (mt->npages * 2 + 3) & ~3u);
  k64_mem_fill(mt->cell, 0, (n0 * n0 + 3) & ~3u);
  u32 flags = mt->cfg.mat_flags & ~(u32)K64_MAT_WRAP;
  for (u32 i = 0; i < mt->nslots; i++) {
    k64_tex_t *t = &mt->tex[i];
    u8 *p = mt->mem + i * mt->page_bytes;
    t->width = t->height = mt->stored;
    t->fmt = mt->fmt; t->siz = mt->siz;
    t->tlut_count = mt->tlut_count;
    t->flags = (rd16(hdr + 18) & 1) ? K64_TEX_BLOCK : 0;   // baker swapped the odd rows
    t->line_bytes = mt->line_bytes;
    t->tmem_line = (u16)(mt->line_bytes / 8);
    t->pixels = p;
    t->tlut = mt->tlut_count ? (const u16 *)(p + ((mt->pix_bytes + 7) & ~7u)) : 0;
    t->levels = 1;
    k64_mat_init(&mt->mat[i], t, flags);
    mt->slot[i].page = 0xFFFFFFFFu;
    mt->slot[i].state = SLOT_FREE;
  }
  k64_piq_init(&mt->q, mt->qreq, K64_MEGATEX_QUEUE);
  // pinned levels: read now, never evicted
  for (u32 pg = mt->base[mt->levels - pin], s = 0; pg < mt->npages; pg++, s++) {
    if (!load_page(mt, s, pg)) return false;
    mt->slot[s].page = pg;
    mt->slot[s].state = SLOT_RESIDENT;
    mt->slot[s].pinned = 1;
    mt->slot_of[pg] = (u16)s;
    mt->st.dma_total += mt->page_bytes;
  }
  mt->st.resident = npin;
  return true;
}

// Marks the pages whose DMA finished resident.
static void retire(k64_megatex_t *mt) {
  u32 done = k64_piq_poll(&mt->q);
  while (mt->retired != done) {
    mt->slot[mt->qslot[mt->retired % K64_MEGATEX_QUEUE]].state = SLOT_RESIDENT;
    mt->retired++;
    mt->st.resident++;
  }
}

u32 k64_megatex_lookup(k64_megatex_t *mt, u32 level, u32 x, u32 y, s16 *s0, s16 *t0, s16 *size) {
  for (u32 k = 0; level + k < mt->levels; k++) {
    u32 l = level + k, px = x >> k, py = y >> k;
    if (px >= mt->tiles[l]) px = mt->tiles[l] - 1u;
    if (py >= mt->tiles[l]) py = mt->tiles[l] - 1u;
    u32 s = k64_megatex_slot_of(mt, k64_megatex_page(mt, l, px, py));
    if (s == K64_MEGATEX_NONE) continue;
    mt->slot[s].last_use = mt->frame;
    // the node is a 1 / 2^k square of the page: s10.5 units, page content = tile texels
    s32 full = (s32)mt->tile * 32, sz = full >> k;
    u32 m = (1u << k) - 1;
    if (sz < 1) sz = 1;
    if (s0) *s0 = (s16)((s32)(x & m) * full >> k);
    if (t0) *t0 = (s16)((s32)(y & m) * full >> k);
    if (size) *size = (s16)sz;
    return s;
  }
  return K64_MEGATEX_NONE;                                          // unreachable: the top is pinned
}

// Records the node's level over the level-0 tiles it covers.
static void fill_cells(k64_megatex_t *mt, u32 level, u32 x, u32 y) {
  u32 n0 = mt->tiles[0], span = 1u << level;
  u32 x0 = x << level, y0 = y << level;
  if (x0 >= n0 || y0 >= n0) return;
  if (x0 + span > n0) span = n0 - x0;
  for (u32 j = 0; j < span && y0 + j < n0; j++) {
    u8 *row = mt->cell + (y0 + j) * n0 + x0;
    for (u32 i = 0; i < span; i++) row[i] = (u8)level;
  }
}

static k64_frustum_t g_fr;

static float box_dist(k64_vec3_t lo, k64_vec3_t hi, k64_vec3_t eye) {
  float dx = lo.x > eye.x ? lo.x - eye.x : eye.x > hi.x ? eye.x - hi.x : 0.f;
  float dy = lo.y > eye.y ? lo.y - eye.y : eye.y > hi.y ? eye.y - hi.y : 0.f;
  float dz = lo.z > eye.z ? lo.z - eye.z : eye.z > hi.z ? eye.z - hi.z : 0.f;
  return k64_sqrtf(dx * dx + dy * dy + dz * dz);
}

// Room left for refining a node: its 4 children plus up to 3 pending siblings per level.
static bool can_refine(const k64_megatex_t *mt) {
  return mt->nnodes + 4 + 3u * mt->levels <= mt->cfg.max_nodes;
}

// Appends node (level, x, y) at distance d bound to its page or the nearest resident ancestor;
// queues its page when missing.
static void emit(k64_megatex_t *mt, u32 level, u32 x, u32 y, float d, u32 surf) {
  if (mt->nnodes >= mt->cfg.max_nodes) return;
  k64_megatex_node_t *nd = &mt->nodes[mt->nnodes++];
  nd->x = (u16)x; nd->y = (u16)y; nd->level = (u8)level;
  nd->dist = (u16)(d > 65535.f ? 65535 : (u32)d);
  nd->surf = (u16)surf;
  u32 page = k64_megatex_page(mt, level, x, y);
  u32 s = k64_megatex_slot_of(mt, page);
  s16 s0 = 0, t0 = 0, sz = (s16)(mt->tile * 32);
  u32 pl = level;
  if (s != K64_MEGATEX_NONE) {
    mt->slot[s].last_use = mt->frame;
  } else {
    s = k64_megatex_lookup(mt, level, x, y, &s0, &t0, &sz);
    for (pl = mt->levels - 1; pl > level && mt->slot[s].page < mt->base[pl]; pl--) {}
    mt->st.fallback++;
    if (mt->slot_of[page] == K64_MEGATEX_NONE) {                    // not already loading
      u32 gap = pl - level;
      u32 near = d >= 1048575.f ? 0 : 1048575u - (u32)d;
      mt->req[mt->nreq * 2] = (gap << 20) | near;
      mt->req[mt->nreq * 2 + 1] = page;
      mt->nreq++;
    }
  }
  nd->slot = (u16)s;
  nd->page_level = (u8)pl;
  nd->s0 = s0; nd->t0 = t0; nd->size = sz;
}

static void visit(k64_megatex_t *mt, u32 level, u32 x, u32 y, k64_vec3_t eye) {
  const k64_megatex_cfg_t *c = &mt->cfg;
  float side = c->texel * (float)((u32)mt->tile << level);
  k64_vec3_t lo = { c->origin.x + side * (float)x, c->y_lo, c->origin.z + side * (float)y };
  k64_vec3_t hi = { lo.x + side, c->y_hi, lo.z + side };
  mt->st.visited++;
  if (!k64_frustum_aabb(&g_fr, lo, hi)) {
    mt->st.culled++;
    fill_cells(mt, level, x, y);
    return;
  }
  float d = box_dist(lo, hi, eye);
  // a texel of this level spans texel * 2^level units, a pixel d / focal: refine while the
  // texel would cover more than lod_bias pixels (and the node budget holds the children)
  float texel = c->texel * (float)(1u << level);
  if (level > 0 && texel * mt->focal > mt->lod * d && (can_refine(mt) || (mt->st.capped++, 0))) {
    u32 cx = x * 2, cy = y * 2, n = mt->tiles[level - 1];
    // near-to-far order by the eye's side of the centre (better early-Z)
    u32 fx = eye.x > lo.x + side * 0.5f, fy = eye.z > lo.z + side * 0.5f;
    for (u32 k = 0; k < 4; k++) {
      u32 qx = cx + ((k & 1) ^ fx), qy = cy + ((k >> 1) ^ fy);
      if (qx < n && qy < n) visit(mt, level - 1, qx, qy, eye);
    }
    return;
  }
  if (mt->nnodes >= c->max_nodes) return;
  fill_cells(mt, level, x, y);
  emit(mt, level, x, y, d, 0);
}

// Surface mode works in the surface's texel space: a world plane p is linear over the
// rectangle (p(s, t) = a + b s + c t) and so is the eye's offset from it, so a node needs
// no world-space box (the VR4300 FPU does not pipeline, so every operation counts).
typedef struct {
  const k64_megatex_surf_t *sf;
  u32 si, ortho;
  float refine2;
  float pa[6], pb[6], pc[6], pab[6], pac[6]; // frustum planes over (s, t), |b|, |c|
  float se, te, h2, ls, lt;                  // eye in (s, t), its squared height, |ds|^2, |dt|^2
  k64_vec3_t eye;
} surf_walk_t;

static void surf_walk_init(surf_walk_t *w, const k64_megatex_surf_t *sf, k64_vec3_t eye, float ls, float lt) {
  w->sf = sf; w->eye = eye; w->ls = ls; w->lt = lt;
  for (int i = 0; i < 6; i++) {
    const float *p = g_fr.p[i];
    w->pa[i] = p[0] * sf->o.x + p[1] * sf->o.y + p[2] * sf->o.z + p[3];
    w->pb[i] = p[0] * sf->ds.x + p[1] * sf->ds.y + p[2] * sf->ds.z;
    w->pc[i] = p[0] * sf->dt.x + p[1] * sf->dt.y + p[2] * sf->dt.z;
    w->pab[i] = __builtin_fabsf(w->pb[i]);
    w->pac[i] = __builtin_fabsf(w->pc[i]);
  }
  // with ds perpendicular to dt the distance to a node is exact in (s, t); otherwise the walk
  // falls back to the world box of the node
  float st = sf->ds.x * sf->dt.x + sf->ds.y * sf->dt.y + sf->ds.z * sf->dt.z;
  w->ortho = st * st <= 1e-8f * ls * lt;
  if (w->ortho) {
    float vx = eye.x - sf->o.x, vy = eye.y - sf->o.y, vz = eye.z - sf->o.z;
    float vs = vx * sf->ds.x + vy * sf->ds.y + vz * sf->ds.z, vt = vx * sf->dt.x + vy * sf->dt.y + vz * sf->dt.z;
    w->se = vs / ls; w->te = vt / lt;
    float h2 = vx * vx + vy * vy + vz * vz - vs * w->se - vt * w->te;
    w->h2 = h2 > 0.f ? h2 : 0.f;
  }
}

// Node (level, x, y) clipped to the surface's rectangle.
static void visit_surf(k64_megatex_t *mt, const surf_walk_t *w, u32 level, u32 x, u32 y, u32 mask) {
  const k64_megatex_surf_t *sf = w->sf;
  float side = (float)((u32)mt->tile << level);
  float a0 = side * (float)x, b0 = side * (float)y, a1 = a0 + side, b1 = b0 + side;
  if (a0 < sf->s0) a0 = sf->s0;
  if (b0 < sf->t0) b0 = sf->t0;
  if (a1 > sf->s1) a1 = sf->s1;
  if (b1 > sf->t1) b1 = sf->t1;
  if (a0 >= a1 || b0 >= b1) return;
  float hs = (a1 - a0) * 0.5f, ht = (b1 - b0) * 0.5f, sc = a0 + hs, tc = b0 + ht;
  mt->st.visited++;
  // frustum: the rectangle's support along each plane (exact, tighter than its world box)
  for (u32 m = mask, i = 0; m; m >>= 1, i++) {
    if (!(m & 1)) continue;
    float d = w->pa[i] + w->pb[i] * sc + w->pc[i] * tc, r = w->pab[i] * hs + w->pac[i] * ht;
    if (d < -r) {
      mt->st.culled++;
      return;
    }
    if (d >= r) mask &= ~(1u << i);
  }
  float d2;
  if (w->ortho) {
    float ds = __builtin_fabsf(w->se - sc) - hs, dt = __builtin_fabsf(w->te - tc) - ht;
    ds = ds > 0.f ? ds : 0.f; dt = dt > 0.f ? dt : 0.f;
    d2 = w->h2 + w->ls * ds * ds + w->lt * dt * dt;
  } else {
    k64_vec3_t c = { sf->o.x + sc * sf->ds.x + tc * sf->dt.x, sf->o.y + sc * sf->ds.y + tc * sf->dt.y,
                     sf->o.z + sc * sf->ds.z + tc * sf->dt.z };
    k64_vec3_t e = { __builtin_fabsf(hs * sf->ds.x) + __builtin_fabsf(ht * sf->dt.x),
                     __builtin_fabsf(hs * sf->ds.y) + __builtin_fabsf(ht * sf->dt.y),
                     __builtin_fabsf(hs * sf->ds.z) + __builtin_fabsf(ht * sf->dt.z) };
    float dx = __builtin_fabsf(w->eye.x - c.x) - e.x, dy = __builtin_fabsf(w->eye.y - c.y) - e.y,
          dz = __builtin_fabsf(w->eye.z - c.z) - e.z;
    dx = dx > 0.f ? dx : 0.f; dy = dy > 0.f ? dy : 0.f; dz = dz > 0.f ? dz : 0.f;
    d2 = dx * dx + dy * dy + dz * dz;
  }
  // same test as visit(), squared (refine2 = (texel0 * focal / lod_bias)^2): the square root
  // only for the emitted nodes
  if (level > 0 && w->refine2 * (float)(1u << (2 * level)) > d2 && (can_refine(mt) || (mt->st.capped++, 0))) {
    for (u32 k = 0; k < 4; k++) visit_surf(mt, w, level - 1, x * 2 + (k & 1), y * 2 + (k >> 1), mask);
    return;
  }
  emit(mt, level, x, y, k64_sqrtf(d2), w->si);
}

// A slot for a new page: a free one, else the least recently used resident page that neither
// this update nor the previous one bound. NONE when every slot is busy.
static u32 alloc_slot(k64_megatex_t *mt) {
  u32 best = K64_MEGATEX_NONE, best_use = 0xFFFFFFFFu;
  for (u32 i = 0; i < mt->nslots; i++) {
    k64_megatex_slot_t *s = &mt->slot[i];
    if (s->state == SLOT_FREE) return i;
    if (s->state == SLOT_RESIDENT && !s->pinned && s->last_use + 1 < mt->frame && s->last_use < best_use) {
      best = i;
      best_use = s->last_use;
    }
  }
  if (best != K64_MEGATEX_NONE) {
    mt->slot_of[mt->slot[best].page] = K64_MEGATEX_NONE;
    mt->slot[best].state = SLOT_FREE;
    mt->st.evictions++;
    mt->st.resident--;
  }
  return best;
}

static void begin_update(k64_megatex_t *mt, const k64_mat4_t *viewproj, float focal_px) {
  mt->frame++;
  retire(mt);
  k64_frustum_from_matrix(&g_fr, viewproj);
  mt->focal = focal_px;
  mt->nnodes = 0;
  mt->nreq = 0;
  mt->st.fallback = mt->st.culled = mt->st.visited = mt->st.capped = 0;
  mt->st.lod = mt->lod;
}

// Adaptive lod_bias (cfg.lod_min > 0), after the update queued its pages: up when the node or
// slot budget fell short, slowly down while both have room.
static void adapt_lod(k64_megatex_t *mt, u32 starved_before) {
  if (mt->cfg.lod_min <= 0.f) return;
  if (mt->st.capped || mt->st.starved != starved_before) {
    mt->lod *= 1.0219014f;                                            // 2^(1/32)
    if (mt->lod > 64.f) mt->lod = 64.f;
  } else if (mt->nnodes * 4 < mt->cfg.max_nodes * 3) {
    mt->lod *= 0.9945994f;                                           // 2^(-1/128)
  }
  if (mt->lod < mt->cfg.lod_min) mt->lod = mt->cfg.lod_min;
}

static void queue_missing(k64_megatex_t *mt);

void k64_megatex_update(k64_megatex_t *mt, const k64_mat4_t *viewproj, k64_vec3_t eye, float focal_px) {
  begin_update(mt, viewproj, focal_px);
  u32 top = mt->levels - 1, n = mt->tiles[top];
  for (u32 y = 0; y < n; y++)
    for (u32 x = 0; x < n; x++) visit(mt, top, x, y, eye);
  u32 sv = mt->st.starved;
  queue_missing(mt);
  adapt_lod(mt, sv);
}

void k64_megatex_update_surfs(k64_megatex_t *mt, const k64_megatex_surf_t *surf, const u16 *order, u32 count,
                              const k64_mat4_t *viewproj, k64_vec3_t eye, float focal_px) {
  begin_update(mt, viewproj, focal_px);
  u32 top = mt->levels - 1, n = mt->tiles[top];
  for (u32 i = 0; i < count; i++) {
    u32 si = order ? order[i] : i;
    const k64_megatex_surf_t *sf = &surf[si];
    // back face: the eye on the far side of the plane through o
    float e = (eye.x - sf->o.x) * sf->n.x + (eye.y - sf->o.y) * sf->n.y + (eye.z - sf->o.z) * sf->n.z;
    if (e < 0.f) continue;
    // world size of a level-0 texel: the longer axis (anisotropic mappings refine on it)
    float ls = sf->ds.x * sf->ds.x + sf->ds.y * sf->ds.y + sf->ds.z * sf->ds.z;
    float lt = sf->dt.x * sf->dt.x + sf->dt.y * sf->dt.y + sf->dt.z * sf->dt.z;
    surf_walk_t w;
    surf_walk_init(&w, sf, eye, ls, lt);
    w.si = si;
    // (texel0 * focal / lod_bias)^2, texel0 = world size of a level-0 texel along the longer axis
    w.refine2 = (ls > lt ? ls : lt) * mt->focal * mt->focal / (mt->lod * mt->lod);
    // start at the finest level whose single node holds the whole rectangle: the levels above
    // would only shrink to that node (same node count, coarser page)
    u32 x0 = (u32)sf->s0, y0 = (u32)sf->t0, x1 = (u32)(sf->s1 - 0.001f), y1 = (u32)(sf->t1 - 0.001f);
    u32 l = top;
    while (l > 0) {
      u32 sh = 0, side = (u32)mt->tile << (l - 1);
      while ((1u << sh) < side) sh++;
      if ((x0 >> sh) != (x1 >> sh) || (y0 >> sh) != (y1 >> sh)) break;
      l--;
    }
    if (l < top) {
      u32 sh = 0, side = (u32)mt->tile << l;
      while ((1u << sh) < side) sh++;
      visit_surf(mt, &w, l, x0 >> sh, y0 >> sh, 0x3Fu);
      continue;
    }
    for (u32 y = 0; y < n; y++)
      for (u32 x = 0; x < n; x++) visit_surf(mt, &w, top, x, y, 0x3Fu);
  }
  u32 sv = mt->st.starved;
  queue_missing(mt);
  adapt_lod(mt, sv);
}

static void queue_missing(k64_megatex_t *mt) {
  mt->st.nodes = mt->nnodes;
  mt->st.requests = mt->nreq;

  // most wanted first: the largest gap between wanted and shown level, then the nearest. Every
  // pass of the loop below issues one page or stops, and the budget caps the pages, so only
  // the first `want` of a stable sort are kept (in place: entry i is read before any write
  // reaches it).
  u32 *r = mt->req;
  u32 want = mt->cfg.dma_budget / mt->page_bytes, m = 0;
  if (want < 1) want = 1;
  for (u32 i = 0; i < mt->nreq; i++) {
    u32 k = r[i * 2], p = r[i * 2 + 1], j = m;
    if (m == want) {
      if (r[(m - 1) * 2] >= k) continue;
      j = m - 1;                                                     // drops the last kept
    } else {
      m++;
    }
    for (; j > 0 && r[(j - 1) * 2] < k; j--) { r[j * 2] = r[(j - 1) * 2]; r[j * 2 + 1] = r[(j - 1) * 2 + 1]; }
    r[j * 2] = k; r[j * 2 + 1] = p;
  }
  bool sync = mt->cfg.read || mt->ptab;
  u32 bytes = 0, issued = 0;
  for (u32 i = 0; i < m; i++) {
    if (issued && bytes + mt->page_bytes > mt->cfg.dma_budget) break;
    retire(mt);                         // qslot entries of done tickets are reused below
    if (k64_piq_pending(&mt->q) >= K64_MEGATEX_QUEUE) break;
    u32 s = alloc_slot(mt);
    if (s == K64_MEGATEX_NONE) { mt->st.starved++; break; }
    u32 page = r[i * 2 + 1];
    mt->slot[s].page = page;
    mt->slot[s].state = SLOT_LOADING;
    mt->slot[s].last_use = mt->frame;
    mt->slot_of[page] = (u16)s;
    bytes += mt->page_bytes;
    issued++;
    if (sync) {                         // synchronous source: read below, as runs
      r[(issued - 1) * 2] = s;          // (slot, page) over entries already consumed
      r[(issued - 1) * 2 + 1] = page;
      continue;
    }
    u32 t = k64_piq_push(&mt->q, mt->mem + s * mt->page_bytes, k64_megatex_page_rom(mt, page), mt->page_bytes);
    K64_ASSERT(t != K64_PIQ_FULL);
    mt->qslot[t % K64_MEGATEX_QUEUE] = (u16)s;
  }
  mt->st.reads = sync ? 0 : issued;
  if (sync) {
    // pages ascending, then one read per run of consecutive pages (within the run buffer):
    // resident now, or freed again on an error
    for (u32 i = 1; i < issued; i++)
      for (u32 j = i; j > 0 && r[(j - 1) * 2 + 1] > r[j * 2 + 1]; j--) {
        u32 s0 = r[j * 2], p0 = r[j * 2 + 1];
        r[j * 2] = r[(j - 1) * 2]; r[j * 2 + 1] = r[(j - 1) * 2 + 1];
        r[(j - 1) * 2] = s0; r[(j - 1) * 2 + 1] = p0;
      }
    for (u32 i = 0, n; i < issued; i += n) {
      u32 a = page_addr(mt, r[i * 2 + 1]);
      for (n = 1; i + n < issued && r[(i + n) * 2 + 1] == r[(i + n - 1) * 2 + 1] + 1 &&
                  page_addr(mt, r[(i + n) * 2 + 1] + 1) - a <= mt->run_bytes; n++) {}
      bool ok = load_run(mt, r + i * 2, n);
      mt->st.reads++;
      for (u32 k = 0; k < n; k++) {
        u32 s = r[(i + k) * 2], page = r[(i + k) * 2 + 1];
        if (ok) {
          mt->slot[s].state = SLOT_RESIDENT;
          mt->st.resident++;
        } else {
          mt->slot[s].state = SLOT_FREE;
          mt->slot[s].page = 0xFFFFFFFFu;
          mt->slot_of[page] = K64_MEGATEX_NONE;
          mt->st.read_errors++;
        }
      }
    }
  }
  mt->st.issued = issued;
  mt->st.dma_bytes = bytes;
  mt->st.dma_total += bytes;
  mt->st.loading = k64_piq_pending(&mt->q);
}

void k64_megatex_poll(k64_megatex_t *mt) {
  retire(mt);
  mt->st.loading = k64_piq_pending(&mt->q);
}

void k64_megatex_flush(k64_megatex_t *mt) {
  k64_piq_flush(&mt->q);
  retire(mt);
  mt->st.loading = 0;
}

void k64_megatex_drop(k64_megatex_t *mt) {
  for (u32 i = 0; i < mt->nslots; i++) {
    k64_megatex_slot_t *s = &mt->slot[i];
    if (s->state != SLOT_RESIDENT || s->pinned) continue;
    mt->slot_of[s->page] = K64_MEGATEX_NONE;
    s->state = SLOT_FREE;
    mt->st.resident--;
  }
}
