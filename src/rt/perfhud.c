// Performance HUD: see include/k64/perfhud.h.
#include <k64/k64.h>
#include <k64/perfhud.h>

extern const u8 k64_font8x8[96][8];

static bool on = K64_PERFHUD != 0;
static u32 t0, nfr;                      // window start (Count), frames counted in it (0 = not started)
static u32 waits[K64_PERFHUD_WAITS];
static u32 rsp_ticks, rsp_t;
static bool rsp_run, rsp_seen;
static u32 dp_pipe, dp_clk, dp_p0, dp_c0;
static k64_perfhud_stats_t st;

void k64_perfhud_enable(bool e) { on = e; nfr = 0; }
bool k64_perfhud_on(void) { return on; }

u32 k64_perfhud_wait_begin(void) { return on ? k64_count() : 0; }

u32 k64_perfhud_wait_end(u32 w0, int kind)
{
  if (!on) return 0;
  u32 d = k64_count() - w0;
  waits[(u32)kind < K64_PERFHUD_WAITS ? kind : K64_PERFHUD_WAIT_OTHER] += d;
  return d;
}

void k64_perfhud_rsp_poll(bool waited)
{
  if (!on) return;
  u32 now = k64_count();
  bool run = !(SP_STATUS & SP_ST_HALT);
  // a halt seen at the end of a wait counts as running until now; one seen in passing, half-way
  if (rsp_run) rsp_ticks += run || waited ? now - rsp_t : (now - rsp_t) / 2;
  rsp_run = run;
  rsp_t = now;
  rsp_seen = true;
}

static void restart(u32 now)
{
  t0 = now;
  nfr = 1;
  __builtin_memset(waits, 0, sizeof waits);
  rsp_ticks = dp_pipe = dp_clk = 0;
}

static u32 per_frame_us(u32 ticks, u32 frames)
{
  return (u32)((u64)ticks * 1000000u / ((u64)K64_COUNT_HZ * frames));
}

bool k64_perfhud_frame(u32 window_ms)
{
  if (!on) return false;
  u32 now = k64_count();
  k64_perfhud_rsp_poll(false);
  u32 pb = DPC_PIPEBUSY & 0xFFFFFF, ck = DPC_CLOCK & 0xFFFFFF;   // 24 bits: wrap in ~0.27 s, sampled every frame
  if (nfr) { dp_pipe += (pb - dp_p0) & 0xFFFFFF; dp_clk += (ck - dp_c0) & 0xFFFFFF; }
  dp_p0 = pb; dp_c0 = ck;
  if (!nfr) { restart(now); return false; }
  u32 dt = now - t0;
  if (dt < (u32)((u64)K64_COUNT_HZ * window_ms / 1000u)) { nfr++; return false; }
  u32 f = nfr;                                        // frames that ended in the window
  st.frames = f;
  st.window_ticks = dt;
  st.frame_us = per_frame_us(dt, f);
  st.fps10 = (u32)((u64)f * 10u * K64_COUNT_HZ / dt);
  u32 wt = 0;
  for (int i = 0; i < K64_PERFHUD_WAITS; i++) { st.wait_us[i] = per_frame_us(waits[i], f); wt += waits[i]; }
  st.wait_total_us = per_frame_us(wt, f);
  st.cpu_us = wt < dt ? per_frame_us(dt - wt, f) : 0;
  st.rsp_us = rsp_seen ? per_frame_us(rsp_ticks < dt ? rsp_ticks : dt, f) : 0;
  st.rdp_us = dp_clk ? (u32)((u64)st.frame_us * (dp_pipe < dp_clk ? dp_pipe : dp_clk) / dp_clk) : 0;
  restart(now);
  return true;
}

const k64_perfhud_stats_t *k64_perfhud_stats(void) { return &st; }

int k64_perfhud_format(char *buf, int cap)
{
  u32 ms10 = (st.frame_us + 50) / 100;
  return k64_snprintf(buf, (u32)cap, "%u.%u fps %u.%ums c%u r%u d%u", (unsigned)(st.fps10 / 10), (unsigned)(st.fps10 % 10),
                  (unsigned)(ms10 / 10), (unsigned)(ms10 % 10), (unsigned)((st.cpu_us + 500) / 1000),
                  (unsigned)((st.rsp_us + 500) / 1000), (unsigned)((st.rdp_us + 500) / 1000));
}

static void draw(const k64_surface_t *fb, int x, int y, int width, u16 color, bool box, u16 boxc, const char *text)
{
  int n = (int)__builtin_strlen(text);
  int w = width > 0 ? width : n * 8 + 8;
  int bx = box ? x - 4 : x, by = box ? y - 4 : y, bh = box ? 16 : 8;
  if (bx < 0) bx = 0;
  if (by < 0) by = 0;
  if (bx + w > (int)fb->width) w = (int)fb->width - bx;
  if (by + bh > (int)fb->height) bh = (int)fb->height - by;
  if (w <= 0 || bh <= 0) return;
  if (box)
    for (int r = 0; r < bh; r++) {
      u16 *row = (u16 *)((u8 *)fb->pixels + (by + r) * fb->stride) + bx;
      for (int c = 0; c < w; c++) row[c] = boxc;
    }
  for (int cx = x; *text && cx + 8 <= bx + w; text++, cx += 8) {
    u32 ch = (u32)(*text - 32) < 96 ? (u32)(*text - 32) : 0;
    for (int r = 0; r < 8 && y + r < by + bh; r++) {
      u16 *row = (u16 *)((u8 *)fb->pixels + (y + r) * fb->stride) + cx;
      for (int b = 0; b < 8; b++) if (k64_font8x8[ch][r] >> b & 1) row[b] = color;
    }
  }
  for (int r = 0; r < bh; r++) k64_dcache_writeback((u8 *)fb->pixels + (by + r) * fb->stride + bx * 2, (u32)w * 2);
}

void k64_perfhud_draw_fb(const k64_surface_t *fb, int x, int y, int width, u16 color, const char *text)
{
  draw(fb, x, y, width, color, false, 0, text);
}

void k64_perfhud_draw_fb_box(const k64_surface_t *fb, int x, int y, int width, u16 color, u16 box, const char *text)
{
  draw(fb, x, y, width, color, true, box, text);
}
