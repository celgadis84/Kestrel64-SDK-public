// k64sdl — version: reports SDL 1.2.15 (the API level implemented).
#ifndef K64SDL_VERSION_H
#define K64SDL_VERSION_H
#include "SDL_stdinc.h"
#ifdef __cplusplus
extern "C" {
#endif

#define SDL_MAJOR_VERSION 1
#define SDL_MINOR_VERSION 2
#define SDL_PATCHLEVEL 15
#define K64SDL 1

typedef struct SDL_version {
  Uint8 major, minor, patch;
} SDL_version;

#define SDL_VERSION(x)                \
  {                                   \
    (x)->major = SDL_MAJOR_VERSION;   \
    (x)->minor = SDL_MINOR_VERSION;   \
    (x)->patch = SDL_PATCHLEVEL;      \
  }
#define SDL_VERSIONNUM(X, Y, Z) ((X) * 1000 + (Y) * 100 + (Z))
#define SDL_COMPILEDVERSION SDL_VERSIONNUM(SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL)
#define SDL_VERSION_ATLEAST(X, Y, Z) (SDL_COMPILEDVERSION >= SDL_VERSIONNUM(X, Y, Z))

const SDL_version *SDL_Linked_Version(void);

#ifdef __cplusplus
}
#endif
#endif
