// kestrel64-sdk — RDP command stream (RDRAM mode, ring of blocks, incremental DPC_END).
#include <k64/rdp.h>
#include <k64/tex.h>
#include <k64/cpu.h>
#include <k64/mem.h>
#include <k64/debug.h>
#include <k64/rsp.h>

#define RDP_BLOCKS      4
#define RDP_BLOCK_WORDS 2048          // 16 KB per block
_Static_assert(RDP_BLOCKS * RDP_BLOCK_WORDS * 8 == K64_RDP_RING_BYTES, "ring size");

k64_rdp_stream_t k64_rdp;
k64_rdp_state_t  k64_rdps;
// CPU pointer to each ring block; set by k64_rdp_init_at.
static u64 *blocks[RDP_BLOCKS];
static bool block_started;            // DPC_START issued for the current block
// DPC_STATUS bits the next DPC_START / END waits out: CMD_BUSY after a SYNC_FULL nobody waited for.
static u32 start_wait;
static bool finish_pending;   // k64_rdp_finish queued a SYNC_FULL nobody waited for yet
// A SYNC_FULL handed over is done once the RDP is idle: right after its DPC_END the RDP may not have
// taken the transfer yet (START / END valid, DMA busy) and CMD_BUSY still reads 0 (hwfix).
#define SYNCF_WAIT (DPC_ST_CMD_BUSY | DPC_ST_DMA_BUSY | DPC_ST_END_VALID | DPC_ST_START_VALID)

void k64_rdp_init(void) {
  k64_rdp_init_at(k64_mem_alloc(K64_ZONE_HEAP, K64_RDP_RING_BYTES, 64));
}

extern volatile u8 k64_dp_irq;   // runtime.c: set by the thread ISR when it acknowledges MI_INTR_DP

void k64_rdp_init_at(void *mem) {
  K64_ASSERT(((u32)mem & 7) == 0);
  for (int i = 0; i < RDP_BLOCKS; i++)
    blocks[i] = (u64 *)mem + i * RDP_BLOCK_WORDS;
  k64_rdp.block_idx = 0;
  k64_rdp.block = k64_rdp.cur = k64_rdp.sent = k64_rdp.lim = blocks[0];
  k64_rdp.end = blocks[0] + RDP_BLOCK_WORDS;
  block_started = false;
  start_wait = 0;
  // Reset the RDP interface (XBUS, freeze, flush) and the MI DP interrupt before first use.
  DPC_STATUS = DPC_WR_CLR_XBUS | DPC_WR_CLR_FREEZE | DPC_WR_CLR_FLUSH;
  k64_dp_irq = 0;
  MI_MODE = MI_MODE_CLR_DP;
  // Cached RDP state starts as unknown (all ones / 0xDEADBEEF) so the first setter always emits.
  k64_rdps = (k64_rdp_state_t){ .other_modes = ~0ull, .combine = ~0ull,
    .fill_color = 0xDEADBEEF, .prim_color = 0xDEADBEEF, .env_color = 0xDEADBEEF,
    .blend_color = 0xDEADBEEF, .fog_color = 0xDEADBEEF };
}

// MI_INTR_DP, or the thread ISR that acknowledged it (K64_EVENT_DP in use).
static inline bool dp_done(void) { return (MI_INTR & MI_INTR_DP) || k64_dp_irq; }
static inline void dp_ack(void) { k64_dp_irq = 0; MI_MODE = MI_MODE_CLR_DP; }

// Waits out a SYNC_FULL nobody waited for (start_wait): the RDP idle in DPC_STATUS AND its DP interrupt
// visible. The status can read idle a little before MI_INTR_DP rises; acknowledging in
// that window left the interrupt to rise afterwards, stale: the next wait_dp / wait_idle returned at
// once, with the new SYNC_FULL still running, cleared start_wait and queued DPC_START / END behind
// it (hangs the RDP: "sync_full never done"). Bounded (2 ms) only so a SYNC_FULL whose interrupt
// was consumed elsewhere cannot hang; a normal one rises within microseconds.
static void sync_wait_done(u32 mask) {
  while (DPC_STATUS & mask) {}
  u32 t = k64_count();
  while (!dp_done() && k64_count() - t < K64_COUNT_HZ / 500) {}
}

