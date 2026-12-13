// Demo 68 — megatexture terrain: one 2048x2048 unique ground texture streamed from ROM
// (k64/megatex.h, docs/MEGATEX.md).
//
// gen_terrain.py makes the ground (procedural, hill shading baked in) and its height map; the
// build bakes the image as a CI4 page pyramid (32x32 texels + gutter, 824 bytes a page, 7 levels,
// 5461 pages, 4.3 MB in ROM). Each frame k64_megatex_update picks the quadtree nodes for the
// camera and queues the missing pages; every node is a 4x4-quad height-map patch (25 vertices,
// 32 triangles) textured with its page, or with a sub-square of the nearest resident ancestor
// while its own page streams in. Edges against a coarser neighbour are bent onto its edge (no
// cracks). The camera flies a loop over the map; A pauses, B tints nodes by level, Z drops every
// page (watch the refill).
//
// Self-test: format, pinned pages, convergence over the magenta marker at the centre (top-down
// view: all pages resident, slots match ROM, the cell map matches the nodes, the rendered
// centre is magenta and a corner is not), then four teleports across the map (fallback pages
// while streaming, DMA per update within budget, evictions, no starved update).
#include <k64/k64.h>
#include <k64/megatex.h>

extern u8 ground[];                     // ROM: page pyramid (PI address)
extern const u8 hmap[];                 // 257 x 257 s16 heights, one per 8 texels

#define W 320
#define H 240
#define HN 257                          // height samples per side
#define TEXEL 12.f                      // world units per level-0 texel
#define ORG (-12288.f)                  // world x / z of texel 0
#define FOV (60.f * K64_PI / 180.f)
#define ZNEAR 100.f
#define ZFAR 14000.f
#define FOG0 6000
#define FOG1 14000
#define SKY_R 150
#define SKY_G 180
#define SKY_B 215
#define SLOTS 320
#define MAXN 256
#define PV 5                            // vertices per patch side (near nodes)
#define PVF 3                           // far nodes (level >= LFAR): 3 x 3, vertices twice as sparse
#define LFAR 1

static k64_megatex_t mt;
static k64_viewport_t vp K64_ALIGN(16);
// Two of each: the CPU records frame N+1 while the RCP draws frame N.
static k64_mtxfx_t mtx[2] K64_ALIGN(16);
static u64 list_buf[2][MAXN * 22 + 64] K64_ALIGN(16);
static k64_vtx_t vbuf[2][MAXN * PV * PV] K64_ALIGN(16);
static k64_kgfx_list_t lists[2];
static k64_mat4_t proj;
static bool tint;

static const u8 level_tint[8][3] = {
  { 255, 255, 255 }, { 255, 160, 160 }, { 160, 255, 160 }, { 160, 160, 255 },
  { 255, 255, 140 }, { 255, 140, 255 }, { 140, 255, 255 }, { 200, 200, 200 },
};

static s32 hsample(int x, int z) {
  const s16 *h = (const s16 *)hmap;
  x = x < 0 ? 0 : x >= HN ? HN - 1 : x;
  z = z < 0 ? 0 : z >= HN ? HN - 1 : z;
  return h[z * HN + x];
}

// Height at sample (x, z) on an edge whose neighbour has vertices every 2^sh samples along `along_x`.
static s32 hedge(int x, int z, int sh, bool along_x) {
  int step = 1 << sh, p = along_x ? x : z, p0 = p >> sh << sh, f = p - p0;   // p >= 0
  if (!f) return hsample(x, z);
  s32 a = along_x ? hsample(p0, z) : hsample(x, p0), b = along_x ? hsample(p0 + step, z) : hsample(x, p0 + step);
  return a + (b - a) * f / step;
}

// Vertex spacing of a node's patch, as a power of two in height samples: 5 x 5 vertices every
// 2^level samples, or (level >= LFAR) 3 x 3 every 2^(level+1). Far nodes are a few pixels per
// quad: a quarter of the triangles there, and the RDP pays a span per triangle and scanline.
// Increasing with the level, so a finer neighbour still bends its edge onto a coarser one.
static int geo_level(u32 level) { return (int)level + (level >= LFAR); }

