// kestrel64-sdk — Video Interface + framebuffer chain.
//
// The display module owns N framebuffers (2 or 3) placed by k64_mem in their own RDRAM
// bank(s), away from the Z-buffer and texture banks. The VI scans one buffer while the
// RDP draws the next. All framebuffer pointers returned are KSEG0 cached addresses; the
// RDP/VI always get physical addresses.
//
// Double vs triple: with two buffers k64_display_show waits for the vblank, so a frame that
// misses a field waits for the next one (60 -> 30 -> 20 fps) and nothing new can be kicked to
// the RSP meanwhile. A third buffer lets show() return at once and the next frame start drawing,
// at the cost of one more framebuffer and one more frame of latency. Allocate 3 and switch with
// k64_display_set_buffers to offer both (a menu option, or picking by measured frame time).
#pragma once
#include "hw.h"

typedef enum { K64_TV_PAL = 0, K64_TV_NTSC = 1, K64_TV_MPAL = 2 } k64_tv_t;
typedef enum { K64_BPP16 = 2, K64_BPP32 = 4 } k64_bpp_t;

typedef struct {
  u16 width, height;   // up to 640 (rows a multiple of 8 bytes; the VI stretches it to the full screen) x 8..479 (progressive; above 240 the VI skims lines: 400x300, 480x360) or 480 (interlaced)
  k64_bpp_t bpp;       // 0 = K64_BPP16 (default: half the RDRAM traffic and blender RMW of 32)
  u8  buffers;         // 2 = double, 3 = triple buffering
  bool antialias;      // VI resample+AA (gamma/dither filter); off = cheapest scanout
  bool dither_filter;  // VI dedither filter (only meaningful at 16bpp)
  bool per_field;      // height 480 only: render each field (buffers of width x 240, serrate
                       // output); draw every frame half a line apart by k64_display_field
} k64_display_cfg_t;

typedef struct {
  void *pixels;        // KSEG0 pointer
  u16 width, height;
  u16 stride;          // bytes per line
  k64_bpp_t bpp;
  u8  index;
} k64_surface_t;

k64_tv_t k64_tv_type(void);                         // from the boot code (osTvType)
// Allocates cfg->buffers (1-3) framebuffers in K64_ZONE_FB (64-byte aligned), clears them to
// black and programs the VI for the console's TV type (unknown types run as NTSC). Asserts on
// an unsupported size. A second call reuses each buffer whose memory fits the new size.
void k64_display_init(const k64_display_cfg_t *cfg);
// Mode change mid-game without a black flash: like k64_display_init but the buffers are not
// cleared and the VI scans buffer 0 from the next field. Draw the first picture of the new mode
// into k64_display_surface(0)->pixels first (its memory must already fit the new size: init
// once at the largest mode at boot) while another buffer is on screen.
void k64_display_reinit(const k64_display_cfg_t *cfg);
const k64_surface_t *k64_display_acquire(void);     // next back buffer
// acquire() would return without waiting (a deferred swap is done or none is due).
bool k64_display_acquire_ready(void);
// The buffer acquire() will return once `shown` has been passed to k64_display_show, NULL when that
// buffer may still be on screen (fewer than three buffers, a double / triple switch pending, a
// deferred swap). Lets a frame clear and attach its target before the previous frame is shown: the
// RDP draws in order, so commands for it queued after the previous frame's are safe (triple
// buffering, docs/KGFX.md "Frame pipeline"). May wait for one field start, like acquire().
const k64_surface_t *k64_display_next(const k64_surface_t *shown);
const k64_surface_t *k64_display_surface(u32 i);    // buffer i of the chain
// Switches between double and triple buffering at run time without allocating: n (1-3) must
// not exceed cfg->buffers of k64_display_init. Init with 3 and call this with 2 to start double
// buffered and let the user pick. Safe at any time: the switch is applied by the next show(),
// which then waits for the vblank once.
void k64_display_set_buffers(u32 n);
// Changes the VI filters of k64_display_init at run time (a graphics menu option): antialias
// (resample + AA using the coverage the RDP wrote, divot on) and, at 16bpp, the dedither
// filter. Written to VI_CTRL at once; at worst one field shows a partly filtered line.
void k64_display_set_filters(bool antialias, bool dither_filter);
u32 k64_display_buffers(void);                      // buffers in use (1-3)
// Deferred double buffering (2 buffers in use; off by default): show() returns at once and the
// swap happens at the next field start; the next acquire() (or show()) waits for that field
// start only if it has not come yet. For code that shows a frame well before it needs the
// other buffer back (an asynchronous RDP present). Off: waits for a swap still due.
void k64_display_defer_swap(bool on);
u32 k64_display_allocated(void);                    // buffers allocated by k64_display_init
// Queue for scanout from the next field. Double buffering waits for the vblank; triple
// buffering returns at once unless a swap already happened in this field.
void k64_display_show(const k64_surface_t *s);
// Frame cap: show() puts a new frame on screen at most every n fields (1 = no cap, the default;
// 2 = 30 fps NTSC / 25 PAL). A frame that is ready early waits in show() for its field, so frames
// stay on screen an even time instead of alternating 1 and 2 fields under triple buffering.
void k64_display_set_min_fields(u32 n);
const k64_surface_t *k64_display_front(void);       // buffer currently scanned
// Per-field mode: the field (0, 1) a frame started now is shown in, if it is drawn and shown
// within this field (60 fps; a late frame is shown in the other field too, half a line off).
// Field 0 is scanned half a line lower: its frame moves the picture up by half a line
// (k64_display_field_dy), so the two fields interleave into 480 lines.
u32 k64_display_field(void);
// Viewport y translation for a field, s13.2 pixels (add to k64_viewport_t trans[1] and [5]).
K64_INLINE s16 k64_display_field_dy(u32 field) { return field ? 0 : -2; }
void k64_vi_wait_vblank(void);
u32  k64_vi_frame_count(void);                      // vblanks seen by k64_display_* polls
void k64_vi_set_origin(u32 phys);
// Scan out a window of a buffer the display does not own: width x height pixels at phys,
// lines stride_px pixels apart, stretched to the full screen by the VI scalers (any width up
// to 640, e.g. a PS1 VRAM display area: stride 1024, width 256..640). Height up to 240 on a
// progressive display (a taller window, up to 480 source lines, is skimmed by Y_SCALE: keep
// stride_px <= 1024, the hardware does not take a bigger line stride; an interlaced PS1 480-line
// area is height 480, stride 1024, not height 240 with stride 2048); up to 480 on an interlaced one (height 480 init), where a window over
// 240 lines is split into the two fields (alternate lines) and a shorter one is scanned whole
// in both. Same bpp as k64_display_init. Takes effect from the next field (waits for a vblank
// only when the window's size or stride changes); k64_display_show goes back to the
// display's own buffers.
void k64_display_scan(u32 phys, u16 width, u16 height, u16 stride_px);

// 8-bit channels to the RDP / VI pixel formats: RGBA5551 (alpha 0 or 1) and RGBA8888.
K64_INLINE u16 k64_rgba16(u8 r, u8 g, u8 b, u8 a) {
  return (u16)(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (a ? 1 : 0));
}
// Packs 8-bit channels as RGBA8888 (r in the top byte).
K64_INLINE u32 k64_rgba32(u8 r, u8 g, u8 b, u8 a) {
  return ((u32)r << 24) | ((u32)g << 16) | ((u32)b << 8) | a;
}