void k64_rdp_flush(void) {
  u64 *a = k64_rdp.sent, *b = k64_rdp.cur;
  if (a == b) return;
  // The RDP reads RDRAM: write back the CPU's commands in [sent, cur) first.
  k64_dcache_writeback(a, (u32)((u8*)b - (u8*)a));
  // A SYNC_FULL still running must finish before any DPC_START / DPC_END: the RDP hangs when
  // a transfer is queued or extended during one.
  if (start_wait) {
    sync_wait_done(start_wait);
    start_wait = 0;
    // That SYNC_FULL (the RSP's, or the one of k64_rdp_finish) is done and raised MI_INTR_DP,
    // which nobody acknowledges: left set, wait_dp / k64_rdp_finished would return at once
    // for the next SYNC_FULL, before the RDP is idle. finish's one is consumed here.
    dp_ack();
    finish_pending = false;
  }
  // One DPC_START per block; later flushes only extend DPC_END while the RDP is reading.
  if (!block_started) {
    while (DPC_STATUS & DPC_ST_START_VALID) {}      // previous START not consumed yet
    DPC_START = K64_PHYS(a);
    block_started = true;
  }
  DPC_END = K64_PHYS(b);                             // extends the transfer in flight
  k64_rdp.sent = b;
}

// Lines claimed with create-dirty past the cursor hold garbage: drop them before anyone else
// writes there, or their eviction (maybe a whole ring lap later) lands over newer commands.
static void drop_ahead(void) {
  u32 a = ((u32)k64_rdp.cur + 15) & ~15u;
  if ((u32)k64_rdp.lim > a) k64_dcache_invalidate((void *)a, (u32)k64_rdp.lim - a);
  k64_rdp.lim = k64_rdp.cur;
}

void k64_rdp_overflow(void) {
  k64_rdp_flush();
  drop_ahead();
  // Next block is free once the RDP has accepted the current block's START: from then on it
  // only ever reads the current block (or is idle).
  if (DPC_STATUS & DPC_ST_START_VALID) {
    u32 t = k64_count();
    while (DPC_STATUS & DPC_ST_START_VALID) {}
    k64_rdps.stat_stall += k64_count() - t;
  }
  k64_rdp.block_idx = (k64_rdp.block_idx + 1) % RDP_BLOCKS;
  k64_rdp.block = k64_rdp.cur = k64_rdp.sent = k64_rdp.lim = blocks[k64_rdp.block_idx];
  k64_rdp.end = k64_rdp.block + RDP_BLOCK_WORDS;
  block_started = false;
}

#define RDP_AHEAD_LINES 16            // lines prepared per k64_rdp_more
#define RDP_CHUNK_WORDS 256           // pending words that trigger an early, non-blocking flush

// Flush only if it needs no spin: no DPC_START still pending (when this block has none yet) and
// no SYNC_FULL running. Else the words wait for the next chance, at most a block later.
static void flush_nowait(void) {
  if (start_wait && (DPC_STATUS & start_wait)) return;
  if (!block_started && (DPC_STATUS & DPC_ST_START_VALID)) return;
  k64_rdp_flush();
}