// The patch of one node: PV x PV (PVF x PVF far) vertices every 2^geo_level height samples,
// edges bent onto coarser neighbours. Interior heights straight from the map (samples 0..256 need no clamp), the edge
// rows / columns through hedge only against a coarser neighbour; positions, colour and texture
// coordinates per row / column, written as whole words.
static void build_patch(k64_vtx_t *v, const k64_megatex_node_t *n) {
  u32 L = n->level, span = 1u << L;                    // level-0 tiles per side
  int tx = n->x << L, ty = n->y << L;                  // first level-0 tile
  int G = geo_level(L), pv = G == (int)L ? PV : PVF;
  int step = 1 << G;                                   // height samples per vertex
  int sx0 = tx * 4, sz0 = ty * 4;                      // a level-0 tile = 4 samples
  int half = (int)span / 2;
  u32 nl = k64_megatex_level_at(&mt, tx - 1, ty + half), nr = k64_megatex_level_at(&mt, tx + (int)span, ty + half);
  u32 nt = k64_megatex_level_at(&mt, tx + half, ty - 1), nb = k64_megatex_level_at(&mt, tx + half, ty + (int)span);
  if (tx == 0) nl = L;
  if (ty == 0) nt = L;
  int gl = geo_level(nl), gr = geo_level(nr), gt = geo_level(nt), gb = geo_level(nb);
  const u8 *c = tint ? level_tint[n->page_level & 7] : level_tint[0];
  const u32 rgba = (u32)c[0] << 24 | (u32)c[1] << 16 | (u32)c[2] << 8 | 255;
  const s16 *hm = (const s16 *)hmap;
  s32 h[PV][PV];
  for (int j = 0; j < pv; j++) {
    const s16 *row = hm + (sz0 + j * step) * HN + sx0;
    for (int i = 0; i < pv; i++) h[j][i] = row[i * step];
  }
  if (gl > G) for (int j = 0; j < pv; j++) h[j][0] = hedge(sx0, sz0 + j * step, gl, false);
  if (gr > G) for (int j = 0; j < pv; j++) h[j][pv - 1] = hedge(sx0 + (pv - 1) * step, sz0 + j * step, gr, false);
  // top / bottom rows: the corners keep a left / right bend (same precedence as one test per vertex)
  if (gt > G)
    for (int i = (gl > G); i < pv - (gr > G); i++) h[0][i] = hedge(sx0 + i * step, sz0, gt, true);
  if (gb > G)
    for (int i = (gl > G); i < pv - (gr > G); i++) h[pv - 1][i] = hedge(sx0 + i * step, sz0 + (pv - 1) * step, gb, true);
  s32 xs[PV], st[PV];
  for (int i = 0; i < pv; i++) {
    xs[i] = (s32)ORG + 96 * (sx0 + i * step);           // a sample = 8 texels = 96 units
    st[i] = n->size * i / (pv - 1);
  }
  for (int j = 0; j < pv; j++) {
    s32 z = (s32)ORG + 96 * (sz0 + j * step);
    s16 t = (s16)(n->t0 + st[j]);
    for (int i = 0; i < pv; i++) {
      u32 *o = (u32 *)&v[j * pv + i];                   // x y | z norm | rgba | s t
      o[0] = (u32)(u16)xs[i] << 16 | (u16)h[j][i];
      o[1] = (u32)(u16)z << 16;
      o[2] = rgba;
      o[3] = (u32)(u16)(n->s0 + st[i]) << 16 | (u16)t;
    }
  }
}

static void camera(k64_vec3_t eye, k64_vec3_t at, k64_vec3_t up, k64_mat4_t *viewproj) {
  k64_mat4_t view;
  k64_mat4_lookat(&view, eye, at, up);
  k64_mat4_mul(viewproj, &proj, &view);
}

