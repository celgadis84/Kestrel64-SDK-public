// k64sdl3 — SDL 3 API subset on libk64 (header: sdl/include3/SDL3/SDL.h).
//
// Same machinery as the SDL 1.2 layer, under the SDL 3 names: cooperative threads on
// k64/thread.h, polled timers, the N64 controllers as joysticks, one audio stream feeding
// the AI. Everything that may wait runs K64SDL3_Service and yields to the other threads.
#include <SDL3/SDL.h>
#include <k64/k64.h>
#include <k64/thread.h>
#include <string.h>

#define STACK_SIZE (64 * 1024)
#define THREAD_PRI 100

// ---- errors, log, memory ----

static char err_buf[256];

bool SDL_SetError(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  k64_vsnprintf(err_buf, sizeof err_buf, fmt, ap);
  va_end(ap);
  return false;
}

const char *SDL_GetError(void) { return err_buf; }

static SDL_LogPriority log_min = SDL_LOG_PRIORITY_INFO;
void SDL_SetLogPriorities(SDL_LogPriority prio) { log_min = prio; }

void SDL_LogMessageV(int category, SDL_LogPriority prio, const char *fmt, va_list ap) {
  (void)category;
  if (prio < log_min) return;
  char buf[256];
  k64_vsnprintf(buf, sizeof buf, fmt, ap);
  k64_printf("%s\n", buf);
}

#define LOG_FN(name, prio)                                \
  void name(int category, const char *fmt, ...) {         \
    va_list ap;                                           \
    va_start(ap, fmt);                                    \
    SDL_LogMessageV(category, prio, fmt, ap);             \
    va_end(ap);                                           \
  }
LOG_FN(SDL_LogDebug, SDL_LOG_PRIORITY_DEBUG)
LOG_FN(SDL_LogInfo, SDL_LOG_PRIORITY_INFO)
LOG_FN(SDL_LogWarn, SDL_LOG_PRIORITY_WARN)
LOG_FN(SDL_LogError, SDL_LOG_PRIORITY_ERROR)

void SDL_Log(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO, fmt, ap);
  va_end(ap);
}

bool SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags flags, const char *title, const char *message, SDL_Window *window) {
  (void)window;
  k64_printf("[%s] %s: %s\n", (flags & SDL_MESSAGEBOX_ERROR) ? "error" : (flags & SDL_MESSAGEBOX_WARNING) ? "warning" : "info",
             title ? title : "", message ? message : "");
  return true;
}

void *SDL_malloc(size_t n) { return k64_malloc((u32)n); }
void *SDL_calloc(size_t n, size_t sz) { return k64_calloc((u32)n, (u32)sz); }
void *SDL_realloc(void *p, size_t n) { return k64_realloc(p, (u32)n); }
void SDL_free(void *p) {
  if (p) k64_free(p);
}

// ---- time ----

static u64 t0;
static bool t0_set;

static u64 since_init(void) {
  if (!t0_set) t0 = k64_gtime(), t0_set = true;
  return k64_gtime() - t0;
}

Uint64 SDL_GetTicks(void) { return since_init() / (K64_COUNT_HZ / 1000u); }
Uint64 SDL_GetTicksNS(void) { return since_init() * 1000u / (K64_COUNT_HZ / 1000000u); }
Uint64 SDL_GetPerformanceCounter(void) { return k64_gtime(); }
Uint64 SDL_GetPerformanceFrequency(void) { return K64_COUNT_HZ; }

void K64SDL3_Yield(void) {
  K64SDL3_Service();
  if (k64_thread_self()) k64_thread_yield();
}

void SDL_DelayNS(Uint64 ns) {
  u64 end = k64_gtime() + ns * (K64_COUNT_HZ / 1000000u) / 1000u;
  do K64SDL3_Yield(), k64_gtime_wait(end);
  while (k64_gtime() < end);
}

void SDL_Delay(Uint32 ms) { SDL_DelayNS((Uint64)ms * 1000000u); }

// ---- timers (polled) ----

