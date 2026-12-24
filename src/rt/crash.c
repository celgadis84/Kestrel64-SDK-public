// kestrel64-sdk — crash screen: what k64_panic and an unhandled CPU exception show.
//
// Pages drawn straight into the scanned framebuffer through KSEG1, switched with L/R or the
// D-pad (pads polled over the SI, interrupts stay off):
//   SUMMARY  the message, PC with its function name, a backtrace, the app's own lines
//            (k64_crash_set_hook: a port's guest state), the main RSP/RDP registers;
//   CPU      all GPRs, HI/LO, EPC/SR/Cause/BadVAddr/FCSR;
//   STACK    the whole backtrace and the raw stack from sp;
//   RCP      SP/DP/MI/VI/AI/PI/SI registers as they were at the crash and the RDP command words
//            around DPC_CURRENT (what a hung RDP is stuck on);
//   DMEM     RSP data memory, scrolled with up/down.
// The log (k64_printf) gets the summary, the backtrace and the RDP words.
// Function names come from the symbol table k64rom.py appends to the ROM (--elf); its ROM
// offset is in header word 0x18 (reserved). Without it the screen shows bare addresses.
// The backtrace reads each frame's prologue (addiu sp,sp,-N / sw ra,off(sp)) from the
// function start the symbol table gives, or the previous `jr ra` without one.
#include <k64/debug.h>
#include <k64/cpu.h>
#include <k64/vi.h>
#include <k64/pad.h>

extern const u8 k64_font8x8[96][8];
extern const u8 __text_start[], __text_end[];

// ---- symbols (ROM, read through the PI) -------------------------------------------------
#define SYM_MAGIC 0x4B363453u   // "K64S"
// Table at sym_base: magic, count, then count entries of {addr, size, name offset} (12 bytes,
// sorted by addr), names NUL-terminated at sym_base + name offset.
static u32 sym_base, sym_n;

// One ROM word at off through the PI's direct (uncached KSEG1) window; the PI must be idle, as a
// direct read during a DMA returns garbage.
static u32 rom_rd(u32 off) {
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  return K64_REG(0xB0000000u + off);
}

// Finds the table from header word 0x18; any implausible offset, magic or count leaves it off.
static void sym_init(void) {
  u32 o = rom_rd(0x18);
  if ((o & 3) || o < 0x1000 || o >= 0x4000000 || rom_rd(o) != SYM_MAGIC) return;
  sym_base = o;
  sym_n = rom_rd(o + 4);
  if (sym_n > 0x40000) sym_n = 0;
}

// Function holding pc: its start (0 if none) and, if name, its name.
static u32 sym_find(u32 pc, char *name, u32 size) {
  if (name) name[0] = 0;
  if (!sym_n) return 0;
  u32 lo = 0, hi = sym_n;
  while (hi - lo > 1) {                 // last entry with addr <= pc
    u32 m = (lo + hi) / 2;
    if (rom_rd(sym_base + 8 + m * 12) <= pc) lo = m; else hi = m;
  }
  u32 e = sym_base + 8 + lo * 12, a = rom_rd(e), sz = rom_rd(e + 4);
  if (a > pc || (sz && pc >= a + sz)) return 0;
  if (name) {
    u32 s = sym_base + rom_rd(e + 8), i = 0;
    for (; i + 1 < size; i++) {
      u32 b = s + i;
      char c = (char)(rom_rd(b & ~3u) >> (24 - 8 * (b & 3)));   // PI reads are words, big-endian
      if (!c) break;
      name[i] = c;
    }
    name[i] = 0;
  }
  return a;
}

// "name+0x1c", or "?" when the table has nothing for pc.
static void sym_fmt(u32 pc, char *out, u32 size) {
  char name[48];
  u32 a = sym_find(pc, name, sizeof name);
  if (a) k64_snprintf(out, size, "%s+0x%x", name, pc - a);
  else k64_snprintf(out, size, "?");
}