// Records list `b` for the nodes of the last update. CPU only (no RDP commands), so it may
// run while the RCP still draws the other list.
static void record(u32 b, const k64_mat4_t *viewproj) {
  // The list starts from unknown TMEM / mode state: the other list may still be running and
  // the CPU clears the frame between the two.
  k64_tex_tmem_forget();
  k64_rmode_forget();
  k64_vtx_t *vb = vbuf[b];
  k64_mtx_to_fixed(&mtx[b], viewproj);
  k64_dcache_writeback(&mtx[b], sizeof mtx[b]);
  for (u32 i = 0; i < mt.nnodes; i++) build_patch(&vb[i * PV * PV], &mt.nodes[i]);
  k64_dcache_writeback(vb, mt.nnodes * PV * PV * sizeof *vb);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf[b], K64_ARRAY_LEN(list_buf[b]));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_mtx(&l, &mtx[b]);
  k64_kgfx_fog(&l, FOG0, FOG1);
  // The TRI2 of a patch are the same for every node of a size: recorded once, copied per node.
  #define NTRIS ((PV - 1) * (PV - 1))
  #define NTRISF ((PVF - 1) * (PVF - 1))
  static u64 tris[NTRIS + 1], trisf[NTRISF + 1];   // +1: the builder keeps the last word for its terminator
  if (!tris[0]) {
    k64_kgfx_list_t t;
    k64_kgfx_begin(&t, tris, NTRIS + 1);
    for (u32 j = 0; j < PV - 1; j++)
      for (u32 q = 0; q < PV - 1; q++) {
        u32 a = j * PV + q, b = a + 1, c = a + PV, d = c + 1;
        k64_kgfx_tri2(&t, a, c, b, b, c, d);
      }
    k64_kgfx_begin(&t, trisf, NTRISF + 1);
    for (u32 j = 0; j < PVF - 1; j++)
      for (u32 q = 0; q < PVF - 1; q++) {
        u32 a = j * PVF + q, b = a + 1, c = a + PVF, d = c + 1;
        k64_kgfx_tri2(&t, a, c, b, b, c, d);
      }
  }
  u32 bound = K64_MEGATEX_NONE;
  for (u32 i = 0; i < mt.nnodes; i++) {
    const k64_megatex_node_t *n = &mt.nodes[i];
    if (n->slot != bound) { k64_megatex_bind_after(&l, &mt, n, bound); bound = n->slot; }
    bool far = geo_level(n->level) != (int)n->level;
    u32 nv = far ? PVF * PVF : PV * PV, nt = far ? NTRISF : NTRIS;
    const u64 *tt = far ? trisf : tris;
    k64_kgfx_vtx(&l, &vb[i * PV * PV], nv, 0);
    K64_ASSERT(l.cur + nt <= l.end);
    u64 *o = l.cur;
    for (u32 k = 0; k < nt; k++) o[k] = tt[k];
    l.cur = o + nt;
  }
  k64_kgfx_end(&l);
  lists[b] = l;
}

// Clears the frame and starts list `b` on the RSP.
static void submit(const k64_surface_t *fb, u16 *zbuf, u32 b) {
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
  k64_rdp_clear(k64_fill_color(SKY_R, SKY_G, SKY_B), true);
  k64_rdp_set_fog_color(((u32)SKY_R << 24) | ((u32)SKY_G << 16) | ((u32)SKY_B << 8) | 255);
  k64_kgfx_run(&lists[b]);
}

static void draw(const k64_surface_t *fb, u16 *zbuf, const k64_mat4_t *viewproj) {
  record(0, viewproj);
  submit(fb, zbuf, 0);
}

// Waits for the RSP while feeding the page queue; returns the kgfx status.
static u32 wait_rsp(void) {
  while (!k64_rsp_wait(256)) k64_megatex_poll(&mt);
  u32 st = k64_kgfx_wait();
  k64_tex_tmem_forget();
  k64_rmode_forget();
  return st;
}

// ---- self-test --------------------------------------------------------------------------
static u32 fails, checks;

static void expect(bool ok, const char *what, u32 a, u32 b) {
  checks++;
  if (!ok) { fails++; k64_printf("[68] FAIL %s (%u, %u)\n", what, a, b); }
}

