// k64sdl — N64-specific extensions of the SDL layer.
#ifndef K64SDL_EXT_H
#define K64SDL_EXT_H
#include "SDL.h"
#ifdef __cplusplus
extern "C" {
#endif

// ---- files ----
// SDL_RWFromFile and the stdio shim resolve a path against these roots, in order:
//   1. the ROM file system (k64/romfs.h, k64_add_rom ROMFS), read-only;
//   2. the flashcart SD card (k64/sd.h), when k64sdl_sd_mount succeeded: read and write.
// Leading "./" and "/" are dropped; '\\' becomes '/'. Lookups are case-insensitive when
// k64sdl_fs_nocase(true) (PC games often mix the case of their data file names).
// k64sdl_sd_mount makes the folder holding `marker` current (dir_hint tried first); without
// one (data in the ROM fs) it falls back to `dir_hint` itself when that folder exists.
bool k64sdl_sd_mount(const char *dir_hint, const char *marker);
void k64sdl_fs_nocase(bool on);

// Opaque file of the k64sdl file layer (used by SDL_RWops and by ports' own stdio shims).
typedef struct k64sdl_file k64sdl_file;
k64sdl_file *k64sdl_fopen(const char *path, const char *mode); // NULL when missing
int k64sdl_fread(k64sdl_file *f, void *dst, int len);           // bytes read
int k64sdl_fwrite(k64sdl_file *f, const void *src, int len);     // SD files only
int k64sdl_fseek(k64sdl_file *f, int offset, int whence);        // new position or -1
int k64sdl_ftell(k64sdl_file *f);
int k64sdl_fsize(k64sdl_file *f);
void k64sdl_fclose(k64sdl_file *f);
bool k64sdl_exists(const char *path);
// SD card file management (false when the SD is not mounted or the call fails). rename
// replaces an existing target like POSIX; truncate cuts or zero-extends (creating the file).
bool k64sdl_remove(const char *path);
bool k64sdl_rename(const char *from, const char *to);
bool k64sdl_truncate(const char *path, Uint32 size);
bool k64sdl_mkdir(const char *path); // true when it exists afterwards
bool k64sdl_isdir(const char *path);

// ---- input ----
// Pad button (K64SDL_JOY_*, or K64SDL_PAD_DUP.. for the D-pad) of controller 0 -> key events.
// The joystick events are still sent. key = SDLK_UNKNOWN removes the mapping.
enum { K64SDL_PAD_DUP = 16, K64SDL_PAD_DDOWN, K64SDL_PAD_DLEFT, K64SDL_PAD_DRIGHT };
void k64sdl_map_key(int pad_button, SDLKey key);
// Analog stick of controller 0 drives the mouse: speed in pixels per field at full tilt
// (0 = off, the default), buttons pad_left / pad_right (K64SDL_JOY_*, -1 = none) click.
void k64sdl_stick_mouse(int speed, int pad_left, int pad_right);
// Second stick for dual-stick games: while pad_button (K64SDL_JOY_*, -1 = off, the default) is
// held, the stick is reported on joystick axes 4/5 and axes 0/1 read centred.
void k64sdl_stick_shift(int pad_button);

// ---- video ----
typedef enum {
  K64SDL_PRESENT_RDP, // 8-bit display surface: RDP copy mode, CI8 + TLUT (default)
  K64SDL_PRESENT_CPU, // 8-bit display surface: CPU palette expand (debug / A-B reference)
} k64sdl_present_t;
void k64sdl_present_mode(k64sdl_present_t mode);
// VI framebuffers behind the display surface, 2 (default) or 1; set before SDL_SetVideoMode.
// One buffer saves 600 KB at 640x480: each present waits for the vblank and the RDP copy then
// runs ahead of the beam (a few ms against a 16 ms field), so nothing tears.
void k64sdl_video_buffers(int n);
// Asynchronous present (K64SDL_PRESENT_RDP with 2 or 3 video buffers, otherwise ignored; double
// buffering then defers its swaps, k64_display_defer_swap): SDL_Flip
// queues the RDP work and returns; the frame is shown once the RDP is done. The RDP still reads
// the display surface then, so the app calls k64sdl_present_wait() before writing its pixels
// directly (SDL_FillRect / SDL_BlitSurface / SDL_LockSurface on it and the next flip wait
// on their own). Turning it off waits for the frame in flight.
void k64sdl_present_async(bool on);
void k64sdl_present_wait(void);
// Shadow copy for the asynchronous present of an 8-bit surface: the RDP first copies the
// surface into a private buffer (pitch x h bytes, allocated at the first such present; a
// 640x480 surface copies in ~1.5 ms of RDP time), then draws the underlay and presents from
// that copy. SDL_Flip returns once the first copy is done, so the app writes the surface while
// the RDP draws and k64sdl_present_wait() / the surface writers no longer wait. Off by default;
// turning it off frees the buffer.
void k64sdl_present_shadow(bool on);
// Gives the shadow copy a buffer of the app's (64-byte aligned, size bytes, e.g. carved out of
// another memory zone) instead of one from the heap: used while it holds pitch x h, never
// freed by k64sdl. NULL goes back to heap buffers. When the heap has no hole that big the
// shadow is skipped and every surface writer waits for the RDP.
void k64sdl_present_shadow_buffer(void *buf, Uint32 size);
// Same, in n app buffers of `bytes` each (64-byte aligned, up to 64): buffer i holds surface
// rows [i * rows, (i + 1) * rows). Used while n * rows covers the surface height and rows x pitch
// fits in `bytes`; no hole of pitch x h is needed. NULL / 0 goes back to heap buffers.
void k64sdl_present_shadow_bands(void *const *bands, int n, Uint32 rows, Uint32 bytes);
// Shadowed present: the framebuffer part waits for a free VI buffer and goes from
// k64sdl_service / SDL_GetTicks once one is (the RDP is idle until then). This queues it now,
// waiting for the buffer if needed: for an app about to change what the underlay reads.
void k64sdl_present_flush(void);
// Queues that framebuffer part if a buffer is free (cheap otherwise): an app with long stretches
// without SDL calls polls it from its inner loops so the RDP starts right at the field start.
void k64sdl_present_poll(void);
// Frame statistics of the last SDL_Flip: CPU microseconds spent presenting, RDP busy.
typedef struct {
  Uint32 present_us; // CPU time inside SDL_Flip / SDL_UpdateRects
  Uint32 acquire_us; // part of present_us spent waiting for a free VI buffer
  Uint32 rdp_clk;    // RDP clocks (DPC_CLOCK) of the last present: underlay + surface copy
  Uint32 frames;     // flips so far
  Uint32 fill_bytes; // bytes cleared by SDL_FillRect so far
  Uint32 surfaces;   // SDL_CreateRGBSurface calls so far (each clears its pixels)
} k64sdl_stats_t;
const k64sdl_stats_t *k64sdl_stats(void);
// RDP underlay of an 8-bit display surface (K64SDL_PRESENT_RDP): every present attaches the
// framebuffer, calls draw(user, ox, oy) (ox, oy = surface origin in the framebuffer) so the
// port can draw with the RDP behind the surface (k64/rdp.h stream, raw words allowed), then
// copies the surface over it with palette index `key` transparent (COPY + alpha compare). The
// port leaves `key` in the surface wherever its RDP drawing must show. NULL draw = off.
typedef void (*k64sdl_underlay_fn)(void *user, int ox, int oy);
void k64sdl_underlay(k64sdl_underlay_fn draw, void *user, Uint8 key);

// ---- audio ----
// Native audio path: a port that plays its sounds through the SDK mixer (k64/audio.h,
// k64/stream.h) instead of an SDL callback registers its tick here; k64sdl_service calls it
// (never re-entered) in place of the SDL_OpenAudio callback pump. NULL removes it.
void k64sdl_audio_tick(void (*tick)(void));

#ifdef __cplusplus
}
#endif
#endif
