# k64sdl — SDL 1.2 API on the SDK

`sdl/` implements a subset of the SDL 1.2 API over libk64, so PC games written for SDL
(software-rendered 2D, palettized) build with few changes. Link `k64_sdl` and include `<SDL.h>`;
N64-only extras live in `<k64sdl.h>`. Demo: `demos/75_sdl`.

```cmake
k64_add_rom(NAME mygame SOURCES main.c LIBS k64_sdl TITLE "MY GAME")
```

`k64_sdl` builds against the SDK's minimal C library (`k64_libc`, `compat/libc`). A game that
brings its own C library (newlib, C++) compiles `${K64SDL_SOURCES}` itself with
`${K64SDL_INCLUDE}` on its include path.

## Video

- `SDL_SetVideoMode(w, h, bpp, flags)`: up to 320x240 opens a 320x240 display, larger a 640x480
  one; the game surface is centred. 8 bpp gives a palettized surface; any other depth is 16 bpp
  RGBA5551 (`Rmask F800, Gmask 07C0, Bmask 003E`). As in SDL 1.2 the returned pointer stays the
  same across mode changes (only its pixels / format are replaced), so a game may keep it.
- `k64sdl_video_buffers(1)` before the first mode set: one VI buffer instead of two (saves
  600 KB at 640x480); each present waits for the vblank and the RDP copy runs ahead of the beam.
- The display surface lives in RDRAM, separate from the scanned buffers; `SDL_Flip` /
  `SDL_UpdateRect(s)` present it.
- **Presenter (8 bpp):** the RDP reads the surface as a CI8 texture in copy mode with the
  palette loaded as a TLUT, in bands that fit TMEM (2 KiB with TLUT). No CPU work per pixel:
  640x480 costs 2.4 ms of RDP time against 36.9 ms for the CPU expanding through a 16-bit table.
  `k64sdl_present_mode(K64SDL_PRESENT_CPU)` selects the CPU path (reference for A/B tests; both
  give bit-identical frames). 16 bpp surfaces are copied by the RDP the same way (4 KiB bands).
- `SDL_SetColors` / `SDL_SetPalette` mark the TLUT for reload at the next present.
- **Underlay (8 bpp, RDP presenter):** `k64sdl_underlay(draw, user, key)` makes every present
  call `draw(user, ox, oy)` right after attaching the framebuffer (ox, oy = surface origin in
  it). The callback draws with the RDP (`k64/rdp.h`, raw command words allowed); then the
  surface is copied on top with palette index `key` transparent (copy mode + alpha compare,
  the TLUT entry loses its alpha bit). A game that renders part of its screen itself (a 3D or
  tile view) leaves `key` in those surface pixels and keeps its 8-bit UI as it is. The RDP
  state is forgotten after the callback, so it may change any mode. `draw = NULL` turns it off.
  The CPU presenter ignores it.
- **Asynchronous present (RDP presenter, 2 or 3 VI buffers):** `k64sdl_present_async(true)`
  makes `SDL_Flip` queue the RDP work (underlay + surface copy, ending in SYNC_FULL) and return
  at once; the frame is shown when the RDP is done (`k64_rdp_finish` / `k64_rdp_wait_idle`).
  The RDP reads the display surface meanwhile, so an app that writes its pixels directly calls
  `k64sdl_present_wait()` first; `SDL_FillRect`, `SDL_BlitSurface`, `SDL_LockSurface` on the
  screen, `SDL_SetVideoMode` and the next flip wait on their own. With two buffers the display
  defers its swaps (`k64_display_defer_swap`): show only writes the origin and the next acquire
  waits for the field start only if it has not come yet. A 640x480 game view went from 12.7 ms
  of CPU time per present to 0.3 ms.
