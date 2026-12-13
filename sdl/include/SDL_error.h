// k64sdl — error string.
#ifndef K64SDL_ERROR_H
#define K64SDL_ERROR_H
#include "SDL_stdinc.h"
#ifdef __cplusplus
extern "C" {
#endif

int SDL_SetError(const char *fmt, ...) __attribute__((format(printf, 1, 2))); // returns -1
const char *SDL_GetError(void);
void SDL_ClearError(void);
#define SDL_OutOfMemory() SDL_SetError("Out of memory")
#define SDL_Unsupported() SDL_SetError("That operation is not supported")
#define SDL_InvalidParamError(param) SDL_SetError("Parameter '%s' is invalid", (param))

#ifdef __cplusplus
}
#endif
#endif
