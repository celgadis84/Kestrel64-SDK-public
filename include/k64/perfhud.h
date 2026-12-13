// Performance HUD: frame rate, frame time and the load of the CPU, RSP and RDP, averaged over
// a short window, for any program. Near-zero cost: a few COP0 Count reads per frame, and the
// text is a couple of short lines.
//
//   k64_perfhud_enable(true);                  // or build with -DK64_PERFHUD=1
//   ... per frame:
//   u32 t = k64_perfhud_wait_begin();          // around every place the CPU waits (optional)
//   k64_rsp_wait(...);
//   k64_perfhud_wait_end(t, K64_PERFHUD_WAIT_RSP);
//   if (k64_perfhud_frame(500)) k64_perfhud_format(line, sizeof line);   // once per shown frame
//   k64_perfhud_draw_fb(fb, 8, 8, 0, 0xFFC1, line);   // last, over the finished picture (CPU, 8x8 font)
//   or draw `line` with k64_font_draw through the RSP (k64_font_target) as the last thing in the list.
//
// Figures, per frame over the window:
//   cpu  = frame time - the waits reported with k64_perfhud_wait_end
//   rsp  = time the RSP was running, from SP_STATUS looks (k64_perfhud_rsp_poll; 0 if never polled)
//   rdp  = frame time x DPC_PIPEBUSY / DPC_CLOCK (24-bit counters sampled every frame)
//   wait = the waits by kind
#pragma once
#include "hw.h"
#include "vi.h"

#ifndef K64_PERFHUD
#define K64_PERFHUD 0                     // 1: on from the start
#endif

// Kinds of CPU wait (k64_perfhud_wait_end).
enum { K64_PERFHUD_WAIT_RSP, K64_PERFHUD_WAIT_RDP, K64_PERFHUD_WAIT_VI, K64_PERFHUD_WAIT_OTHER, K64_PERFHUD_WAITS };

// Averages of the last closed window.
typedef struct {
  u32 fps10;                              // frames per second x 10
  u32 frame_us;                           // per frame, microseconds
  u32 cpu_us, rsp_us, rdp_us;             // per frame
  u32 wait_us[K64_PERFHUD_WAITS];         // per frame, by kind
  u32 wait_total_us;                      // per frame, all kinds
  u32 frames;                             // frames in the window
  u32 window_ticks;                       // Count ticks the window lasted
} k64_perfhud_stats_t;

// Turns the counting on or off (off: the wait / poll calls return at once). Restarts the window.
void k64_perfhud_enable(bool on);
// Whether it is on.
bool k64_perfhud_on(void);
// Start of a CPU wait: the Count now (0 when off).
u32 k64_perfhud_wait_begin(void);
// End of a CPU wait started at `t0`, counted as `kind`. Returns its length in Count ticks (0 when off).
u32 k64_perfhud_wait_end(u32 t0, int kind);
// Looks at SP_STATUS for the RSP figure: call it after waits (`waited` = the wait was for the RSP,
// so a halt seen now counts as running until now) and from time to time in long CPU stretches.
void k64_perfhud_rsp_poll(bool waited);
// Once per shown frame. Returns true when a window of at least `window_ms` closed and the stats
// were updated.
bool k64_perfhud_frame(u32 window_ms);
// The stats of the last closed window (zeros before the first).
const k64_perfhud_stats_t *k64_perfhud_stats(void);
// "20.7 fps 48.2ms c23 r12 d25" (ms per frame, rounded): fps, frame time, cpu, rsp, rdp.
int k64_perfhud_format(char *buf, int cap);
// Draws `text` with the 8x8 font (no background) on a 16-bit surface and writes
// the rows back from the data cache. `width` 0 = the text's own width. CPU: for the finished picture.
void k64_perfhud_draw_fb(const k64_surface_t *fb, int x, int y, int width, u16 color, const char *text);
// Same over a filled box of colour `box` (4 px margin, 16 rows high).
void k64_perfhud_draw_fb_box(const k64_surface_t *fb, int x, int y, int width, u16 color, u16 box, const char *text);