- **Shadow present (8 bpp, async):** `k64sdl_present_shadow(true)` makes the RDP copy the
  surface into a private buffer first (pitch x h bytes; ~1.5 ms at 640x480; allocated at the
  first such present, or the app's own via `k64sdl_present_shadow_buffer` when the heap may be
  too fragmented by then: without a buffer the shadow is skipped and CPU and RDP run in
  series) and present from it, so `SDL_Flip` returns once that copy is done and the app writes the surface while the RDP
  draws (no waits in `k64sdl_present_wait` / surface writers). The framebuffer part is queued
  only once a VI buffer is free (`k64_display_acquire_ready`): from `k64sdl_service`,
  `SDL_GetTicks` or `k64sdl_present_poll()`, which an app with long stretches without SDL calls
  polls from its inner loops; `k64sdl_present_flush()` queues it at once (before changing what
  the underlay reads). A game view measured 41 → 48 fps against the plain async present.
- Surfaces, `SDL_BlitSurface` (same format copy, colour key, palette → RGB conversion, generic
  RGBA path), `SDL_FillRect`, clip rects, `SDL_ConvertSurface`, `SDL_DisplayFormat(Alpha)`,
  `SDL_MapRGB(A)` / `SDL_GetRGB(A)`. `SDL_LoadBMP` / `SDL_SaveBMP` are not provided.
- `k64sdl_stats()` returns the last present time (µs, and the part spent waiting for a VI
  buffer), the RDP clocks of the last present, the frame count and fill / surface counters.

## Input

- Pads are polled from `SDL_PumpEvents` (at most every 16 ms).
- Joystick API: buttons in the order `K64SDL_JOY_A, B, Z, START, L, R, CUP, CDOWN, CLEFT,
  CRIGHT`; hat 0 is the D-pad; axes 0/1 the stick (±32767, dead zone), 2/3 the C buttons,
  4/5 a second stick: `k64sdl_stick_shift(button)` reports the stick there (0/1 centred)
  while that button is held, e.g. walk with the stick, aim a cursor with Z + stick.
  Button / hat / axis events are sent only for opened joysticks.
- Keyboard: `k64sdl_map_key(pad_button, SDLK_x)` turns a controller-1 button (including
  `K64SDL_PAD_DUP..DRIGHT`) into key events; `SDL_GetKeyState` / `SDL_GetModState` follow them.
- Mouse: `k64sdl_stick_mouse(speed, pad_left, pad_right)` moves a virtual pointer with the
  stick and maps two buttons to the left / right mouse buttons.

## Audio

`SDL_OpenAudio`: 8 or 16-bit, mono or stereo, 8–48 kHz. The AI divider lands near the asked
rate; within 0.5 % the obtained spec reports the asked rate (22050, not 22047), so mixers that
skip resampling on equal rates do. The callback runs from
`k64sdl_service()` (called on every present, `SDL_Delay`, `SDL_PollEvent`) whenever the AI
has a free buffer; mono and 8-bit output is widened to 16-bit stereo. A game that goes long
without presenting or polling must call `SDL_Delay(0)` to keep audio fed.
`SDL_LockAudio` holds back the callback; `SDL_MixAudio` mixes 16-bit with saturation.

Native path: decoding and mixing on the CPU is the expensive part of a PC game's audio. A
port can bake its sounds offline into SDK streams (`k64bake.py stream --format adpcm`, in a
ROM file system) and play them through `k64/stream.h` + the kgfx mixer, decoded and mixed on
the RSP. `k64sdl_audio_tick(fn)` hands the service slot to that code: `fn` runs where the
callback pump would (same polling points, never re-entered) and fills the AI buffers itself
(`k64_audio_next` / `k64_kgfx_run_nordp`, which leaves the RDP stream to the presenter).

## Time and threads

- `SDL_GetTicks`, `SDL_Delay`, `SDL_AddTimer` / `SDL_SetTimer` (timers are polled from
  `k64sdl_service`, not run from an interrupt).
- All SDL time (ticks, performance counter, timers, `SDL_Delay`, wait timeouts, both shims)
  reads the game clock `k64_gtime()` (`k64/timer.h`). `k64_gtime_fixed(step)` before the game
  starts makes it a fixed clock: `step` ticks per `k64_display_show`, 1 ms per wait round,
  1 ms per 20000 reads without a frame. Builds that differ only in code speed then run the
  same frames (A/B checks, profiling). Real time stays in `k64_time()`.
