// k64sdl — file layer (ROM file system, then SD card) and SDL_RWops.
#include "sdl_internal.h"
#include <k64/romfs.h>
#include <k64/sd.h>

enum { F_ROM, F_SDREAD, F_SDWRITE };

struct k64sdl_file {
  int kind;
  u32 pos, size;
  union {
    k64_file_t rom;
    k64_sdfile_t sd;
    FIL fil;
  } u;
};

static bool sd_up, nocase;

bool k64sdl_sd_mount(const char *dir_hint, const char *marker) {
  if (!k64_sd_init()) {
    k64_printf("[k64sdl] SD: %s\n", k64_sd_error());
    return false;
  }
  char dir[128];
  if (marker && k64_sd_find(dir_hint ? dir_hint : "", marker, NULL, NULL, dir, sizeof dir)) {
    k64_sd_chdir(dir);
    k64_printf("[k64sdl] SD: %s found in /%s\n", marker, dir);
  } else if (dir_hint && *dir_hint && k64_sd_chdir(dir_hint)) {
    k64_printf("[k64sdl] SD: /%s\n", dir_hint);   // data in ROM: the folder still holds saves
  }
  sd_up = true;
  return true;
}

void k64sdl_fs_nocase(bool on) { nocase = on; }

static void norm(char *o, const char *p, u32 n) {
  while (p[0] == '.' && (p[1] == '/' || p[1] == '\\')) p += 2;
  while (*p == '/' || *p == '\\') p++;
  u32 i = 0;
  for (; *p && i + 1 < n; p++) o[i++] = *p == '\\' ? '/' : *p;
  o[i] = 0;
}

static bool rom_open(k64_file_t *f, char *path) {
  if (k64_romfs_open(f, path)) return true;
  if (!nocase) return false;
  for (char *c = path; *c; c++) *c = (char)tolower((unsigned char)*c);
  if (k64_romfs_open(f, path)) return true;
  for (char *c = path; *c; c++) *c = (char)toupper((unsigned char)*c);
  return k64_romfs_open(f, path);
}

k64sdl_file *k64sdl_fopen(const char *path, const char *mode) {
  char p[256];
  norm(p, path, sizeof p);
  bool wr = strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+');
  k64sdl_file *f = k64_calloc(1, sizeof *f);
  if (!f) return NULL;
  if (!wr && rom_open(&f->u.rom, p)) {
    f->kind = F_ROM, f->size = f->u.rom.size;
    return f;
  }
  norm(p, path, sizeof p);
  if (sd_up) {
    if (!wr) {
      if (k64_sd_open(&f->u.sd, p)) {
        f->kind = F_SDREAD, f->size = k64_sd_size(&f->u.sd);
        return f;
      }
    } else {
      BYTE fm = FA_READ | FA_WRITE;
      fm |= strchr(mode, 'w') ? FA_CREATE_ALWAYS : strchr(mode, 'a') ? FA_OPEN_APPEND : FA_OPEN_EXISTING;
      if (f_open(&f->u.fil, p, fm) == FR_OK) {
        f->kind = F_SDWRITE, f->size = (u32)f_size(&f->u.fil), f->pos = (u32)f_tell(&f->u.fil);
        return f;
      }
    }
  }
  k64_free(f);
  return NULL;
}

bool k64sdl_exists(const char *path) {
  k64sdl_file *f = k64sdl_fopen(path, "rb");
  if (!f) return false;
  k64sdl_fclose(f);
  return true;
}

// ---- SD-only file management (the ROM file system is read-only) ----

static bool sd_path(char *o, const char *path, u32 n) {
  if (!sd_up) return false;
  norm(o, path, n);
  return true;
}

bool k64sdl_remove(const char *path) {
  char p[256];
  return sd_path(p, path, sizeof p) && f_unlink(p) == FR_OK;
}

bool k64sdl_rename(const char *from, const char *to) {
  char a[256], b[256];
  if (!sd_path(a, from, sizeof a) || !sd_path(b, to, sizeof b)) return false;
  f_unlink(b); // POSIX rename replaces the target
  return f_rename(a, b) == FR_OK;
}

bool k64sdl_truncate(const char *path, Uint32 size) {
  char p[256];
  FIL fil;
  if (!sd_path(p, path, sizeof p) || f_open(&fil, p, FA_READ | FA_WRITE | FA_OPEN_ALWAYS) != FR_OK) return false;
  bool ok = f_lseek(&fil, size) == FR_OK && f_truncate(&fil) == FR_OK; // lseek past the end grows the file
  f_close(&fil);
  return ok;
}

