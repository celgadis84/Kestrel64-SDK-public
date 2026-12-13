// k64sdl — event queue, controllers as joysticks, pad-to-key maps, stick mouse.
#include "sdl_internal.h"

#define QLEN 128

static SDL_Event q[QLEN];
static u32 qhead, qcount;
static SDL_EventFilter filter;
static Uint8 disabled[SDL_NUMEVENTS];
static Uint8 keystate[SDLK_LAST];
static SDLMod modstate;
static u64 last_poll; // k64_time of the last controller poll (0 = poll now)
static bool joy_events = true;

// controllers
static u16 held[4];
static s16 axes[4][6];   // 0/1 stick, 2/3 C buttons, 4/5 the stick while the shift button is held
static int stick_shift_pad = -1;
static Uint8 hats[4];
static bool opened[4];
struct _SDL_Joystick {
  int index;
};
static struct _SDL_Joystick joys[4] = { { 0 }, { 1 }, { 2 }, { 3 } };

// pad -> key maps (controller 0), stick mouse
static SDLKey keymap[20];
static int mouse_x, mouse_y, mouse_dx, mouse_dy, mouse_speed;
static int mouse_btn_pad[2] = { -1, -1 };
static Uint8 mouse_buttons;
static int cursor_shown = 1;

static const u16 joy_bit[K64SDL_JOY_BUTTONS] = {
  K64_PAD_A, K64_PAD_B, K64_PAD_Z, K64_PAD_START, K64_PAD_L, K64_PAD_R,
  K64_PAD_CUP, K64_PAD_CDOWN, K64_PAD_CLEFT, K64_PAD_CRIGHT,
};
static const u16 dpad_bit[4] = { K64_PAD_UP, K64_PAD_DOWN, K64_PAD_LEFT, K64_PAD_RIGHT };

static u16 pad_bit(int b) {
  if (b >= 0 && b < K64SDL_JOY_BUTTONS) return joy_bit[b];
  if (b >= K64SDL_PAD_DUP && b <= K64SDL_PAD_DRIGHT) return dpad_bit[b - K64SDL_PAD_DUP];
  return 0;
}

void k64sdl_events_init(void) {
  qhead = qcount = 0;
}

void k64sdl_map_key(int pad_button, SDLKey key) {
  if (pad_button >= 0 && pad_button < (int)K64_ARRAY_LEN(keymap)) keymap[pad_button] = key;
}

void k64sdl_stick_mouse(int speed, int pad_left, int pad_right) {
  mouse_speed = speed;
  mouse_btn_pad[0] = pad_left, mouse_btn_pad[1] = pad_right;
  SDL_Surface *s = SDL_GetVideoSurface();
  if (s) mouse_x = s->w / 2, mouse_y = s->h / 2;
}

void k64sdl_stick_shift(int pad_button) { stick_shift_pad = pad_button; }

// ---- queue ----

static bool push(const SDL_Event *e) {
  if (disabled[e->type]) return false;
  if (filter && !filter(e)) return false;
  if (qcount == QLEN) return false;
  q[(qhead + qcount++) % QLEN] = *e;
  return true;
}

int SDL_PushEvent(SDL_Event *e) {
  if (qcount == QLEN) return -1;
  q[(qhead + qcount++) % QLEN] = *e;
  return 0;
}

int SDL_PeepEvents(SDL_Event *ev, int n, SDL_eventaction action, Uint32 mask) {
  if (action == SDL_ADDEVENT) {
    int i = 0;
    for (; i < n; i++)
      if (SDL_PushEvent(&ev[i]) < 0) break;
    return i;
  }
  int found = 0;
  for (u32 i = 0; i < qcount && (found < n || !ev);) {
    SDL_Event *e = &q[(qhead + i) % QLEN];
    if (!(mask & SDL_EVENTMASK(e->type))) {
      i++;
      continue;
    }
    if (ev) ev[found] = *e;
    found++;
    if (action == SDL_GETEVENT) { // remove: shift the later ones down
      for (u32 j = i; j + 1 < qcount; j++) q[(qhead + j) % QLEN] = q[(qhead + j + 1) % QLEN];
      qcount--;
    } else {
      i++;
    }
    if (!ev) break;
  }
  return found;
}

