// k64sdl3 — SDL 3 API subset on libk64 (docs/SDL.md, "SDL 3 subset").
//
// Separate from the SDL 1.2 headers (sdl/include): the two APIs reuse names with other
// signatures (SDL_CreateThread, SDL_AddTimer, SDL_Event), so a program builds against one
// of them. Same model as the SDL 1.2 layer: one cooperative thread system on k64/thread.h,
// timers and audio serviced from the waiting calls (SDL_Delay, SDL_WaitEvent, condition /
// semaphore waits, SDL_PumpEvents), the N64 controllers as joysticks.
//
// Not provided: windows, renderers, OpenGL. Video goes through the SDK (kgfx / RDP).
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int8_t Sint8;
typedef uint8_t Uint8;
typedef int16_t Sint16;
typedef uint16_t Uint16;
typedef int32_t Sint32;
typedef uint32_t Uint32;
typedef int64_t Sint64;
typedef uint64_t Uint64;

// ---- init, errors, log, memory ----

#define SDL_INIT_AUDIO 0x00000010u
#define SDL_INIT_VIDEO 0x00000020u
#define SDL_INIT_JOYSTICK 0x00000200u
#define SDL_INIT_HAPTIC 0x00001000u
#define SDL_INIT_GAMEPAD 0x00002000u
#define SDL_INIT_EVENTS 0x00004000u
typedef Uint32 SDL_InitFlags;

// Starts the requested subsystems (joysticks are polled, audio waits for a stream).
bool SDL_Init(SDL_InitFlags flags);
// Stops audio and frees the event queue.
void SDL_Quit(void);

// Sets the thread-less error string (printf format); always returns false.
bool SDL_SetError(const char *fmt, ...);
// Last error string ("" if none).
const char *SDL_GetError(void);

enum {
  SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_CATEGORY_ERROR, SDL_LOG_CATEGORY_ASSERT,
  SDL_LOG_CATEGORY_SYSTEM, SDL_LOG_CATEGORY_AUDIO, SDL_LOG_CATEGORY_VIDEO,
  SDL_LOG_CATEGORY_RENDER, SDL_LOG_CATEGORY_INPUT, SDL_LOG_CATEGORY_TEST,
  SDL_LOG_CATEGORY_GPU, SDL_LOG_CATEGORY_CUSTOM = 19
};
typedef enum {
  SDL_LOG_PRIORITY_INVALID, SDL_LOG_PRIORITY_TRACE, SDL_LOG_PRIORITY_VERBOSE,
  SDL_LOG_PRIORITY_DEBUG, SDL_LOG_PRIORITY_INFO, SDL_LOG_PRIORITY_WARN,
  SDL_LOG_PRIORITY_ERROR, SDL_LOG_PRIORITY_CRITICAL
} SDL_LogPriority;

// Messages go to the SDK debug output (k64_printf). Debug/verbose ones are dropped unless
// SDL_SetLogPriorities lowers the threshold (default: INFO).
void SDL_Log(const char *fmt, ...);
void SDL_LogDebug(int category, const char *fmt, ...);
void SDL_LogInfo(int category, const char *fmt, ...);
void SDL_LogWarn(int category, const char *fmt, ...);
void SDL_LogError(int category, const char *fmt, ...);
void SDL_LogMessageV(int category, SDL_LogPriority prio, const char *fmt, va_list ap);
void SDL_SetLogPriorities(SDL_LogPriority prio);

typedef Uint32 SDL_MessageBoxFlags;
#define SDL_MESSAGEBOX_ERROR 0x10u
#define SDL_MESSAGEBOX_WARNING 0x20u
#define SDL_MESSAGEBOX_INFORMATION 0x40u
typedef struct SDL_Window SDL_Window;
// No screen to put it on: logged.
bool SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags flags, const char *title, const char *message, SDL_Window *window);

// Heap of the SDK (k64/heap.h).
void *SDL_malloc(size_t n);
void *SDL_calloc(size_t n, size_t sz);
void *SDL_realloc(void *p, size_t n);
void SDL_free(void *p);

// ---- time ----