void k64_rdp_more(u32 n) {
  // Not enough room left in this block for n words: move on to the next ring block.
  if (k64_rdp.cur + n > k64_rdp.end) k64_rdp_overflow();
  // A chunk written since the last DPC_END: hand it over now, so the RDP starts on it while the
  // CPU writes the rest (one writeback + one register store per 2 KB, no wait).
  else if (k64_rdp.cur - k64_rdp.sent >= RDP_CHUNK_WORDS) flush_nowait();
  // Lines from the first one not prepared yet up to past cur + n, a few ahead, within the block
  u32 a = ((u32)(k64_rdp.lim > k64_rdp.cur ? k64_rdp.lim : k64_rdp.cur) + 15) & ~15u;
  u32 to = ((u32)(k64_rdp.cur + n) + RDP_AHEAD_LINES * 16 - 1) & ~15u;
  if (to > (u32)k64_rdp.end) to = (u32)k64_rdp.end;
  // Create-dirty claims each line without reading RDRAM: the commands overwrite all of it.
  for (; a < to; a += 16) K64_CACHE_OP(K64_D_CREATE_DIRTY, a);
  k64_rdp.lim = (u64 *)to;
}

void k64_rdp_ring_export(k64_rdp_ring_t *r) {
  k64_rdp_flush();
  drop_ahead();                       // the other producer writes from the cursor on
  for (int i = 0; i < RDP_BLOCKS; i++) r->block[i] = K64_PHYS(blocks[i]);
  r->idx = k64_rdp.block_idx;
  r->cur = K64_PHYS(k64_rdp.cur);
  r->end = K64_PHYS(k64_rdp.end);
  r->started = block_started;
  r->syncf = start_wait;
}

void k64_rdp_ring_to_dmem(u32 ring, u32 syncf) {
  k64_rdp_ring_t r;
  k64_rdp_ring_export(&r);
  const u32 *w = (const u32 *)&r;
  for (u32 i = 0; i < __builtin_offsetof(k64_rdp_ring_t, syncf) / 4; i++) k64_dmem_write(ring + i * 4, w[i]);
  k64_dmem_write(syncf, r.syncf);
}

void k64_rdp_ring_from_dmem(u32 ring, u32 syncf) {
  k64_rdp_ring_t r;
  u32 *w = (u32 *)&r;
  for (u32 i = 0; i < __builtin_offsetof(k64_rdp_ring_t, syncf) / 4; i++) w[i] = k64_dmem_read(ring + i * 4);
  r.syncf = k64_dmem_read(syncf);
  k64_rdp_ring_import(&r);
}

void k64_rdp_ring_import(const k64_rdp_ring_t *r) {
  K64_ASSERT(r->idx < RDP_BLOCKS && (r->cur & 7) == 0);
  k64_rdp.block_idx = r->idx;
  k64_rdp.block = blocks[r->idx];
  k64_rdp.cur = k64_rdp.sent = k64_rdp.lim = (u64 *)K64_KSEG0(r->cur);
  k64_rdp.end = (u64 *)K64_KSEG0(r->end);
  block_started = r->started != 0;
  start_wait = r->syncf ? (r->syncf | SYNCF_WAIT) : 0;
  // The line holding the new cursor may sit stale in D$ (an earlier lap of the ring): the
  // next CPU store would merge into it and write the other producer's bytes back over.
  k64_dcache_invalidate((void *)((u32)k64_rdp.cur & ~15u), 16);
}

static u32 ext_n;                     // words reserved by k64_rdp_ext_begin (0: none)

u32 k64_rdp_ext_begin(u32 n) {
  K64_ASSERT(n > 0 && n <= RDP_BLOCK_WORDS && !ext_n);
  if (k64_rdp.cur + n > k64_rdp.end) k64_rdp_overflow();
  else { k64_rdp_flush(); drop_ahead(); }
  ext_n = n;
  return K64_PHYS(k64_rdp.cur);
}

void k64_rdp_ext_end(u32 used) {
  K64_ASSERT(ext_n && used <= ext_n);
  ext_n = 0;
  if (!used) return;
  u64 *a = k64_rdp.cur, *b = a + used;
  // The producer wrote RDRAM: a line over the range still in D$ (the CPU's last commands
  // before it, or an earlier lap of the ring) would be merged into by the next CPU store and
  // written back over the producer's words. Those lines are clean (ext_begin flushed the
  // CPU's commands, earlier laps were flushed when sent), so a writeback-invalidate drops them
  // exactly like an invalidate, and past the D$ size it walks the 512 lines by index instead
  // of one Hit op per line of the range (up to 1024 for a full block).
  u32 la = (u32)a & ~15u, lb = ((u32)b + 15) & ~15u;
  k64_dcache_writeback_invalidate((void *)la, lb - la);
  k64_rdp.cur = k64_rdp.lim = b;
  k64_rdp_flush();                    // writeback of [sent, cur) misses the cache: DPC_END only
}

