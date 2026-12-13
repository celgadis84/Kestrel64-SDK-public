// k64sdl — time, timers, threads and synchronisation.
//
// Threads are cooperative: every SDL thread runs at the main thread's priority on
// k64/thread.h, and control changes hands only where a thread waits (SDL_Delay, SDL_Flip,
// a contended mutex, a semaphore or condition wait, SDL_WaitThread) or calls K64SDL_Yield.
// The thread system is started by the first SDL_CreateThread, so programs without threads
// never enable it.
#include "sdl_internal.h"

#define K64SDL_STACK (64 * 1024)
#define K64SDL_PRI 100

static u64 t_start;
static bool t_started;

Uint32 SDL_GetTicks(void) {
  k64sdl_video_service();   // cheap: queues a waiting shadowed present once a buffer is free
  if (!t_started) t_start = k64_gtime(), t_started = true;
  return (Uint32)((k64_gtime() - t_start) / (K64_COUNT_HZ / 1000u));
}

void K64SDL_Yield(void) {
  if (k64_thread_self()) k64_thread_yield();
}

void SDL_Delay(Uint32 ms) {
  u64 end = k64_gtime() + K64_TICKS_MS(ms);
  do {
    k64sdl_service();
    K64SDL_Yield();
    k64_gtime_wait(end);
  } while (k64_gtime() < end);
}

// ---- timers (polled) ----

struct _SDL_TimerID {
  struct _SDL_TimerID *next;
  Uint32 interval, due;
  SDL_NewTimerCallback cb;
  void *param;
};
static struct _SDL_TimerID *timers;
static SDL_TimerCallback old_cb;
static SDL_TimerID old_id;
static bool in_timers;

SDL_TimerID SDL_AddTimer(Uint32 interval, SDL_NewTimerCallback cb, void *param) {
  struct _SDL_TimerID *t = k64_calloc(1, sizeof *t);
  if (!t) return NULL;
  t->interval = interval ? interval : 1;
  t->due = SDL_GetTicks() + t->interval;
  t->cb = cb, t->param = param;
  t->next = timers, timers = t;
  return t;
}

SDL_bool SDL_RemoveTimer(SDL_TimerID id) {
  for (struct _SDL_TimerID **p = &timers; *p; p = &(*p)->next) {
    if (*p == id) {
      *p = id->next;
      k64_free(id);
      return SDL_TRUE;
    }
  }
  return SDL_FALSE;
}

static Uint32 old_tramp(Uint32 interval, void *param) {
  (void)param;
  return old_cb ? old_cb(interval) : 0;
}

int SDL_SetTimer(Uint32 interval, SDL_TimerCallback cb) {
  if (old_id) SDL_RemoveTimer(old_id), old_id = NULL;
  old_cb = cb;
  if (cb && interval) old_id = SDL_AddTimer(interval, old_tramp, NULL);
  return 0;
}

void k64sdl_timers_service(void) {
  if (!timers || in_timers) return;
  in_timers = true;
  Uint32 now = SDL_GetTicks();
  for (struct _SDL_TimerID *t = timers, *next; t; t = next) {
    next = t->next;
    if ((Sint32)(now - t->due) < 0) continue;
    Uint32 iv = t->cb(t->interval, t->param);
    if (iv) {
      t->interval = iv, t->due = now + iv;
    } else {
      if (t == old_id) old_id = NULL;
      SDL_RemoveTimer(t);
    }
  }
  in_timers = false;
}

// ---- threads ----

struct SDL_Thread {
  k64_thread_t t;
  int (*fn)(void *);
  void *data;
  int status;
  volatile bool done;
  void *stack;
};
static u32 next_id = 2;

static void thread_entry(void *arg) {
  SDL_Thread *th = arg;
  th->status = th->fn(th->data);
  th->done = true;
  k64_thread_stop(NULL);
}

static void threads_up(void) {
  if (!k64_thread_self()) k64_threads_init(K64SDL_PRI);
}

SDL_Thread *SDL_CreateThread(int (*fn)(void *), void *data) {
  threads_up();
  SDL_Thread *th = k64_calloc(1, sizeof *th);
  if (!th) {
    SDL_OutOfMemory();
    return NULL;
  }
  th->stack = k64_memalign(16, K64SDL_STACK);
  if (!th->stack) {
    k64_free(th);
    SDL_OutOfMemory();
    return NULL;
  }
  th->fn = fn, th->data = data;
  k64_thread_create(&th->t, next_id++, thread_entry, th, (u8 *)th->stack + K64SDL_STACK,
                    k64_thread_get_pri(K64_PRI_SELF));
  k64_thread_start(&th->t);
  return th;
}

Uint32 SDL_ThreadID(void) {
  k64_thread_t *t = k64_thread_self();
  return t ? t->id : 1;
}

Uint32 SDL_GetThreadID(SDL_Thread *th) { return th ? th->t.id : SDL_ThreadID(); }

