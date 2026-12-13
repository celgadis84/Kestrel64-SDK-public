// k64sdl — init / quit, error string, small C library helpers, version.
#include "sdl_internal.h"

static Uint32 inited;
static char errbuf[256];

int SDL_Init(Uint32 flags) {
  return SDL_InitSubSystem(flags);
}

int SDL_InitSubSystem(Uint32 flags) {
  if (!inited) {
    k64_printf("[k64sdl] init\n");
  }
  if (flags & (SDL_INIT_VIDEO | SDL_INIT_JOYSTICK)) k64sdl_events_init();
  inited |= flags;
  return 0;
}

void SDL_QuitSubSystem(Uint32 flags) {
  if (flags & SDL_INIT_AUDIO) k64sdl_audio_quit();
  if (flags & SDL_INIT_VIDEO) k64sdl_video_quit();
  inited &= ~flags;
}

Uint32 SDL_WasInit(Uint32 flags) {
  if (!flags) flags = SDL_INIT_EVERYTHING;
  return inited & flags;
}

void SDL_Quit(void) {
  SDL_QuitSubSystem(inited);
}

void k64sdl_service(void) {
  k64sdl_video_service();
  k64sdl_audio_service();
  k64sdl_timers_service();
}

int SDL_SetError(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  k64_vsnprintf(errbuf, sizeof errbuf, fmt, ap);
  va_end(ap);
  k64_printf("[k64sdl] error: %s\n", errbuf);
  return -1;
}

const char *SDL_GetError(void) { return errbuf; }
void SDL_ClearError(void) { errbuf[0] = 0; }

const SDL_version *SDL_Linked_Version(void) {
  static SDL_version v = { SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL };
  return &v;
}

int SDL_strcasecmp(const char *a, const char *b) {
  for (;; a++, b++) {
    int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
    if (ca != cb || !ca) return ca - cb;
  }
}

int SDL_strncasecmp(const char *a, const char *b, size_t n) {
  for (; n; n--, a++, b++) {
    int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
    if (ca != cb || !ca) return ca - cb;
  }
  return 0;
}

size_t SDL_strlcpy(char *dst, const char *src, size_t maxlen) {
  size_t len = strlen(src);
  if (maxlen) {
    size_t n = len < maxlen - 1 ? len : maxlen - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
  }
  return len;
}

size_t SDL_strlcat(char *dst, const char *src, size_t maxlen) {
  size_t d = strlen(dst);
  return d + SDL_strlcpy(dst + d, src, maxlen > d ? maxlen - d : 0);
}

char *SDL_getenv(const char *name) {
  (void)name;
  return NULL;
}

int SDL_putenv(const char *variable) {
  (void)variable;
  return 0;
}

double SDL_floor(double x) {
  double t = (double)(long long)x;
  return t > x ? t - 1.0 : t;
}

char *SDL_iconv_string(const char *tocode, const char *fromcode, const char *inbuf, size_t inbytesleft) {
  (void)tocode;
  (void)fromcode;
  char *out = malloc(inbytesleft + 1);
  if (!out) return NULL;
  memcpy(out, inbuf, inbytesleft);
  out[inbytesleft] = 0;
  return out;
}
