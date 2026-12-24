// kestrel64-sdk — VI timing tables + framebuffer chain (poll-driven, v1).
// Timing values: libdragon n64sys.c / n64brew VI page (standard 320x240 progressive).
#include <k64/vi.h>
#include <k64/mem.h>
#include <k64/cpu.h>
#include <k64/debug.h>
#include <k64/timer.h>

// VI regs 5..11: burst, v_sync, h_sync, h_sync_leap, h_video, v_video, v_burst
static const u32 vi_timing[3][7] = {
  [K64_TV_PAL]  = { 0x0404233a, 0x00000271, 0x00150c69, 0x0c6f0c6e, 0x00800300, 0x005f0239, 0x0009026b },
  [K64_TV_NTSC] = { 0x03e52239, 0x0000020d, 0x00000c15, 0x0c150c15, 0x006c02ec, 0x002501ff, 0x000e0204 },
  [K64_TV_MPAL] = { 0x04651e39, 0x0000020d, 0x00040c11, 0x0c190c1a, 0x006c02ec, 0x002501ff, 0x000e0204 },
};

#define VI_TYPE_16       2u          // VI_CTRL bits 0-1: pixel type
#define VI_TYPE_32       3u
#define VI_GAMMA_DITHER  (1u << 2)
#define VI_DIVOT         (1u << 4)   // divot filter (AA on)
#define VI_SERRATE       (1u << 6)   // serrate: interlaced output
#define SR_IM_RCP        0x0400u    // IP2: RCP (MI) interrupt line
#define VI_AA_FULL       (0u << 8)   // AA + resample, always fetch extra line
#define VI_AA_RESAMPLE   (2u << 8)   // resample only
#define VI_DEDITHER      (1u << 16)  // dedither filter
#define VI_PIXEL_ADV     (3u << 12)  // pixel advance field; 3 is the usual value

// Per field (V_CURRENT bit 0 at the vblank interrupt): VI_ORIGIN, VI_V_BURST. Read by
// crt0.S, layout fixed: [field * 2 + 0] = origin, [field * 2 + 1] = v_burst.
// [4] = field * 8 saved by the ISR between its two lookups (P3-3).
u32 k64_vi_field[8] K64_ALIGN(16);
bool k64_vi_interlaced;

// MPAL: old VI revisions (NUS-CPU-02) garble the top unless V_BURST changes every field.
// Values from libdragon vi.c (found on hardware by its authors; Unlicense).
static const u32 mpal_vburst[2] = { 0x000B0202, 0x000E0204 };

static k64_surface_t surf[3];
static u16 own_width, own_height;  // scaler setup of the own buffers
static bool scanning;              // k64_display_scan window active
static u32 scan_key;               // its width, height and stride
static u8  field_lines;            // interlaced: line step between the two field origins (1, or 0 per field)
static u8  nbuf, nalloc, front;   // buffers in use, buffers allocated (>= nbuf)
static u32 frames;
static u32 vi_ctrl;

// Boot-time TV type (the IPL writes it at 0x80000300); unknown values fall back to NTSC.
k64_tv_t k64_tv_type(void) {
  u32 t = K64_BOOT_TVTYPE;
  return t <= 2 ? (k64_tv_t)t : K64_TV_NTSC;
}

// Start of the next vertical blank, or 40 ms when the VI does not scan at all (registers at 0: V_CURRENT stands still).
static void vblank_bounded(void) {
  u32 t = k64_count();
  while ((VI_V_CURRENT & ~1u) == 2) if (k64_count() - t > K64_COUNT_HZ / 25) return;
  while ((VI_V_CURRENT & ~1u) != 2) if (k64_count() - t > K64_COUNT_HZ / 25) return;
}

void k64_vi_wait_vblank(void) {
  // V_CURRENT counts half-lines; line 2 is the start of the vertical blank interval as
  // programmed by the tables above (V_INTR convention). Wait for a fresh arrival.
  while ((VI_V_CURRENT & ~1u) == 2) {}
  while ((VI_V_CURRENT & ~1u) != 2) {}
  frames++;
}

