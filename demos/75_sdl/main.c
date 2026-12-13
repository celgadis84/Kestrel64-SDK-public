// Demo 75 — k64sdl: a program written against the SDL 1.2 API (sdl/include, docs/SDL.md).
// 640x480 8-bit palettized display surface drawn by the CPU (a plasma from a sine table plus
// a box moved by the stick / D-pad), presented by the RDP as a CI8 texture through the
// palette as a TLUT. A cycles the palette, B toggles the CPU expand path (A/B reference),
// Start pauses. Every 60 frames it prints the present cost (k64sdl_stats).
#include <SDL.h>
#include <k64sdl.h>
#include <k64/k64.h> // k64_printf

#define W 640
#define H 480

static Uint8 sine[256];

static void make_palette(SDL_Color *pal, int phase) {
  for (int i = 0; i < 256; i++) {
    int a = (i + phase) & 255;
    pal[i].r = sine[a];
    pal[i].g = sine[(a + 85) & 255];
    pal[i].b = sine[(a + 170) & 255];
  }
}

int main(void) {
  // integer sine 0..255 (parabolic segments, no libm)
  for (int i = 0; i < 256; i++) {
    int x = i & 127, v = x * (128 - x) / 16; // 0..256 hump
    v = v > 255 ? 255 : v;
    sine[i] = (Uint8)(i < 128 ? 128 + v / 2 : 127 - v / 2);
  }
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) < 0) return 1;
  SDL_Surface *screen = SDL_SetVideoMode(W, H, 8, SDL_HWPALETTE);
  if (!screen) return 1;
  SDL_JoystickOpen(0);
#ifdef DEMO75_TEST // A/B test build: animation stops after 8 frames, presenter fixed
  k64sdl_present_mode(DEMO75_TEST);
#endif
  SDL_Color pal[256];
  int phase = 0, t = 0, bx = W / 2 - 32, by = H / 2 - 32, cycle = 1, paused = 0;
  Uint32 frames = 0, t0 = SDL_GetTicks();
  for (;;) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_JOYBUTTONDOWN) {
        if (e.jbutton.button == K64SDL_JOY_A) cycle ^= 1;
        if (e.jbutton.button == K64SDL_JOY_B) {
          static int cpu;
          cpu ^= 1;
          k64sdl_present_mode(cpu ? K64SDL_PRESENT_CPU : K64SDL_PRESENT_RDP);
        }
        if (e.jbutton.button == K64SDL_JOY_START) paused ^= 1;
      }
    }
    SDL_Joystick *j = SDL_JoystickOpen(0);
    Uint8 hat = SDL_JoystickGetHat(j, 0);
    bx += SDL_JoystickGetAxis(j, 0) / 4096 + ((hat & SDL_HAT_RIGHT) ? 4 : 0) - ((hat & SDL_HAT_LEFT) ? 4 : 0);
    by += SDL_JoystickGetAxis(j, 1) / 4096 + ((hat & SDL_HAT_DOWN) ? 4 : 0) - ((hat & SDL_HAT_UP) ? 4 : 0);
    bx = bx < 0 ? 0 : bx > W - 64 ? W - 64 : bx;
    by = by < 0 ? 0 : by > H - 64 ? H - 64 : by;

    if (!paused) {
      Uint8 *row = screen->pixels;
      for (int y = 0; y < H; y++, row += screen->pitch) {
        Uint8 sy = sine[(y + t) & 255], sy2 = sine[(y * 2 - t) & 255];
        for (int x = 0; x < W; x++) row[x] = (Uint8)(sine[(x + sy) & 255] + sy2 + (x >> 2));
      }
      t += 2;
    }
    SDL_Rect box = { (Sint16)bx, (Sint16)by, 64, 64 };
    SDL_FillRect(screen, &box, 0);
#ifdef DEMO75_TEST
    if (frames >= 8) paused = 1, cycle = 0;
#endif
    if (cycle) phase++;
    make_palette(pal, phase);
    pal[0].r = pal[0].g = pal[0].b = 255; // box colour
    SDL_SetColors(screen, pal, 0, 256);
    SDL_Flip(screen);
    if (++frames % 60 == 0) {
      Uint32 now = SDL_GetTicks();
      k64_printf("[75_sdl] %u frames, %u ms/frame, present %u us\n", (unsigned)frames, (unsigned)((now - t0) / 60),
                 (unsigned)k64sdl_stats()->present_us);
      t0 = now;
    }
  }
}