typedef struct Timer {
  struct Timer *next;
  SDL_TimerID id;
  Uint32 interval;
  u64 due;
  SDL_TimerCallback cb;
  void *userdata;
} Timer;
static Timer *timers;
static SDL_TimerID next_timer = 1;
static u64 timer_cb_due;    // due time of the callback running now (0: none)

// How far a timer may lag behind its schedule and still be caught up by a burst of fires (past it:
// resync from now, no spiral). 8 periods with the fixed game clock (deterministic builds, hashes
// unchanged); in real time at least 100 ms, so a service every frame still fires a 1 ms timer
// (a one-shot that re-arms itself) once per elapsed period and a game counting ticks in its timer
// callback keeps real-time speed at any frame rate.
#define TIMER_CATCHUP_MS 100
static u64 timer_lag_cap(Uint32 interval) {
  u64 c = 8 * K64_TICKS_MS(interval);
  if (!k64_gtime_is_fixed() && c < K64_TICKS_MS(TIMER_CATCHUP_MS)) c = K64_TICKS_MS(TIMER_CATCHUP_MS);
  return c;
}

SDL_TimerID SDL_AddTimer(Uint32 interval, SDL_TimerCallback cb, void *userdata) {
  Timer *t = k64_calloc(1, sizeof *t);
  if (!t || !cb) {
    SDL_free(t);
    SDL_SetError("SDL_AddTimer failed");
    return 0;
  }
  t->id = next_timer++;
  t->interval = interval;
  // a timer added from a timer callback (a one-shot re-arming itself) counts from the time the
  // callback was due, not from now: the clock can be a whole frame past it (fixed game clock),
  // and counting from now would cap such a chain at one fire per frame. Far behind: from now.
  u64 now = since_init(), base = now;
  if (timer_cb_due && interval && timer_cb_due + timer_lag_cap(interval) > now) base = timer_cb_due;
  t->due = base + K64_TICKS_MS(interval);
  t->cb = cb, t->userdata = userdata;
  t->next = timers, timers = t;
  return t->id;
}

bool SDL_RemoveTimer(SDL_TimerID id) {
  for (Timer **p = &timers; *p; p = &(*p)->next) {
    if ((*p)->id == id) {
      Timer *t = *p;
      *p = t->next;
      k64_free(t);
      return true;
    }
  }
  return false;
}

static void timers_service(void) {
  static bool busy;
  if (busy || !timers) return;
  busy = true;
  u64 now = since_init();
  for (Timer *t = timers, *n; t; t = n) {
    n = t->next;
    if (now < t->due) continue;
    SDL_TimerID id = t->id;
    timer_cb_due = t->due;
    Uint32 next = t->cb(t->userdata, id, t->interval);
    timer_cb_due = 0;
    // Let the threads the callback woke run before the next fire. A timer callback that signals
    // an auto-reset event per tick (a tick thread counting wake-ups) loses every tick but one of
    // a burst otherwise: several fires per service (fixed game clock, a frame at a time) set
    // the event again before its waiter consumed it. Those threads may change the timer list.
    bool yielded = false;
    if (k64_thread_self()) k64_thread_yield(), yielded = true;
    // the callback may have removed timers: look it up again
    Timer *f = timers;
    while (f && f->id != id) f = f->next;
    if (yielded) n = timers;   // n may be gone; due timers already run have their new due time
    if (!f) {
      n = timers;   // restart the walk; due timers already run have their new due time
      continue;
    }
    if (!next) {
      SDL_RemoveTimer(id);
      n = timers;
      continue;
    }
    // periodic: keep the schedule (due += interval), as SDL does, so a timer faster than the
    // service rate fires once per elapsed period instead of once per service (with the fixed
    // game clock the clock moves a whole frame at a time: a 64 Hz timer must fire twice per
    // 30 Hz frame). Far behind (> 8 periods): resync instead of a burst.
    f->interval = next;
    f->due += K64_TICKS_MS(next);
    if (f->due + timer_lag_cap(next) <= now) f->due = now + K64_TICKS_MS(next);
    else if (f->due <= now) n = f;   // still due: run it again
  }
  busy = false;
}

// ---- threads ----

