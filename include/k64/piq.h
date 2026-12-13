// kestrel64-sdk — queue of cartridge (PI) reads: several requests in flight, completion by ticket.
//
// The PI moves one transfer at a time; the queue keeps the next ones ready so the bus never
// idles between them (read-ahead rings: CD sectors, streamed levels, texture pages). Polled:
// k64_piq_poll() retires the finished transfer and starts the next one. Call it once per frame,
// from the main loop, or from a thread woken by K64_EVENT_PI (k64/thread.h); push / done /
// flush poll too. Not reentrant: one thread per queue.
//
// Other PI users (k64_pi_read, audio streams) can run in between: the queue only starts a
// transfer while the bus is idle, and theirs wait for the queue's one in flight.
#pragma once
#include "pi.h"

typedef struct {
  void *dst;
  u32 rom, len;
} k64_piq_req_t;

typedef struct {
  k64_piq_req_t *req;   // ring of cap requests (caller's storage)
  u32 cap;
  u32 pushed, done;     // tickets: pushed = next one handed out, done = all below it are complete
  bool active;          // request `done` is on the bus
} k64_piq_t;

#define K64_PIQ_FULL 0xFFFFFFFFu

// Empty queue over `req` (cap entries, caller's storage, must outlive the queue).
void k64_piq_init(k64_piq_t *q, k64_piq_req_t *req, u32 cap);
// Queues a read (same alignment as k64_pi_read: dst 8, rom 2, len even). dst is made safe for
// the DMA now: whole lines invalidated, partial edge lines written back first. Do not touch
// dst until the ticket is done. Returns the ticket, or K64_PIQ_FULL when cap reads are pending.
u32 k64_piq_push(k64_piq_t *q, void *dst, u32 rom_addr, u32 len);
// Retires the finished transfer, starts the next. Returns the count of completed tickets.
u32 k64_piq_poll(k64_piq_t *q);
K64_INLINE bool k64_piq_done(k64_piq_t *q, u32 ticket) { return k64_piq_poll(q) > ticket; }
K64_INLINE u32 k64_piq_pending(const k64_piq_t *q) { return q->pushed - q->done; }
// Waits for every queued read.
void k64_piq_flush(k64_piq_t *q);