// ---- backtrace --------------------------------------------------------------------------
// Plausibility checks for walked values: word-aligned code inside the image, stack in RDRAM.
// Demand-paged code (k64/vm.h) counts while its unit is resident: it is read through the
// frame's KSEG0 address from the pager's table, never through the TLB (no refill can happen,
// which the crash path, in exception context, must not take). A unit not resident ends the walk.
extern const u8 __k64_vm_start[] __attribute__((weak)), __k64_vm_end[] __attribute__((weak));
extern u32 k64_vm_base __attribute__((weak)), k64_vm_units __attribute__((weak));
extern u32 *k64_vm_table __attribute__((weak));
extern u32 k64_vm_code4k __attribute__((weak));
#define VM_UNIT 0x2000u

// KSEG0 address holding the code word at a (a itself outside the paged range), 0 if paged out.
static u32 code_addr(u32 a) {
  if (a >= (u32)__text_start && a < (u32)__text_end) return a;
  if (!&k64_vm_table || !k64_vm_table || !__k64_vm_start || a < (u32)__k64_vm_start || a >= (u32)__k64_vm_end)
    return 0;
  u32 size = &k64_vm_code4k && k64_vm_code4k ? 0x1000u : VM_UNIT;
  u32 unit = (a - k64_vm_base) / size;
  if (unit >= k64_vm_units) return 0;
  u32 lo = k64_vm_table[unit] & 0x00FFFFFFu;   // EntryLo0 (top byte: referenced flag)
  if (!(lo & 2u)) return 0;                     // V clear: not resident
  return 0x80000000u + ((lo >> 6) << 12) + (a & (size - 1));
}
static bool in_text(u32 a) { return !(a & 3) && code_addr(a) != 0; }
static u32 code_word(u32 a) { return *(const u32 *)code_addr(a); }
static bool in_ram(u32 a) { return !(a & 3) && a >= 0x80000000u && a < 0x80800000u; }

// pc/sp/ra of the faulting point; out gets frame pcs (the first is pc, the others call sites).
static int backtrace(u32 pc, u32 sp, u32 ra, u32 *out, int max) {
  int n = 0;
  bool first = true;
  if (!in_text(pc) && max > 0) {      // jumped into the weeds: the caller is in ra
    out[n++] = pc;
    pc = ra - 8;
  }
  while (n < max && in_text(pc) && in_ram(sp)) {
    out[n++] = pc;
    u32 start = sym_find(pc, 0, 0);
    if (!start) {                     // no symbols: back to the previous function's jr ra
      start = pc;
      for (u32 i = 0; i < 8192 && in_text(start - 8); i++, start -= 4)
        if (code_word(start - 8) == 0x03E00008u) break;
    }
    s32 frame = 0, raoff = -1;
    for (u32 a = start; a < pc && a - start < 0x4000; a += 4) {
      if (!in_text(a)) break;           // prologue in a unit paged out
      u32 w = code_word(a);
      u32 hi = w >> 16;
      if ((hi == 0x27BD || hi == 0x67BD) && (s16)w < 0) frame = -(s16)w;   // (d)addiu sp,sp,-N
      else if (hi == 0xAFBF) raoff = (s16)w;                               // sw ra,off(sp)
      else if (hi == 0xFFBF) raoff = (s16)w + 4;                           // sd ra: low word
    }
    u32 next;
    if (raoff >= 0 && in_ram(sp + raoff)) next = *(const u32 *)(sp + raoff);
    else if (first && raoff < 0) next = ra;                                  // leaf, ra live
    else break;
    if (!first && frame == 0) break;
    sp += frame;
    if (!in_text(next - 8)) break;
    pc = next - 8;                                                          // the jal
    first = false;
  }
  return n;
}

int k64_backtrace(u32 *out, int max) {
  // start inside this function (past its prologue, which the walker reads back) and drop
  // this frame from the result
  u32 sp, ra, pc;
  __asm__ volatile("move %1, $ra\n\tbal 1f\n\tnop\n1:\tmove %2, $ra\n\tmove $ra, %1\n\tmove %0, $sp"
                   : "=r"(sp), "=&r"(ra), "=&r"(pc));
  if (!sym_n) sym_init();
  u32 tmp[24];
  if (max > 23) max = 23;
  int n = backtrace(pc, sp, ra, tmp, max + 1) - 1;
  for (int i = 0; i < n; i++) out[i] = tmp[i + 1];
  if (n < 0) n = 0;
  return n;
}

// ---- drawing ----------------------------------------------------------------------------
static const k64_surface_t *fb;
static u32 cy, cols;
static u32 col_bg, col_fg, col_hi, col_dim;