struct SDL_Thread {
  k64_thread_t t;
  SDL_ThreadFunction fn;
  void *data;
  int status;
  volatile bool done;
  bool detached;
  void *stack;
  u32 stack_size;
  SDL_Thread *next;   // live threads, for K64SDL3_ThreadStackPeak
};
static u32 next_thread_id = 2;
static u32 thread_stack_size = STACK_SIZE;
static SDL_Thread *threads;
#define STACK_PAINT 0x5A5A5A5Au

void K64SDL3_SetThreadStackSize(Uint32 bytes) {
  thread_stack_size = (bytes + 15) & ~15u;
}

Uint32 K64SDL3_ThreadStackPeak(void) {
  u32 peak = 0;
  for (SDL_Thread *th = threads; th; th = th->next) {
    const u32 *w = th->stack, n = th->stack_size / 4;
    u32 i = 0;
    while (i < n && w[i] == STACK_PAINT) i++;   // stacks grow down: untouched words at the bottom
    if ((n - i) * 4 > peak) peak = (n - i) * 4;
  }
  return peak;
}

static void thread_free(SDL_Thread *th) {
  for (SDL_Thread **p = &threads; *p; p = &(*p)->next)
    if (*p == th) {
      *p = th->next;
      break;
    }
  k64_free(th->stack);
  k64_free(th);
}

static void thread_entry(void *arg) {
  SDL_Thread *th = arg;
  th->status = th->fn(th->data);
  th->done = true;
  // a detached thread cannot free its own stack while running on it: leaked (rare)
  k64_thread_stop(NULL);
}

SDL_Thread *SDL_CreateThread(SDL_ThreadFunction fn, const char *name, void *data) {
  (void)name;
  if (!k64_thread_self()) k64_threads_init(THREAD_PRI);
  SDL_Thread *th = k64_calloc(1, sizeof *th);
  if (th) th->stack = k64_memalign(16, thread_stack_size);
  if (!th || !th->stack) {
    SDL_free(th);
    SDL_SetError("Out of memory");
    return NULL;
  }
  th->stack_size = thread_stack_size;
  for (u32 *w = th->stack, *e = w + th->stack_size / 4; w < e; w++) *w = STACK_PAINT;
  th->next = threads, threads = th;
  th->fn = fn, th->data = data;
  k64_thread_create(&th->t, next_thread_id++, thread_entry, th, (u8 *)th->stack + th->stack_size,
                    k64_thread_get_pri(K64_PRI_SELF));
  k64_thread_start(&th->t);
  return th;
}

void SDL_WaitThread(SDL_Thread *th, int *status) {
  if (!th) return;
  while (!th->done) K64SDL3_Yield();
  if (status) *status = th->status;
  thread_free(th);
}

void SDL_DetachThread(SDL_Thread *th) {
  if (!th) return;
  if (th->done) thread_free(th);
  else th->detached = true;
}

SDL_ThreadID SDL_GetCurrentThreadID(void) {
  k64_thread_t *t = k64_thread_self();
  return t ? t->id : 1;
}

SDL_ThreadID SDL_GetThreadID(SDL_Thread *th) { return th ? th->t.id : SDL_GetCurrentThreadID(); }

// ---- mutex (recursive), semaphore, condition ----

struct SDL_Mutex {
  SDL_ThreadID owner;
  Uint32 count;
};

SDL_Mutex *SDL_CreateMutex(void) { return k64_calloc(1, sizeof(SDL_Mutex)); }
void SDL_DestroyMutex(SDL_Mutex *m) { SDL_free(m); }

bool SDL_TryLockMutex(SDL_Mutex *m) {
  if (!m) return true;
  SDL_ThreadID me = SDL_GetCurrentThreadID();
  if (m->count && m->owner != me) return false;
  m->owner = me, m->count++;
  return true;
}

void SDL_LockMutex(SDL_Mutex *m) {
  while (!SDL_TryLockMutex(m)) K64SDL3_Yield();
}

// Threads are cooperative: code written for preemptive ones polls shared state under a mutex
// (lock, check a flag, unlock, again) and would spin forever waiting for a thread that never
// runs. Every 16th full release lets the others (and the timers) run.
void SDL_UnlockMutex(SDL_Mutex *m) {
  static Uint32 releases;
  if (m && m->count && m->owner == SDL_GetCurrentThreadID() && --m->count == 0 && (++releases & 15) == 0)
    K64SDL3_Yield();
}

