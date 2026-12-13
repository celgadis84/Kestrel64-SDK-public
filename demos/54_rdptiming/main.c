// Demo 54 - RDP timing for calibration (docs/RDP-MODES.md, "RDP timing ROM (demo 54)").
//
// Replaces the 45_tritiming numbers for calibration: several batch sizes per cell (slope +
// intercept instead of one N), separate height and width sweeps, repeats, DPC_STATUS per batch,
// and the CSV written to the flashcart SD (RDPTIME.CSV) so nothing is transcribed from photos.
//
// Every batch is built in RDRAM by the CPU and handed to the RDP with ONE DPC_START/END; the CPU
// only waits for the SYNC_FULL interrupt and reads DPC_CLOCK (and PIPEBUSY / BUFBUSY / TMEM)
// before and after. A batch is: setup (sync pipe, colour + Z image, scissor, modes) + N
// primitives + SYNC_FULL. N = 0 gives the base cost of the setup + SYNC_FULL. The colour and Z
// buffers are cleared (untimed) before every batch, so every batch draws the same pixels.
//
// Configs (tags as in the 45 / emulator CSV): FILL (rectangles only: FILL triangles hang the RDP
// on HW), 1C, 1C+Z, 1C+Z+AA, 1C TEX+Z, 2C TEX+Z, 2C+Z, 32B 1C+Z (triangles), TEXRECT 1C and COPY
// (texture rectangles, 32x32 RGBA16 in TMEM, wrapped), then a sweep of the other modes (AA /
// coverage destinations, Z modes, blending, dither, texture sampling and formats CI4 / CI8 / I8 /
// IA16 / RGBA32, 2-cycle combos, 32 bpp, rectangles in 1/2-cycle and COPY variants): 61 configs,
// ~40k rows. Triangles only in 1/2-cycle (FILL / COPY triangles hang the RDP on HW); the result
// page shows 13 configs per page, L / R to turn it. 320x240, Z 16 bpp. Everything but 32B is
// drawn into the framebuffer that is shown next; 32B draws into an offscreen 32 bpp buffer.
// Triangles are right triangles WxH (first line W wide, shrinking to 0, vertical left edge, x
// shifted by 0.25 px steps, Z decreasing so every pixel passes); rectangles are WxH.
// Cells (W,H): height sweep H = 1..64 at W = 2, 16, 64 and width sweep W = 2..128 at H = 1, 16,
// 64 (33 distinct cells). Per cell: N = 0, n, 2n, 3n (n for ~20k clk), 5 repeats, interleaved.
//
// Output, one row per batch: build,config,prim,W,H,N,rep,clk_delta,dpc_status_pre,
// dpc_status_post,clk_per_prim,pipe_delta,buf_delta,tmem_delta,cpu_us
// to RDPTIME.CSV (root of the SD, when there is one) and to ISViewer prefixed "T54,". Final line
// "T54,END,<rows>,<sd state>". The screen shows progress, then per config the intercept and the
// slope (clk per primitive, medians) of a few cells. START runs it again.
#include <k64/k64.h>
#include <k64/rdpmode.h>
#include <k64/sd.h>

#ifndef BUILD_ID
#define BUILD_ID "nogit"
#endif

#define W 320
#define H 240
#define BUF_WORDS 24000          // 192 KB: 900 triangles of 22 words + setup
#define NMAX 300
#define REPS 5
#define NLEV 4

enum { PRIM_TRI, PRIM_RECT, PRIM_TEXRECT };
static const char *const prim_name[3] = { "tri", "rect", "texrect" };

// tex: texture loaded into TMEM tile 0 before the cell (TX_*), 0 = none.
enum { TX_NONE, TX_RGBA16, TX_CI4, TX_CI8, TX_I8, TX_IA16, TX_RGBA32, TX_COUNT };
typedef struct { const char *name, *tag; u64 om, cc; u32 flags; u8 prim; bool bpp32; u8 tex; } cfg_t;

// Shorthands for the mode sweep below.
#define OPA    K64_OM_1C_OPAQUE
#define ZB     K64_OM_ZBUF
#define ZC     K64_OM_Z_COMPARE
#define AA     K64_OM_ANTIALIAS
#define RD     K64_OM_IMAGE_READ
#define ACS    K64_OM_ALPHA_CVG_SEL
#define TXF    (K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR)
#define DITH(n) ((OPA & ~K64_OM_RGB_DITHER(3)) | K64_OM_RGB_DITHER(n))
#define T_S    (K64_TRI_SHADE | K64_TRI_Z)
#define T_ST   (K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX)
#define T_N    K64_TRI_SHADE                        // no Z coefficients
// 2-cycle: cycle 0 passes the pixel, cycle 1 blends pixel * a + mem * (1 - a)
#define OM_2C_XLU (K64_OM_BASE | K64_OM_CYCLE_2 | K64_OM_FORCE_BLEND | RD | \
                   K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA))