void SDL_WaitThread(SDL_Thread *th, int *status) {
  if (!th) return;
  while (!th->done) {
    k64sdl_service();
    K64SDL_Yield();
  }
  if (status) *status = th->status;
  k64_free(th->stack);
  k64_free(th);
}

void SDL_KillThread(SDL_Thread *th) {
  if (!th) return;
  if (!th->done) k64_thread_stop(&th->t);
  th->done = true;
}

// ---- mutex (recursive), semaphore, condition ----

struct SDL_mutex {
  Uint32 owner, count;
};

SDL_mutex *SDL_CreateMutex(void) { return k64_calloc(1, sizeof(SDL_mutex)); }
void SDL_DestroyMutex(SDL_mutex *m) { k64_free(m); }

int SDL_TryLockMutex(SDL_mutex *m) {
  if (!m) return SDL_SetError("Passed a NULL mutex");
  Uint32 me = SDL_ThreadID();
  if (m->count && m->owner != me) return SDL_MUTEX_TIMEDOUT;
  m->owner = me, m->count++;
  return 0;
}

int SDL_mutexP(SDL_mutex *m) {
  if (!m) return SDL_SetError("Passed a NULL mutex");
  while (SDL_TryLockMutex(m) == SDL_MUTEX_TIMEDOUT) K64SDL_Yield();
  return 0;
}

int SDL_mutexV(SDL_mutex *m) {
  if (!m) return SDL_SetError("Passed a NULL mutex");
  if (!m->count || m->owner != SDL_ThreadID()) return SDL_SetError("mutex not owned by this thread");
  if (!--m->count) m->owner = 0;
  return 0;
}

struct SDL_semaphore {
  volatile Uint32 value;
};

SDL_sem *SDL_CreateSemaphore(Uint32 v) {
  SDL_sem *s = k64_calloc(1, sizeof *s);
  if (s) s->value = v;
  return s;
}

void SDL_DestroySemaphore(SDL_sem *s) { k64_free(s); }

int SDL_SemTryWait(SDL_sem *s) {
  if (!s) return SDL_SetError("Passed a NULL semaphore");
  if (!s->value) return SDL_MUTEX_TIMEDOUT;
  s->value--;
  return 0;
}

int SDL_SemWaitTimeout(SDL_sem *s, Uint32 ms) {
  if (!s) return SDL_SetError("Passed a NULL semaphore");
  Uint32 t0 = SDL_GetTicks();
  while (SDL_SemTryWait(s) == SDL_MUTEX_TIMEDOUT) {
    if (ms != SDL_MUTEX_MAXWAIT && SDL_GetTicks() - t0 >= ms) return SDL_MUTEX_TIMEDOUT;
    k64sdl_service();
    K64SDL_Yield();
    k64_gtime_wait(~0ull);
  }
  return 0;
}

int SDL_SemWait(SDL_sem *s) { return SDL_SemWaitTimeout(s, SDL_MUTEX_MAXWAIT); }

int SDL_SemPost(SDL_sem *s) {
  if (!s) return SDL_SetError("Passed a NULL semaphore");
  s->value++;
  return 0;
}

Uint32 SDL_SemValue(SDL_sem *s) { return s ? s->value : 0; }

struct SDL_cond {
  volatile Uint32 waiting, signals;
};

SDL_cond *SDL_CreateCond(void) { return k64_calloc(1, sizeof(SDL_cond)); }
void SDL_DestroyCond(SDL_cond *c) { k64_free(c); }

int SDL_CondSignal(SDL_cond *c) {
  if (!c) return SDL_SetError("Passed a NULL condition variable");
  if (c->waiting > c->signals) c->signals++;
  return 0;
}

int SDL_CondBroadcast(SDL_cond *c) {
  if (!c) return SDL_SetError("Passed a NULL condition variable");
  c->signals = c->waiting;
  return 0;
}

int SDL_CondWaitTimeout(SDL_cond *c, SDL_mutex *m, Uint32 ms) {
  if (!c) return SDL_SetError("Passed a NULL condition variable");
  c->waiting++;
  Uint32 depth = m->count;
  m->count = 0, m->owner = 0;
  Uint32 t0 = SDL_GetTicks();
  int r = 0;
  for (;;) {
    if (c->signals) {
      c->signals--;
      break;
    }
    if (ms != SDL_MUTEX_MAXWAIT && SDL_GetTicks() - t0 >= ms) {
      r = SDL_MUTEX_TIMEDOUT;
      break;
    }
    k64sdl_service();
    K64SDL_Yield();
    k64_gtime_wait(~0ull);
  }
  c->waiting--;
  SDL_mutexP(m);
  m->count = depth;
  return r;
}

int SDL_CondWait(SDL_cond *c, SDL_mutex *m) { return SDL_CondWaitTimeout(c, m, SDL_MUTEX_MAXWAIT); }