// 8x8 glyphs, written through KSEG1 so they reach RDRAM (and the VI) with no cache flush.
static void put(u32 x, u32 y, u32 color, const char *s) {
  for (; *s; s++, x += 8) {
    u8 c = (u8)*s;
    if (c < 32 || c > 127) c = '?';
    const u8 *g = k64_font8x8[c - 32];
    for (u32 r = 0; r < 8; r++) for (u32 b = 0; b < 8; b++) {
      u32 px = x + b, py = y + r;
      if (px >= fb->width || py >= fb->height) continue;
      u32 v = (g[r] >> b) & 1 ? color : col_bg;
      if (fb->bpp == K64_BPP16) ((u16 *)K64_KSEG1(fb->pixels))[py * (fb->stride / 2) + px] = (u16)v;
      else ((u32 *)K64_KSEG1(fb->pixels))[py * (fb->stride / 4) + px] = v;
    }
  }
}

// Text in lines: wraps at the screen width and at '\n'.
static void line(u32 color, const char *s) {
  char buf[96];
  while (*s) {
    u32 n = 0;
    while (s[n] && s[n] != '\n' && n < cols && n < sizeof buf - 1) n++;
    for (u32 i = 0; i < n; i++) buf[i] = s[i];
    buf[n] = 0;
    if (cy + 8 <= fb->height - 8) put(16, cy, color, buf);
    cy += 9;
    s += n;
    if (*s == '\n') s++;
  }
}

// Clears the buffer the VI shows (bringing up a 320x240 display if none exists) and picks the
// colours for its depth. False if no display could be had: the report then only goes to the log.
static bool screen_open(void) {
  fb = k64_display_front();
  if (!fb->pixels) {
    k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
    fb = k64_display_front();
    if (!fb->pixels) return false;
  }
  if (fb->bpp == K64_BPP16) { col_bg = 0x0015; col_fg = 0xFFFF; col_hi = 0xFFC1; col_dim = 0xA529; }
  else { col_bg = 0x000050FF; col_fg = 0xFFFFFFFF; col_hi = 0xFFF000FF; col_dim = 0xA0A0A0FF; }
  k64_dcache_writeback_all();           // no dirty line may land on the screen later
  // A port may scan its own buffer (k64_display_scan): show this one.
  if (fb->height <= 240 && fb->width <= 640)
    k64_display_scan(K64_PHYS(fb->pixels), fb->width, fb->height, (u16)(fb->stride / fb->bpp));
  cols = (fb->width - 32) / 8;
  return true;
}

static void screen_clear(void) {
  u32 words = (u32)fb->stride * fb->height / 4;
  u32 fill = fb->bpp == K64_BPP16 ? col_bg << 16 | col_bg : col_bg;
  for (u32 i = 0; i < words; i++) ((u32 *)K64_KSEG1(fb->pixels))[i] = fill;
  cy = 12;
}

// Lines left on the screen from cy down.
static u32 rows_left(void) { return cy + 16 <= fb->height ? (fb->height - 8 - cy) / 9 : 0; }

// ---- report -----------------------------------------------------------------------------
static void (*hook)(char *buf, u32 size);
void k64_crash_set_hook(void (*fn)(char *buf, u32 size)) { hook = fn; }

static const char *exc_name(u32 code) {
  static const char *n[32] = { "Interrupt", "TLB modification", "TLB miss (load)", "TLB miss (store)",
    "Address error (load)", "Address error (store)", "Bus error (fetch)", "Bus error (data)",
    "Syscall", "Breakpoint", "Reserved instruction", "Coprocessor unusable", "Overflow",
    "Trap", "?", "Floating point", [23] = "Watch" };
  return n[code & 31] ? n[code & 31] : "?";
}

// ---- pages ------------------------------------------------------------------------------
enum { PAGE_SUMMARY, PAGE_CPU, PAGE_STACK, PAGE_RCP, PAGE_DMEM, PAGES };
static const char *const page_name[PAGES] = { "SUMMARY", "CPU", "STACK", "RCP", "DMEM" };