u32 k64_vi_frame_count(void) { return frames; }
void k64_vi_set_origin(u32 phys) { VI_ORIGIN = phys; }

// Thread-module side of k64_vi_isr: called from its interrupt handler before the ack.
void k64_vi_field_irq(void) {
  u32 f = VI_V_CURRENT & 1;
  VI_ORIGIN = k64_vi_field[f * 2];
  VI_V_BURST = k64_vi_field[f * 2 + 1];
}

// Interlaced: field 0 starts one line down (odd lines), field 1 at the top, so they interleave.
// Per-field rendering scans the whole 240-line buffer in both fields (serrate does the offset).
// lines: 1 for a 480-line buffer, 0 when both fields scan the same lines.
static void set_field_origins(u32 phys, u32 stride, u32 lines) {
  k64_vi_field[0] = phys + stride * lines;
  k64_vi_field[2] = phys;
}

u32 k64_display_field(void) { return (VI_V_CURRENT & 1) ^ (nbuf >= 3); }

static bool init_keep;   // k64_display_reinit: no clear

void k64_display_reinit(const k64_display_cfg_t *cfg) {
  init_keep = true;
  k64_display_init(cfg);
  init_keep = false;
}

void k64_display_init(const k64_display_cfg_t *cfg) {
  k64_display_cfg_t def = *cfg;
  if (!def.bpp) def.bpp = K64_BPP16;                      // 16 bpp by default (half the RDP RMW traffic)
  cfg = &def;
  K64_ASSERT(cfg->buffers >= 1 && cfg->buffers <= 3);
  K64_ASSERT(cfg->width >= 8 && cfg->width <= 640 && (cfg->width * cfg->bpp) % 8 == 0 && (cfg->height == 480 || (cfg->height >= 8 && cfg->height < 480)));   // <240: shorter buffers, 241..479: taller ones (progressive, Y_SCALE skims the lines); the VI scaler fits them to 240 lines
  bool ilace = cfg->height == 480;
  u32 lines = ilace && cfg->per_field ? 240 : cfg->height;
  field_lines = lines == 480;
  nbuf = nalloc = cfg->buffers;
  own_width = cfg->width; own_height = (u16)lines; scanning = false;
  u32 stride = cfg->width * cfg->bpp;
  u32 size = stride * lines;
  // A later init (mode change) reuses each buffer's memory when the new one fits in it: the
  // zone is a bump allocator, so allocating again on every init would run it dry.
  // After a k64_mem_init (the boot logo's, before main) the zones are empty again and the
  // slots belong to whoever allocates next: forget them.
  static void *slot[3];
  static u32 slot_size[3], slot_gen;
  if (slot_gen != k64_mem_generation) {
    slot_gen = k64_mem_generation;
    for (int i = 0; i < 3; i++) slot_size[i] = 0;
  }
  for (int i = 0; i < nbuf; i++) {
    // 64-byte align: RDP color image must be 64B aligned for best bursts (8B minimum).
    // Buffers bigger than 320x240x16bpp (high-resolution modes) go to the Expansion Pak's RAM when there is one (the heap zone's
    // extra region), leaving the framebuffer bank and the Z / texture banks of the 4 MB layout untouched.
    if (size > slot_size[i]) {
      // (a program that gave that heap to malloc at boot still has the framebuffer zone)
      bool ext = size > 320u * 240u * 2u && k64_mem_total() > 0x400000u && k64_mem_largest_free(K64_ZONE_HEAP) >= size + 64;
      slot[i] = k64_mem_alloc(ext ? K64_ZONE_HEAP : K64_ZONE_FB, size, 64);
      slot_size[i] = size;
    }
    void *p = slot[i];
    surf[i] = (k64_surface_t){ p, cfg->width, (u16)lines, (u16)stride, cfg->bpp, (u8)i };
    if (init_keep) continue;   // k64_display_reinit: the caller drew buffer 0 already
    // A reused slot may still have dirty lines in the D$ (CPU drawing in the previous mode): they would be
    // written back over the cleared buffer. Discard them first.
    k64_dcache_invalidate(p, size);
    // Clear through KSEG1: no point dragging 150-300 KB through the 8 KB D$.
    u64 *q = (u64*)K64_KSEG1(p);
    for (u32 n = 0; n < size / 8; n++) q[n] = 0;
  }
  front = 0;

  vi_ctrl = (cfg->bpp == K64_BPP32 ? VI_TYPE_32 : VI_TYPE_16) | VI_PIXEL_ADV;
  vi_ctrl |= cfg->antialias ? (VI_AA_FULL | VI_DIVOT) : VI_AA_RESAMPLE;
  if (cfg->bpp == K64_BPP16) {
    vi_ctrl |= VI_GAMMA_DITHER;
    if (cfg->dither_filter) vi_ctrl |= VI_DEDITHER;
  }

  if (ilace) vi_ctrl |= VI_SERRATE;

  k64_tv_t tv = k64_tv_type();
  const u32 *t = vi_timing[tv];
  // Interrupts off: the VI handler must not see the origins or timing half written.
  u32 ie = k64_irq_disable();
  // Leaving interlace: the VI interrupt (MI bit 3) only serves the per-field origin swap.
  if (k64_vi_interlaced && !ilace) MI_MASK = MI_MASK_CLR(3);
  k64_vi_interlaced = ilace;
  // Never with a line being fetched: switched on or over in the middle of a frame the VI can lose its place and stay
  // that way until the next power-on (console, 2026-12-16: black picture or the same 64 bytes over and over, with the program
  // and its music running). So: stop the fetch at a vertical blank, program everything and start the sync with no picture
  // (H_VIDEO = 0, final filter mode), and open the picture at a later vertical blank.
  vblank_bounded();
  VI_H_VIDEO = 0;
  vblank_bounded();
  VI_CTRL = 0;
  VI_ORIGIN = K64_PHYS(surf[0].pixels);
  VI_WIDTH = cfg->width;
  VI_V_INTR = 2;
  for (int i = 0; i < 7; i++) VI_REGS[5 + i] = i == 4 ? 0 : t[i];   // 4: H_VIDEO
  if (ilace) VI_V_SYNC = t[1] & ~1u;            // V_SYNC is lines - 1: interlace is odd
  VI_X_SCALE = (cfg->width * 1024u) / 640u;     // 320 -> 0x200, 640 -> 0x400, others stretched
  VI_Y_SCALE = (lines * 1024u) / 240u;          // 240 -> 0x400, 480 -> 0x800
  VI_V_CURRENT = 0;                             // write clears VI interrupt
  VI_CTRL = vi_ctrl;
  vblank_bounded();
  vblank_bounded();
  VI_H_VIDEO = t[4];
  if (ilace) {
    set_field_origins(K64_PHYS(surf[0].pixels), stride, field_lines);
    // V_BURST per field: only MPAL alternates it (see mpal_vburst), the others keep the table value.
    for (int f = 0; f < 2; f++) k64_vi_field[f * 2 + 1] = tv == K64_TV_MPAL ? mpal_vburst[f] : t[6];
    // The VI interrupt fires every field and swaps the origin (k64_vi_field_irq).
    MI_MASK = MI_MASK_SET(3);
    k64_set_status(k64_status() | SR_IM_RCP);   // IE comes back with the restore below
    ie = 1;
  }
  k64_irq_restore(ie);
}