struct SDL_Semaphore {
  Uint32 value;
};

SDL_Semaphore *SDL_CreateSemaphore(Uint32 initial) {
  SDL_Semaphore *s = k64_calloc(1, sizeof *s);
  if (s) s->value = initial;
  return s;
}

void SDL_DestroySemaphore(SDL_Semaphore *s) { SDL_free(s); }

bool SDL_TryWaitSemaphore(SDL_Semaphore *s) {
  if (!s || !s->value) return false;
  s->value--;
  return true;
}

bool SDL_WaitSemaphoreTimeout(SDL_Semaphore *s, Sint32 ms) {
  if (!s) return false;
  u64 end = ms < 0 ? ~0ull : k64_gtime() + K64_TICKS_MS((u32)ms);
  while (!s->value) {
    if (k64_gtime() >= end) return false;
    K64SDL3_Yield();
    k64_gtime_wait(end);
  }
  s->value--;
  return true;
}

void SDL_WaitSemaphore(SDL_Semaphore *s) { SDL_WaitSemaphoreTimeout(s, -1); }
void SDL_SignalSemaphore(SDL_Semaphore *s) {
  if (s) s->value++;
}
Uint32 SDL_GetSemaphoreValue(SDL_Semaphore *s) { return s ? s->value : 0; }

struct SDL_Condition {
  Uint32 gen;
};

SDL_Condition *SDL_CreateCondition(void) { return k64_calloc(1, sizeof(SDL_Condition)); }
void SDL_DestroyCondition(SDL_Condition *c) { SDL_free(c); }
// every waiter wakes (spurious wake-ups are allowed by the API)
void SDL_SignalCondition(SDL_Condition *c) {
  if (c) c->gen++;
}
void SDL_BroadcastCondition(SDL_Condition *c) {
  if (c) c->gen++;
}

bool SDL_WaitConditionTimeout(SDL_Condition *c, SDL_Mutex *m, Sint32 ms) {
  if (!c) return false;
  Uint32 gen = c->gen, depth = 0;
  if (m && m->count && m->owner == SDL_GetCurrentThreadID()) depth = m->count, m->count = 0;
  u64 end = ms < 0 ? ~0ull : k64_gtime() + K64_TICKS_MS((u32)ms);
  bool ok = true;
  while (c->gen == gen) {
    if (k64_gtime() >= end) {
      ok = false;
      break;
    }
    K64SDL3_Yield();
    k64_gtime_wait(end);
  }
  if (depth) {
    SDL_LockMutex(m);
    m->count = depth;
  }
  return ok;
}

void SDL_WaitCondition(SDL_Condition *c, SDL_Mutex *m) { SDL_WaitConditionTimeout(c, m, -1); }

// ---- atomics ----

int SDL_AddAtomicInt(SDL_AtomicInt *a, int v) {
  int o = a->value;
  a->value = o + v;
  return o;
}
int SDL_GetAtomicInt(SDL_AtomicInt *a) { return a->value; }
int SDL_SetAtomicInt(SDL_AtomicInt *a, int v) {
  int o = a->value;
  a->value = v;
  return o;
}
bool SDL_CompareAndSwapAtomicInt(SDL_AtomicInt *a, int oldval, int newval) {
  if (a->value != oldval) return false;
  a->value = newval;
  return true;
}
Uint32 SDL_AddAtomicU32(SDL_AtomicU32 *a, int v) {
  Uint32 o = a->value;
  a->value = o + (Uint32)v;
  return o;
}
Uint32 SDL_GetAtomicU32(SDL_AtomicU32 *a) { return a->value; }
Uint32 SDL_SetAtomicU32(SDL_AtomicU32 *a, Uint32 v) {
  Uint32 o = a->value;
  a->value = v;
  return o;
}

// ---- events ----

#ifndef K64SDL_QSIZE
#define K64SDL_QSIZE 256            // events kept (128 B each); a port short of resident RAM defines less
#endif
#define QSIZE K64SDL_QSIZE
#define TEXT_MAX 32
static SDL_Event queue[QSIZE];
static char queue_text[QSIZE][TEXT_MAX];
static u32 q_head, q_tail;
static Uint32 next_user = SDL_EVENT_USER;