// Milliseconds since SDL_Init.
Uint64 SDL_GetTicks(void);
// Nanoseconds since SDL_Init.
Uint64 SDL_GetTicksNS(void);
// CPU count register, extended to 64 bits (call at least every ~45 s to keep the carry).
Uint64 SDL_GetPerformanceCounter(void);
Uint64 SDL_GetPerformanceFrequency(void);
// Waits, servicing timers/audio and letting the other threads run.
void SDL_Delay(Uint32 ms);
void SDL_DelayNS(Uint64 ns);

typedef Uint32 SDL_TimerID;
typedef Uint32 (*SDL_TimerCallback)(void *userdata, SDL_TimerID id, Uint32 interval);
// Polled timer: runs from the waiting calls on the thread that waits. The callback returns
// the next interval, 0 removes the timer.
SDL_TimerID SDL_AddTimer(Uint32 interval, SDL_TimerCallback cb, void *userdata);
bool SDL_RemoveTimer(SDL_TimerID id);

// ---- threads and synchronisation (cooperative) ----

typedef struct SDL_Thread SDL_Thread;
typedef Uint64 SDL_ThreadID;
typedef int (*SDL_ThreadFunction)(void *data);
// New thread at the caller's priority; it first runs when the caller waits or yields.
SDL_Thread *SDL_CreateThread(SDL_ThreadFunction fn, const char *name, void *data);
// Waits for the thread to end and frees it.
void SDL_WaitThread(SDL_Thread *t, int *status);
// Frees the thread's handle once it ends on its own.
void SDL_DetachThread(SDL_Thread *t);
SDL_ThreadID SDL_GetCurrentThreadID(void);
SDL_ThreadID SDL_GetThreadID(SDL_Thread *t);
// Hands the CPU to the other ready threads (and services timers/audio). Code that spins
// on a flag set by another thread must call it inside the loop.
void K64SDL3_Yield(void);
// Stack size of the threads created from now on (default 64 KiB, rounded up to 16 bytes).
void K64SDL3_SetThreadStackSize(Uint32 bytes);
// Deepest stack use (bytes) seen so far by any thread still alive: their stacks are painted
// at creation and scanned here. For sizing K64SDL3_SetThreadStackSize.
Uint32 K64SDL3_ThreadStackPeak(void);

typedef struct SDL_Mutex SDL_Mutex;      // recursive
SDL_Mutex *SDL_CreateMutex(void);
void SDL_DestroyMutex(SDL_Mutex *m);
void SDL_LockMutex(SDL_Mutex *m);
bool SDL_TryLockMutex(SDL_Mutex *m);
void SDL_UnlockMutex(SDL_Mutex *m);

typedef struct SDL_Semaphore SDL_Semaphore;
SDL_Semaphore *SDL_CreateSemaphore(Uint32 initial);
void SDL_DestroySemaphore(SDL_Semaphore *s);
void SDL_WaitSemaphore(SDL_Semaphore *s);
bool SDL_TryWaitSemaphore(SDL_Semaphore *s);
// Timeout in ms, -1 = forever. True if the semaphore was taken.
bool SDL_WaitSemaphoreTimeout(SDL_Semaphore *s, Sint32 ms);
void SDL_SignalSemaphore(SDL_Semaphore *s);
Uint32 SDL_GetSemaphoreValue(SDL_Semaphore *s);

typedef struct SDL_Condition SDL_Condition;
SDL_Condition *SDL_CreateCondition(void);
void SDL_DestroyCondition(SDL_Condition *c);
void SDL_SignalCondition(SDL_Condition *c);
void SDL_BroadcastCondition(SDL_Condition *c);
void SDL_WaitCondition(SDL_Condition *c, SDL_Mutex *m);
// Timeout in ms, -1 = forever. False on timeout.
bool SDL_WaitConditionTimeout(SDL_Condition *c, SDL_Mutex *m, Sint32 ms);

// Atomics: one CPU, threads switch only at waits, so plain operations are atomic.
typedef struct { int value; } SDL_AtomicInt;
typedef struct { Uint32 value; } SDL_AtomicU32;
// Adds v, returns the previous value.
int SDL_AddAtomicInt(SDL_AtomicInt *a, int v);
int SDL_GetAtomicInt(SDL_AtomicInt *a);
int SDL_SetAtomicInt(SDL_AtomicInt *a, int v);
bool SDL_CompareAndSwapAtomicInt(SDL_AtomicInt *a, int oldval, int newval);
Uint32 SDL_AddAtomicU32(SDL_AtomicU32 *a, int v);
Uint32 SDL_GetAtomicU32(SDL_AtomicU32 *a);
Uint32 SDL_SetAtomicU32(SDL_AtomicU32 *a, Uint32 v);
#define SDL_AtomicIncRef(a) SDL_AddAtomicInt(a, 1)
#define SDL_AtomicDecRef(a) (SDL_AddAtomicInt(a, -1) == 1)