bool k64sdl_mkdir(const char *path) {
  char p[256];
  if (!sd_path(p, path, sizeof p)) return false;
  size_t n = strlen(p);
  while (n && p[n - 1] == '/') p[--n] = 0; // FatFs rejects a trailing separator
  if (!p[0]) return true;                  // the current folder
  FRESULT r = f_mkdir(p);
  return r == FR_OK || r == FR_EXIST;
}

bool k64sdl_isdir(const char *path) {
  char p[256];
  FILINFO fi;
  if (!sd_path(p, path, sizeof p)) return false;
  if (!p[0] || (p[0] == '.' && !p[1])) return true;
  size_t n = strlen(p);
  if (n && p[n - 1] == '/') p[n - 1] = 0;
  return f_stat(p, &fi) == FR_OK && (fi.fattrib & AM_DIR);
}

int k64sdl_fread(k64sdl_file *f, void *dst, int len) {
  if (len <= 0 || f->pos >= f->size) return 0;
  if ((u32)len > f->size - f->pos) len = (int)(f->size - f->pos);
  u32 got = 0;
  switch (f->kind) {
  case F_ROM:
    k64_romfs_seek(&f->u.rom, f->pos);
    got = k64_romfs_read(&f->u.rom, dst, (u32)len);
    break;
  case F_SDREAD: got = k64_sd_pread(&f->u.sd, dst, f->pos, (u32)len); break;
  default: {
    UINT br = 0;
    f_lseek(&f->u.fil, f->pos);
    f_read(&f->u.fil, dst, (UINT)len, &br);
    got = br;
  }
  }
  f->pos += got;
  return (int)got;
}

int k64sdl_fwrite(k64sdl_file *f, const void *src, int len) {
  if (f->kind != F_SDWRITE || len <= 0) return 0;
  UINT bw = 0;
  f_lseek(&f->u.fil, f->pos);
  f_write(&f->u.fil, src, (UINT)len, &bw);
  f->pos += bw;
  if (f->pos > f->size) f->size = f->pos;
  return (int)bw;
}

int k64sdl_fseek(k64sdl_file *f, int off, int whence) {
  long base = whence == SEEK_CUR ? (long)f->pos : whence == SEEK_END ? (long)f->size : 0;
  long np = base + off;
  if (np < 0) return -1;
  f->pos = (u32)np;
  return (int)np;
}

int k64sdl_ftell(k64sdl_file *f) { return (int)f->pos; }
int k64sdl_fsize(k64sdl_file *f) { return (int)f->size; }

void k64sdl_fclose(k64sdl_file *f) {
  if (!f) return;
  if (f->kind == F_SDREAD) k64_sd_close(&f->u.sd);
  else if (f->kind == F_SDWRITE) f_close(&f->u.fil);
  k64_free(f);
}

// ---- SDL_RWops ----

SDL_RWops *SDL_AllocRW(void) {
  SDL_RWops *rw = k64_calloc(1, sizeof *rw);
  if (!rw) SDL_OutOfMemory();
  return rw;
}

void SDL_FreeRW(SDL_RWops *rw) { k64_free(rw); }

static int file_seek(SDL_RWops *c, int off, int whence) { return k64sdl_fseek(c->hidden.k64.handle, off, whence); }

static int file_read(SDL_RWops *c, void *p, int size, int n) {
  if (size <= 0 || n <= 0) return 0;
  return k64sdl_fread(c->hidden.k64.handle, p, size * n) / size;
}

static int file_write(SDL_RWops *c, const void *p, int size, int n) {
  if (size <= 0 || n <= 0) return 0;
  return k64sdl_fwrite(c->hidden.k64.handle, p, size * n) / size;
}

static int file_close(SDL_RWops *c) {
  k64sdl_fclose(c->hidden.k64.handle);
  SDL_FreeRW(c);
  return 0;
}

SDL_RWops *SDL_RWFromFile(const char *file, const char *mode) {
  k64sdl_file *f = k64sdl_fopen(file, mode);
  if (!f) {
    SDL_SetError("Couldn't open %s", file);
    return NULL;
  }
  SDL_RWops *rw = SDL_AllocRW();
  if (!rw) {
    k64sdl_fclose(f);
    return NULL;
  }
  rw->seek = file_seek, rw->read = file_read, rw->write = file_write, rw->close = file_close;
  rw->hidden.k64.handle = f;
  return rw;
}

