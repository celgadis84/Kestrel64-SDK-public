// k64sdl — audio: the game's callback fills the AI buffers (polled from k64sdl_service).
#include "sdl_internal.h"

static SDL_AudioSpec spec;
static bool opened, paused = true;
static int lock_depth;
static Uint8 *tmp; // callback buffer when the game's format is not s16 stereo native

int SDL_AudioInit(const char *driver_name) {
  (void)driver_name;
  return 0;
}

void SDL_AudioQuit(void) { SDL_CloseAudio(); }

char *SDL_AudioDriverName(char *buf, int maxlen) {
  SDL_strlcpy(buf, "k64ai", maxlen);
  return buf;
}

int SDL_OpenAudio(SDL_AudioSpec *want, SDL_AudioSpec *got) {
  if (opened) return SDL_SetError("Audio device is already opened");
  if (!want->callback) return SDL_SetError("SDL_OpenAudio() passed a NULL callback");
  spec = *want;
  if (spec.freq < 8000) spec.freq = 22050;
  if (spec.freq > 48000) spec.freq = 48000;
  if (spec.channels != 1) spec.channels = 2;
  if (spec.format != AUDIO_U8 && spec.format != AUDIO_S8) spec.format = AUDIO_S16SYS;
  u32 frames = spec.samples ? spec.samples : 1024;
  u32 minf = (u32)spec.freq / 50 + 4; // at least one buffer per PAL field
  if (frames < minf) frames = minf;
  frames = (frames + 3) & ~3u;
  k64_audio_init((u32)spec.freq, frames);
  // the AI divider lands near, not on, the asked rate (22050 -> 22047): within 0.5 % report the
  // asked one, the pitch error is inaudible and callers skip resampling their sources
  int rate = (int)k64_audio_rate(), d = rate - spec.freq;
  if ((d < 0 ? -d : d) * 200 > spec.freq) spec.freq = rate;
  spec.samples = (Uint16)frames;
  int bps = (spec.format & 0xFF) / 8;
  spec.size = frames * spec.channels * bps;
  spec.silence = spec.format == AUDIO_U8 ? 0x80 : 0;
  tmp = k64_memalign(16, spec.size);
  if (!tmp) return SDL_OutOfMemory();
  if (got) *got = spec;
  opened = true, paused = true;
  k64_printf("[k64sdl] audio %d Hz, %d ch, %u frames\n", spec.freq, spec.channels, (unsigned)frames);
  return 0;
}

SDL_audiostatus SDL_GetAudioStatus(void) { return !opened ? SDL_AUDIO_STOPPED : paused ? SDL_AUDIO_PAUSED : SDL_AUDIO_PLAYING; }
void SDL_PauseAudio(int on) { paused = on != 0; }
void SDL_LockAudio(void) { lock_depth++; }
void SDL_UnlockAudio(void) {
  if (lock_depth) lock_depth--;
}

void SDL_CloseAudio(void) {
  if (!opened) return;
  opened = false;
  k64_free(tmp);
  tmp = NULL;
}

void k64sdl_audio_quit(void) { SDL_CloseAudio(); }

static void (*native_tick)(void);
void k64sdl_audio_tick(void (*tick)(void)) { native_tick = tick; }

void k64sdl_audio_service(void) {
  static bool busy;
  if (native_tick) {
    if (!busy) busy = true, native_tick(), busy = false;
    return;
  }
  if (!opened || busy || lock_depth) return;
  busy = true;
  s16 *out;
  while ((out = k64_audio_next())) {
    u32 frames = spec.samples;
    if (paused) {
      memset(out, 0, frames * 4);
    } else {
      memset(tmp, spec.silence, spec.size);
      spec.callback(spec.userdata, tmp, (int)spec.size);
      if (spec.format == AUDIO_S16SYS) {
        if (spec.channels == 2) {
          memcpy(out, tmp, frames * 4);
        } else {
          const s16 *m = (const s16 *)tmp;
          for (u32 i = 0; i < frames; i++) out[2 * i] = out[2 * i + 1] = m[i];
        }
      } else { // 8-bit
        const Uint8 *b = tmp;
        int x = spec.format == AUDIO_U8 ? 0x80 : 0;
        for (u32 i = 0; i < frames; i++) {
          s16 l = (s16)(((b[i * spec.channels] ^ x) & 0xFF) << 8);
          s16 r = spec.channels == 2 ? (s16)(((b[i * 2 + 1] ^ x) & 0xFF) << 8) : l;
          out[2 * i] = l, out[2 * i + 1] = r;
        }
      }
    }
    k64_dcache_writeback(out, frames * 4);
    k64_audio_submit(out);
  }
  busy = false;
}

void SDL_MixAudio(Uint8 *dst, const Uint8 *src, Uint32 len, int volume) {
  s16 *d = (s16 *)dst;
  const s16 *s = (const s16 *)src;
  for (Uint32 i = 0; i < len / 2; i++) {
    int v = d[i] + s[i] * volume / SDL_MIX_MAXVOLUME;
    d[i] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
  }
}
