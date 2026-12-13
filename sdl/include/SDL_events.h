// k64sdl — events, keyboard, mouse, joystick, app state.
//
// The N64 controllers are SDL joysticks 0..3: buttons (K64SDL_JOY_* order below), hat 0 =
// D-pad, axes 0/1 = analog stick (+-32767, y down), axes 2/3 = C buttons as a second stick.
// Events are made in SDL_PumpEvents from one controller poll per video field. A game that
// expects a keyboard can map pad buttons to keys with k64sdl_map_key (k64sdl.h).
#ifndef K64SDL_EVENTS_H
#define K64SDL_EVENTS_H
#include "SDL_stdinc.h"
#include "SDL_keysym.h"
#include "SDL_video.h"
#ifdef __cplusplus
extern "C" {
#endif

// ---- keyboard ----
typedef struct SDL_keysym {
  Uint8 scancode;
  SDLKey sym;
  SDLMod mod;
  Uint16 unicode;
} SDL_keysym;
#define SDL_ALL_HOTKEYS 0xFFFFFFFF
#define SDL_DEFAULT_REPEAT_DELAY 500
#define SDL_DEFAULT_REPEAT_INTERVAL 30
int SDL_EnableUNICODE(int enable);
int SDL_EnableKeyRepeat(int delay, int interval);
Uint8 *SDL_GetKeyState(int *numkeys);
SDLMod SDL_GetModState(void);
void SDL_SetModState(SDLMod modstate);
char *SDL_GetKeyName(SDLKey key);

// ---- mouse ----
typedef struct SDL_Cursor SDL_Cursor;
#define SDL_BUTTON(X) (1 << ((X) - 1))
#define SDL_BUTTON_LEFT 1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT 3
#define SDL_BUTTON_WHEELUP 4
#define SDL_BUTTON_WHEELDOWN 5
#define SDL_BUTTON_X1 6
#define SDL_BUTTON_X2 7
#define SDL_BUTTON_LMASK SDL_BUTTON(SDL_BUTTON_LEFT)
#define SDL_BUTTON_MMASK SDL_BUTTON(SDL_BUTTON_MIDDLE)
#define SDL_BUTTON_RMASK SDL_BUTTON(SDL_BUTTON_RIGHT)
Uint8 SDL_GetMouseState(int *x, int *y);
Uint8 SDL_GetRelativeMouseState(int *x, int *y);
void SDL_WarpMouse(Uint16 x, Uint16 y);
int SDL_ShowCursor(int toggle);
SDL_Cursor *SDL_CreateCursor(Uint8 *data, Uint8 *mask, int w, int h, int hot_x, int hot_y);
void SDL_SetCursor(SDL_Cursor *cursor);
SDL_Cursor *SDL_GetCursor(void);
void SDL_FreeCursor(SDL_Cursor *cursor);
#define SDL_DISABLE 0
#define SDL_ENABLE 1
#define SDL_QUERY -1
#define SDL_IGNORE 0

// ---- joystick ----
typedef struct _SDL_Joystick SDL_Joystick;
enum {
  K64SDL_JOY_A, K64SDL_JOY_B, K64SDL_JOY_Z, K64SDL_JOY_START, K64SDL_JOY_L, K64SDL_JOY_R,
  K64SDL_JOY_CUP, K64SDL_JOY_CDOWN, K64SDL_JOY_CLEFT, K64SDL_JOY_CRIGHT, K64SDL_JOY_BUTTONS
};
#define SDL_HAT_CENTERED 0x00
#define SDL_HAT_UP 0x01
#define SDL_HAT_RIGHT 0x02
#define SDL_HAT_DOWN 0x04
#define SDL_HAT_LEFT 0x08
#define SDL_HAT_RIGHTUP (SDL_HAT_RIGHT | SDL_HAT_UP)
#define SDL_HAT_RIGHTDOWN (SDL_HAT_RIGHT | SDL_HAT_DOWN)
#define SDL_HAT_LEFTUP (SDL_HAT_LEFT | SDL_HAT_UP)
#define SDL_HAT_LEFTDOWN (SDL_HAT_LEFT | SDL_HAT_DOWN)
int SDL_NumJoysticks(void);
const char *SDL_JoystickName(int device_index);
SDL_Joystick *SDL_JoystickOpen(int device_index);
int SDL_JoystickOpened(int device_index);
int SDL_JoystickIndex(SDL_Joystick *joystick);
int SDL_JoystickNumAxes(SDL_Joystick *joystick);
int SDL_JoystickNumBalls(SDL_Joystick *joystick);
int SDL_JoystickNumHats(SDL_Joystick *joystick);
int SDL_JoystickNumButtons(SDL_Joystick *joystick);
void SDL_JoystickUpdate(void);
int SDL_JoystickEventState(int state);
Sint16 SDL_JoystickGetAxis(SDL_Joystick *joystick, int axis);
Uint8 SDL_JoystickGetHat(SDL_Joystick *joystick, int hat);
int SDL_JoystickGetBall(SDL_Joystick *joystick, int ball, int *dx, int *dy);
Uint8 SDL_JoystickGetButton(SDL_Joystick *joystick, int button);
void SDL_JoystickClose(SDL_Joystick *joystick);

// ---- app state ----
#define SDL_APPMOUSEFOCUS 0x01
#define SDL_APPINPUTFOCUS 0x02
#define SDL_APPACTIVE 0x04
Uint8 SDL_GetAppState(void);

// ---- events ----
typedef enum {
  SDL_NOEVENT = 0, SDL_ACTIVEEVENT, SDL_KEYDOWN, SDL_KEYUP, SDL_MOUSEMOTION, SDL_MOUSEBUTTONDOWN,
  SDL_MOUSEBUTTONUP, SDL_JOYAXISMOTION, SDL_JOYBALLMOTION, SDL_JOYHATMOTION, SDL_JOYBUTTONDOWN,
  SDL_JOYBUTTONUP, SDL_QUIT, SDL_SYSWMEVENT, SDL_EVENT_RESERVEDA, SDL_EVENT_RESERVEDB, SDL_VIDEORESIZE,
  SDL_VIDEOEXPOSE, SDL_EVENT_RESERVED2, SDL_EVENT_RESERVED3, SDL_EVENT_RESERVED4, SDL_EVENT_RESERVED5,
  SDL_EVENT_RESERVED6, SDL_EVENT_RESERVED7, SDL_USEREVENT = 24, SDL_NUMEVENTS = 32
} SDL_EventType;
#define SDL_EVENTMASK(X) (1 << (X))
#define SDL_ALLEVENTS 0xFFFFFFFF
#define SDL_PRESSED 1
#define SDL_RELEASED 0

typedef struct SDL_ActiveEvent { Uint8 type, gain, state; } SDL_ActiveEvent;
typedef struct SDL_KeyboardEvent { Uint8 type, which, state; SDL_keysym keysym; } SDL_KeyboardEvent;
typedef struct SDL_MouseMotionEvent { Uint8 type, which, state; Uint16 x, y; Sint16 xrel, yrel; } SDL_MouseMotionEvent;
typedef struct SDL_MouseButtonEvent { Uint8 type, which, button, state; Uint16 x, y; } SDL_MouseButtonEvent;
typedef struct SDL_JoyAxisEvent { Uint8 type, which, axis; Sint16 value; } SDL_JoyAxisEvent;
typedef struct SDL_JoyBallEvent { Uint8 type, which, ball; Sint16 xrel, yrel; } SDL_JoyBallEvent;
typedef struct SDL_JoyHatEvent { Uint8 type, which, hat, value; } SDL_JoyHatEvent;
typedef struct SDL_JoyButtonEvent { Uint8 type, which, button, state; } SDL_JoyButtonEvent;
typedef struct SDL_ResizeEvent { Uint8 type; int w, h; } SDL_ResizeEvent;
typedef struct SDL_ExposeEvent { Uint8 type; } SDL_ExposeEvent;
typedef struct SDL_QuitEvent { Uint8 type; } SDL_QuitEvent;
typedef struct SDL_UserEvent { Uint8 type; int code; void *data1, *data2; } SDL_UserEvent;
typedef struct SDL_SysWMEvent { Uint8 type; void *msg; } SDL_SysWMEvent;

typedef union SDL_Event {
  Uint8 type;
  SDL_ActiveEvent active;
  SDL_KeyboardEvent key;
  SDL_MouseMotionEvent motion;
  SDL_MouseButtonEvent button;
  SDL_JoyAxisEvent jaxis;
  SDL_JoyBallEvent jball;
  SDL_JoyHatEvent jhat;
  SDL_JoyButtonEvent jbutton;
  SDL_ResizeEvent resize;
  SDL_ExposeEvent expose;
  SDL_QuitEvent quit;
  SDL_UserEvent user;
  SDL_SysWMEvent syswm;
} SDL_Event;

typedef enum { SDL_ADDEVENT, SDL_PEEKEVENT, SDL_GETEVENT } SDL_eventaction;
typedef int (*SDL_EventFilter)(const SDL_Event *event);

void SDL_PumpEvents(void);
int SDL_PeepEvents(SDL_Event *events, int numevents, SDL_eventaction action, Uint32 mask);
int SDL_PollEvent(SDL_Event *event);
int SDL_WaitEvent(SDL_Event *event);
int SDL_PushEvent(SDL_Event *event);
void SDL_SetEventFilter(SDL_EventFilter filter);
SDL_EventFilter SDL_GetEventFilter(void);
Uint8 SDL_EventState(Uint8 type, int state);
#define SDL_QuitRequested() (SDL_PumpEvents(), SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT, SDL_EVENTMASK(SDL_QUIT)))

#ifdef __cplusplus
}
#endif
#endif
