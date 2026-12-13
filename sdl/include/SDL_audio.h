// k64sdl — audio: the SDL callback fills the AI buffers (k64/audio.h).
//
// The device is s16 stereo or mono at the requested rate (the AI divider rounds it; obtained
// reports the real one). The callback runs from SDL_PumpEvents / SDL_Delay / SDL_Flip whenever
// an AI buffer is free (polled, like the rest of k64sdl), so a game must keep pumping events
// or flipping at least every buffer length (samples / freq).
#ifndef K64SDL_AUDIO_H
#define K64SDL_AUDIO_H
#include "SDL_stdinc.h"
#include "SDL_error.h"
#include "SDL_rwops.h"
#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_U8 0x0008
#define AUDIO_S8 0x8008
#define AUDIO_U16LSB 0x0010
#define AUDIO_S16LSB 0x8010
#define AUDIO_U16MSB 0x1010
#define AUDIO_S16MSB 0x9010
#define AUDIO_U16 AUDIO_U16LSB
#define AUDIO_S16 AUDIO_S16LSB
#define AUDIO_U16SYS AUDIO_U16MSB
#define AUDIO_S16SYS AUDIO_S16MSB
#define SDL_MIX_MAXVOLUME 128

typedef struct SDL_AudioSpec {
  int freq;
  Uint16 format;
  Uint8 channels;
  Uint8 silence;
  Uint16 samples;
  Uint16 padding;
  Uint32 size;
  void (*callback)(void *userdata, Uint8 *stream, int len);
  void *userdata;
} SDL_AudioSpec;

typedef enum { SDL_AUDIO_STOPPED = 0, SDL_AUDIO_PLAYING, SDL_AUDIO_PAUSED } SDL_audiostatus;

int SDL_AudioInit(const char *driver_name);
void SDL_AudioQuit(void);
char *SDL_AudioDriverName(char *namebuf, int maxlen);
int SDL_OpenAudio(SDL_AudioSpec *desired, SDL_AudioSpec *obtained);
SDL_audiostatus SDL_GetAudioStatus(void);
void SDL_PauseAudio(int pause_on);
void SDL_LockAudio(void);
void SDL_UnlockAudio(void);
void SDL_CloseAudio(void);
void SDL_MixAudio(Uint8 *dst, const Uint8 *src, Uint32 len, int volume); // s16 native samples

#ifdef __cplusplus
}
#endif
#endif