static u32 show_line, show_count;
static bool defer_swap, swap_due;  // double buffering, deferred: the last show's swap may be ahead

// True while no field started since the last show: the buffer it replaced may still be on
// screen. V_CURRENT went back down -> a new field. Otherwise a whole field may have gone by
// and the line come back past show_line: compare the Count elapsed with what the line
// distance alone takes, half a field of margin. (A plain "less than a field of Count" test
// with a rounded-up field length took a loop of 16.7..16.9 ms for the same field and waited
// a whole field more.)
static bool same_field(void) {
  u32 line = VI_V_CURRENT & ~1u;
  if (line < show_line) return false;
  u32 field = k64_tv_type() == K64_TV_PAL ? K64_COUNT_HZ / 50 : K64_COUNT_HZ / 60;
  u32 lines = (VI_V_SYNC & 0x3FF) + 1;
  u32 expect = (u32)((u64)(line - show_line) * field / lines);
  return k64_count() - show_count < expect + field / 2;
}

const k64_surface_t *k64_display_acquire(void) {
  // Double buffering: show() swaps at vblank synchronously, so the non-front buffer is free
  // (deferred: waits here when the swap has not happened yet).
  // Triple: show() allows one swap per field, so front + 1 left the screen a field ago.
  if (swap_due) {
    if (same_field()) k64_vi_wait_vblank();
    swap_due = false;
  }
  return &surf[(front + 1) % nbuf];
}

