// kestrel64-sdk — time base and deadline timers.
//
// Time is a 64-bit tick count at K64_COUNT_HZ (46.875 MHz), built by extending COP0 Count,
// which wraps every ~91.6 s. The extension only sees a wrap if k64_time() runs at least once
// per wrap period; k64_display_show() and k64_timer_poll() call it, so any game that shows
// frames or polls timers is covered.
//
// Timers are polled, not interrupt driven (the runtime runs with interrupts masked): the
// main loop calls k64_timer_poll(), which runs the callbacks whose deadline has passed, in
// deadline order. A callback may start or stop any timer, itself included; a timer it arms
// runs on a later poll (each poll works on one time snapshot, so it always terminates, even
// with zero delays). Lateness is
// bounded by how often the loop polls (once per frame = up to a frame late).
//
// Periodic timers keep their phase: the next deadline is the previous one plus the period,
// never "now + period", so they do not drift. If the loop falls more than a period behind,
// the missed periods are skipped (counted in `overruns`) instead of firing in a burst.
#pragma once
#include "hw.h"

#define K64_TICKS_US(us)  ((u64)(us) * K64_COUNT_HZ / 1000000u)
#define K64_TICKS_MS(ms)  ((u64)(ms) * (K64_COUNT_HZ / 1000u))

// Monotonic ticks since boot (64-bit, does not wrap in practice).
u64 k64_time(void);
K64_INLINE u64 k64_time_us(void) { return k64_time() * 1000000u / K64_COUNT_HZ; }
K64_INLINE u64 k64_ticks_to_us(u64 t) { return t * 1000000u / K64_COUNT_HZ; }

// Game clock: the time a game sees (k64sdl's SDL_GetTicks, SDL_Delay, timers, performance
// counter and wait timeouts read it). By default it is k64_time(). In fixed mode it only
// moves by `step` ticks per k64_display_show(), by 1 ms per wait round (k64_gtime_wait) and
// by 1 ms per 20000 reads without a show (so busy-wait loops end): what the game does each
// frame no longer depends on how fast its code runs, and two builds of the same game give
// the same frames. For A/B tests and profiling of ports; real time stays in k64_time().
// Call k64_gtime_fixed before the game first reads the time; 0 = back to real time.
void k64_gtime_fixed(u64 step);
bool k64_gtime_is_fixed(void);
u64 k64_gtime(void);
// One round of a wait that ends at game time `end`: in fixed mode moves the game clock
// forward by at most 1 ms towards `end`; in real mode does nothing.
void k64_gtime_wait(u64 end);
// Frame boundary: in fixed mode moves the game clock by the step (k64_display_show calls it).
void k64_gtime_frame(void);
// Manual stepping (fixed mode only): k64_display_show no longer steps the clock, the game calls
// k64_gtime_frame itself at a point of its own flow. A show can happen at a different place of
// the game's work depending on how fast the code runs (async present), a game-side step cannot.
void k64_gtime_manual(bool manual);
bool k64_gtime_is_manual(void);

typedef struct k64_timer k64_timer_t;
typedef void (*k64_timer_fn)(k64_timer_t *t, void *arg);

struct k64_timer {
  u64 deadline;           // absolute, in k64_time() ticks
  u64 period;             // 0 = one-shot
  k64_timer_fn fn;
  void *arg;
  u32 overruns;           // periods skipped because the loop polled too late
  bool active;
  k64_timer_t *next;      // internal: pending list, sorted by deadline
};

// (Re)starts `t`: first call after `delay` ticks, then every `period` ticks (0 = once).
void k64_timer_start(k64_timer_t *t, u64 delay, u64 period, k64_timer_fn fn, void *arg);
void k64_timer_stop(k64_timer_t *t);
// Runs every due callback. Returns how many ran.
u32 k64_timer_poll(void);
// Ticks until the earliest deadline (0 if one is due, ~0 if no timer is running).
u64 k64_timer_next(void);