static Uint64 stamp(void) { return SDL_GetTicksNS(); }

bool SDL_PushEvent(SDL_Event *e) {
  u32 n = (q_tail + 1) % QSIZE;
  if (n == q_head) return SDL_SetError("Event queue is full");
  SDL_Event *d = &queue[q_tail];
  *d = *e;
  if (!d->common.timestamp) d->common.timestamp = stamp();
  if (d->type == SDL_EVENT_TEXT_INPUT || d->type == SDL_EVENT_TEXT_EDITING) {
    const char *s = e->text.text ? e->text.text : "";
    strncpy(queue_text[q_tail], s, TEXT_MAX - 1);
    queue_text[q_tail][TEXT_MAX - 1] = 0;
  }
  q_tail = n;
  return true;
}

static bool pop(SDL_Event *e) {
  static char text_out[4][TEXT_MAX];
  static u32 text_slot;
  if (q_head == q_tail) return false;
  if (e) {
    *e = queue[q_head];
    if (e->type == SDL_EVENT_TEXT_INPUT || e->type == SDL_EVENT_TEXT_EDITING) {
      char *t = text_out[text_slot++ & 3];
      memcpy(t, queue_text[q_head], TEXT_MAX);
      e->text.text = t;
    }
    q_head = (q_head + 1) % QSIZE;
  }
  return true;
}

Uint32 SDL_RegisterEvents(int n) {
  if (n <= 0 || next_user + (Uint32)n > SDL_EVENT_LAST + 1u) return 0;
  Uint32 first = next_user;
  next_user += (Uint32)n;
  return first;
}

void SDL_FlushEvents(Uint32 min_type, Uint32 max_type) {
  SDL_Event keep[QSIZE];
  static char keep_text[QSIZE][TEXT_MAX];
  u32 k = 0;
  for (u32 i = q_head; i != q_tail; i = (i + 1) % QSIZE) {
    if (queue[i].type >= min_type && queue[i].type <= max_type) continue;
    keep[k] = queue[i];
    memcpy(keep_text[k], queue_text[i], TEXT_MAX);
    k++;
  }
  memcpy(queue, keep, k * sizeof(SDL_Event));
  memcpy(queue_text, keep_text, k * TEXT_MAX);
  q_head = 0, q_tail = k;
}

// ---- joysticks ----

#define NBUTTONS 10
#define NAXES 4
static const u16 joy_bit[NBUTTONS] = {
  K64_PAD_A, K64_PAD_B, K64_PAD_Z, K64_PAD_START, K64_PAD_L, K64_PAD_R,
  K64_PAD_CUP, K64_PAD_CDOWN, K64_PAD_CLEFT, K64_PAD_CRIGHT,
};

struct SDL_Joystick {
  int port;
};
static SDL_Joystick joys[4] = { { 0 }, { 1 }, { 2 }, { 3 } };
static bool joy_open[4], joy_events = true, joy_polled;
static u16 joy_held[4];
static Sint16 joy_axes[4][NAXES];
static Uint8 joy_hat[4];
static u64 joy_last;

static Sint16 scale_axis(int v) {   // stick ~ -80..80 -> -32767..32767, small dead zone
  if (v > -8 && v < 8) return 0;
  int r = v * 32767 / 80;
  return (Sint16)(r > 32767 ? 32767 : r < -32767 ? -32767 : r);
}

static void joy_event(Uint32 type, int port, int index, int value) {
  if (!joy_events || !joy_open[port]) return;
  SDL_Event e;
  memset(&e, 0, sizeof e);
  e.type = type;
  if (type == SDL_EVENT_JOYSTICK_AXIS_MOTION) {
    e.jaxis.which = (SDL_JoystickID)port, e.jaxis.axis = (Uint8)index, e.jaxis.value = (Sint16)value;
  } else if (type == SDL_EVENT_JOYSTICK_HAT_MOTION) {
    e.jhat.which = (SDL_JoystickID)port, e.jhat.hat = (Uint8)index, e.jhat.value = (Uint8)value;
  } else {
    e.jbutton.which = (SDL_JoystickID)port, e.jbutton.button = (Uint8)index, e.jbutton.down = value != 0;
  }
  SDL_PushEvent(&e);
}

