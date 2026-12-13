// kestrel64-sdk — AI output: three rotating buffers fed through the AI's two-entry DMA queue.
//
// The AI plays one buffer and holds one queued. While its queue is not full it holds at most
// the last buffer submitted, so the one after it (two submissions back) is free to fill.
#include <k64/k64.h>

#define AUDIO_BUFS 3

static s16 *bufs[AUDIO_BUFS];
static u32 nframes, out_rate, next_buf;
static bool filling;
static u32 cap;                                // frames the buffers hold: a new init reuses them
static u32 cur;                                // frames of the buffer handed out (k64_audio_frames)
static u32 period_q4;                          // k64_audio_next_var: output frames between calls, EMA, Q4
static u32 delay_q4;                           // output frames from k64_audio_next_var to its submit, EMA, Q4
static u64 last_t, t_call;
static u32 gaps;                               // calls that found the AI idle after a submit
static bool started;

// The AI sample rate is this TV standard's VI clock divided by an integer (k64_audio_init).
static u32 vi_clock(void) {
  switch (k64_tv_type()) {
  case K64_TV_PAL:  return 49656530;
  case K64_TV_MPAL: return 48628316;
  default:          return 48681812;
  }
}

void k64_audio_init(u32 rate, u32 frames) {
  K64_ASSERT((frames & 3) == 0 && frames > 0);
  u32 clock = vi_clock();
  u32 dac = (2 * clock / rate + 1) / 2;        // rounded divider
  u32 bits = dac / 66;
  if (bits > 16) bits = 16;
  // the registers hold the divider minus one
  AI_DACRATE = dac - 1;
  AI_BITRATE = bits - 1;
  AI_CONTROL = 1;                              // DMA enable
  out_rate = clock / dac;
  nframes = frames;
  for (u32 i = 0; i < AUDIO_BUFS; i++) {
    if (frames > cap)                          // AI DMA reads them: any bank will do, so a full heap spills to fb
    {
      // 16 bytes extra: a buffer that would end on an 8 KB boundary starts 16 later (see k64_audio_submit)
      bufs[i] = k64_mem_alloc(k64_mem_largest_free(K64_ZONE_HEAP) >= frames * 4 + 32 ? K64_ZONE_HEAP : K64_ZONE_FB,
                              frames * 4 + 16, 16);
      if (((K64_PHYS(bufs[i]) + frames * 4) & 0x1FFF) == 0) bufs[i] += 8;   // s16 *: 8 samples = 16 bytes
    }
    // silence: a buffer queued before the game fills it plays as quiet
    for (u32 k = 0; k < frames * 2; k++) bufs[i][k] = 0;
    // the AI DMA reads RDRAM, not the cache
    k64_dcache_writeback(bufs[i], frames * 4);
  }
  if (frames > cap) cap = frames;
  next_buf = 0;
  filling = false;
  cur = frames;
  period_q4 = delay_q4 = 0;
  last_t = t_call = 0;
  started = false;
}

u32 k64_audio_rate(void)   { return out_rate; }
u32 k64_audio_frames(void) { return cur; }
u32 k64_audio_gaps(void)   { return gaps; }

s16 *k64_audio_next(void) {
  // the buffer handed out stays the same until it is submitted
  if (filling) return bufs[next_buf];
  // AI queue full (both entries taken): no buffer this frame
  if (AI_STATUS & AI_ST_FULL) return NULL;
  filling = true;
  cur = nframes;
  return bufs[next_buf];
}

static u32 to_frames(u64 ticks) { return (u32)(ticks * out_rate / K64_COUNT_HZ); }

// Variable size. The AI queue holds two buffers (one playing, one waiting), so a new one can only
// go in once the one playing is the last: at a call that finds `L` frames left of it, the next call
// that can queue again comes k periods later (k = L / period rounded up, at least 1) and its buffer
// lands `delay` after that (the mix runs between next and submit). The new buffer must cover up to
// then plus a margin: k * period + delay + margin - L frames. Period and delay are EMAs in frames.
s16 *k64_audio_next_var(u32 *frames) {
  if (filling) { *frames = cur; return bufs[next_buf]; }
  u64 t = k64_time();
  u32 el = last_t ? to_frames(t - last_t) : nframes;
  last_t = t;
  if (el > nframes) el = nframes;
  period_q4 = period_q4 ? (period_q4 * 3 + (el << 4)) >> 2 : el << 4;
  u32 st = AI_STATUS;
  if (st & AI_ST_FULL) return NULL;
  if (!(st & AI_ST_BUSY) && started) gaps++;
  // AI_LEN reads what is left of the buffer playing (the queue is not full: nothing behind it)
  u32 left = st & AI_ST_BUSY ? AI_LEN / 4 : 0;
  u32 p = (period_q4 >> 4) | 1, k = left <= p ? 1 : (left + p - 1) / p;
  u32 need = k * p + (delay_q4 >> 4) + p / 4 + 32;
  u32 n = need > left ? (need - left + 3) & ~3u : 0;
  if (n < 64) n = 64;
  if (n > nframes) n = nframes;
  t_call = t;
  cur = n;
  *frames = n;
  filling = true;
  return bufs[next_buf];
}

void k64_audio_submit(s16 *buf) {
  K64_ASSERT(filling && buf == bufs[next_buf]);
  while (AI_STATUS & AI_ST_FULL) {}              // poll for a free queue entry
  // Hardware bug (libultra's osAiSetNextBuffer works around it): a DMA that ends exactly on an 8 KB boundary
  // makes the next one start at the wrong address. Ending 4 frames early avoids it (init already moves the
  // fixed-size buffers off the boundary; this is for the variable lengths and for buffers reused at another size).
  u32 len = cur * 4;
  if (((K64_PHYS(buf) + len) & 0x1FFF) == 0) len -= 16;
  AI_DRAM_ADDR = K64_PHYS(buf);
  AI_LEN = len;
  if (t_call) {                                // k64_audio_next_var: how long the fill took
    u32 d = to_frames(k64_time() - t_call);
    if (d > nframes) d = nframes;
    delay_q4 = started ? (delay_q4 * 3 + (d << 4)) >> 2 : d << 4;
    t_call = 0;
  }
  started = true;
  AI_STATUS = 0;                               // acknowledge the AI interrupt (masked anyway)
  filling = false;
  next_buf = next_buf + 1 == AUDIO_BUFS ? 0 : next_buf + 1;
}

void k64_audio_stop(void) {
  if (!cap) return;
  while (AI_STATUS & (AI_ST_FULL | AI_ST_BUSY)) {}   // the queued buffers play out
  AI_CONTROL = 0;
  AI_STATUS = 0;
  cap = 0;
  started = false;
  filling = false;
  for (u32 i = 0; i < AUDIO_BUFS; i++) bufs[i] = 0;
}
