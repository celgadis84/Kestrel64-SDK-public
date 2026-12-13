// Demo 45 - RDP triangle timing sweep (docs/RDP-MODES.md, "Triangle timing sweep (demo 45)").
//
// Purpose: measure what the RDP itself spends on small triangles, on real hardware and in the
// emulator, to calibrate the emulator's timing model. No RSP and no CPU in the loop: for every
// cell (config x size) the whole batch of N triangles is built in an RDRAM buffer first, then ONE
// DPC_START/END hands it to the RDP and the CPU only waits for the SYNC_FULL interrupt. Around the
// batch it reads DPC_CLOCK, DPC_PIPEBUSY, DPC_BUFBUSY and DPC_TMEM (deltas) and the CPU count.
//
// Rows (configs): FILL 16bpp; 1-cycle shade (no Z); 1-cycle shade + Z; 1-cycle shade + Z + IM_RD + AA;
// 1-cycle texture (32x32 RGBA16 in TMEM, bilinear, perspective) + Z; 2-cycle shade + Z; 32bpp 1-cycle
// shade + Z. 320x240, Z buffer 16 bpp.
// Columns (sizes), right triangles WxH (W = width of the first line, shrinking to 0, area W*H/2,
// flat top, vertical left edge, so even a 1-line triangle has pixels): zero (3 vertices on one line: command parsed, no scanline), 2x1, 64x1, 2x2, 4x4, 8x8, 16x16,
// 32x32, 64x64, and the thin / wide spans 2x16, 64x16, 2x64.
// Each cell: N triangles (chosen for >= ~20k GCLK), positions spread over the screen on a grid,
// x shifted by 0.25 px steps, Z decreasing per triangle so every pixel passes the Z test.
//
// Output: ISViewer lines "[45] cfg,size,N,clk,pipe,buf,clk_per_tri_x10,clk_per_line_x10,tmem,us"
// and paged tables on screen (L/R or D-pad left/right = page, START = run again).
#include <k64/k64.h>
#include <k64/rdpmode.h>

#ifndef BUILD_ID
#define BUILD_ID "nogit"
#endif

#define W 320
#define H 240
#define BUF_WORDS 24000          // 192 KB: 1000 triangles of 22 words + setup

typedef struct { const char *name, *tag; u64 om, cc; u32 flags; bool bpp32; } cfg_t;
typedef struct { u16 w, h; const char *label; } size_t_;

static const cfg_t cfgs[] = {
  { "FILL 16bpp",                  "FILL",   K64_OM_FILL, 0, 0, false },
  { "1-cycle shade, no Z",         "1C",     K64_OM_1C_OPAQUE, K64_CC_SHADE, K64_TRI_SHADE, false },
  { "1-cycle shade + Z",           "1C+Z",   K64_OM_1C_OPAQUE | K64_OM_ZBUF, K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, false },
  { "1-cycle shade + Z + IM_RD/AA", "1C+Z+AA", K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_IMAGE_READ | K64_OM_ANTIALIAS,
    K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, false },
  { "1-cycle texture + Z",         "1C TEX+Z", K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR,
    K64_CC_TEX_SHADE, K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX, false },
  { "2-cycle shade + Z",           "2C+Z",   K64_OM_2C_FOG_SHADE | K64_OM_ZBUF, K64_CC_2C_SHADE, K64_TRI_SHADE | K64_TRI_Z, false },
  { "32bpp 1-cycle shade + Z",     "32B 1C+Z", K64_OM_1C_OPAQUE | K64_OM_ZBUF, K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, true },
};
#define NCFG ((u32)(sizeof cfgs / sizeof cfgs[0]))

static const size_t_ sizes[] = {
  { 2, 2, "zero" }, { 2, 1, "2x1" }, { 64, 1, "64x1" }, { 2, 2, "2x2" }, { 4, 4, "4x4" }, { 8, 8, "8x8" },
  { 16, 16, "16x16" }, { 32, 32, "32x32" }, { 64, 64, "64x64" }, { 2, 16, "2x16" }, { 64, 16, "64x16" }, { 2, 64, "2x64" },
};
#define NSZ ((u32)(sizeof sizes / sizeof sizes[0]))
#define ZERO_COL 0

typedef struct { u32 n, clk, pipe, buf, tmem, us, lines; } cell_t;
static cell_t res[NCFG][NSZ];
static bool have[NCFG];

static u64 *batch;                       // command buffer (cached KSEG0, written back before each run)
static u16 *zbuf;
static void *fb16, *fb32;
static u16 tex_px[32 * 32] K64_ALIGN(16);
static k64_tex_t tex;