void SDL_UpdateJoysticks(void) {
  // the PIF round trip runs behind the CPU: take the poll started last time and start the next
  // (one update of latency); only the first update waits for a full poll
  if (joy_polled) k64_pad_poll_end();
  else k64_pad_poll();
  k64_pad_poll_start();
  joy_polled = true, joy_last = k64_time();
  for (int p = 0; p < 4; p++) {
    const k64_pad_t *pad = &k64_pads[p];
    u16 now = pad->present ? pad->held : 0, chg = now ^ joy_held[p];
    for (int b = 0; b < NBUTTONS; b++)
      if (chg & joy_bit[b])
        joy_event((now & joy_bit[b]) ? SDL_EVENT_JOYSTICK_BUTTON_DOWN : SDL_EVENT_JOYSTICK_BUTTON_UP, p, b,
                  (now & joy_bit[b]) != 0);
    joy_held[p] = now;
    Uint8 hat = ((now & K64_PAD_UP) ? SDL_HAT_UP : 0) | ((now & K64_PAD_DOWN) ? SDL_HAT_DOWN : 0)
                | ((now & K64_PAD_LEFT) ? SDL_HAT_LEFT : 0) | ((now & K64_PAD_RIGHT) ? SDL_HAT_RIGHT : 0);
    if (hat != joy_hat[p]) joy_event(SDL_EVENT_JOYSTICK_HAT_MOTION, p, 0, hat);
    joy_hat[p] = hat;
    Sint16 ax[NAXES] = {
      scale_axis(pad->present ? pad->x : 0), scale_axis(pad->present ? -pad->y : 0),
      (Sint16)((now & K64_PAD_CRIGHT) ? 32767 : (now & K64_PAD_CLEFT) ? -32767 : 0),
      (Sint16)((now & K64_PAD_CDOWN) ? 32767 : (now & K64_PAD_CUP) ? -32767 : 0),
    };
    for (int a = 0; a < NAXES; a++) {
      if (ax[a] != joy_axes[p][a]) joy_event(SDL_EVENT_JOYSTICK_AXIS_MOTION, p, a, ax[a]);
      joy_axes[p][a] = ax[a];
    }
  }
}

static void joy_ensure(void) {
  if (!joy_polled) SDL_UpdateJoysticks();
}

SDL_JoystickID *SDL_GetJoysticks(int *count) {
  joy_ensure();
  SDL_JoystickID *ids = k64_calloc(5, sizeof *ids);
  int n = 0;
  for (int p = 0; p < 4; p++)
    if (k64_pads[p].present && ids) ids[n++] = (SDL_JoystickID)(p + 1);
  if (count) *count = n;
  return ids;
}

bool SDL_HasJoystick(void) {
  joy_ensure();
  for (int p = 0; p < 4; p++)
    if (k64_pads[p].present) return true;
  return false;
}

SDL_Joystick *SDL_OpenJoystick(SDL_JoystickID id) {
  if (id < 1 || id > 4) {
    SDL_SetError("Invalid joystick ID");
    return NULL;
  }
  joy_open[id - 1] = true;
  return &joys[id - 1];
}

void SDL_CloseJoystick(SDL_Joystick *j) {
  if (j) joy_open[j->port] = false;
}

SDL_JoystickID SDL_GetJoystickID(SDL_Joystick *j) { return j ? (SDL_JoystickID)(j->port + 1) : 0; }
const char *SDL_GetJoystickName(SDL_Joystick *j) { return j ? "N64 Controller" : NULL; }
bool SDL_JoystickConnected(SDL_Joystick *j) { return j && k64_pads[j->port].present; }
int SDL_GetNumJoystickAxes(SDL_Joystick *j) { return j ? NAXES : -1; }
int SDL_GetNumJoystickButtons(SDL_Joystick *j) { return j ? NBUTTONS : -1; }
int SDL_GetNumJoystickHats(SDL_Joystick *j) { return j ? 1 : -1; }