static struct {
  u32 sp_status, sp_pc, sp_dma, sp_full, sp_mem, sp_dram, sp_sema;
  u32 dp_start, dp_end, dp_cur, dp_status, dp_clock, dp_buf, dp_pipe, dp_tmem;
  u32 mi_intr, mi_mask, vi_origin, vi_line, ai_status, pi_status, si_status;
} rcp;

typedef struct {
  const char *title;
  const k64_exc_frame_t *f;
  u32 pc, sp, ra;
  int skip, nbt;
  const u32 *bt;
  const char *extra;
} crash_t;
static crash_t crash;

// RDP command words around the RDP's read cursor (DPC_CURRENT), in RDRAM or, with the XBUS
// bit set, in DMEM. off is a byte offset from the cursor rounded down to a command (8 bytes).
enum { RDP_BACK = 8, RDP_AHEAD = 4 };
static u32 rdp_word(int off) {
  u32 a = (rcp.dp_cur & ~7u) + (u32)off;
  if (rcp.dp_status & 1) return SP_DMEM[(a & 0xFFF) / 4];
  return *(const volatile u32 *)K64_KSEG1(a & 0x7FFFFF);
}

static const char *rdp_cmd_name(u32 w) {
  static const char *const n[64] = {
    [0x08] = "TRI", [0x09] = "TRI_Z", [0x0A] = "TRI_T", [0x0B] = "TRI_TZ", [0x0C] = "TRI_S", [0x0D] = "TRI_SZ",
    [0x0E] = "TRI_ST", [0x0F] = "TRI_STZ", [0x24] = "TEXRECT", [0x25] = "TEXRFLIP", [0x26] = "LOADSYNC",
    [0x27] = "PIPESYNC", [0x28] = "TILESYNC", [0x29] = "FULLSYNC", [0x2A] = "KEY_GB", [0x2B] = "KEY_R",
    [0x2C] = "CONVERT", [0x2D] = "SCISSOR", [0x2E] = "PRIMDEPTH", [0x2F] = "OTHERMODE", [0x30] = "LOADTLUT",
    [0x32] = "TILESIZE", [0x33] = "LOADBLOCK", [0x34] = "LOADTILE", [0x35] = "SETTILE", [0x36] = "FILLRECT",
    [0x37] = "FILLCOL", [0x38] = "FOGCOL", [0x39] = "BLENDCOL", [0x3A] = "PRIMCOL", [0x3B] = "ENVCOL",
    [0x3C] = "COMBINE", [0x3D] = "TEXIMG", [0x3E] = "ZIMG", [0x3F] = "COLORIMG",
  };
  const char *s = n[(w >> 24) & 0x3F];
  return s ? s : "";
}

static void page_header(int page) {
  char buf[64];
  k64_snprintf(buf, sizeof buf, "%s %d/%d %s", crash.f ? "EXCEPTION" : "PANIC", page + 1, PAGES,
               page_name[page]);
  line(col_hi, buf);
  line(col_dim, "L/R: page");
  cy += 3;
}

static void page_summary(void) {
  char buf[160], s[64];
  line(col_fg, crash.title);
  cy += 3;
  if (crash.f) {
    sym_fmt(crash.f->epc, s, sizeof s);
    k64_snprintf(buf, sizeof buf, "PC  %08x %s", crash.f->epc, s); line(col_fg, buf);
    k64_snprintf(buf, sizeof buf, "BAD %08x CA %08x SR %08x", crash.f->badvaddr, crash.f->cause, crash.f->status);
    line(col_dim, buf);
  }
  for (int i = crash.skip; i < crash.nbt && i < crash.skip + 6; i++) {
    sym_fmt(crash.bt[i], s, sizeof s);
    k64_snprintf(buf, sizeof buf, "#%d %08x %s", i - crash.skip, crash.bt[i], s);
    line(col_fg, buf);
  }
  if (crash.extra[0]) { cy += 3; line(col_hi, crash.extra); }
  cy += 3;
  k64_snprintf(buf, sizeof buf, "SP %04x pc %03x  MI %02x  DP %04x", (unsigned)(rcp.sp_status & 0x7FFF),
               (unsigned)(rcp.sp_pc & 0xFFF), (unsigned)(rcp.mi_intr & 0x3F), (unsigned)(rcp.dp_status & 0x7FF));
  line(col_dim, buf);
  k64_snprintf(buf, sizeof buf, "DPC %06x %06x %06x", (unsigned)(rcp.dp_start & 0xFFFFFF),
               (unsigned)(rcp.dp_end & 0xFFFFFF), (unsigned)(rcp.dp_cur & 0xFFFFFF));
  line(col_dim, buf);
}