bool k64_display_acquire_ready(void) {
  return !swap_due || !same_field();
}

void k64_display_defer_swap(bool on) {
  if (!on && swap_due) {
    if (same_field()) k64_vi_wait_vblank();
    swap_due = false;
  }
  defer_swap = on;
}

const k64_surface_t *k64_display_surface(u32 i) { return &surf[i % nbuf]; }

// Takes effect at the next show(), which then waits for the vblank once like double buffering:
// a switch breaks the round-robin order triple buffering relies on (the buffer after the front
// one may still be on screen), the vblank wait makes the old front free again.
static u8 want_buf;
static u8 min_fields = 1;   // k64_display_set_min_fields

void k64_display_set_min_fields(u32 n) { min_fields = (u8)(n ? (n > 8 ? 8 : n) : 1); }

// Frame cap: waits until `need` field starts went by since the last show (the first one after the
// rest of that show's field, then one per field period; 1/32 field of slack for the vblank
// wait returning right at a start).
static void pace(u32 need) {
  if (!need) return;
  u32 field = k64_tv_type() == K64_TV_PAL ? K64_COUNT_HZ / 50 : K64_COUNT_HZ / 60;
  u32 lines = (VI_V_SYNC & 0x3FF) + 1;
  u32 first = show_line < lines ? (u32)((u64)(lines - show_line) * field / lines) : 0;
  for (;;) {
    u32 el = k64_count() - show_count + field / 32;
    u32 n = el < first ? 0 : 1 + (el - first) / field;
    if (n >= need) return;
    k64_vi_wait_vblank();
  }
}

void k64_display_set_buffers(u32 n) {
  K64_ASSERT(n >= 1 && n <= nalloc);
  want_buf = (u8)n;
}

// The buffer after `shown` is the one acquire() hands out once `shown` is on its way to the screen
// (show sets front to it). With three buffers it is the one that left the screen when the frame
// before `shown` went up, a field after that show: wait for that field start if it has not come.
// Not with two (it is the one on screen) nor across a double / triple switch (the next show waits
// for the vblank and breaks the order).
const k64_surface_t *k64_display_next(const k64_surface_t *shown) {
  if (nbuf < 3 || (want_buf && want_buf != nbuf) || swap_due) return NULL;
  if (same_field()) k64_vi_wait_vblank();
  return &surf[(shown->index + 1) % nbuf];
}

void k64_display_set_filters(bool antialias, bool dither_filter) {
  u32 c = vi_ctrl & ~((3u << 8) | VI_DIVOT | VI_DEDITHER);
  c |= antialias ? (VI_AA_FULL | VI_DIVOT) : VI_AA_RESAMPLE;
  if ((c & 3) == VI_TYPE_16 && dither_filter) c |= VI_DEDITHER;
  vi_ctrl = c;
  vblank_bounded();   // a filter change in the middle of a frame can hang the VI too
  VI_CTRL = c;
}

u32 k64_display_buffers(void) { return want_buf ? want_buf : nbuf; }

u32 k64_display_allocated(void) { return nalloc; }