// ---- keyboard codes (SDL 3 values) ----

typedef Uint32 SDL_Keycode;
typedef Uint16 SDL_Keymod;
typedef enum {
  SDL_SCANCODE_UNKNOWN = 0,
  SDL_SCANCODE_A = 4, SDL_SCANCODE_B, SDL_SCANCODE_C, SDL_SCANCODE_D, SDL_SCANCODE_E,
  SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_I, SDL_SCANCODE_J,
  SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_M, SDL_SCANCODE_N, SDL_SCANCODE_O,
  SDL_SCANCODE_P, SDL_SCANCODE_Q, SDL_SCANCODE_R, SDL_SCANCODE_S, SDL_SCANCODE_T,
  SDL_SCANCODE_U, SDL_SCANCODE_V, SDL_SCANCODE_W, SDL_SCANCODE_X, SDL_SCANCODE_Y,
  SDL_SCANCODE_Z,
  SDL_SCANCODE_1 = 30, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5,
  SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0,
  SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_TAB,
  SDL_SCANCODE_SPACE, SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS, SDL_SCANCODE_LEFTBRACKET,
  SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_BACKSLASH, SDL_SCANCODE_NONUSHASH,
  SDL_SCANCODE_SEMICOLON, SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_GRAVE, SDL_SCANCODE_COMMA,
  SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH, SDL_SCANCODE_CAPSLOCK,
  SDL_SCANCODE_F1 = 58, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4, SDL_SCANCODE_F5,
  SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8, SDL_SCANCODE_F9, SDL_SCANCODE_F10,
  SDL_SCANCODE_F11, SDL_SCANCODE_F12,
  SDL_SCANCODE_PRINTSCREEN = 70, SDL_SCANCODE_SCROLLLOCK, SDL_SCANCODE_PAUSE,
  SDL_SCANCODE_INSERT, SDL_SCANCODE_HOME, SDL_SCANCODE_PAGEUP, SDL_SCANCODE_DELETE,
  SDL_SCANCODE_END, SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_RIGHT, SDL_SCANCODE_LEFT,
  SDL_SCANCODE_DOWN, SDL_SCANCODE_UP, SDL_SCANCODE_NUMLOCKCLEAR, SDL_SCANCODE_KP_DIVIDE,
  SDL_SCANCODE_KP_MULTIPLY, SDL_SCANCODE_KP_MINUS, SDL_SCANCODE_KP_PLUS, SDL_SCANCODE_KP_ENTER,
  SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3, SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5,
  SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9, SDL_SCANCODE_KP_0,
  SDL_SCANCODE_KP_PERIOD,
  SDL_SCANCODE_LCTRL = 224, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_LALT, SDL_SCANCODE_LGUI,
  SDL_SCANCODE_RCTRL, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_RALT, SDL_SCANCODE_RGUI,
  SDL_SCANCODE_COUNT = 512
} SDL_Scancode;

