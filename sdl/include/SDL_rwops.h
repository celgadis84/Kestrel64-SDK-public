// k64sdl — SDL_RWops: memory streams and files.
// SDL_RWFromFile reads through the k64sdl file layer (k64sdl.h: ROM file system, optionally
// the flashcart SD card); "w"/"a" modes open files on the SD card only.
#ifndef K64SDL_RWOPS_H
#define K64SDL_RWOPS_H
#include "SDL_stdinc.h"
#include "SDL_error.h"
#ifdef __cplusplus
extern "C" {
#endif

#define RW_SEEK_SET 0
#define RW_SEEK_CUR 1
#define RW_SEEK_END 2

typedef struct SDL_RWops {
  int (*seek)(struct SDL_RWops *context, int offset, int whence);
  int (*read)(struct SDL_RWops *context, void *ptr, int size, int maxnum);
  int (*write)(struct SDL_RWops *context, const void *ptr, int size, int num);
  int (*close)(struct SDL_RWops *context);
  Uint32 type;
  union {
    struct {
      Uint8 *base, *here, *stop;
    } mem;
    struct {
      void *handle; // k64sdl file (k64sdl.h)
    } k64;
    struct {
      void *data1;
    } unknown;
  } hidden;
} SDL_RWops;

SDL_RWops *SDL_RWFromFile(const char *file, const char *mode);
SDL_RWops *SDL_RWFromFP(FILE *fp, int autoclose);
SDL_RWops *SDL_RWFromMem(void *mem, int size);
SDL_RWops *SDL_RWFromConstMem(const void *mem, int size);
SDL_RWops *SDL_AllocRW(void);
void SDL_FreeRW(SDL_RWops *area);

#define SDL_RWseek(ctx, offset, whence) (ctx)->seek(ctx, offset, whence)
#define SDL_RWtell(ctx) (ctx)->seek(ctx, 0, RW_SEEK_CUR)
#define SDL_RWread(ctx, ptr, size, n) (ctx)->read(ctx, ptr, size, n)
#define SDL_RWwrite(ctx, ptr, size, n) (ctx)->write(ctx, ptr, size, n)
#define SDL_RWclose(ctx) (ctx)->close(ctx)

Uint16 SDL_ReadLE16(SDL_RWops *src);
Uint16 SDL_ReadBE16(SDL_RWops *src);
Uint32 SDL_ReadLE32(SDL_RWops *src);
Uint32 SDL_ReadBE32(SDL_RWops *src);
int SDL_WriteLE16(SDL_RWops *dst, Uint16 value);
int SDL_WriteBE16(SDL_RWops *dst, Uint16 value);
int SDL_WriteLE32(SDL_RWops *dst, Uint32 value);
int SDL_WriteBE32(SDL_RWops *dst, Uint32 value);

#ifdef __cplusplus
}
#endif
#endif
