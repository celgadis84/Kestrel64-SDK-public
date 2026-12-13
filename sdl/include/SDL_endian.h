// k64sdl — byte order. The N64 is big-endian.
#ifndef K64SDL_ENDIAN_H
#define K64SDL_ENDIAN_H
#include "SDL_stdinc.h"

#define SDL_LIL_ENDIAN 1234
#define SDL_BIG_ENDIAN 4321
#define SDL_BYTEORDER SDL_BIG_ENDIAN

static inline Uint16 SDL_Swap16(Uint16 x) { return (Uint16)((x << 8) | (x >> 8)); }
static inline Uint32 SDL_Swap32(Uint32 x) { return __builtin_bswap32(x); }
static inline Uint64 SDL_Swap64(Uint64 x) { return __builtin_bswap64(x); }

#define SDL_SwapLE16(x) SDL_Swap16(x)
#define SDL_SwapLE32(x) SDL_Swap32(x)
#define SDL_SwapLE64(x) SDL_Swap64(x)
#define SDL_SwapBE16(x) (x)
#define SDL_SwapBE32(x) (x)
#define SDL_SwapBE64(x) (x)
#endif