#define SDLK_SCANCODE_MASK (1u << 30)
#define SDL_SCANCODE_TO_KEYCODE(x) ((SDL_Keycode)(x) | SDLK_SCANCODE_MASK)
#define SDLK_UNKNOWN 0x00u
#define SDLK_RETURN 0x0du
#define SDLK_ESCAPE 0x1bu
#define SDLK_BACKSPACE 0x08u
#define SDLK_TAB 0x09u
#define SDLK_SPACE 0x20u
#define SDLK_APOSTROPHE 0x27u
#define SDLK_COMMA 0x2cu
#define SDLK_MINUS 0x2du
#define SDLK_PERIOD 0x2eu
#define SDLK_SLASH 0x2fu
#define SDLK_0 0x30u
#define SDLK_1 0x31u
#define SDLK_2 0x32u
#define SDLK_3 0x33u
#define SDLK_4 0x34u
#define SDLK_5 0x35u
#define SDLK_6 0x36u
#define SDLK_7 0x37u
#define SDLK_8 0x38u
#define SDLK_9 0x39u
#define SDLK_SEMICOLON 0x3bu
#define SDLK_EQUALS 0x3du
#define SDLK_LEFTBRACKET 0x5bu
#define SDLK_BACKSLASH 0x5cu
#define SDLK_RIGHTBRACKET 0x5du
#define SDLK_GRAVE 0x60u
#define SDLK_A 0x61u
#define SDLK_B 0x62u
#define SDLK_C 0x63u
#define SDLK_D 0x64u
#define SDLK_E 0x65u
#define SDLK_F 0x66u
#define SDLK_G 0x67u
#define SDLK_H 0x68u
#define SDLK_I 0x69u
#define SDLK_J 0x6au
#define SDLK_K 0x6bu
#define SDLK_L 0x6cu
#define SDLK_M 0x6du
#define SDLK_N 0x6eu
#define SDLK_O 0x6fu
#define SDLK_P 0x70u
#define SDLK_Q 0x71u
#define SDLK_R 0x72u
#define SDLK_S 0x73u
#define SDLK_T 0x74u
#define SDLK_U 0x75u
#define SDLK_V 0x76u
#define SDLK_W 0x77u
#define SDLK_X 0x78u
#define SDLK_Y 0x79u
#define SDLK_Z 0x7au
#define SDLK_DELETE 0x7fu
#define SDLK_CAPSLOCK SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_CAPSLOCK)
#define SDLK_F1 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F1)
#define SDLK_F2 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F2)
#define SDLK_F3 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F3)
#define SDLK_F4 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F4)
#define SDLK_F5 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F5)
#define SDLK_F6 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F6)
#define SDLK_F7 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F7)
#define SDLK_F8 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F8)
#define SDLK_F9 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F9)
#define SDLK_F10 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F10)
#define SDLK_F11 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F11)
#define SDLK_F12 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F12)
#define SDLK_PAUSE SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PAUSE)
#define SDLK_INSERT SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_INSERT)
#define SDLK_HOME SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_HOME)
#define SDLK_PAGEUP SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PAGEUP)
#define SDLK_END SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_END)
#define SDLK_PAGEDOWN SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PAGEDOWN)
#define SDLK_RIGHT SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RIGHT)
#define SDLK_LEFT SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LEFT)
#define SDLK_DOWN SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_DOWN)
#define SDLK_UP SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_UP)
#define SDLK_KP_DIVIDE SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_DIVIDE)
#define SDLK_KP_MULTIPLY SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_MULTIPLY)
#define SDLK_KP_MINUS SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_MINUS)
#define SDLK_KP_PLUS SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_PLUS)
#define SDLK_KP_ENTER SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_ENTER)
#define SDLK_KP_1 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_1)
#define SDLK_KP_2 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_2)
#define SDLK_KP_3 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_3)
#define SDLK_KP_4 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_4)
#define SDLK_KP_5 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_5)
#define SDLK_KP_6 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_6)
#define SDLK_KP_7 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_7)
#define SDLK_KP_8 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_8)
#define SDLK_KP_9 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_9)
#define SDLK_KP_0 SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_0)
#define SDLK_KP_PERIOD SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_PERIOD)
#define SDLK_LCTRL SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LCTRL)
#define SDLK_LSHIFT SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LSHIFT)
#define SDLK_LALT SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LALT)
#define SDLK_RCTRL SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RCTRL)
#define SDLK_RSHIFT SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RSHIFT)
#define SDLK_RALT SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RALT)
#define SDL_KMOD_NONE 0x0000u
#define SDL_KMOD_LSHIFT 0x0001u
#define SDL_KMOD_RSHIFT 0x0002u
#define SDL_KMOD_LCTRL 0x0040u
#define SDL_KMOD_RCTRL 0x0080u
#define SDL_KMOD_LALT 0x0100u
#define SDL_KMOD_RALT 0x0200u

// ---- joysticks: the N64 controllers ----
//
// IDs are 1..4 (port + 1) for the connected pads. Buttons: 0 A, 1 B, 2 Z, 3 START, 4 L,
// 5 R, 6 C-up, 7 C-down, 8 C-left, 9 C-right. Axes: 0/1 stick x/y (down positive),
// 2/3 the C buttons as a digital second stick. Hat 0: the D-pad.
// Events carry `which` = port (0..3).