- `SDL_CreateThread` starts a `k64/thread.h` thread at the caller's priority (the first one
  initialises the scheduler). Threads are **cooperative**: a thread runs until it blocks,
  yields, or calls an SDL function that waits (`SDL_Delay`, mutex / semaphore / condition
  waits, `SDL_Flip`). Mutexes are recursive; semaphores and condition variables spin with yield.

## Files

`SDL_RWFromFile` and the `k64sdl_f*` calls look up a path first in the ROM file system
(`k64/romfs.h`, case-sensitive unless `k64sdl_fs_nocase(true)`), then on the SD card once
`k64sdl_sd_mount(dir_hint, marker)` has mounted it (the folder holding `marker` becomes the
current directory). Writes go to the SD card only. `./` and leading `/` are dropped, `\` is `/`.
`SDL_RWFromMem` / `SDL_RWFromConstMem` and the `SDL_Read*/Write*` endian helpers are provided.
For save games and settings, `k64sdl_remove`, `k64sdl_rename` (replaces the target),
`k64sdl_truncate`, `k64sdl_mkdir` and `k64sdl_isdir` manage files on the SD card, so a port's
POSIX glue (`unlink`, `rename`, `truncate`, `mkdir`, `stat`) can sit directly on them.

## Not provided (yet)

SDL2 window / renderer / texture API, OpenGL, `SDL_LoadBMP`, CD-ROM, `SDL_RWFromFP`,
environment variables (`SDL_getenv` returns NULL), preemptive threads.

## SDL 3 subset (k64sdl3)

A second, separate source set for programs written against SDL 3: headers in
`sdl/include3` (`#include <SDL3/SDL.h>`), sources in `sdl/src3`, CMake target `k64_sdl3`
(variables `K64SDL3_INCLUDE` / `K64SDL3_SOURCES` for programs that build them against their
own C library). SDL 1.2 and SDL 3 reuse names with other signatures, so a program links one
of the two.

Same model as the SDL 1.2 layer:

- **Threads**: cooperative on `k64/thread.h` (`SDL_CreateThread(fn, name, data)`, 64 KiB
  stacks). Mutexes (recursive), semaphores and conditions wait by yielding; code that spins
  on a flag set by another thread calls `K64SDL3_Yield()` in the loop. Atomics are plain
  operations (one CPU, switches only at waits). `SDL_AtomicIncRef` / `SDL_AtomicDecRef` work.
- **Timers**: `SDL_AddTimer(ms, Uint32 (*)(void *, SDL_TimerID, Uint32), void *)`, polled from
  every waiting call; `K64SDL3_Service()` runs them (and refills audio) from a loop that never
  waits. `SDL_GetTicks` (Uint64 ms), `SDL_GetTicksNS`, performance counter = CPU count.
- **Events**: SDL 3 layout (`key.key`, `key.scancode`, `key.down`, `text.text`,
  `user.code/data1/data2`, `jaxis/jhat/jbutton`), SDL 3 keycode and scancode values,
  `SDL_RegisterEvents`, `SDL_PushEvent` from any thread, `SDL_WaitEvent[Timeout]` yields.
- **Joysticks**: the N64 controllers, IDs 1..4 (`SDL_GetJoysticks`, `SDL_OpenJoystick`,
  `SDL_GetJoystickAxis/Button/Hat`). Buttons 0 A, 1 B, 2 Z, 3 START, 4 L, 5 R, 6–9 C up / down /
  left / right; axes 0/1 the stick (down positive), 2/3 the C buttons as a digital stick; hat 0
  the D-pad. Events carry `which` = port 0..3. The PIF is read at most every 8 ms.
- **Audio**: one stream, `SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
  callback, userdata)`. U8 / S8 / S16 (native = big-endian) / S16LE, mono or stereo, converted to
  stereo s16 when queued with `SDL_PutAudioStreamData`. The callback is asked for exactly the
  bytes the next AI buffer still needs; the device starts paused (`SDL_ResumeAudioDevice`).
- **Log / errors**: `SDL_Log*` to `k64_printf` (debug hidden below `SDL_SetLogPriorities`),
  `SDL_ShowSimpleMessageBox` logs.

Not provided: windows, renderers, OpenGL, gamepad (mapped) API, file I/O (use the program's C
library over the SDK file system, as with SDL 1.2 `k64sdl_f*`).