static void pixel(const k64_surface_t *fb, int x, int y, int *r, int *g, int *b) {
  u16 v = ((const u16 *)fb->pixels)[y * fb->width + x];
  *r = ((v >> 11) & 31) * 8; *g = ((v >> 6) & 31) * 8; *b = ((v >> 1) & 31) * 8;
}

// Updates (flushing the DMA each time) until no page is missing; checks the per-update limits.
static u32 converge(const k64_mat4_t *viewproj, k64_vec3_t eye, bool *saw_fallback) {
  float focal = k64_megatex_focal(FOV, H);
  u32 budget = mt.cfg.dma_budget > mt.page_bytes ? mt.cfg.dma_budget : mt.page_bytes;
  for (u32 it = 0; it < 64; it++) {
    k64_megatex_update(&mt, viewproj, eye, focal);
    if (mt.st.fallback && saw_fallback) *saw_fallback = true;
    if (mt.st.dma_bytes > budget) expect(false, "dma per update over budget", mt.st.dma_bytes, budget);
    if (mt.st.resident > mt.nslots) expect(false, "resident over slots", mt.st.resident, mt.nslots);
    for (u32 i = 0; i < mt.nnodes; i++) {
      const k64_megatex_node_t *n = &mt.nodes[i];
      if (n->slot >= mt.nslots || mt.slot[n->slot].state != 2 || n->page_level < n->level) {
        expect(false, "node bound to a missing page", i, n->slot);
        break;
      }
    }
    if (!mt.st.requests) return it + 1;
    k64_megatex_flush(&mt);
    // after the flush: no slot left loading, the resident count matches the slots
    u32 nst[3] = { 0, 0, 0 };
    for (u32 i = 0; i < mt.nslots; i++) nst[mt.slot[i].state]++;
    if (nst[1] || nst[2] != mt.st.resident) {
      expect(false, "slot states after flush", nst[1], nst[2]);
      return 0;
    }
  }
  return 0;
}