// ---- one DPC run: start, wait for SYNC_FULL, deltas of the counters -------------------------
static void run(const u64 *cmds, u32 words, cell_t *out) {
  k64_dcache_writeback((void *)cmds, words * 8);
  while (DPC_STATUS & (DPC_ST_START_VALID | DPC_ST_CMD_BUSY | DPC_ST_PIPE_BUSY)) {}
  MI_MODE = MI_MODE_CLR_DP;
  u32 c0 = DPC_CLOCK & 0xFFFFFF, p0 = DPC_PIPEBUSY & 0xFFFFFF, b0 = DPC_BUFBUSY & 0xFFFFFF, m0 = DPC_TMEM & 0xFFFFFF;
  u32 t0 = k64_count();
  DPC_START = K64_PHYS(cmds);
  DPC_END = K64_PHYS(cmds) + words * 8;
  while (!(MI_INTR & MI_INTR_DP))
    if (k64_count() - t0 > 2 * K64_COUNT_HZ) k64_panic("45: sync_full never done\nDPC %08x %08x st %04x", (unsigned)DPC_CURRENT, (unsigned)DPC_END, (unsigned)DPC_STATUS);
  u32 t1 = k64_count();
  u32 c1 = DPC_CLOCK & 0xFFFFFF, p1 = DPC_PIPEBUSY & 0xFFFFFF, b1 = DPC_BUFBUSY & 0xFFFFFF, m1 = DPC_TMEM & 0xFFFFFF;
  MI_MODE = MI_MODE_CLR_DP;
  if (out) {
    out->clk = (c1 - c0) & 0xFFFFFF; out->pipe = (p1 - p0) & 0xFFFFFF; out->buf = (b1 - b0) & 0xFFFFFF;
    out->tmem = (m1 - m0) & 0xFFFFFF; out->us = K64_US(t1 - t0);
  }
}

// Clears Z (far) and the colour buffer, untimed.
static void clear_cell(bool bpp32) {
  u64 *c = batch;
  void *fb = bpp32 ? fb32 : fb16;
  u32 siz = bpp32 ? K64_SIZ_32 : K64_SIZ_16;
  *c++ = k64_rdpc_sync_pipe();
  *c++ = k64_rdpc_color_image(K64_FMT_RGBA, K64_SIZ_16, W, K64_PHYS(zbuf));
  *c++ = k64_rdpc_scissor(0, 0, W * 4, H * 4);
  *c++ = k64_rdpc_other_modes(K64_OM_FILL);
  *c++ = k64_rdpc_fill_color(0xFFFCFFFC);
  *c++ = k64_rdpc_fill_rect(0, 0, W * 4 - 4, H * 4 - 4);
  *c++ = k64_rdpc_sync_pipe();
  *c++ = k64_rdpc_color_image(K64_FMT_RGBA, siz, W, K64_PHYS(fb));
  *c++ = k64_rdpc_fill_color(0);
  *c++ = k64_rdpc_fill_rect(0, 0, W * 4 - 4, H * 4 - 4);
  *c++ = k64_rdpc_sync_full();
  run(batch, (u32)(c - batch), NULL);
}

static u32 pick_n(u32 h, bool zero) {
  if (zero) return 1000;
  u32 n = 40000 / (24 * h + 16);
  return n < 32 ? 32 : n > 1000 ? 1000 : n;
}

// Builds the batch of one cell into `batch` (setup + N triangles + SYNC_FULL); returns the words.
static u32 build_cell(const cfg_t *c, u32 w, u32 h, u32 n, bool zero) {
  u64 *p = batch;
  *p++ = k64_rdpc_sync_pipe();
  *p++ = k64_rdpc_color_image(K64_FMT_RGBA, c->bpp32 ? K64_SIZ_32 : K64_SIZ_16, W, K64_PHYS(c->bpp32 ? fb32 : fb16));
  *p++ = k64_rdpc_z_image(K64_PHYS(zbuf));
  *p++ = k64_rdpc_scissor(0, 0, W * 4, H * 4);
  *p++ = k64_rdpc_other_modes(c->om);
  if (c->cc) *p++ = k64_rdpc_combine(c->cc);
  if (c->om == K64_OM_FILL) *p++ = k64_rdpc_fill_color(0xF800F800);
  *p++ = k64_rdpc_sync_pipe();
  u32 cols = (W - 4) / (w + 2), rows = (H - 4) / (h + 2), per = cols * rows;
  k64_rdp_stream_t save = k64_rdp;               // k64_rdp_tri writes through the stream: point it at the batch
  k64_rdp.cur = k64_rdp.sent = p; k64_rdp.lim = k64_rdp.end = batch + BUF_WORDS;
  for (u32 i = 0; i < n; i++) {
    u32 k = i % per;
    float x = 2.f + (float)(k % cols) * (float)(w + 2) + 0.25f * (float)(i & 3);
    float y = 2.f + (float)(k / cols) * (float)(h + 2);
    float z = 0.6f - 0.0005f * (float)i;
    k64_svtx_t a = { x, y, z, 1.f, 255, 0, 0, 255, 0, 0 };
    k64_svtx_t b = { x, y + (float)h, z, 1.f, 0, 255, 0, 255, 0, (float)h };
    k64_svtx_t d = { x + (float)w, y, z, 1.f, 0, 0, 255, 255, (float)w, 0 };
    u64 *start = k64_rdp.cur;
    k64_rdp_tri(c->flags, 0, &a, &d, &b);
    if (zero) {                                  // same command, all three Y equal: no scanline
      u64 y1 = start[0] & 0x3FFF;
      start[0] = (start[0] & ~((0x3FFFull << 32) | (0x3FFFull << 16))) | (y1 << 32) | (y1 << 16);
    }
  }
  p = k64_rdp.cur;
  k64_rdp = save;
  *p++ = k64_rdpc_sync_full();
  return (u32)(p - batch);
}

