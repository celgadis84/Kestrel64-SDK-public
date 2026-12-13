// k64sdl — SDL 1.2 API subset on kestrel64-sdk: basic types and C library wrappers.
// Written from the SDL 1.2 documentation; source compatible, not binary compatible.
#ifndef K64SDL_STDINC_H
#define K64SDL_STDINC_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { SDL_FALSE = 0, SDL_TRUE = 1 } SDL_bool;
typedef int8_t Sint8;
typedef uint8_t Uint8;
typedef int16_t Sint16;
typedef uint16_t Uint16;
typedef int32_t Sint32;
typedef uint32_t Uint32;
typedef int64_t Sint64;
typedef uint64_t Uint64;
#define SDL_HAS_64BIT_TYPE 1

#define DECLSPEC
#define SDLCALL
#define SDL_INLINE inline
#define SDL_FORCE_INLINE static inline

#define SDL_arraysize(a) (sizeof(a) / sizeof((a)[0]))
#define SDL_TABLESIZE(a) SDL_arraysize(a)
#define SDL_zero(x) memset(&(x), 0, sizeof(x))
#define SDL_zerop(x) memset((x), 0, sizeof(*(x)))

#define SDL_malloc malloc
#define SDL_calloc calloc
#define SDL_realloc realloc
#define SDL_free free
#define SDL_memset memset
#define SDL_memcpy memcpy
#define SDL_memmove memmove
#define SDL_memcmp memcmp
#define SDL_strlen strlen
#define SDL_strcmp strcmp
#define SDL_strncmp strncmp
#define SDL_strchr strchr
#define SDL_strrchr strrchr
#define SDL_strstr strstr
#define SDL_strdup strdup
#define SDL_atoi atoi
#define SDL_atof atof
#define SDL_strtol strtol
#define SDL_strtoul strtoul
#define SDL_snprintf snprintf
#define SDL_vsnprintf vsnprintf
#define SDL_sscanf sscanf
#define SDL_qsort qsort
#define SDL_abs abs
#define SDL_min(x, y) (((x) < (y)) ? (x) : (y))
#define SDL_max(x, y) (((x) > (y)) ? (x) : (y))
#define SDL_toupper toupper
#define SDL_tolower tolower
#define SDL_isdigit isdigit
#define SDL_isspace isspace

int SDL_strcasecmp(const char *a, const char *b);
int SDL_strncasecmp(const char *a, const char *b, size_t n);
size_t SDL_strlcpy(char *dst, const char *src, size_t maxlen);
size_t SDL_strlcat(char *dst, const char *src, size_t maxlen);
char *SDL_getenv(const char *name);   // always NULL: no environment
int SDL_putenv(const char *variable); // ignored
double SDL_floor(double x);
// SDL_iconv: only UTF-8 <-> UTF-8 / ASCII copies (returns a malloc'd copy).
char *SDL_iconv_string(const char *tocode, const char *fromcode, const char *inbuf, size_t inbytesleft);

#ifdef __cplusplus
}
#endif
#endif