// Triple buffering does not wait for the vblank: the VI latches VI_ORIGIN at the start of
// each field, so a write at any time is shown from the next field on, without tearing. The
// only rule is one swap per field, otherwise the buffer replaced last time could still be
// on screen when it is handed out again. A field start has passed when V_CURRENT went back
// down, or when more than a field period went by (same_field). Deferred double buffering
// (k64_display_defer_swap) uses the same rule: show() only writes the origin, the next
// acquire() waits for the field start if it has not come yet.

void k64_display_show(const k64_surface_t *s) {
  k64_time();                       // keeps the 64-bit time base ahead of Count wraps
  if (!k64_gtime_is_manual()) k64_gtime_frame();   // fixed game clock: one step per shown frame
  bool sw = want_buf && want_buf != nbuf;
  if (want_buf) { nbuf = want_buf; want_buf = 0; }
  // frame cap: a swap at most every min_fields fields (double buffering waits one more below)
  if (min_fields > 1 && show_count) pace(nbuf < 3 || sw ? min_fields - 1u : min_fields);
  if (nbuf == 2 && defer_swap && !sw) {
    // the swap of the last show must be done before this one replaces its buffer
    if (swap_due && same_field()) k64_vi_wait_vblank();
    swap_due = true;
    show_line = VI_V_CURRENT & ~1u;
    show_count = k64_count();
  } else if (nbuf < 3 || sw) {
    k64_vi_wait_vblank();
    swap_due = false;
    show_line = VI_V_CURRENT & ~1u;   // a switch to triple: this swap counts for the field
    show_count = k64_count();
  } else {
    // Same field as the last show: a second swap in one field would be unsafe, so wait for
    // the next field start.
    if (same_field())
      k64_vi_wait_vblank();
    else
      frames++;
    show_line = VI_V_CURRENT & ~1u;
    show_count = k64_count();
  }
  if (scanning) {                     // leave the k64_display_scan window: own scaler setup back
    VI_WIDTH = own_width;
    VI_X_SCALE = (own_width * 1024u) / 640u;
    VI_Y_SCALE = (own_height * 1024u) / 240u;
    scanning = false;
  }
  if (k64_vi_interlaced) {
    // The vblank interrupt may already have run for this field: apply its origin here too.
    u32 ie = k64_irq_disable();
    set_field_origins(K64_PHYS(s->pixels), s->stride, field_lines);
    VI_ORIGIN = k64_vi_field[(VI_V_CURRENT & 1) * 2];
    k64_irq_restore(ie);
  } else {
    VI_ORIGIN = K64_PHYS(s->pixels);
  }
  front = s->index;
}

void k64_display_scan(u32 phys, u16 width, u16 height, u16 stride_px) {
  K64_ASSERT(width && width <= 640 && height && height <= 480 &&
             stride_px >= width);
  // The registers latch at the field start like VI_ORIGIN: written together outside the
  // active area nothing tears. The same window elsewhere (a PS1 flip) only moves the origin,
  // as k64_display_show does: no wait.
  u32 key = (u32)width | (u32)height << 10 | (u32)stride_px << 20;
  if (!scanning || key != scan_key) k64_vi_wait_vblank();
  scan_key = key;
  u32 ie = k64_irq_disable();
  VI_WIDTH = stride_px;
  VI_X_SCALE = (width * 1024u) / 640u;          // input pixels per output pixel, 2.10
  VI_Y_SCALE = (height * 1024u) / 240u;         // over 240 lines each field skips the other's
  if (k64_vi_interlaced) {
    // Over 240 lines the fields take alternate lines (field 0 one line down); up to 240 both
    // fields scan the same lines.
    set_field_origins(phys, stride_px * surf[0].bpp, height > 240);
    VI_ORIGIN = k64_vi_field[(VI_V_CURRENT & 1) * 2];
  } else {
    VI_ORIGIN = phys;
  }
  k64_irq_restore(ie);
  scanning = true;
}

const k64_surface_t *k64_display_front(void) { return &surf[front]; }