static void emit_line(u32 ci, u32 si) {
  const cell_t *r = &res[ci][si];
  u32 t10 = r->n ? (u32)((u64)r->clk * 10 / r->n) : 0;
  u32 l10 = r->lines ? (u32)((u64)r->clk * 10 / ((u64)r->n * r->lines)) : 0;
  k64_printf("[45] %s,%s,%u,%u,%u,%u,%u,%u,%u,%u\n", cfgs[ci].tag, sizes[si].label, r->n, r->clk, r->pipe, r->buf, t10, l10, r->tmem, r->us);
}

static void sweep_cfg(u32 ci) {
  const cfg_t *c = &cfgs[ci];
  if (c->flags & K64_TRI_TEX) {                 // texture into TMEM (through the ring), tile 0
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb16, NULL);
    k64_rdp_set_other_modes(c->om);
    k64_rdp_load_tex(0, 0, &tex, K64_TEX_WRAP, K64_TEX_WRAP);
    k64_rdp_wait_idle();
  }
  for (u32 si = 0; si < NSZ; si++) {
    bool zero = si == ZERO_COL;
    u32 h = sizes[si].h;
    u32 n = pick_n(h, zero);
    clear_cell(c->bpp32);
    u32 words = build_cell(c, sizes[si].w, h, n, zero);
    run(batch, words, &res[ci][si]);
    res[ci][si].n = n; res[ci][si].lines = zero ? 0 : h;
    emit_line(ci, si);
  }
  have[ci] = true;
}

// After raw DPC runs: the SDK's tracked RDP state and TMEM residency are stale.
static void forget(void) {
  k64_rmode_forget();
  k64_tex_tmem_forget();
  k64_rdps.color_image = k64_rdps.z_image = 0xFFFFFFFFu;
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = false;
}

static void tex_build(void) {
  for (u32 y = 0; y < 32; y++)
    for (u32 x = 0; x < 32; x++) {
      bool a = ((x >> 2) + (y >> 2)) & 1;
      tex_px[y * 32 + x] = k64_rgba16(a ? 240 : 60, a ? 220 : 120, a ? 200 : 220, 255);
    }
  k64_dcache_writeback(tex_px, sizeof tex_px);
  tex = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16, .line_bytes = 64, .tmem_line = 8,
                     .pixels = tex_px, .levels = 1 };
}

// ---- screen ------------------------------------------------------------------------------
#define BG16 (k64_rgba16(0x10, 0x14, 0x28, 255) * 0x10001u)
#define NPAGE (NCFG + 1)
static const char *const build = BUILD_ID " " __DATE__;     // + the time (hh:mm) where it is printed: 40 columns

static void page_footer(u32 page) {
  k64_text_printf(8, 200, 0xFFE040FF, "page %u/%u", page + 1, NPAGE);
  k64_text_printf(8, 212, 0xFFE040FF, "%s %.5s", build, __TIME__);
  k64_text_printf(8, 224, 0x90B0FFFF, "L/R page  START run again");
}