Sint16 SDL_GetJoystickAxis(SDL_Joystick *j, int axis) {
  return j && axis >= 0 && axis < NAXES ? joy_axes[j->port][axis] : 0;
}

bool SDL_GetJoystickButton(SDL_Joystick *j, int button) {
  return j && button >= 0 && button < NBUTTONS && (joy_held[j->port] & joy_bit[button]);
}

Uint8 SDL_GetJoystickHat(SDL_Joystick *j, int hat) { return j && hat == 0 ? joy_hat[j->port] : 0; }
void SDL_SetJoystickEventsEnabled(bool enabled) { joy_events = enabled; }
bool SDL_JoystickEventsEnabled(void) { return joy_events; }

// ---- event pump / wait ----

void SDL_PumpEvents(void) {
  // one PIF round trip costs ~0.5 ms: at most every 8 ms
  if (!joy_polled || k64_time() - joy_last >= K64_TICKS_MS(8)) SDL_UpdateJoysticks();
  K64SDL3_Service();
}

bool SDL_PollEvent(SDL_Event *e) {
  if (q_head == q_tail) SDL_PumpEvents();
  return pop(e);
}

bool SDL_WaitEventTimeout(SDL_Event *e, Sint32 ms) {
  u64 end = ms < 0 ? ~0ull : k64_gtime() + K64_TICKS_MS((u32)ms);
  for (;;) {
    SDL_PumpEvents();
    if (pop(e)) return true;
    if (k64_gtime() >= end) return false;
    if (k64_thread_self()) k64_thread_yield();
    k64_gtime_wait(end);
  }
}

bool SDL_WaitEvent(SDL_Event *e) { return SDL_WaitEventTimeout(e, -1); }

// ---- audio stream ----

struct SDL_AudioStream {
  SDL_AudioSpec spec;
  SDL_AudioStreamCallback cb;
  void *userdata;
  int in_frame;        // bytes per input frame
  s16 *ring;           // stereo s16 native
  u32 cap, rd, wr;     // frames; rd == wr: empty
  int lock;
};
static SDL_AudioStream *stream;
static bool audio_paused = true;
static u32 ai_frames;

SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID dev, const SDL_AudioSpec *spec, SDL_AudioStreamCallback cb, void *userdata) {
  (void)dev;
  if (stream) {
    SDL_SetError("k64sdl3: one audio stream only");
    return NULL;
  }
  SDL_AudioStream *s = k64_calloc(1, sizeof *s);
  if (!s) return NULL;
  s->spec = spec ? *spec : (SDL_AudioSpec){ SDL_AUDIO_S16, 2, 22050 };
  if (s->spec.channels != 1) s->spec.channels = 2;
  if (s->spec.freq < 8000 || s->spec.freq > 48000) s->spec.freq = 22050;
  if (s->spec.format != SDL_AUDIO_U8 && s->spec.format != SDL_AUDIO_S8 && s->spec.format != SDL_AUDIO_S16LE)
    s->spec.format = SDL_AUDIO_S16;
  s->in_frame = s->spec.channels * ((s->spec.format & 0xFF) / 8);
  s->cb = cb, s->userdata = userdata;
  ai_frames = ((u32)s->spec.freq / 50 + 4 + 3) & ~3u;   // one buffer per PAL field at least
  k64_audio_init((u32)s->spec.freq, ai_frames);
  ai_frames = k64_audio_frames();
  s->cap = ai_frames * 4 + 1;
  s->ring = k64_memalign(16, s->cap * 4);
  if (!s->ring) {
    k64_free(s);
    SDL_SetError("Out of memory");
    return NULL;
  }
  audio_paused = true;
  stream = s;
  k64_printf("[k64sdl3] audio %d Hz (AI %u), %d ch, %u frames\n", s->spec.freq, (unsigned)k64_audio_rate(),
             s->spec.channels, (unsigned)ai_frames);
  return s;
}

void SDL_DestroyAudioStream(SDL_AudioStream *s) {
  if (!s) return;
  if (s == stream) stream = NULL;
  k64_free(s->ring);
  k64_free(s);
}