// ---- input poll ----

static void key_event(SDLKey k, bool down) {
  if (k == SDLK_UNKNOWN || keystate[k] == down) return;
  keystate[k] = down;
  SDLMod bit = k == SDLK_LSHIFT ? KMOD_LSHIFT : k == SDLK_RSHIFT ? KMOD_RSHIFT : k == SDLK_LCTRL ? KMOD_LCTRL
             : k == SDLK_RCTRL ? KMOD_RCTRL : k == SDLK_LALT ? KMOD_LALT : k == SDLK_RALT ? KMOD_RALT : KMOD_NONE;
  modstate = down ? (SDLMod)(modstate | bit) : (SDLMod)(modstate & ~bit);
  SDL_Event e = { 0 };
  e.key.type = down ? SDL_KEYDOWN : SDL_KEYUP;
  e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
  e.key.keysym.sym = k;
  e.key.keysym.mod = modstate;
  e.key.keysym.unicode = k < 128 ? k : 0;
  push(&e);
}

static s16 scale_axis(int v) { // stick ~ -80..80 -> -32767..32767, small dead zone
  if (v > -8 && v < 8) return 0;
  int r = v * 32767 / 80;
  return r > 32767 ? 32767 : r < -32767 ? -32767 : r;
}

static void poll_pads(void) {
  // the PIF round trip runs behind the CPU: take the poll started last time and start the next
  // (one poll of latency); only the first one waits for a full round trip
  static bool started;
  if (started) k64_pad_poll_end();
  else k64_pad_poll(), started = true;
  k64_pad_poll_start();
  for (int p = 0; p < 4; p++) {
    const k64_pad_t *pad = &k64_pads[p];
    u16 now = pad->present ? pad->held : 0, chg = now ^ held[p];
    if (joy_events && opened[p]) {
      SDL_Event e = { 0 };
      for (int b = 0; b < K64SDL_JOY_BUTTONS; b++) {
        if (!(chg & joy_bit[b])) continue;
        bool dn = (now & joy_bit[b]) != 0;
        e.jbutton.type = dn ? SDL_JOYBUTTONDOWN : SDL_JOYBUTTONUP;
        e.jbutton.which = p, e.jbutton.button = b, e.jbutton.state = dn;
        push(&e);
      }
    }
    Uint8 hat = ((now & K64_PAD_UP) ? SDL_HAT_UP : 0) | ((now & K64_PAD_DOWN) ? SDL_HAT_DOWN : 0)
                | ((now & K64_PAD_LEFT) ? SDL_HAT_LEFT : 0) | ((now & K64_PAD_RIGHT) ? SDL_HAT_RIGHT : 0);
    if (hat != hats[p] && joy_events && opened[p]) {
      SDL_Event e = { 0 };
      e.jhat.type = SDL_JOYHATMOTION, e.jhat.which = p, e.jhat.hat = 0, e.jhat.value = hat;
      push(&e);
    }
    hats[p] = hat;
    s16 ax[6] = {
      scale_axis(pad->present ? pad->x : 0), scale_axis(pad->present ? -pad->y : 0),
      (s16)((now & K64_PAD_CRIGHT) ? 32767 : (now & K64_PAD_CLEFT) ? -32767 : 0),
      (s16)((now & K64_PAD_CDOWN) ? 32767 : (now & K64_PAD_CUP) ? -32767 : 0),
      0, 0,
    };
    if (stick_shift_pad >= 0 && (now & pad_bit(stick_shift_pad))) { // the stick as a second stick
      ax[4] = ax[0], ax[5] = ax[1];
      ax[0] = ax[1] = 0;
    }
    for (int a = 0; a < 6; a++) {
      if (ax[a] != axes[p][a] && joy_events && opened[p]) {
        SDL_Event e = { 0 };
        e.jaxis.type = SDL_JOYAXISMOTION, e.jaxis.which = p, e.jaxis.axis = a, e.jaxis.value = ax[a];
        push(&e);
      }
      axes[p][a] = ax[a];
    }
    if (p == 0) {
      for (int b = 0; b < (int)K64_ARRAY_LEN(keymap); b++) {
        u16 bit = pad_bit(b);
        if (keymap[b] && (chg & bit)) key_event(keymap[b], (now & bit) != 0);
      }
      if (mouse_speed) {
        SDL_Surface *s = SDL_GetVideoSurface();
        int w = s ? s->w : 640, h = s ? s->h : 480;
        int dx = ax[0] * mouse_speed / 32767, dy = ax[1] * mouse_speed / 32767;
        if (dx || dy) {
          int nx = mouse_x + dx, ny = mouse_y + dy;
          nx = nx < 0 ? 0 : nx >= w ? w - 1 : nx;
          ny = ny < 0 ? 0 : ny >= h ? h - 1 : ny;
          if (nx != mouse_x || ny != mouse_y) SDL_WarpMouse((Uint16)nx, (Uint16)ny);
        }
        for (int i = 0; i < 2; i++) {
          u16 bit = pad_bit(mouse_btn_pad[i]);
          if (!bit || !(chg & bit)) continue;
          bool dn = (now & bit) != 0;
          int btn = i ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
          mouse_buttons = dn ? mouse_buttons | SDL_BUTTON(btn) : mouse_buttons & ~SDL_BUTTON(btn);
          SDL_Event e = { 0 };
          e.button.type = dn ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
          e.button.button = btn, e.button.state = dn, e.button.x = mouse_x, e.button.y = mouse_y;
          push(&e);
        }
      }
    }
    held[p] = now;
  }
}