static u32 exec_a, exec_b;            // physical range of the last k64_rdp_exec transfer

void k64_rdp_exec(const void *cmds, u32 words) {
  K64_ASSERT(((u32)cmds & 7) == 0 && !ext_n);
  if (!words) return;
  // Close the current block (flush + wait for its START to be taken) and move to the next:
  // the ring goes on there with a fresh DPC_START queued behind this transfer.
  k64_rdp_overflow();
  if (start_wait) { sync_wait_done(start_wait); start_wait = 0; }
  while (DPC_STATUS & DPC_ST_START_VALID) {}
  exec_a = K64_PHYS(cmds);
  exec_b = exec_a + words * 8;
  DPC_START = exec_a;
  DPC_END = exec_b;
}

bool k64_rdp_reading(const void *cmds, u32 words) {
  u32 a = K64_PHYS(cmds), b = a + words * 8;
  u32 cur = DPC_CURRENT;
  if (cur >= a && cur < b) return true;             // reading it now
  if (exec_b <= a || exec_a >= b) return false;     // not the last queued transfer
  // the last exec, its START still queued behind the transfer in flight
  if ((DPC_STATUS & DPC_ST_START_VALID) && !(cur >= exec_a && cur <= exec_b)) return true;
  exec_a = exec_b = 0;                              // past it for good
  return false;
}

void k64_rdp_forget(void) {
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  k64_rdps.other_modes = k64_rdps.combine = ~0ull;
  k64_rdps.fill_color = k64_rdps.prim_color = k64_rdps.env_color = 0xDEADBEEF;
  k64_rdps.blend_color = k64_rdps.fog_color = 0xDEADBEEF;
  k64_tex_tmem_forget();      // TMEM residency and cached tiles are RDP state too
  // color_image / z_image stay: k64_rdp_clear uses them as the attached surfaces.
}

bool k64_rdp_busy(void) {
  return (DPC_STATUS & (DPC_ST_START_VALID | DPC_ST_CMD_BUSY | DPC_ST_PIPE_BUSY | DPC_ST_DMA_BUSY)) != 0;
}

static u32 finish_cur;        // stream cursor right after it

static void wait_dp(u32 t0) {
  while (!dp_done())
    if (k64_count() - t0 > 2 * K64_COUNT_HZ)   // a frame is milliseconds: this is a hang
      k64_panic("rdp: sync_full never done\nDPC %08x %08x %08x st %04x\nSP %08x PC %03x",
                (unsigned)DPC_START, (unsigned)DPC_END, (unsigned)DPC_CURRENT,
                (unsigned)DPC_STATUS, (unsigned)SP_STATUS, (unsigned)SP_PC);
  dp_ack();
}

void k64_rdp_finish(void) {
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = false;
  // one outstanding SYNC_FULL at a time: wait for the previous one only (what was queued after
  // it keeps running)
  if (finish_pending) {
    finish_pending = false;
    wait_dp(k64_count());
  }
  k64_rdp_put(k64_rdpc_sync_full());
  k64_rdp_flush();
  finish_pending = true;
  finish_cur = (u32)(uintptr_t)k64_rdp.cur;
  // The SYNC_FULL is running: the next flush must not queue / extend DPC_END until it is done.
  start_wait = SYNCF_WAIT;
}

bool k64_rdp_finished(void) {
  return !finish_pending || dp_done();
}