static void self_test(u16 *zbuf) {
  static u8 tmp[2048] K64_ALIGN(16);
  expect(mt.width == 2048 && mt.tile == 32 && mt.stored == 33, "format", mt.width, mt.tile);
  expect(mt.levels == 7 && mt.npages == 5461, "pyramid", mt.levels, mt.npages);
  expect(mt.page_bytes == 824 && mt.tlut_count == 16, "ci4 page", mt.page_bytes, mt.tlut_count);
  expect(mt.st.resident == 5, "pinned pages", mt.st.resident, 5);

  // top-down over the marker (plateau at height 360): every page resident, level 0 in the middle
  k64_mat4_t vpm;
  k64_vec3_t eye = { 0.f, 1060.f, 0.f };
  camera(eye, (k64_vec3_t){ 0.f, 360.f, 0.f }, (k64_vec3_t){ 0.f, 0.f, -1.f }, &vpm);
  u32 it = converge(&vpm, eye, 0);
  k64_printf("[68] marker view: converged in %u updates, %u nodes, %u resident\n", it, mt.st.nodes, mt.st.resident);
  expect(it > 1, "convergence", it, 0);
  bool exact = true, centre0 = false, cells = true;
  for (u32 i = 0; i < mt.nnodes; i++) {
    const k64_megatex_node_t *n = &mt.nodes[i];
    if (n->page_level != n->level || n->size != 32 * 32 || n->s0 || n->t0) exact = false;
    u32 x0 = (u32)n->x << n->level, y0 = (u32)n->y << n->level, span = 1u << n->level;
    if (n->level == 0 && n->x >= 31 && n->x <= 32 && n->y >= 31 && n->y <= 32) centre0 = true;
    for (u32 y = y0; y < y0 + span; y++)
      for (u32 x = x0; x < x0 + span; x++)
        if (k64_megatex_level_at(&mt, (int)x, (int)y) != n->level) cells = false;
  }
  expect(exact, "every node shows its own page", 0, 0);
  expect(centre0, "level 0 under the eye", 0, 0);
  expect(cells, "cell map matches the nodes", 0, 0);
  // slot contents = ROM
  u32 cmp = 0, bad = 0;
  for (u32 s = 0; s < mt.nslots && cmp < 24; s++) {
    if (mt.slot[s].state != 2) continue;
    k64_pi_read(tmp, k64_megatex_page_rom(&mt, mt.slot[s].page), mt.page_bytes);
    const u8 *p = mt.mem + s * mt.page_bytes;
    for (u32 i = 0; i < mt.page_bytes; i++)
      if (p[i] != tmp[i]) { bad++; break; }
    cmp++;
  }
  expect(cmp >= 8 && !bad, "slots match ROM", cmp, bad);
  // the picture: magenta marker in the middle, terrain in the corner
  const k64_surface_t *fb = k64_display_acquire();
  draw(fb, zbuf, &vpm);
  u32 st = wait_rsp();
  expect(!st, "kgfx status", st, 0);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  int r, g, b;
  pixel(fb, W / 2, H / 2, &r, &g, &b);
  expect(r > 200 && g < 60 && b > 200, "centre pixel magenta", (u32)(r << 16 | g << 8 | b), 0xF800F8);
  pixel(fb, 6, 6, &r, &g, &b);
  expect(!(r > 200 && g < 60 && b > 200) && !(r == SKY_R / 8 * 8 && g == SKY_G / 8 * 8), "corner pixel terrain",
         (u32)(r << 16 | g << 8 | b), 0);
  k64_display_show(fb);

  // teleports: drop everything but the pinned levels, then stream four far views back in
  k64_megatex_drop(&mt);
  expect(mt.st.resident == 5, "drop keeps the pinned pages", mt.st.resident, 5);
  static const float spots[4][2] = { { -7000.f, -7000.f }, { 7000.f, -6000.f }, { 6500.f, 7000.f }, { -6000.f, 6500.f } };
  bool fallback = false;
  u32 total = 0;
  for (u32 k = 0; k < 4; k++) {
    eye = (k64_vec3_t){ spots[k][0], 2200.f, spots[k][1] };
    camera(eye, (k64_vec3_t){ spots[k][0] * 0.4f, 300.f, spots[k][1] * 0.4f }, (k64_vec3_t){ 0.f, 1.f, 0.f }, &vpm);
    u32 n = converge(&vpm, eye, &fallback);
    expect(n > 0, "teleport converges", k, n);
    total += n;
  }
  k64_printf("[68] teleports: %u updates, %u evictions, %u KB read in all\n", total, mt.st.evictions,
             (u32)(mt.st.dma_total / 1024));
  expect(fallback, "coarser pages stand in while streaming", 0, 0);
  expect(mt.st.evictions > 0, "evictions", mt.st.evictions, 0);
  expect(!mt.st.starved, "no starved update", mt.st.starved, 0);
  k64_printf("[68] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 3 });   // triple: a frame that misses a field does not wait for the next vblank
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, ZNEAR, ZFAR);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_mat4_perspective(&proj, FOV, (float)W / H, ZNEAR, ZFAR);

  bool ok = k64_megatex_init(&mt, ground, &(k64_megatex_cfg_t){
      .slots = SLOTS, .dma_budget = 16 * 1024, .max_nodes = MAXN, .pin_levels = 2, .lod_bias = 1.5f,
      .origin = { ORG, 0.f, ORG }, .texel = TEXEL, .y_lo = -10.f, .y_hi = 1700.f,
      .mat_flags = K64_MAT_UNLIT | K64_MAT_FOG });
  K64_ASSERT(ok);
  k64_printf("[68] megatex %ux%u tile %u: %u levels, %u pages x %u B, %u slots = %u KB RDRAM\n", mt.width, mt.width,
             mt.tile, mt.levels, mt.npages, mt.page_bytes, mt.nslots, mt.nslots * mt.page_bytes / 1024);
  self_test(zbuf);

  float focal = k64_megatex_focal(FOV, H), t = 0.f;
  bool paused = false, want_drop = false;
  const k64_surface_t *fb = NULL;       // frame on the RCP, NULL when none
  u32 cur = 0;                          // buffer set recorded next
  u32 cpu_us = 0, rsp_us = 0, upd_us = 0, frame_us = 0, last = k64_count();
  u32 acc_dma = 0, acc_frames = 0, acc_us = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    if (!paused) t += 1.f / 60.f;
    // flight: a loop around the map with a slow figure-of-eight drift, nose down
    float a = t * 0.07f;
    k64_vec3_t eye = { 7000.f * k64_cosf(a) + 1500.f * k64_sinf(a * 2.3f), 0.f, 6000.f * k64_sinf(a) };
    k64_vec3_t ahead = { -7000.f * k64_sinf(a) + 3450.f * k64_cosf(a * 2.3f), 0.f, 6000.f * k64_cosf(a) };
    float len = k64_sqrtf(ahead.x * ahead.x + ahead.z * ahead.z);
    eye.y = 1900.f + 300.f * k64_sinf(t * 0.21f);
    k64_vec3_t at = { eye.x + ahead.x / len * 3000.f, 500.f, eye.z + ahead.z / len * 3000.f };
    k64_mat4_t vpm;
    camera(eye, at, (k64_vec3_t){ 0.f, 1.f, 0.f }, &vpm);
    // Frame N+1 is updated and recorded while the RCP still draws frame N (megatex never
    // evicts a page the previous update bound), then N is finished and shown, N+1 started.
    if (want_drop) {                    // freed slots must not be bound by a frame in flight
      if (fb) { wait_rsp(); k64_rdp_wait_idle(); k64_display_show(fb); fb = NULL; }
      k64_megatex_drop(&mt);
      want_drop = false;
    }
    u32 tu = k64_count();
    k64_megatex_update(&mt, &vpm, eye, focal);
    upd_us = K64_US(k64_count() - tu);
    record(cur, &vpm);
    u32 t1 = k64_count();
    cpu_us = K64_US(t1 - t0);
    const k64_megatex_stats_t *s = &mt.st;
    if (fb) {
      u32 st = wait_rsp();
      rsp_us = K64_US(k64_count() - t1);
      if (st) k64_printf("[68] kgfx status %x\n", st);
      k64_text_printf(8, 8, 0xFFFFFFFF, "68 megatex %s%s", fails ? "FAIL" : "PASS", tint ? "  level tint" : "");
      k64_text_printf(8, 196, 0xFFE040FF, "nodes %3u fb %3u res %3u/%u ld %2u", s->nodes, s->fallback, s->resident,
                      mt.nslots, s->loading);
      k64_text_printf(8, 208, 0xFFE040FF, "req %3u dma %2u pg %5u B evict %u", s->requests, s->issued, s->dma_bytes,
                      s->evictions);
      k64_text_printf(8, 220, 0xFFE040FF, "upd %4u cpu %5u wait %5u us %2u fps", upd_us, cpu_us, rsp_us,
                      frame_us ? 1000000u / frame_us : 0);
      k64_rdp_wait_idle();
      k64_display_show(fb);
    }
    fb = k64_display_acquire();
    submit(fb, zbuf, cur);
    cur ^= 1;
    k64_pad_poll_end();
    if (pad->pressed & K64_PAD_A) paused = !paused;
    if (pad->pressed & K64_PAD_B) tint = !tint;
    if (pad->pressed & K64_PAD_Z) want_drop = true;
    u32 now = k64_count();
    frame_us = K64_US(now - last);
    last = now;
    acc_dma += s->dma_bytes; acc_us += frame_us; acc_frames++;
    if ((frame & 63) == 63) {
      k64_printf("[68] frame %u nodes %u fallback %u resident %u requests %u dma %u B/frame evictions %u update %u us cpu %u us wait %u us "
                 "%u fps\n", frame, s->nodes, s->fallback, s->resident, s->requests, acc_dma / acc_frames, s->evictions,
                 upd_us, cpu_us, rsp_us, acc_us ? acc_frames * 1000000u / acc_us : 0);
      acc_dma = acc_us = acc_frames = 0;
    }
  }
}