void SDL_PumpEvents(void) {
  k64sdl_service();
  u64 now = k64_time();
  if (last_poll && now - last_poll < K64_TICKS_MS(16)) return; // about one poll per field
  last_poll = now;
  poll_pads();
}

int SDL_PollEvent(SDL_Event *e) {
  SDL_PumpEvents();
  if (!qcount) return 0;
  if (e) {
    *e = q[qhead];
    qhead = (qhead + 1) % QLEN;
    qcount--;
  }
  return 1;
}

int SDL_WaitEvent(SDL_Event *e) {
  while (!SDL_PollEvent(e)) {
    K64SDL_Yield();
  }
  return 1;
}

void SDL_SetEventFilter(SDL_EventFilter f) { filter = f; }
SDL_EventFilter SDL_GetEventFilter(void) { return filter; }

Uint8 SDL_EventState(Uint8 type, int state) {
  if (type >= SDL_NUMEVENTS) return SDL_IGNORE;
  Uint8 cur = disabled[type] ? SDL_IGNORE : SDL_ENABLE;
  if (state == SDL_IGNORE) disabled[type] = 1;
  else if (state == SDL_ENABLE) disabled[type] = 0;
  return cur;
}

// ---- keyboard ----

int SDL_EnableUNICODE(int enable) {
  (void)enable;
  return 1;
}

int SDL_EnableKeyRepeat(int delay, int interval) {
  (void)delay, (void)interval;
  return 0;
}

Uint8 *SDL_GetKeyState(int *numkeys) {
  if (numkeys) *numkeys = SDLK_LAST;
  return keystate;
}

SDLMod SDL_GetModState(void) { return modstate; }
void SDL_SetModState(SDLMod m) { modstate = m; }

char *SDL_GetKeyName(SDLKey key) {
  static char buf[8];
  if (key > 32 && key < 127) {
    buf[0] = (char)key, buf[1] = 0;
    return buf;
  }
  k64_snprintf(buf, sizeof buf, "#%d", (int)key);
  return buf;
}

// ---- mouse ----

Uint8 SDL_GetMouseState(int *x, int *y) {
  if (x) *x = mouse_x;
  if (y) *y = mouse_y;
  return mouse_buttons;
}

