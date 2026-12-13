// k64sdl — SDL 1.2 API subset on kestrel64-sdk (docs/SDL.md).
// The N64-specific extensions (file roots, pad-to-key maps, present mode) are in k64sdl.h.
#ifndef K64SDL_H_INCLUDED
#define K64SDL_H_INCLUDED
#include "SDL_stdinc.h"
#include "SDL_endian.h"
#include "SDL_error.h"
#include "SDL_rwops.h"
#include "SDL_video.h"
#include "SDL_events.h"
#include "SDL_thread.h"
#include "SDL_audio.h"
#include "SDL_version.h"
#ifdef __cplusplus
extern "C" {
#endif

#define SDL_INIT_TIMER 0x00000001
#define SDL_INIT_AUDIO 0x00000010
#define SDL_INIT_VIDEO 0x00000020
#define SDL_INIT_CDROM 0x00000100
#define SDL_INIT_JOYSTICK 0x00000200
#define SDL_INIT_NOPARACHUTE 0x00100000
#define SDL_INIT_EVENTTHREAD 0x01000000
#define SDL_INIT_EVERYTHING 0x0000FFFF

int SDL_Init(Uint32 flags);
int SDL_InitSubSystem(Uint32 flags);
void SDL_QuitSubSystem(Uint32 flags);
Uint32 SDL_WasInit(Uint32 flags);
void SDL_Quit(void);

#ifdef __cplusplus
}
#endif
#endif
