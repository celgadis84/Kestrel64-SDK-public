// k64sdl — shared internals.
#ifndef K64SDL_INTERNAL_H
#define K64SDL_INTERNAL_H
#include "k64sdl.h"
#include <k64/k64.h>
#include <k64/thread.h>

// Called from every k64sdl entry point that may wait or that a game calls each frame
// (SDL_PumpEvents, SDL_Delay, SDL_Flip): feeds audio, runs SDL timers.
void k64sdl_service(void);

void k64sdl_events_init(void);
void k64sdl_audio_service(void);
void k64sdl_video_service(void);
void k64sdl_timers_service(void);
void k64sdl_video_quit(void);
void k64sdl_audio_quit(void);

#endif