typedef Uint32 SDL_JoystickID;
typedef struct SDL_Joystick SDL_Joystick;
#define SDL_HAT_CENTERED 0x00u
#define SDL_HAT_UP 0x01u
#define SDL_HAT_RIGHT 0x02u
#define SDL_HAT_DOWN 0x04u
#define SDL_HAT_LEFT 0x08u
#define SDL_HAT_RIGHTUP (SDL_HAT_RIGHT | SDL_HAT_UP)
#define SDL_HAT_RIGHTDOWN (SDL_HAT_RIGHT | SDL_HAT_DOWN)
#define SDL_HAT_LEFTUP (SDL_HAT_LEFT | SDL_HAT_UP)
#define SDL_HAT_LEFTDOWN (SDL_HAT_LEFT | SDL_HAT_DOWN)
#define SDL_JOYSTICK_AXIS_MAX 32767
#define SDL_JOYSTICK_AXIS_MIN -32768

// Connected pads (0-terminated array, free with SDL_free); count may be NULL.
SDL_JoystickID *SDL_GetJoysticks(int *count);
bool SDL_HasJoystick(void);
SDL_Joystick *SDL_OpenJoystick(SDL_JoystickID id);
void SDL_CloseJoystick(SDL_Joystick *j);
SDL_JoystickID SDL_GetJoystickID(SDL_Joystick *j);
const char *SDL_GetJoystickName(SDL_Joystick *j);
bool SDL_JoystickConnected(SDL_Joystick *j);
int SDL_GetNumJoystickAxes(SDL_Joystick *j);
int SDL_GetNumJoystickButtons(SDL_Joystick *j);
int SDL_GetNumJoystickHats(SDL_Joystick *j);
Sint16 SDL_GetJoystickAxis(SDL_Joystick *j, int axis);
bool SDL_GetJoystickButton(SDL_Joystick *j, int button);
Uint8 SDL_GetJoystickHat(SDL_Joystick *j, int hat);
// Reads the controllers now (SDL_PumpEvents also does).
void SDL_UpdateJoysticks(void);
// Joystick events are queued only while enabled and the joystick is open (default: on).
void SDL_SetJoystickEventsEnabled(bool enabled);
bool SDL_JoystickEventsEnabled(void);

// ---- events (SDL 3 layout) ----

typedef enum {
  SDL_EVENT_FIRST = 0,
  SDL_EVENT_QUIT = 0x100,
  SDL_EVENT_KEY_DOWN = 0x300, SDL_EVENT_KEY_UP, SDL_EVENT_TEXT_EDITING, SDL_EVENT_TEXT_INPUT,
  SDL_EVENT_JOYSTICK_AXIS_MOTION = 0x600, SDL_EVENT_JOYSTICK_BALL_MOTION,
  SDL_EVENT_JOYSTICK_HAT_MOTION, SDL_EVENT_JOYSTICK_BUTTON_DOWN, SDL_EVENT_JOYSTICK_BUTTON_UP,
  SDL_EVENT_JOYSTICK_ADDED, SDL_EVENT_JOYSTICK_REMOVED,
  SDL_EVENT_USER = 0x8000,
  SDL_EVENT_LAST = 0xFFFF
} SDL_EventType;

typedef Uint32 SDL_WindowID;
typedef Uint32 SDL_KeyboardID;

typedef struct { Uint32 type, reserved; Uint64 timestamp; } SDL_CommonEvent;
typedef struct {
  Uint32 type, reserved; Uint64 timestamp;
  SDL_WindowID windowID;
  SDL_KeyboardID which;
  SDL_Scancode scancode;
  SDL_Keycode key;
  SDL_Keymod mod;
  Uint16 raw;
  bool down, repeat;
} SDL_KeyboardEvent;
typedef struct {
  Uint32 type, reserved; Uint64 timestamp;
  SDL_WindowID windowID;
  const char *text;
} SDL_TextInputEvent;
typedef struct {
  Uint32 type, reserved; Uint64 timestamp;
  SDL_JoystickID which;
  Uint8 axis, padding1, padding2, padding3;
  Sint16 value;
  Uint16 padding4;
} SDL_JoyAxisEvent;
typedef struct {
  Uint32 type, reserved; Uint64 timestamp;
  SDL_JoystickID which;
  Uint8 hat, value, padding1, padding2;
} SDL_JoyHatEvent;
typedef struct {
  Uint32 type, reserved; Uint64 timestamp;
  SDL_JoystickID which;
  Uint8 button;
  bool down;
  Uint8 padding1, padding2;
} SDL_JoyButtonEvent;
typedef struct {
  Uint32 type, reserved; Uint64 timestamp;
  SDL_JoystickID which;
} SDL_JoyDeviceEvent;
typedef struct {
  Uint32 type, reserved; Uint64 timestamp;
  SDL_WindowID windowID;
  Sint32 code;
  void *data1, *data2;
} SDL_UserEvent;
typedef struct { Uint32 type, reserved; Uint64 timestamp; } SDL_QuitEvent;