SDL_RWops *SDL_RWFromFP(FILE *fp, int autoclose) {
  (void)fp, (void)autoclose;
  SDL_SetError("SDL_RWFromFP: not available, use SDL_RWFromFile");
  return NULL;
}

static int mem_seek(SDL_RWops *c, int off, int whence) {
  Uint8 *b = whence == RW_SEEK_SET ? c->hidden.mem.base : whence == RW_SEEK_CUR ? c->hidden.mem.here : c->hidden.mem.stop;
  b += off;
  if (b < c->hidden.mem.base) b = c->hidden.mem.base;
  if (b > c->hidden.mem.stop) b = c->hidden.mem.stop;
  c->hidden.mem.here = b;
  return (int)(b - c->hidden.mem.base);
}

static int mem_read(SDL_RWops *c, void *p, int size, int n) {
  if (size <= 0 || n <= 0) return 0;
  int avail = (int)(c->hidden.mem.stop - c->hidden.mem.here) / size;
  if (n > avail) n = avail;
  memcpy(p, c->hidden.mem.here, (size_t)n * size);
  c->hidden.mem.here += n * size;
  return n;
}

static int mem_write(SDL_RWops *c, const void *p, int size, int n) {
  if (size <= 0 || n <= 0) return 0;
  int avail = (int)(c->hidden.mem.stop - c->hidden.mem.here) / size;
  if (n > avail) n = avail;
  memcpy(c->hidden.mem.here, p, (size_t)n * size);
  c->hidden.mem.here += n * size;
  return n;
}

static int mem_write_const(SDL_RWops *c, const void *p, int size, int n) {
  (void)c, (void)p, (void)size, (void)n;
  SDL_SetError("Can't write to read-only memory");
  return -1;
}

static int mem_close(SDL_RWops *c) {
  SDL_FreeRW(c);
  return 0;
}

SDL_RWops *SDL_RWFromMem(void *mem, int size) {
  SDL_RWops *rw = SDL_AllocRW();
  if (!rw) return NULL;
  rw->seek = mem_seek, rw->read = mem_read, rw->write = mem_write, rw->close = mem_close;
  rw->hidden.mem.base = rw->hidden.mem.here = mem;
  rw->hidden.mem.stop = (Uint8 *)mem + size;
  return rw;
}

SDL_RWops *SDL_RWFromConstMem(const void *mem, int size) {
  SDL_RWops *rw = SDL_RWFromMem((void *)mem, size);
  if (rw) rw->write = mem_write_const;
  return rw;
}

Uint16 SDL_ReadLE16(SDL_RWops *s) {
  Uint8 b[2] = { 0 };
  SDL_RWread(s, b, 1, 2);
  return (Uint16)(b[0] | (b[1] << 8));
}

Uint16 SDL_ReadBE16(SDL_RWops *s) {
  Uint8 b[2] = { 0 };
  SDL_RWread(s, b, 1, 2);
  return (Uint16)((b[0] << 8) | b[1]);
}

Uint32 SDL_ReadLE32(SDL_RWops *s) {
  Uint8 b[4] = { 0 };
  SDL_RWread(s, b, 1, 4);
  return b[0] | (b[1] << 8) | (b[2] << 16) | ((Uint32)b[3] << 24);
}

Uint32 SDL_ReadBE32(SDL_RWops *s) {
  Uint8 b[4] = { 0 };
  SDL_RWread(s, b, 1, 4);
  return ((Uint32)b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3];
}

int SDL_WriteLE16(SDL_RWops *d, Uint16 v) {
  Uint8 b[2] = { (Uint8)v, (Uint8)(v >> 8) };
  return SDL_RWwrite(d, b, 2, 1);
}

int SDL_WriteBE16(SDL_RWops *d, Uint16 v) {
  Uint8 b[2] = { (Uint8)(v >> 8), (Uint8)v };
  return SDL_RWwrite(d, b, 2, 1);
}

int SDL_WriteLE32(SDL_RWops *d, Uint32 v) {
  Uint8 b[4] = { (Uint8)v, (Uint8)(v >> 8), (Uint8)(v >> 16), (Uint8)(v >> 24) };
  return SDL_RWwrite(d, b, 4, 1);
}

int SDL_WriteBE32(SDL_RWops *d, Uint32 v) {
  Uint8 b[4] = { (Uint8)(v >> 24), (Uint8)(v >> 16), (Uint8)(v >> 8), (Uint8)v };
  return SDL_RWwrite(d, b, 4, 1);
}
