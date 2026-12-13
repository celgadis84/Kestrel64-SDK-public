// k64sdl — timers, threads, mutexes, semaphores, condition variables.
//
// Threads are k64/thread.h threads, cooperative: every SDL thread runs at the main thread's
// priority and control changes hands only where a thread waits
// (SDL_Delay, SDL_Flip, a contended mutex, a semaphore / condition wait, SDL_WaitThread) or
// calls K64SDL_Yield. That is enough for loader / worker threads; a thread that
// spins without blocking starves the rest.
#ifndef K64SDL_THREAD_H
#define K64SDL_THREAD_H
#include "SDL_stdinc.h"
#include "SDL_error.h"
#ifdef __cplusplus
extern "C" {
#endif

// ---- time ----
Uint32 SDL_GetTicks(void);
void SDL_Delay(Uint32 ms);
typedef Uint32 (*SDL_TimerCallback)(Uint32 interval);
int SDL_SetTimer(Uint32 interval, SDL_TimerCallback callback);
typedef Uint32 (*SDL_NewTimerCallback)(Uint32 interval, void *param);
typedef struct _SDL_TimerID *SDL_TimerID;
// Timer callbacks run from SDL_PumpEvents / SDL_Delay / SDL_Flip (polled, never preemptive).
SDL_TimerID SDL_AddTimer(Uint32 interval, SDL_NewTimerCallback callback, void *param);
SDL_bool SDL_RemoveTimer(SDL_TimerID t);

// ---- threads ----
typedef struct SDL_Thread SDL_Thread;
SDL_Thread *SDL_CreateThread(int (*fn)(void *), void *data);
Uint32 SDL_ThreadID(void);
Uint32 SDL_GetThreadID(SDL_Thread *thread);
void SDL_WaitThread(SDL_Thread *thread, int *status);
void SDL_KillThread(SDL_Thread *thread);
void K64SDL_Yield(void); // lets the other ready threads of the same priority run

// ---- synchronisation ----
#define SDL_MUTEX_TIMEDOUT 1
#define SDL_MUTEX_MAXWAIT (~(Uint32)0)
typedef struct SDL_mutex SDL_mutex;
SDL_mutex *SDL_CreateMutex(void);
int SDL_mutexP(SDL_mutex *mutex);
int SDL_mutexV(SDL_mutex *mutex);
int SDL_TryLockMutex(SDL_mutex *mutex); // SDL 2 name, provided for convenience
#define SDL_LockMutex(m) SDL_mutexP(m)
#define SDL_UnlockMutex(m) SDL_mutexV(m)
void SDL_DestroyMutex(SDL_mutex *mutex);

typedef struct SDL_semaphore SDL_sem;
SDL_sem *SDL_CreateSemaphore(Uint32 initial_value);
void SDL_DestroySemaphore(SDL_sem *sem);
int SDL_SemWait(SDL_sem *sem);
int SDL_SemTryWait(SDL_sem *sem);
int SDL_SemWaitTimeout(SDL_sem *sem, Uint32 ms);
int SDL_SemPost(SDL_sem *sem);
Uint32 SDL_SemValue(SDL_sem *sem);

typedef struct SDL_cond SDL_cond;
SDL_cond *SDL_CreateCond(void);
void SDL_DestroyCond(SDL_cond *cond);
int SDL_CondSignal(SDL_cond *cond);
int SDL_CondBroadcast(SDL_cond *cond);
int SDL_CondWait(SDL_cond *cond, SDL_mutex *mut);
int SDL_CondWaitTimeout(SDL_cond *cond, SDL_mutex *mutex, Uint32 ms);

#ifdef __cplusplus
}
#endif
#endif