Uint8 SDL_GetRelativeMouseState(int *x, int *y) {
  if (x) *x = mouse_dx;
  if (y) *y = mouse_dy;
  mouse_dx = mouse_dy = 0;
  return mouse_buttons;
}

void SDL_WarpMouse(Uint16 x, Uint16 y) {
  SDL_Event e = { 0 };
  e.motion.type = SDL_MOUSEMOTION;
  e.motion.x = x, e.motion.y = y;
  e.motion.xrel = x - mouse_x, e.motion.yrel = y - mouse_y;
  e.motion.state = mouse_buttons;
  mouse_dx += e.motion.xrel, mouse_dy += e.motion.yrel;
  mouse_x = x, mouse_y = y;
  push(&e);
}

int SDL_ShowCursor(int toggle) {
  int old = cursor_shown;
  if (toggle >= 0) cursor_shown = toggle;
  return old;
}

struct SDL_Cursor {
  int dummy;
};
static SDL_Cursor def_cursor;
SDL_Cursor *SDL_CreateCursor(Uint8 *data, Uint8 *mask, int w, int h, int hx, int hy) {
  (void)data, (void)mask, (void)w, (void)h, (void)hx, (void)hy;
  return &def_cursor;
}
void SDL_SetCursor(SDL_Cursor *c) { (void)c; }
SDL_Cursor *SDL_GetCursor(void) { return &def_cursor; }
void SDL_FreeCursor(SDL_Cursor *c) { (void)c; }

Uint8 SDL_GetAppState(void) { return SDL_APPMOUSEFOCUS | SDL_APPINPUTFOCUS | SDL_APPACTIVE; }

// ---- joystick ----

int SDL_NumJoysticks(void) {
  int n = 0;
  for (int p = 0; p < 4; p++)
    if (k64_pads[p].present) n = p + 1;
  return n ? n : 1; // controller 1 always counts (a pad plugged in later works at once)
}

const char *SDL_JoystickName(int i) {
  static const char *names[4] = { "N64 Controller 1", "N64 Controller 2", "N64 Controller 3", "N64 Controller 4" };
  return i >= 0 && i < 4 ? names[i] : NULL;
}

SDL_Joystick *SDL_JoystickOpen(int i) {
  if (i < 0 || i >= 4) {
    SDL_SetError("Joystick index out of range");
    return NULL;
  }
  opened[i] = true;
  return &joys[i];
}

int SDL_JoystickOpened(int i) { return i >= 0 && i < 4 && opened[i]; }
int SDL_JoystickIndex(SDL_Joystick *j) { return j ? j->index : -1; }
int SDL_JoystickNumAxes(SDL_Joystick *j) { return j ? 6 : -1; }
int SDL_JoystickNumBalls(SDL_Joystick *j) { return j ? 0 : -1; }
int SDL_JoystickNumHats(SDL_Joystick *j) { return j ? 1 : -1; }
int SDL_JoystickNumButtons(SDL_Joystick *j) { return j ? K64SDL_JOY_BUTTONS : -1; }

void SDL_JoystickUpdate(void) {
  last_poll = 0;
  SDL_PumpEvents();
}

int SDL_JoystickEventState(int state) {
  if (state == SDL_QUERY) return joy_events;
  joy_events = state == SDL_ENABLE;
  return joy_events;
}

Sint16 SDL_JoystickGetAxis(SDL_Joystick *j, int a) { return j && a >= 0 && a < 6 ? axes[j->index][a] : 0; }
Uint8 SDL_JoystickGetHat(SDL_Joystick *j, int h) { return j && h == 0 ? hats[j->index] : 0; }

int SDL_JoystickGetBall(SDL_Joystick *j, int b, int *dx, int *dy) {
  (void)j, (void)b, (void)dx, (void)dy;
  return -1;
}

Uint8 SDL_JoystickGetButton(SDL_Joystick *j, int b) {
  return j && b >= 0 && b < K64SDL_JOY_BUTTONS && (held[j->index] & joy_bit[b]) ? 1 : 0;
}

void SDL_JoystickClose(SDL_Joystick *j) {
  if (j) opened[j->index] = false;
}