static void page_cpu(void) {
  static const char rn[32][3] = { "zr","at","v0","v1","a0","a1","a2","a3","t0","t1","t2","t3",
    "t4","t5","t6","t7","s0","s1","s2","s3","s4","s5","s6","s7","t8","t9","k0","k1","gp","sp","fp","ra" };
  static const u8 order[] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,28,29,30,31 };
  char buf[96];
  const k64_exc_frame_t *f = crash.f;
  if (!f) {
    line(col_dim, "k64_panic: no exception frame");
    k64_snprintf(buf, sizeof buf, "pc %08x sp %08x ra %08x", crash.pc, crash.sp, crash.ra);
    line(col_fg, buf);
    k64_snprintf(buf, sizeof buf, "SR %08x CA %08x", (unsigned)K64_C0_READ(12), (unsigned)K64_C0_READ(13));
    line(col_fg, buf);
    return;
  }
  for (u32 i = 0; i < sizeof order; i += 3) {
    u32 n = 0;
    for (u32 j = i; j < i + 3 && j < sizeof order; j++)
      n += k64_snprintf(buf + n, sizeof buf - n, "%s %08x ", rn[order[j]], (u32)f->gpr[order[j]]);
    line(col_fg, buf);
  }
  cy += 3;
  k64_snprintf(buf, sizeof buf, "hi %08x%08x", (u32)(f->hi >> 32), (u32)f->hi); line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "lo %08x%08x", (u32)(f->lo >> 32), (u32)f->lo); line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "EPC %08x SR %08x", f->epc, f->status); line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "CA  %08x BAD %08x", f->cause, f->badvaddr); line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "FCSR %08x  exc %u", f->fcsr, (unsigned)((f->cause >> 2) & 31)); line(col_fg, buf);
}

static void page_stack(void) {
  char buf[96], s[64];
  for (int i = crash.skip; i < crash.nbt; i++) {
    sym_fmt(crash.bt[i], s, sizeof s);
    k64_snprintf(buf, sizeof buf, "#%d %08x %s", i - crash.skip, crash.bt[i], s);
    line(col_fg, buf);
  }
  cy += 3;
  u32 sp = crash.sp & ~3u;
  for (u32 r = rows_left(); r && in_ram(sp) && in_ram(sp + 8); r--, sp += 12) {
    const u32 *w = (const u32 *)sp;
    k64_snprintf(buf, sizeof buf, "%06x %08x %08x %08x", sp & 0xFFFFFF, w[0], w[1], w[2]);
    line(col_dim, buf);
  }
}

static void page_rcp(void) {
  char buf[96];
  k64_snprintf(buf, sizeof buf, "SP st %04x pc %03x dma %x/%x sem %x", (unsigned)(rcp.sp_status & 0x7FFF),
               (unsigned)(rcp.sp_pc & 0xFFF), (unsigned)rcp.sp_dma, (unsigned)rcp.sp_full, (unsigned)rcp.sp_sema);
  line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "   mem %04x dram %06x", (unsigned)(rcp.sp_mem & 0x1FFF),
               (unsigned)(rcp.sp_dram & 0xFFFFFF));
  line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "DP st %04x %06x %06x %06x", (unsigned)(rcp.dp_status & 0x7FF),
               (unsigned)(rcp.dp_start & 0xFFFFFF), (unsigned)(rcp.dp_end & 0xFFFFFF),
               (unsigned)(rcp.dp_cur & 0xFFFFFF));
  line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "   clk %06x buf %06x pipe %06x", (unsigned)(rcp.dp_clock & 0xFFFFFF),
               (unsigned)(rcp.dp_buf & 0xFFFFFF), (unsigned)(rcp.dp_pipe & 0xFFFFFF));
  line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "MI %02x/%02x VI %06x ln %03x", (unsigned)(rcp.mi_intr & 0x3F),
               (unsigned)(rcp.mi_mask & 0x3F), (unsigned)(rcp.vi_origin & 0xFFFFFF), (unsigned)(rcp.vi_line & 0x3FF));
  line(col_fg, buf);
  k64_snprintf(buf, sizeof buf, "AI %08x PI %02x SI %04x", (unsigned)rcp.ai_status, (unsigned)(rcp.pi_status & 0xFF),
               (unsigned)(rcp.si_status & 0xFFFF));
  line(col_fg, buf);
  cy += 3;
  line(col_dim, rcp.dp_status & 1 ? "RDP words (DMEM), > = DPC_CURRENT" : "RDP words, > = DPC_CURRENT");
  for (int i = -RDP_BACK; i < RDP_AHEAD; i++) {
    u32 w0 = rdp_word(i * 8), w1 = rdp_word(i * 8 + 4);
    k64_snprintf(buf, sizeof buf, "%c%06x %08x %08x %s", i ? ' ' : '>',
                 (unsigned)(((rcp.dp_cur & ~7u) + (u32)(i * 8)) & 0xFFFFFF), (unsigned)w0, (unsigned)w1,
                 rdp_cmd_name(w0));
    line(i ? col_fg : col_hi, buf);
  }
}