void k64_rdp_wait_idle(void) {
  u32 t0 = k64_count();
  if (finish_pending) {
    finish_pending = false;
    wait_dp(t0);
    if ((u32)(uintptr_t)k64_rdp.cur == finish_cur) {   // nothing queued after it: idle now
      k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = false;
      start_wait = 0;
      k64_rdp_overflow();
      return;
    }
  }
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = false;
  if (start_wait && k64_rdp.cur == k64_rdp.sent) {
    // The last command handed to the RDP is already a SYNC_FULL (the other producer's): no
    // second one, CMD_BUSY drops once it is done (nothing follows it).
    while (DPC_STATUS & SYNCF_WAIT)
      if (k64_count() - t0 > 2 * K64_COUNT_HZ)
        k64_panic("rdp: sync_full never done\nDPC %08x %08x %08x st %04x",
                  (unsigned)DPC_START, (unsigned)DPC_END, (unsigned)DPC_CURRENT,
                  (unsigned)DPC_STATUS);
    sync_wait_done(0);                                // its DP interrupt may rise just after the status drops
    dp_ack();
    start_wait = 0;
    k64_rdp_overflow();
    return;
  }
  // SYNC_FULL raises the DP interrupt once the RDP has drained everything queued so far.
  k64_rdp_put(k64_rdpc_sync_full());
  k64_rdp_flush();
  wait_dp(t0);
  start_wait = 0;                                   // the RDP is idle: nothing to wait out
  // Start the next frame on a fresh block boundary: keeps DPC buffers short and lets the
  // ring recycle without ever waiting on START_VALID mid-frame.
  k64_rdp_overflow();
}

u32 k64_rdp_clock(void) { return DPC_CLOCK & 0xFFFFFF; }

void k64_rdp_attach(u32 fmt, u32 siz, u32 width, u32 height, void *color, void *z) {
  k64_rdp_pipe_guard();
  u32 c = K64_PHYS(color);
  // Re-emit the image setter only when the image changed (cached state). The address alone is
  // not enough: a display mode change reuses the same buffer at another width.
  if (c != k64_rdps.color_image || fmt != k64_rdps.att_fmt || siz != k64_rdps.att_siz || width != k64_rdps.att_w) {
    k64_rdp_put(k64_rdpc_color_image(fmt, siz, width, c));
    k64_rdps.color_image = c;
  }
  k64_rdps.att_fmt = fmt; k64_rdps.att_siz = siz; k64_rdps.att_w = width; k64_rdps.att_h = height;
  if (z) {
    u32 zp = K64_PHYS(z);
    if (zp != k64_rdps.z_image) { k64_rdp_put(k64_rdpc_z_image(zp)); k64_rdps.z_image = zp; }
  }
  k64_rdp_put(k64_rdpc_scissor(0, 0, width * 4, height * 4));
}

void k64_rdp_clear_z(void) {
  u32 w = k64_rdps.att_w, h = k64_rdps.att_h;
  k64_rdp_set_other_modes(K64_OM_FILL);
  if (!k64_rdps.z_image) return;
  // Z buffer is a 16-bit image: draw into it as a color image with the max depth value.
  k64_rdp_pipe_guard();
  k64_rdp_put(k64_rdpc_color_image(K64_FMT_RGBA, K64_SIZ_16, w, k64_rdps.z_image));
  // 0xFFFC is the far depth in the RDP's Z encoding, in both 16-bit halves of the fill word.
  k64_rdp_set_fill_color(0xFFFCFFFC);
  k64_rdp_fill_rect(0, 0, w, h);
  k64_rdp_pipe_guard();
  k64_rdp_put(k64_rdpc_color_image(k64_rdps.att_fmt, k64_rdps.att_siz, w, k64_rdps.color_image));
}

void k64_rdp_clear(u32 fill, bool clear_z) {
  u32 w = k64_rdps.att_w, h = k64_rdps.att_h;
  if (clear_z) k64_rdp_clear_z();
  else k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(fill);
  k64_rdp_fill_rect(0, 0, w, h);
}