static void draw_page(u32 page) {
  if (page == 0) {                                // overview: the sizes that matter most
    static const u32 cols[5] = { ZERO_COL, 1, 5, 10, 8 };
    static const char *const lab[5] = { "zero", "2x1", "8x8", "64x16", "64x64" };
    k64_text_printf(8, 8, 0xFFFFFFFF, "45 tri timing, GCLK 62.5 MHz");
    k64_text_printf(80, 22, 0xA0FFA0FF, "clk/tri");
    k64_text_printf(176, 22, 0xFFFFFFFF, "clk/line");
    for (u32 k = 0; k < 5; k++) k64_text_printf(80 + 48 * k, 34, 0xC0C0C0FF, "%s", lab[k]);
    u32 y = 50;
    for (u32 ci = 0; ci < NCFG; ci++, y += 12) {
      k64_text_printf(8, y, 0xFFFFFFFF, "%-8s", cfgs[ci].tag);
      for (u32 k = 0; k < 5; k++) {
        const cell_t *r = &res[ci][cols[k]];
        if (!r->n) continue;
        u32 v10 = k < 2 ? (u32)((u64)r->clk * 10 / r->n) : (u32)((u64)r->clk * 10 / ((u64)r->n * r->lines));
        k64_text_printf(80 + 48 * k, y, k < 2 ? 0xA0FFA0FF : 0xFFFFFFFF, "%u.%u", v10 / 10, v10 % 10);
      }
    }
    k64_text_printf(8, 140, 0xC0C0C0FF, "L/R: one page per config (all sizes)");
    page_footer(0);
    return;
  }
  u32 ci = page - 1;
  k64_text_printf(8, 8, 0xFFFFFFFF, "%s", cfgs[ci].name);
  k64_text_printf(8, 20, 0xC0C0C0FF, "size      N  clk/tri clk/line pi%% bu%%");
  for (u32 si = 0; si < NSZ; si++) {
    const cell_t *r = &res[ci][si];
    u32 y = 34 + 12 * si;
    u32 col = si == ZERO_COL ? 0xA0FFA0FF : (si & 1) ? 0xFFFFFFFF : 0xB8D8FFFF;
    if (!r->n) { k64_text_printf(8, y, col, "%-6s  -", sizes[si].label); continue; }
    u32 t10 = (u32)((u64)r->clk * 10 / r->n);
    u32 pp = r->clk ? (u32)((u64)r->pipe * 100 / r->clk) : 0, bp = r->clk ? (u32)((u64)r->buf * 100 / r->clk) : 0;
    if (r->lines) {
      u32 l10 = (u32)((u64)r->clk * 10 / ((u64)r->n * r->lines));
      k64_text_printf(8, y, col, "%-6s %4u %6u.%u %6u.%u %3u %3u", sizes[si].label, r->n, t10 / 10, t10 % 10, l10 / 10, l10 % 10, pp, bp);
    } else {
      k64_text_printf(8, y, col, "%-6s %4u %6u.%u        - %3u %3u", sizes[si].label, r->n, t10 / 10, t10 % 10, pp, bp);
    }
  }
  page_footer(page);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  fb16 = k64_mem_alloc(K64_ZONE_HEAP, W * H * 2, 64);
  fb32 = k64_mem_alloc(K64_ZONE_HEAP, W * H * 4, 64);
  batch = k64_mem_alloc(K64_ZONE_HEAP, BUF_WORDS * 8, 64);
  tex_build();
  k64_printf("[45] build %s\n", build);
  k64_printf("[45] cfg,size,N,clk,pipe,buf,clk_per_tri_x10,clk_per_line_x10,tmem,us\n");

  u32 page = 0, next_cfg = 0;                     // next_cfg < NCFG: sweep in progress, one row per frame
  bool running = true;
  for (;;) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    if (running) {
      k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
      k64_rdp_clear(BG16, false);
      k64_text_printf(8, 8, 0xFFFFFFFF, "45 tri timing sweep");
      k64_text_printf(8, 24, 0xFFE040FF, "running: config %u/%u", next_cfg + 1, NCFG);
      k64_text_printf(8, 36, 0xC0C0C0FF, "%s", cfgs[next_cfg].name);
      k64_text_printf(8, 224, 0x90B0FFFF, "%s %.5s", build, __TIME__);
      k64_rdp_wait_idle();
      k64_display_show(fb);
      k64_pad_poll_end();
      sweep_cfg(next_cfg);                        // raw DPC runs, after the progress frame is on screen
      forget();
      if (++next_cfg == NCFG) { running = false; page = 0; k64_printf("[45] done\n"); }
      continue;
    }
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_rdp_clear(BG16, false);
    draw_page(page);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    u16 p = k64_pads[0].pressed;
    if (p & (K64_PAD_R | K64_PAD_RIGHT)) page = (page + 1) % NPAGE;
    if (p & (K64_PAD_L | K64_PAD_LEFT)) page = (page + NPAGE - 1) % NPAGE;
    if (p & K64_PAD_START) { running = true; next_cfg = 0; }
  }
}