typedef union SDL_Event {
  Uint32 type;
  SDL_CommonEvent common;
  SDL_KeyboardEvent key;
  SDL_TextInputEvent text;
  SDL_JoyAxisEvent jaxis;
  SDL_JoyHatEvent jhat;
  SDL_JoyButtonEvent jbutton;
  SDL_JoyDeviceEvent jdevice;
  SDL_UserEvent user;
  SDL_QuitEvent quit;
  Uint8 padding[128];
} SDL_Event;

// Polls the controllers (queues their events) and services timers/audio.
void SDL_PumpEvents(void);
// Takes the next event (NULL: only tells whether one is queued).
bool SDL_PollEvent(SDL_Event *e);
// Waits for an event, letting the other threads run meanwhile.
bool SDL_WaitEvent(SDL_Event *e);
// Timeout in ms, -1 = forever.
bool SDL_WaitEventTimeout(SDL_Event *e, Sint32 ms);
// Queues an event (any thread). Text events keep their own copy of the text.
bool SDL_PushEvent(SDL_Event *e);
// Reserves n user event types; returns the first, 0 if none left.
Uint32 SDL_RegisterEvents(int n);
void SDL_FlushEvents(Uint32 min_type, Uint32 max_type);

// ---- audio streams ----

typedef enum {
  SDL_AUDIO_UNKNOWN = 0, SDL_AUDIO_U8 = 0x0008, SDL_AUDIO_S8 = 0x8008,
  SDL_AUDIO_S16LE = 0x8010, SDL_AUDIO_S16BE = 0x9010,
  SDL_AUDIO_S16 = SDL_AUDIO_S16BE   // native: big-endian
} SDL_AudioFormat;
typedef struct { SDL_AudioFormat format; int channels; int freq; } SDL_AudioSpec;
typedef Uint32 SDL_AudioDeviceID;
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK ((SDL_AudioDeviceID)0xFFFFFFFFu)
typedef struct SDL_AudioStream SDL_AudioStream;
typedef void (*SDL_AudioStreamCallback)(void *userdata, SDL_AudioStream *stream, int additional_amount, int total_amount);

// One playback stream on the AI (the SDK DAC). The spec's rate becomes the output rate;
// U8/S8/S16 mono or stereo is converted to stereo s16 when queued. With a callback, it is
// asked for exactly the bytes the next AI buffer needs. The device starts paused.
SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID dev, const SDL_AudioSpec *spec, SDL_AudioStreamCallback cb, void *userdata);
void SDL_DestroyAudioStream(SDL_AudioStream *s);
// Queues len bytes in the stream's format.
bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len);
// Bytes queued, in the stream's format.
int SDL_GetAudioStreamQueued(SDL_AudioStream *s);
bool SDL_ClearAudioStream(SDL_AudioStream *s);
// The callback is never entered between Lock and Unlock.
bool SDL_LockAudioStream(SDL_AudioStream *s);
bool SDL_UnlockAudioStream(SDL_AudioStream *s);
SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *s);
bool SDL_ResumeAudioDevice(SDL_AudioDeviceID dev);
bool SDL_PauseAudioDevice(SDL_AudioDeviceID dev);
bool SDL_AudioDevicePaused(SDL_AudioDeviceID dev);
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s);
bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s);

// ---- k64 extras ----

// Called from every waiting call (SDL_Delay, waits, SDL_PumpEvents): runs due timers and
// refills the AI. A program with a long loop that never waits calls it once per frame.
void K64SDL3_Service(void);

#ifdef __cplusplus
}
#endif