static u32 rows_left_dmem(void) {
  u32 lines = fb->height > 60 ? (fb->height - 8 - 12) / 9 : 1;
  return lines > 4 ? lines - 4 : 1;   // header and title lines
}

static void page_dmem(u32 start) {
  char buf[96];
  k64_snprintf(buf, sizeof buf, "up/down: scroll  C-up/down: 1 KB");
  line(col_dim, buf);
  for (u32 a = start, r = rows_left(); r && a < 0x1000; r--, a += 12) {
    k64_snprintf(buf, sizeof buf, "%03x %08x %08x %08x", (unsigned)a, (unsigned)SP_DMEM[a / 4],
                 (unsigned)SP_DMEM[(a + 4) / 4 & 0x3FF], (unsigned)SP_DMEM[(a + 8) / 4 & 0x3FF]);
    line(col_fg, buf);
  }
}

static void draw_page(int page, u32 dmem) {
  screen_clear();
  page_header(page);
  switch (page) {
  case PAGE_SUMMARY: page_summary(); break;
  case PAGE_CPU: page_cpu(); break;
  case PAGE_STACK: page_stack(); break;
  case PAGE_RCP: page_rcp(); break;
  case PAGE_DMEM: page_dmem(dmem); break;
  }
}

static __attribute__((noreturn)) void report(const char *title, const k64_exc_frame_t *f, u32 pc, u32 sp, u32 ra,
                                             int skip) {
  static int depth;
  if (depth++) for (;;) {}              // crashed while reporting
  k64_set_status(K64_C0_READ(12) & ~1u);   // IE off: no thread switch or handler from here on
  sym_init();
  char s[64];
  static u32 bt[16];
  int nbt = backtrace(pc, sp, ra, bt, K64_ARRAY_LEN(bt));

  k64_printf("\n*** CRASH: %s\n", title);
  for (int i = skip; i < nbt; i++) {
    sym_fmt(bt[i], s, sizeof s);
    k64_printf("  #%d %08x %s\n", i - skip, bt[i], s);
  }
  if (f) {                               // CPU context in the log too (no screen needed)
    k64_printf("  EPC %08x BadVA %08x Cause %08x SR %08x\n", (unsigned)f->epc, (unsigned)f->badvaddr,
               (unsigned)f->cause, (unsigned)f->status);
    for (int r = 0; r < 32; r += 4)
      k64_printf("  r%-2d %08x %08x %08x %08x\n", r, (unsigned)f->gpr[r], (unsigned)f->gpr[r + 1],
                 (unsigned)f->gpr[r + 2], (unsigned)f->gpr[r + 3]);
  }
  static char extra[160];
  extra[0] = 0;
  if (hook) { hook(extra, sizeof extra); k64_printf("%s\n", extra); }

  // RCP state as it was at the crash (DPC_CLOCK and friends keep counting afterwards).
  rcp.sp_status = SP_STATUS; rcp.sp_pc = SP_PC; rcp.sp_dma = SP_DMA_BUSY; rcp.sp_full = SP_DMA_FULL;
  rcp.sp_mem = SP_MEM_ADDR; rcp.sp_dram = SP_DRAM_ADDR; rcp.sp_sema = SP_SEMAPHORE;
  rcp.dp_start = DPC_START; rcp.dp_end = DPC_END; rcp.dp_cur = DPC_CURRENT; rcp.dp_status = DPC_STATUS;
  rcp.dp_clock = DPC_CLOCK; rcp.dp_buf = DPC_BUFBUSY; rcp.dp_pipe = DPC_PIPEBUSY; rcp.dp_tmem = DPC_TMEM;
  rcp.mi_intr = MI_INTR; rcp.mi_mask = MI_MASK; rcp.vi_origin = VI_ORIGIN; rcp.vi_line = VI_V_CURRENT;
  rcp.ai_status = AI_STATUS; rcp.pi_status = PI_STATUS; rcp.si_status = SI_STATUS;
  k64_printf("SP %08x pc %03x  DPC %08x %08x %08x st %04x\n", (unsigned)rcp.sp_status,
             (unsigned)(rcp.sp_pc & 0xFFF), (unsigned)rcp.dp_start, (unsigned)rcp.dp_end, (unsigned)rcp.dp_cur,
             (unsigned)rcp.dp_status);
  for (int i = -RDP_BACK; i < RDP_AHEAD; i++)
    k64_printf("  %c %06x %08x %08x\n", i ? ' ' : '>', (unsigned)(((rcp.dp_cur & ~7u) + i * 8) & 0xFFFFFF),
               (unsigned)rdp_word(i * 8), (unsigned)rdp_word(i * 8 + 4));

  if (!screen_open()) for (;;) {}
  crash = (crash_t){ title, f, pc, sp, ra, skip, nbt, bt, extra };
  // Pages: L/R or D-pad left/right; up/down (C-up/C-down: 1 KB) scroll the DMEM page.
  // Interrupts are off: the pads are polled straight over the SI, about 60 times a second.
  int page = 0;
  u32 dmem = 0;
  for (bool redraw = true;; ) {
    if (redraw) { draw_page(page, dmem); redraw = false; }
    k64_wait_ticks(16000 * K64_TICKS_PER_US);
    k64_pad_poll();
    u16 p = 0;
    for (int i = 0; i < 4; i++) p |= k64_pads[i].pressed;
    if (p & (K64_PAD_R | K64_PAD_RIGHT)) { page = (page + 1) % PAGES; redraw = true; }
    if (p & (K64_PAD_L | K64_PAD_LEFT)) { page = (page + PAGES - 1) % PAGES; redraw = true; }
    if (page == PAGE_DMEM) {
      u32 step = rows_left_dmem() * 12;
      if (p & K64_PAD_DOWN) { dmem = dmem + step < 0x1000 ? dmem + step : dmem; redraw = true; }
      if (p & K64_PAD_UP) { dmem = dmem >= step ? dmem - step : 0; redraw = true; }
      if (p & K64_PAD_CDOWN) { dmem = dmem + 0x400 < 0x1000 ? dmem + 0x400 : dmem; redraw = true; }
      if (p & K64_PAD_CUP) { dmem = dmem >= 0x400 ? dmem - 0x400 : 0; redraw = true; }
    }
  }
}

void k64_crash(k64_exc_frame_t *f) {
  char title[48];
  k64_snprintf(title, sizeof title, "%s", exc_name((f->cause >> 2) & 31));
  report(title, f, f->epc, (u32)f->gpr[29], (u32)f->gpr[31], 0);
}

// Kept for code that drew its own title (fault probes): same screen, under the caller's title.
void k64_crash_screen(const char *title, const k64_exc_frame_t *f) {
  report(title, f, f ? f->epc : 0, f ? (u32)f->gpr[29] : 0, f ? (u32)f->gpr[31] : 0, 0);
}

// k64_panic's body: the backtrace starts at the call in k64_panic, with k64_panic's own sp (the
// CFA of this frame), and k64_panic is left out of the list. (A label inside this function gave
// its entry point: the prologue was never seen, sp was off by this frame and the walk stopped.)
__attribute__((noinline, noreturn)) void k64_crash_panic(const char *msg) {
  u32 ra = (u32)__builtin_return_address(0);
  u32 sp = (u32)__builtin_dwarf_cfa();
  report(msg, 0, ra - 8, sp, 0, 1);
}