// Triangles only in 1- and 2-cycle: FILL / COPY triangles hang the RDP on HW, so FILL and COPY
// are measured with rectangles. Decal (Z mode 3) against the far Z buffer fails the compare: it
// measures the walk with nothing written.
static const cfg_t cfgs[] = {
  { "FILL 16bpp rects",            "FILL",     K64_OM_FILL, 0, 0, PRIM_RECT, false, false },
  { "1-cycle shade, no Z",         "1C",       K64_OM_1C_OPAQUE, K64_CC_SHADE, K64_TRI_SHADE, PRIM_TRI, false, false },
  { "1-cycle shade + Z",           "1C+Z",     K64_OM_1C_OPAQUE | K64_OM_ZBUF, K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, PRIM_TRI, false, false },
  { "1-cycle shade + Z + IM_RD/AA", "1C+Z+AA", K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_IMAGE_READ | K64_OM_ANTIALIAS,
    K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, PRIM_TRI, false, false },
  { "1-cycle shade + Z + AA, no IM_RD", "1C+Z+RA", K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_ANTIALIAS,
    K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, PRIM_TRI, false, false },
  { "1-cycle shade + Z compare only", "1C+ZC", K64_OM_1C_OPAQUE | K64_OM_Z_COMPARE,
    K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, PRIM_TRI, false, false },
  { "1-cycle shade + Z update only", "1C+ZU",  K64_OM_1C_OPAQUE | K64_OM_Z_UPDATE,
    K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, PRIM_TRI, false, false },
  { "1-cycle texture + Z",        "1C TEX+Z", K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR,
    K64_CC_TEX_SHADE, K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX, PRIM_TRI, false, true },
  { "2-cycle texture + Z",         "2C TEX+Z", K64_OM_2C_TEX | K64_OM_ZBUF, K64_CC_2C_TEX_SHADE,
    K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX, PRIM_TRI, false, true },
  { "2-cycle shade + Z",           "2C+Z",     K64_OM_2C_FOG_SHADE | K64_OM_ZBUF, K64_CC_2C_SHADE, K64_TRI_SHADE | K64_TRI_Z, PRIM_TRI, false, false },
  { "32bpp 1-cycle shade + Z",     "32B 1C+Z", K64_OM_1C_OPAQUE | K64_OM_ZBUF, K64_CC_SHADE, K64_TRI_SHADE | K64_TRI_Z, PRIM_TRI, true, false },
  { "1-cycle texrect, point",      "TEXRECT 1C", K64_OM_1C_OPAQUE, K64_CC_TEX, 0, PRIM_TEXRECT, false, true },
  { "COPY texrect",                "COPY",     K64_OM_COPY, 0, 0, PRIM_TEXRECT, false, true },
  // ---- mode sweep (second HW pass) ----
  // AA / coverage destinations (a typical game's surfaces: AA_ZB_OPA = AA+ZB+RD+ACS clamp, RA = no RD)
  { "AA ZB opa surf (IM_RD, ACS)", "ZB AA OPA", OPA | ZB | AA | RD | ACS, K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "RA ZB opa surf (ACS)",        "ZB RA OPA", OPA | ZB | AA | ACS, K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "AA ZB cvg wrap",              "AA WRAP",   OPA | ZB | AA | RD | K64_OM_CVG_DEST(1), K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "AA ZB cvg full (zap)",        "AA ZAP",    OPA | ZB | AA | RD | K64_OM_CVG_DEST(2), K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "AA ZB cvg save",              "AA SAVE",   OPA | ZB | AA | RD | K64_OM_CVG_DEST(3), K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "AA ZB color on cvg",          "AA CLRCVG", OPA | ZB | AA | RD | K64_OM_CVG_DEST(1) | K64_OM_COLOR_ON_CVG, K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "AA no Z (IM_RD)",             "1C AA",     OPA | AA | RD, K64_CC_SHADE, T_N, PRIM_TRI, false, 0 },
  { "RA no Z",                     "1C RA",     OPA | AA, K64_CC_SHADE, T_N, PRIM_TRI, false, 0 },
  // Z modes
  { "AA ZB interpenetrating",      "Z INTER",   OPA | ZB | AA | RD | ACS | K64_OM_Z_MODE(1), K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "Z transparent, blend",        "Z XLU",     K64_OM_1C_XLU | ZC | K64_OM_Z_MODE(2), K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "AA Z transparent, blend",     "Z XLU AA",  K64_OM_1C_XLU | ZC | AA | K64_OM_CVG_DEST(1) | K64_OM_COLOR_ON_CVG | K64_OM_Z_MODE(2),
    K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "Z decal (fails vs far Z)",    "Z DECAL",   OPA | ZC | K64_OM_Z_MODE(3), K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "AA Z decal (fails vs far Z)", "Z DEC AA",  OPA | ZC | AA | RD | ACS | K64_OM_CVG_DEST(1) | K64_OM_Z_MODE(3), K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "Z from prim depth",           "Z PRIM",    OPA | ZB | K64_OM_Z_SOURCE_PRIM, K64_CC_SHADE, K64_TRI_SHADE, PRIM_TRI, false, 0 },
  // blending without Z
  { "1-cycle blend, no Z",         "1C XLU",    K64_OM_1C_XLU, K64_CC_SHADE, T_N, PRIM_TRI, false, 0 },
  { "1-cycle force blend + Z",     "FORCE BL",  OPA | ZB | K64_OM_FORCE_BLEND, K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "2-cycle blend + Z",           "2C XLU+Z",  OM_2C_XLU | ZC | K64_OM_Z_MODE(2), K64_CC_2C_SHADE, T_S, PRIM_TRI, false, 0 },
  { "2-cycle blend, no Z",         "2C XLU",    OM_2C_XLU, K64_CC_2C_SHADE, T_N, PRIM_TRI, false, 0 },
  // dither
  { "Z, RGB dither magic square",  "DITH MAG",  DITH(0) | ZB, K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "Z, RGB dither bayer",         "DITH BAY",  DITH(1) | ZB, K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  { "Z, RGB dither noise",         "DITH NOI",  DITH(2) | ZB, K64_CC_SHADE, T_S, PRIM_TRI, false, 0 },
  // texture sampling / formats (1-cycle, Z)
  { "tex point sample + Z",        "TEX POINT", OPA | ZB | K64_OM_PERSP_TEX, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_RGBA16 },
  { "tex bilinear, no persp + Z",  "TEX NOPER", OPA | ZB | K64_OM_SAMPLE_BILINEAR, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_RGBA16 },
  { "tex bilinear mid texel + Z",  "TEX MID",   OPA | ZB | TXF | K64_OM_MID_TEXEL, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_RGBA16 },
  { "tex alpha compare + Z",       "TEX ACMP",  OPA | ZB | TXF | K64_OM_ALPHA_COMPARE, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_RGBA16 },
  { "tex edge (AA cvg x alpha)",   "TEX EDGE",  OPA | ZB | TXF | AA | RD | ACS | K64_OM_CVG_X_ALPHA, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_RGBA16 },
  { "tex CI4 TLUT + Z",            "TEX CI4",   OPA | ZB | TXF | K64_OM_TLUT, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_CI4 },
  { "tex CI8 TLUT + Z",            "TEX CI8",   OPA | ZB | TXF | K64_OM_TLUT, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_CI8 },
  { "tex I8 + Z",                  "TEX I8",    OPA | ZB | TXF, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_I8 },
  { "tex IA16 + Z",                "TEX IA16",  OPA | ZB | TXF, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_IA16 },
  { "tex RGBA32 + Z",              "TEX RGBA32", OPA | ZB | TXF, K64_CC_TEX_SHADE, T_ST, PRIM_TRI, false, TX_RGBA32 },
  { "tex 1C, no Z",                "TEX NOZ",   OPA | TXF, K64_CC_TEX_SHADE, K64_TRI_SHADE | K64_TRI_TEX, PRIM_TRI, false, TX_RGBA16 },
  // 2-cycle combos
  { "2-cycle tex + AA ZB (IM_RD)", "2C TEX AA", K64_OM_2C_TEX | ZB | AA | RD | ACS, K64_CC_2C_TEX_SHADE, T_ST, PRIM_TRI, false, TX_RGBA16 },
  { "2-cycle tex + RA ZB",         "2C TEX RA", K64_OM_2C_TEX | ZB | AA | ACS, K64_CC_2C_TEX_SHADE, T_ST, PRIM_TRI, false, TX_RGBA16 },
  { "2-cycle fog + AA ZB",         "2C FOG AA", K64_OM_2C_FOG_SHADE | ZB | AA | RD | ACS, K64_CC_2C_SHADE, T_S, PRIM_TRI, false, 0 },
  { "2-cycle tex, no Z",           "2C TEX",    K64_OM_2C_TEX, K64_CC_2C_TEX_SHADE, K64_TRI_SHADE | K64_TRI_TEX, PRIM_TRI, false, TX_RGBA16 },
  // 32 bpp colour buffer
  { "32bpp AA ZB (IM_RD)",         "32B AA",    OPA | ZB | AA | RD | ACS, K64_CC_SHADE, T_S, PRIM_TRI, true, 0 },
  { "32bpp blend + Z",             "32B XLU",   K64_OM_1C_XLU | ZC | K64_OM_Z_MODE(2), K64_CC_SHADE, T_S, PRIM_TRI, true, 0 },
  { "32bpp 1-cycle, no Z",         "32B 1C",    OPA, K64_CC_SHADE, T_N, PRIM_TRI, true, 0 },
  // rectangles
  { "FILL 32bpp rects",            "FILL 32B",  K64_OM_FILL, 0, 0, PRIM_RECT, true, 0 },
  { "1-cycle rect, prim colour",   "RECT 1C",   OPA, K64_CC_PRIM, 0, PRIM_RECT, false, 0 },
  { "1-cycle rect blend",          "RECT XLU",  K64_OM_1C_XLU, K64_CC_PRIM, 0, PRIM_RECT, false, 0 },
  { "1-cycle texrect bilinear",    "TXR BILIN", OPA | K64_OM_SAMPLE_BILINEAR, K64_CC_TEX, 0, PRIM_TEXRECT, false, TX_RGBA16 },
  { "2-cycle texrect",             "TXR 2C",    K64_OM_2C_TEX & ~K64_OM_PERSP_TEX, K64_CC_2C_TEX_SHADE, 0, PRIM_TEXRECT, false, TX_RGBA16 },
  { "1-cycle texrect blend",       "TXR XLU",   K64_OM_1C_XLU, K64_CC_TEX, 0, PRIM_TEXRECT, false, TX_RGBA16 },
  { "1-cycle texrect CI8",         "TXR CI8",   OPA | K64_OM_TLUT, K64_CC_TEX, 0, PRIM_TEXRECT, false, TX_CI8 },
  { "COPY texrect alpha compare",  "COPY ACMP", K64_OM_COPY_ALPHA, 0, 0, PRIM_TEXRECT, false, TX_RGBA16 },
  { "COPY texrect CI8",            "COPY CI8",  K64_OM_COPY | K64_OM_TLUT, 0, 0, PRIM_TEXRECT, false, TX_CI8 },
};
#define NCFG ((u32)(sizeof cfgs / sizeof cfgs[0]))

// ---- cells: height sweep at W = 2/16/64, width sweep at H = 1/16/64, duplicates dropped ------
typedef struct { u16 w, h; } cell_t;
static cell_t cells[64];
static u32 ncell;

static void add_cell(u32 w, u32 h) {
  for (u32 i = 0; i < ncell; i++) if (cells[i].w == w && cells[i].h == h) return;
  cells[ncell++] = (cell_t){ (u16)w, (u16)h };
}

static void cells_build(void) {
  static const u16 fixw[3] = { 2, 16, 64 }, fixh[3] = { 1, 16, 64 };
  for (u32 k = 0; k < 3; k++)
    for (u32 h = 1; h <= 64; h <<= 1) add_cell(fixw[k], h);
  for (u32 k = 0; k < 3; k++)
    for (u32 w = 2; w <= 128; w <<= 1) add_cell(w, fixh[k]);
}

// Medians per (config, cell, N level) for the result page.
#define MAXCFG 72
_Static_assert(sizeof cfgs / sizeof cfgs[0] <= MAXCFG, "54: too many configs");
static u32 med[MAXCFG][64][NLEV], nval[MAXCFG][64];

#define CYCLE(om) ((om) & K64_OM_CYCLE_FILL)

static u64 *batch, *clrbuf;              // command buffers (cached KSEG0, written back before each run)
static u16 *zbuf;
static void *fb32;
static u16 tex_px[32 * 32] K64_ALIGN(16);
static u32 tex_px32[32 * 32] K64_ALIGN(16);
static u8 tex_ci4[32 * 16] K64_ALIGN(16), tex_ci8[32 * 32] K64_ALIGN(16), tex_i8[32 * 32] K64_ALIGN(16);
static u16 tex_ia16[32 * 32] K64_ALIGN(16), tex_tlut[256] K64_ALIGN(16);
static k64_tex_t texs[TX_COUNT];

// ---- CSV: RAM buffer, flushed to the SD file -----------------------------------------------
static FIL csv_file;
static bool sd_ok, csv_open;
static const char *sd_state = "no SD";
static char csv_buf[48 * 1024];
static u32 csv_len, rows;
static const char *const build = BUILD_ID;

static void csv_flush(void) {
  if (csv_open && csv_len) {
    UINT wr = 0;
    if (f_write(&csv_file, csv_buf, csv_len, &wr) != FR_OK || wr != csv_len) { csv_open = false; sd_state = "write error"; f_close(&csv_file); }
    else f_sync(&csv_file);
  }
  csv_len = 0;
}

// One line to ISViewer ("T54," + line) and to the CSV buffer.
static void out_line(const char *line) {
  k64_printf("T54,%s\n", line);
  u32 n = (u32)__builtin_strlen(line);
  if (csv_len + n + 2 > sizeof csv_buf) csv_flush();
  __builtin_memcpy(csv_buf + csv_len, line, n);
  csv_len += n;
  csv_buf[csv_len++] = '\r'; csv_buf[csv_len++] = '\n';
}

static void csv_start(void) {
  sd_ok = k64_sd_init();
  if (!sd_ok) { sd_state = k64_sd_error(); return; }
  if (f_open(&csv_file, "RDPTIME.CSV", FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) { sd_state = "open error"; return; }
  csv_open = true; sd_state = "SD ok";
}

static void csv_end(void) {
  csv_flush();
  if (csv_open) { f_close(&csv_file); csv_open = false; sd_state = "RDPTIME.CSV written"; }
}

// ---- one DPC run: start, wait for SYNC_FULL, deltas of the counters -------------------------
typedef struct { u32 clk, pipe, buf, tmem, us, st0, st1; } meas_t;

static void run(const u64 *cmds, u32 words, meas_t *out) {
  k64_dcache_writeback((void *)cmds, words * 8);
  while (DPC_STATUS & (DPC_ST_START_VALID | DPC_ST_CMD_BUSY | DPC_ST_PIPE_BUSY)) {}
  MI_MODE = MI_MODE_CLR_DP;
  u32 st0 = DPC_STATUS & 0x7FF;
  u32 c0 = DPC_CLOCK & 0xFFFFFF, p0 = DPC_PIPEBUSY & 0xFFFFFF, b0 = DPC_BUFBUSY & 0xFFFFFF, m0 = DPC_TMEM & 0xFFFFFF;
  u32 t0 = k64_count();
  DPC_START = K64_PHYS(cmds);
  DPC_END = K64_PHYS(cmds) + words * 8;
  while (!(MI_INTR & MI_INTR_DP))
    if (k64_count() - t0 > 2 * K64_COUNT_HZ) k64_panic("54: sync_full never done\nDPC %08x %08x st %04x", (unsigned)DPC_CURRENT, (unsigned)DPC_END, (unsigned)DPC_STATUS);
  u32 t1 = k64_count();
  u32 c1 = DPC_CLOCK & 0xFFFFFF, p1 = DPC_PIPEBUSY & 0xFFFFFF, b1 = DPC_BUFBUSY & 0xFFFFFF, m1 = DPC_TMEM & 0xFFFFFF;
  u32 st1 = DPC_STATUS & 0x7FF;
  MI_MODE = MI_MODE_CLR_DP;
  if (out) {
    out->clk = (c1 - c0) & 0xFFFFFF; out->pipe = (p1 - p0) & 0xFFFFFF; out->buf = (b1 - b0) & 0xFFFFFF;
    out->tmem = (m1 - m0) & 0xFFFFFF; out->us = K64_US(t1 - t0); out->st0 = st0; out->st1 = st1;
  }
}

// FILL rectangle (pixels, inclusive end) into a command list.
static u64 *fill_band(u64 *c, u32 color, u32 x0, u32 y0, u32 x1, u32 y1) {
  *c++ = k64_rdpc_fill_color(color);
  *c++ = k64_rdpc_fill_rect(x0 * 4, y0 * 4, x1 * 4, y1 * 4);
  return c;
}

// Clears Z (far) and the colour buffer, untimed.
static void clear_cell(void *fb, bool bpp32) {
  u64 *c = clrbuf;
  *c++ = k64_rdpc_sync_pipe();
  *c++ = k64_rdpc_color_image(K64_FMT_RGBA, K64_SIZ_16, W, K64_PHYS(zbuf));
  *c++ = k64_rdpc_scissor(0, 0, W * 4, H * 4);
  *c++ = k64_rdpc_other_modes(K64_OM_FILL);
  c = fill_band(c, 0xFFFCFFFC, 0, 0, W - 1, H - 1);
  *c++ = k64_rdpc_sync_pipe();
  *c++ = k64_rdpc_color_image(K64_FMT_RGBA, bpp32 ? K64_SIZ_32 : K64_SIZ_16, W, K64_PHYS(fb));
  c = fill_band(c, 0, 0, 0, W - 1, H - 1);
  *c++ = k64_rdpc_sync_full();
  run(clrbuf, (u32)(c - clrbuf), NULL);
}

static u32 pick_n(const cfg_t *c, u32 w, u32 h) {
  u32 cost = c->prim == PRIM_TRI ? h * (w / 2 + 8) + 24 : h * (w / 4 + 4) + 16;   // rough clk guess
  u32 n = 20000 / cost;
  return n < 8 ? 8 : n > NMAX ? NMAX : n;
}

// Builds setup + `n` primitives of one cell into `batch`; off[i] = word index of primitive i
// (off[n] = end). A batch of N primitives is run by putting SYNC_FULL at off[N].
static u32 off[3 * NMAX + 1];

static void build_cell(const cfg_t *c, void *fb, u32 w, u32 h, u32 n) {
  u64 *p = batch;
  *p++ = k64_rdpc_sync_pipe();
  *p++ = k64_rdpc_color_image(K64_FMT_RGBA, c->bpp32 ? K64_SIZ_32 : K64_SIZ_16, W, K64_PHYS(fb));
  *p++ = k64_rdpc_z_image(K64_PHYS(zbuf));
  *p++ = k64_rdpc_scissor(0, 0, W * 4, H * 4);
  *p++ = k64_rdpc_other_modes(c->om);
  if (c->cc) *p++ = k64_rdpc_combine(c->cc);
  if (CYCLE(c->om) == K64_OM_CYCLE_FILL) *p++ = k64_rdpc_fill_color(0xF800F800);
  *p++ = k64_rdpc_prim_color(0x80C0F0C0, 0, 0);       // RECT 1C / XLU colour
  *p++ = k64_rdpc_prim_depth(0x1000, 0);              // Z PRIM: nearer than the cleared Z
  *p++ = k64_rdpc_sync_pipe();
  u32 cols = (W - 4) / (w + 2), rows_ = (H - 4) / (h + 2), per = cols * rows_;
  if (c->prim == PRIM_TRI) {
    k64_rdp_stream_t save = k64_rdp;             // k64_rdp_tri writes through the stream: point it at the batch
    k64_rdp.cur = k64_rdp.sent = p; k64_rdp.lim = k64_rdp.end = batch + BUF_WORDS;
    for (u32 i = 0; i < n; i++) {
      u32 k = i % per;
      float x = 2.f + (float)(k % cols) * (float)(w + 2) + 0.25f * (float)(i & 3);
      float y = 2.f + (float)(k / cols) * (float)(h + 2);
      float z = 0.6f - 0.0005f * (float)i;
      k64_svtx_t a = { x, y, z, 1.f, 255, 0, 0, 255, 0, 0 };
      k64_svtx_t b = { x, y + (float)h, z, 1.f, 0, 255, 0, 255, 0, (float)h };
      k64_svtx_t d = { x + (float)w, y, z, 1.f, 0, 0, 255, 255, (float)w, 0 };
      off[i] = (u32)(k64_rdp.cur - batch);
      k64_rdp_tri(c->flags, 0, &a, &d, &b);
    }
    p = k64_rdp.cur;
    k64_rdp = save;
  } else {
    bool copy = CYCLE(c->om) == K64_OM_CYCLE_COPY;
    bool cf = copy || CYCLE(c->om) == K64_OM_CYCLE_FILL;      // inclusive end in FILL / COPY
    for (u32 i = 0; i < n; i++) {
      u32 k = i % per;
      u32 x = 2 + (k % cols) * (w + 2), y = 2 + (k / cols) * (h + 2);
      u32 x1 = (x + w) * 4 - (cf ? 4 : 0), y1 = (y + h) * 4 - (cf ? 4 : 0);
      off[i] = (u32)(p - batch);
      if (c->prim == PRIM_RECT) {
        *p++ = k64_rdpc_fill_rect(x * 4, y * 4, x1, y1);
      } else {
        *p++ = k64_rdpc_tex_rect0(0, x * 4, y * 4, x1, y1);
        *p++ = k64_rdpc_tex_rect1(0, 0, copy ? 4 << 10 : 1 << 10, 1 << 10);
      }
    }
  }
  off[n] = (u32)(p - batch);
}

static u32 median5(u32 *v) {
  for (u32 i = 1; i < REPS; i++)
    for (u32 j = i; j > 0 && v[j - 1] > v[j]; j--) { u32 t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
  return v[REPS / 2];
}

// All runs of one cell: N = 0, n, 2n, 3n, REPS times, interleaved.
static void run_cell(u32 ci, u32 cell, void *fb16) {
  const cfg_t *c = &cfgs[ci];
  u32 w = cells[cell].w, h = cells[cell].h, n = pick_n(c, w, h);
  void *fb = c->bpp32 ? fb32 : fb16;
  build_cell(c, fb, w, h, 3 * n);
  u32 clk[NLEV][REPS];
  char line[160];
  for (u32 r = 0; r < REPS; r++)
    for (u32 l = 0; l < NLEV; l++) {
      u32 nn = l * n, at = off[nn];
      u64 keep = batch[at];
      batch[at] = k64_rdpc_sync_full();
      clear_cell(fb, c->bpp32);
      meas_t m;
      run(batch, at + 1, &m);
      batch[at] = keep;
      clk[l][r] = m.clk;
      u32 p10 = nn ? (u32)((u64)m.clk * 10 / nn) : 0;
      k64_snprintf(line, sizeof line, "%s,%s,%s,%u,%u,%u,%u,%u,%03x,%03x,%u.%u,%u,%u,%u,%u", build, c->tag, prim_name[c->prim],
               (unsigned)w, (unsigned)h, (unsigned)nn, (unsigned)r, (unsigned)m.clk, (unsigned)m.st0, (unsigned)m.st1,
               (unsigned)(p10 / 10), (unsigned)(p10 % 10), (unsigned)m.pipe, (unsigned)m.buf, (unsigned)m.tmem, (unsigned)m.us);
      out_line(line);
      rows++;
    }
  for (u32 l = 0; l < NLEV; l++) med[ci][cell][l] = median5(clk[l]);
  nval[ci][cell] = n;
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
  for (u32 y = 0; y < 32; y++)
    for (u32 x = 0; x < 32; x++) {
      u32 a = ((x >> 2) + (y >> 2)) & 1, i = y * 32 + x, v = (x * 7 + y * 3) & 255;
      tex_px32[i] = a ? 0xF0DCC8FF : 0x3C78DCFF;
      tex_ci8[i] = (u8)v;
      tex_i8[i] = a ? 230 : 70;
      tex_ia16[i] = a ? 0xE6FF : 0x46FF;
      if (!(x & 1)) tex_ci4[i >> 1] = (u8)(((v & 15) << 4) | ((v + 5) & 15));
    }
  for (u32 i = 0; i < 256; i++) tex_tlut[i] = k64_rgba16(i, 255 - i, (i * 3) & 255, 255);
  k64_dcache_writeback(tex_px, sizeof tex_px);
  k64_dcache_writeback(tex_px32, sizeof tex_px32);
  k64_dcache_writeback(tex_ci4, sizeof tex_ci4);
  k64_dcache_writeback(tex_ci8, sizeof tex_ci8);
  k64_dcache_writeback(tex_i8, sizeof tex_i8);
  k64_dcache_writeback(tex_ia16, sizeof tex_ia16);
  k64_dcache_writeback(tex_tlut, sizeof tex_tlut);
  texs[TX_RGBA16] = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16, .line_bytes = 64,
                                 .tmem_line = 8, .pixels = tex_px, .levels = 1 };
  texs[TX_RGBA32] = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_32, .line_bytes = 128,
                                 .tmem_line = 8, .pixels = tex_px32, .levels = 1 };
  texs[TX_CI4] = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_CI, .siz = K64_SIZ_4, .line_bytes = 16,
                              .tmem_line = 2, .pixels = tex_ci4, .tlut = tex_tlut, .tlut_count = 16, .levels = 1 };
  texs[TX_CI8] = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_CI, .siz = K64_SIZ_8, .line_bytes = 32,
                              .tmem_line = 4, .pixels = tex_ci8, .tlut = tex_tlut, .tlut_count = 256, .levels = 1 };
  texs[TX_I8] = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = 32,
                             .tmem_line = 4, .pixels = tex_i8, .levels = 1 };
  texs[TX_IA16] = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_IA, .siz = K64_SIZ_16, .line_bytes = 64,
                               .tmem_line = 8, .pixels = tex_ia16, .levels = 1 };
}