static u32 ring_used(const SDL_AudioStream *s) { return (s->wr + s->cap - s->rd) % s->cap; }

bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len) {
  if (!s || len < 0) return false;
  const u8 *b = buf;
  u32 frames = (u32)len / (u32)s->in_frame, room = s->cap - 1 - ring_used(s);
  if (frames > room) frames = room;   // overflow: drop the tail
  for (u32 i = 0; i < frames; i++, b += s->in_frame) {
    s16 l, r;
    switch (s->spec.format) {
    case SDL_AUDIO_U8: l = (s16)((b[0] ^ 0x80) << 8), r = s->spec.channels == 2 ? (s16)((b[1] ^ 0x80) << 8) : l; break;
    case SDL_AUDIO_S8: l = (s16)(b[0] << 8), r = s->spec.channels == 2 ? (s16)(b[1] << 8) : l; break;
    case SDL_AUDIO_S16LE:
      l = (s16)(b[0] | b[1] << 8), r = s->spec.channels == 2 ? (s16)(b[2] | b[3] << 8) : l;
      break;
    default:
      l = (s16)(b[0] << 8 | b[1]), r = s->spec.channels == 2 ? (s16)(b[2] << 8 | b[3]) : l;
      break;
    }
    s->ring[s->wr * 2] = l, s->ring[s->wr * 2 + 1] = r;
    s->wr = (s->wr + 1) % s->cap;
  }
  return true;
}

int SDL_GetAudioStreamQueued(SDL_AudioStream *s) { return s ? (int)(ring_used(s) * (u32)s->in_frame) : -1; }

bool SDL_ClearAudioStream(SDL_AudioStream *s) {
  if (!s) return false;
  s->rd = s->wr = 0;
  return true;
}

bool SDL_LockAudioStream(SDL_AudioStream *s) {
  if (s) s->lock++;
  return s != NULL;
}

bool SDL_UnlockAudioStream(SDL_AudioStream *s) {
  if (s && s->lock) s->lock--;
  return s != NULL;
}

SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *s) { return s ? 1 : 0; }
bool SDL_ResumeAudioDevice(SDL_AudioDeviceID dev) {
  (void)dev;
  audio_paused = false;
  return true;
}
bool SDL_PauseAudioDevice(SDL_AudioDeviceID dev) {
  (void)dev;
  audio_paused = true;
  return true;
}
bool SDL_AudioDevicePaused(SDL_AudioDeviceID dev) {
  (void)dev;
  return audio_paused;
}
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) { return SDL_ResumeAudioDevice(SDL_GetAudioStreamDevice(s)); }
bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s) { return SDL_PauseAudioDevice(SDL_GetAudioStreamDevice(s)); }

static void audio_service(void) {
  static bool busy;
  SDL_AudioStream *s = stream;
  if (!s || busy || s->lock) return;
  busy = true;
  s16 *out;
  while ((out = k64_audio_next())) {
    if (audio_paused) {
      memset(out, 0, ai_frames * 4);
    } else {
      u32 have = ring_used(s);
      if (have < ai_frames && s->cb) {
        int need = (int)((ai_frames - have) * (u32)s->in_frame);
        s->cb(s->userdata, s, need, need);
        have = ring_used(s);
      }
      u32 n = have < ai_frames ? have : ai_frames;
      for (u32 i = 0; i < n; i++) {
        out[2 * i] = s->ring[s->rd * 2], out[2 * i + 1] = s->ring[s->rd * 2 + 1];
        s->rd = (s->rd + 1) % s->cap;
      }
      if (n < ai_frames) memset(out + 2 * n, 0, (ai_frames - n) * 4);   // underrun
    }
    k64_dcache_writeback(out, ai_frames * 4);
    k64_audio_submit(out);
  }
  busy = false;
}

// ---- init / service ----

void K64SDL3_Service(void) {
  timers_service();
  audio_service();
}

bool SDL_Init(SDL_InitFlags flags) {
  since_init();
  if (flags & (SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD)) joy_ensure();
  return true;
}

void SDL_Quit(void) {
  SDL_DestroyAudioStream(stream);
  while (timers) SDL_RemoveTimer(timers->id);
  q_head = q_tail = 0;
}