// ---- screen ------------------------------------------------------------------------------
#define BG16 (k64_rgba16(0x10, 0x14, 0x28, 255) * 0x10001u)

static u32 find_cell(u32 w, u32 h) {
  for (u32 i = 0; i < ncell; i++) if (cells[i].w == w && cells[i].h == h) return i;
  return 0;
}

// clk per primitive x10 from the medians: (med(3n) - med(n)) / 2n.
static u32 slope10(u32 ci, u32 cell) {
  u32 n = nval[ci][cell];
  if (!n || med[ci][cell][3] < med[ci][cell][1]) return 0;
  return (u32)((u64)(med[ci][cell][3] - med[ci][cell][1]) * 10 / (2 * n));
}

#define PAGE 13
static u32 page;
static void draw_results(void) {
  static const u16 sw[4] = { 2, 16, 64, 64 }, sh[4] = { 1, 16, 1, 64 };
  k64_text_printf(8, 8, 0xFFFFFFFF, "54 RDP timing, medians, GCLK");
  k64_text_printf(8, 22, 0xC0C0C0FF, "config      N=0   2x1 16x16  64x1 64x64");
  for (u32 ci = page * PAGE; ci < NCFG && ci < (page + 1) * PAGE; ci++) {
    u32 y = 34 + 10 * (ci - page * PAGE);
    k64_text_printf(8, y, 0xFFFFFFFF, "%-10s %4u", cfgs[ci].tag, (unsigned)med[ci][0][0]);
    for (u32 k = 0; k < 4; k++) {
      u32 s = slope10(ci, find_cell(sw[k], sh[k]));
      k64_text_printf(136 + 48 * k, y, (k & 1) ? 0xA0FFA0FF : 0xB8D8FFFF, "%5u", (unsigned)((s + 5) / 10));
    }
  }
  k64_text_printf(8, 172, 0xC0C0C0FF, "N=0: setup+SYNC_FULL; others clk/prim");
  k64_text_printf(8, 188, 0xFFE040FF, "rows %u  %s", (unsigned)rows, sd_state);
  k64_text_printf(8, 212, 0xFFE040FF, "%s %.5s", build, __TIME__);
  k64_text_printf(8, 224, 0x90B0FFFF, "START run again  L/R page %u/%u", (unsigned)(page + 1), (unsigned)((NCFG + PAGE - 1) / PAGE));
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  fb32 = k64_mem_alloc(K64_ZONE_HEAP, W * H * 4, 64);
  batch = k64_mem_alloc(K64_ZONE_HEAP, BUF_WORDS * 8, 64);
  clrbuf = k64_mem_alloc(K64_ZONE_HEAP, 64 * 8, 64);
  tex_build();
  cells_build();
  k64_printf("[54] build %s, %u configs x %u cells x %u N x %u reps\n", build, (unsigned)NCFG, (unsigned)ncell, NLEV, REPS);

  u32 ci = 0, cell = 0;
  bool running = true, started = false;
  for (;;) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    if (running) {
      if (!started) {
        rows = 0; csv_len = 0;
        csv_start();
        out_line("build,config,prim,W,H,N,rep,clk_delta,dpc_status_pre,dpc_status_post,clk_per_prim,pipe_delta,buf_delta,tmem_delta,cpu_us");
        started = true;
      }
      const cfg_t *c = &cfgs[ci];
      if (c->tex) {                               // texture into TMEM (through the ring), tile 0
        k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
        k64_rdp_set_other_modes(c->om);
        k64_rdp_load_tex(0, 0, &texs[c->tex], K64_TEX_WRAP, K64_TEX_WRAP);
        k64_rdp_wait_idle();
      }
      run_cell(ci, cell, fb->pixels);             // raw DPC runs; the last one stays on screen
      u64 *b = clrbuf;                            // backdrop for the progress text
      *b++ = k64_rdpc_sync_pipe();
      *b++ = k64_rdpc_color_image(K64_FMT_RGBA, K64_SIZ_16, W, K64_PHYS(fb->pixels));
      *b++ = k64_rdpc_scissor(0, 0, W * 4, H * 4);
      *b++ = k64_rdpc_other_modes(K64_OM_FILL);
      b = fill_band(b, c->bpp32 ? BG16 : 0, 0, c->bpp32 ? 0 : 196, W - 1, H - 1);
      *b++ = k64_rdpc_sync_full();
      run(clrbuf, (u32)(b - clrbuf), NULL);
      forget();
      k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
      k64_text_printf(8, 200, 0xFFFFFFFF, "54 %u/%u %-10s %ux%u", (unsigned)(ci + 1), (unsigned)NCFG, c->tag,
                      (unsigned)cells[cell].w, (unsigned)cells[cell].h);
      k64_text_printf(8, 212, 0xFFE040FF, "rows %u  %s", (unsigned)rows, sd_state);
      k64_text_printf(8, 224, 0x90B0FFFF, "%s %.5s", build, __TIME__);
      k64_rdp_wait_idle();
      k64_display_show(fb);
      k64_pad_poll_end();
      if (++cell == ncell) { cell = 0; csv_flush(); ++ci; }
      if (ci == NCFG) {
        char line[64];
        k64_snprintf(line, sizeof line, "END,%u,%s", (unsigned)rows, sd_state);
        out_line(line);                           // last CSV line too
        csv_end();
        k64_printf("[54] done, %u rows, %s\n", (unsigned)rows, sd_state);
        running = false; started = false; ci = 0;
      }
      continue;
    }
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_rdp_clear(BG16, false);
    draw_results();
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if (k64_pads[0].pressed & K64_PAD_START) running = true;
    if (k64_pads[0].pressed & K64_PAD_R) page = (page + 1) % ((NCFG + PAGE - 1) / PAGE);
    if (k64_pads[0].pressed & K64_PAD_L) page = (page + (NCFG + PAGE - 1) / PAGE - 1) % ((NCFG + PAGE - 1) / PAGE);
  }
}
