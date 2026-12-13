// k64sdl — video: display surface, presentation, palettes, software surfaces and blits.
//
// The display surface is a software surface in RDRAM (8 or 16 bpp) the game draws into with
// the CPU. SDL_Flip / SDL_UpdateRect(s) present it into the next VI framebuffer (16 bpp):
//   - 8 bpp, K64SDL_PRESENT_RDP (default): the RDP in copy mode reads the surface as a CI8
//     texture through the palette loaded as a TLUT, a band of lines per TMEM load. The CPU
//     only writes back the surface from its D-cache and queues a few commands per band.
//   - 8 bpp, K64SDL_PRESENT_CPU: the CPU expands each pixel through a 16-bit palette table
//     straight into the framebuffer (debug / A-B reference for the RDP path).
//   - 16 bpp (RGBA5551): RDP copy mode, RGBA16 texture bands.
// Modes up to 320x240 use a 320x240 display, larger ones (up to 640x480) a 640x480 interlaced
// display; a smaller surface is centred. Presenting waits for the RDP before returning, since
// the game draws into the surface again right after.
#include "sdl_internal.h"

#define LOAD_TILE 7
#define TMEM_TLUT 0x100 // TLUT in the upper half of TMEM (64-bit words)

static SDL_Surface *screen;
static k64sdl_present_t present_mode = K64SDL_PRESENT_RDP;
static k64sdl_stats_t stats;
static u16 *tlut;     // 256 RGBA5551, 16-byte aligned, for the RDP
static bool tlut_dirty = true;
static u16 disp_w, disp_h;
static bool video_up;
static char *wm_title;

static u8 vbuffers = 2;
static k64sdl_underlay_fn underlay;   // RDP drawing behind the 8-bit surface (NULL = none)
static void *underlay_user;
static int underlay_key = -1;         // palette index made transparent in the TLUT, -1 = none

void k64sdl_underlay(k64sdl_underlay_fn draw, void *user, Uint8 key) {
  underlay = draw;
  underlay_user = user;
  int k = draw ? key : -1;
  if (k != underlay_key) { underlay_key = k; tlut_dirty = true; }
}

void k64sdl_present_mode(k64sdl_present_t mode) { present_mode = mode; }
void k64sdl_video_buffers(int n) { vbuffers = n <= 1 ? 1 : n >= 3 ? 3 : 2; }

// ---- asynchronous present: SDL_Flip leaves the RDP drawing, the next touch of the screen
// surface (or the next flip) waits for it and only then shows the framebuffer ----
static bool async;
static const k64_surface_t *pending;   // drawn by the RDP, shown once it is done
static bool pending_reads;             // the RDP still reads the display surface (no shadow)
static u32 pending_clk;
static bool shadow_on;
static u8 *shadow;                     // pitch x h copy of an 8-bit surface (shadow_on)
static u32 shadow_size;
static bool stage2_due;                // shadow copied, framebuffer part not queued yet
static u32 stage2_clk;
static void stage2(void);

static void show_pending(void) {
  if (stage2_due) stage2();
  if (!pending) return;
  k64_rdp_wait_idle();
  stats.rdp_clk = (DPC_CLOCK - pending_clk) & 0xFFFFFF;
  k64_display_show(pending);
  pending = NULL;
  pending_reads = false;
}

static u8 *shadow_ext;                 // app buffer (k64sdl_present_shadow_buffer), never freed here
static u32 shadow_ext_size;
// app band buffers (k64sdl_present_shadow_bands): band i holds rows [i * band_rows, ...)
#define SHADOW_BANDS_MAX 64
static u8 *band_buf[SHADOW_BANDS_MAX];
static int band_n;
static u32 band_rows, band_bytes;
static bool shadow_banded;             // `shadow` is band_buf[0] of an app band set

// the heap shadow is ours to free; app buffers / bands are not
static bool shadow_owned(void) { return shadow && shadow != shadow_ext && !shadow_banded; }

static void shadow_free(void) {
  show_pending();   // the RDP may still read it
  if (shadow_owned()) k64_free(shadow);
  shadow = NULL;
  shadow_size = 0;
  shadow_banded = false;
}

void k64sdl_present_shadow_buffer(void *buf, Uint32 size) {
  if (shadow) shadow_free();
  shadow_ext = (u8 *)buf;
  shadow_ext_size = buf ? size : 0;
  band_n = 0;
}

void k64sdl_present_shadow_bands(void *const *bands, int n, Uint32 rows, Uint32 bytes) {
  if (shadow) shadow_free();
  shadow_ext = NULL;
  shadow_ext_size = 0;
  band_n = bands && n > 0 && n <= SHADOW_BANDS_MAX && rows > 0 ? n : 0;
  for (int i = 0; i < band_n; i++) band_buf[i] = (u8 *)bands[i];
  band_rows = rows;
  band_bytes = bytes;
}

// Shadow piece p: its buffer and rows (one piece unless banded).
static int shadow_pieces(void) {
  return shadow_banded ? (int)((screen->h + band_rows - 1) / band_rows) : 1;
}
static u8 *shadow_piece(int p, u32 *y0, u32 *rows) {
  u32 r = shadow_banded ? band_rows : (u32)screen->h;
  *y0 = (u32)p * r;
  *rows = (u32)screen->h - *y0 < r ? (u32)screen->h - *y0 : r;
  return shadow_banded ? band_buf[p] : shadow;
}

void k64sdl_present_async(bool on) {
  if (!on) show_pending();
  async = on;
  // double buffered: the show at the end of the wait only queues the swap, the next acquire
  // (a frame later) finds it done instead of waiting for the vblank in the middle
  k64_display_defer_swap(on);
}

void k64sdl_present_shadow(bool on) {
  if (!on && shadow) shadow_free();
  shadow_on = on;
}

void k64sdl_present_wait(void) {
  if (pending_reads) show_pending();
}

void k64sdl_present_flush(void) {
  if (stage2_due) stage2();
}

// Polled from k64sdl_service: the framebuffer part of a shadowed present is queued as soon as
// a buffer is free, and a finished async frame goes on screen at once (so the next acquire,
// double buffering, finds its swap done).
void k64sdl_present_poll(void) { k64sdl_video_service(); }

void k64sdl_video_service(void) {
  if (stage2_due && k64_display_acquire_ready()) stage2();
  if (pending && k64_rdp_finished()) show_pending();
}

static inline void touch(const SDL_Surface *s) {
  if (pending_reads && s == screen) show_pending();
}
const k64sdl_stats_t *k64sdl_stats(void) { return &stats; }

// ---- pixel formats ----

static SDL_PixelFormat *format_new(int bpp, Uint32 rm, Uint32 gm, Uint32 bm, Uint32 am) {
  SDL_PixelFormat *f = k64_calloc(1, sizeof *f);
  if (!f) return NULL;
  f->BitsPerPixel = bpp;
  f->BytesPerPixel = (bpp + 7) / 8;
  f->alpha = 255;
  if (bpp == 8) {
    f->palette = k64_calloc(1, sizeof(SDL_Palette));
    f->palette->ncolors = 256;
    f->palette->colors = k64_calloc(256, sizeof(SDL_Color));
    for (int i = 0; i < 256; i++) { // SDL's default: 3-3-2 ramp
      SDL_Color *c = &f->palette->colors[i];
      c->r = (i & 0xE0) | ((i & 0xE0) >> 3) | ((i & 0xC0) >> 6);
      c->g = ((i << 3) & 0xE0) | (i & 0x1C) | ((i & 0x18) >> 3);
      c->b = ((i & 3) << 6) | ((i & 3) << 4) | ((i & 3) << 2) | (i & 3);
    }
    f->Rloss = f->Gloss = f->Bloss = f->Aloss = 8;
    return f;
  }
  if (bpp > 8 && !rm && !gm && !bm) { // defaults: N64 native 5551 / 8888
    if (bpp == 16) rm = 0xF800, gm = 0x07C0, bm = 0x003E, am = 0x0001;
    else rm = 0xFF000000, gm = 0x00FF0000, bm = 0x0000FF00, am = 0x000000FF;
    if (bpp == 24) rm = 0xFF0000, gm = 0x00FF00, bm = 0x0000FF, am = 0;
  }
  Uint32 m[4] = { rm, gm, bm, am };
  Uint8 sh[4], lo[4];
  for (int k = 0; k < 4; k++) {
    sh[k] = 0, lo[k] = 8;
    if (m[k]) {
      Uint32 v = m[k];
      while (!(v & 1)) v >>= 1, sh[k]++;
      while (v & 1) v >>= 1, lo[k]--;
    }
  }
  f->Rmask = rm, f->Gmask = gm, f->Bmask = bm, f->Amask = am;
  f->Rshift = sh[0], f->Gshift = sh[1], f->Bshift = sh[2], f->Ashift = sh[3];
  f->Rloss = lo[0], f->Gloss = lo[1], f->Bloss = lo[2], f->Aloss = lo[3];
  return f;
}

static void format_free(SDL_PixelFormat *f) {
  if (!f) return;
  if (f->palette) {
    k64_free(f->palette->colors);
    k64_free(f->palette);
  }
  k64_free(f);
}

Uint32 SDL_MapRGBA(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
  if (f->palette) { // nearest palette entry
    int best = 0, bestd = 0x7FFFFFFF;
    for (int i = 0; i < f->palette->ncolors; i++) {
      const SDL_Color *c = &f->palette->colors[i];
      int dr = c->r - r, dg = c->g - g, db = c->b - b, d = dr * dr + dg * dg + db * db;
      if (d < bestd) {
        bestd = d, best = i;
        if (!d) break;
      }
    }
    return best;
  }
  return ((Uint32)(r >> f->Rloss) << f->Rshift) | ((Uint32)(g >> f->Gloss) << f->Gshift)
         | ((Uint32)(b >> f->Bloss) << f->Bshift) | (((Uint32)(a >> f->Aloss) << f->Ashift) & f->Amask);
}

Uint32 SDL_MapRGB(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b) { return SDL_MapRGBA(f, r, g, b, 255); }

static Uint8 expand(Uint32 v, Uint8 loss) {
  if (loss >= 8) return 0;
  v <<= loss;
  return (Uint8)(v | (v >> (8 - loss)));
}

void SDL_GetRGBA(Uint32 px, const SDL_PixelFormat *f, Uint8 *r, Uint8 *g, Uint8 *b, Uint8 *a) {
  if (f->palette) {
    const SDL_Color *c = &f->palette->colors[px & 0xFF];
    *r = c->r, *g = c->g, *b = c->b;
    if (a) *a = 255;
    return;
  }
  *r = expand((px & f->Rmask) >> f->Rshift, f->Rloss);
  *g = expand((px & f->Gmask) >> f->Gshift, f->Gloss);
  *b = expand((px & f->Bmask) >> f->Bshift, f->Bloss);
  if (a) *a = f->Amask ? expand((px & f->Amask) >> f->Ashift, f->Aloss) : 255;
}

void SDL_GetRGB(Uint32 px, const SDL_PixelFormat *f, Uint8 *r, Uint8 *g, Uint8 *b) { SDL_GetRGBA(px, f, r, g, b, NULL); }

// ---- surfaces ----

SDL_Surface *SDL_CreateRGBSurfaceFrom(void *pixels, int w, int h, int depth, int pitch, Uint32 rm, Uint32 gm,
                                      Uint32 bm, Uint32 am) {
  SDL_Surface *s = k64_calloc(1, sizeof *s);
  if (!s) {
    SDL_OutOfMemory();
    return NULL;
  }
  s->format = format_new(depth, rm, gm, bm, am);
  s->w = w, s->h = h, s->pitch = pitch, s->pixels = pixels;
  s->flags = SDL_PREALLOC;
  s->refcount = 1;
  s->clip_rect.w = w, s->clip_rect.h = h;
  return s;
}

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int w, int h, int depth, Uint32 rm, Uint32 gm, Uint32 bm, Uint32 am) {
  int bpp = (depth + 7) / 8;
  int pitch = (w * bpp + 7) & ~7; // 8-byte lines: RDP texture loads, 64-bit copies
  void *px = k64_memalign(16, (u32)pitch * (h ? h : 1));
  if (!px) {
    SDL_OutOfMemory();
    return NULL;
  }
  memset(px, 0, (size_t)pitch * h);
  stats.surfaces++;
  SDL_Surface *s = SDL_CreateRGBSurfaceFrom(px, w, h, depth, pitch, rm, gm, bm, am);
  if (!s) {
    k64_free(px);
    return NULL;
  }
  s->flags = flags & ~SDL_PREALLOC;
  return s;
}

void SDL_FreeSurface(SDL_Surface *s) {
  if (!s || s == screen) return;
  if (--s->refcount > 0) return;
  if (!(s->flags & SDL_PREALLOC)) k64_free(s->pixels);
  format_free(s->format);
  k64_free(s);
}

int SDL_LockSurface(SDL_Surface *s) {
  touch(s);
  s->locked++;
  return 0;
}

void SDL_UnlockSurface(SDL_Surface *s) {
  if (s->locked) s->locked--;
}

int SDL_SetColorKey(SDL_Surface *s, Uint32 flag, Uint32 key) {
  if (flag & SDL_SRCCOLORKEY) {
    s->flags |= SDL_SRCCOLORKEY;
    s->format->colorkey = key;
  } else {
    s->flags &= ~SDL_SRCCOLORKEY;
  }
  return 0;
}

int SDL_SetAlpha(SDL_Surface *s, Uint32 flag, Uint8 alpha) {
  if (flag & SDL_SRCALPHA) s->flags |= SDL_SRCALPHA;
  else s->flags &= ~SDL_SRCALPHA;
  s->format->alpha = alpha;
  return 0;
}

static bool rect_intersect(const SDL_Rect *a, const SDL_Rect *b, SDL_Rect *out) {
  int x0 = a->x > b->x ? a->x : b->x, y0 = a->y > b->y ? a->y : b->y;
  int x1 = a->x + a->w < b->x + b->w ? a->x + a->w : b->x + b->w;
  int y1 = a->y + a->h < b->y + b->h ? a->y + a->h : b->y + b->h;
  if (x1 <= x0 || y1 <= y0) {
    out->x = out->y = 0, out->w = out->h = 0;
    return false;
  }
  out->x = x0, out->y = y0, out->w = x1 - x0, out->h = y1 - y0;
  return true;
}

SDL_bool SDL_SetClipRect(SDL_Surface *s, const SDL_Rect *r) {
  SDL_Rect full = { 0, 0, (Uint16)s->w, (Uint16)s->h };
  if (!r) {
    s->clip_rect = full;
    return SDL_TRUE;
  }
  return rect_intersect(r, &full, &s->clip_rect) ? SDL_TRUE : SDL_FALSE;
}

void SDL_GetClipRect(SDL_Surface *s, SDL_Rect *r) { *r = s->clip_rect; }

static inline Uint32 get_px(const Uint8 *p, int bpp) {
  switch (bpp) {
  case 1: return *p;
  case 2: return *(const Uint16 *)p;
  case 3: return ((Uint32)p[0] << 16) | ((Uint32)p[1] << 8) | p[2];
  default: return *(const Uint32 *)p;
  }
}

static inline void put_px(Uint8 *p, int bpp, Uint32 v) {
  switch (bpp) {
  case 1: *p = (Uint8)v; break;
  case 2: *(Uint16 *)p = (Uint16)v; break;
  case 3: p[0] = v >> 16, p[1] = v >> 8, p[2] = v; break;
  default: *(Uint32 *)p = v; break;
  }
}

static bool same_format(const SDL_PixelFormat *a, const SDL_PixelFormat *b) {
  return a->BitsPerPixel == b->BitsPerPixel && a->Rmask == b->Rmask && a->Gmask == b->Gmask && a->Bmask == b->Bmask;
}

// Clipped rectangles in, any formats: 8->8 copies indices (SDL does the same when both have
// palettes), equal formats copy lines, anything else converts per pixel through RGBA.
int SDL_LowerBlit(SDL_Surface *src, SDL_Rect *sr, SDL_Surface *dst, SDL_Rect *dr) {
  int w = sr->w, h = sr->h;
  int sb = src->format->BytesPerPixel, db = dst->format->BytesPerPixel;
  const Uint8 *sp = (const Uint8 *)src->pixels + sr->y * src->pitch + sr->x * sb;
  Uint8 *dp = (Uint8 *)dst->pixels + dr->y * dst->pitch + dr->x * db;
  bool key = (src->flags & SDL_SRCCOLORKEY) != 0;
  Uint32 ck = src->format->colorkey;
  bool same = same_format(src->format, dst->format) || (sb == 1 && db == 1);
  if (same && !key) {
    for (int y = 0; y < h; y++, sp += src->pitch, dp += dst->pitch) memcpy(dp, sp, (size_t)w * sb);
    return 0;
  }
  if (same && sb == 1) {
    for (int y = 0; y < h; y++, sp += src->pitch, dp += dst->pitch)
      for (int x = 0; x < w; x++)
        if (sp[x] != ck) dp[x] = sp[x];
    return 0;
  }
  Uint32 lut[256];
  bool pal = src->format->palette != NULL;
  if (pal) {
    for (int i = 0; i < 256; i++) {
      const SDL_Color *c = &src->format->palette->colors[i];
      lut[i] = SDL_MapRGBA(dst->format, c->r, c->g, c->b, 255);
    }
  }
  for (int y = 0; y < h; y++, sp += src->pitch, dp += dst->pitch) {
    for (int x = 0; x < w; x++) {
      Uint32 v = get_px(sp + x * sb, sb);
      if (key && v == ck) continue;
      Uint32 o;
      if (pal) {
        o = lut[v & 0xFF];
      } else if (same) {
        o = v;
      } else {
        Uint8 r, g, b, a;
        SDL_GetRGBA(v, src->format, &r, &g, &b, &a);
        o = SDL_MapRGBA(dst->format, r, g, b, a);
      }
      put_px(dp + x * db, db, o);
    }
  }
  return 0;
}

int SDL_UpperBlit(SDL_Surface *src, SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect) {
  if (!src || !dst) return SDL_SetError("SDL_UpperBlit: passed a NULL surface");
  touch(dst);
  SDL_Rect sr = srcrect ? *srcrect : (SDL_Rect){ 0, 0, (Uint16)src->w, (Uint16)src->h };
  SDL_Rect full = { 0, 0, (Uint16)src->w, (Uint16)src->h };
  int dx = dstrect ? dstrect->x : 0, dy = dstrect ? dstrect->y : 0;
  SDL_Rect c;
  // clip the source to itself, shifting the destination with it
  if (!rect_intersect(&sr, &full, &c)) goto empty;
  dx += c.x - sr.x, dy += c.y - sr.y;
  sr = c;
  SDL_Rect d = { (Sint16)dx, (Sint16)dy, sr.w, sr.h };
  if (!rect_intersect(&d, &dst->clip_rect, &c)) goto empty;
  sr.x += c.x - d.x, sr.y += c.y - d.y, sr.w = c.w, sr.h = c.h;
  if (dstrect) *dstrect = c;
  return SDL_LowerBlit(src, &sr, dst, &c);
empty:
  if (dstrect) dstrect->w = dstrect->h = 0;
  return 0;
}

int SDL_FillRect(SDL_Surface *dst, SDL_Rect *r, Uint32 color) {
  touch(dst);
  SDL_Rect c;
  if (r) {
    if (!rect_intersect(r, &dst->clip_rect, &c)) return 0;
  } else {
    c = dst->clip_rect;
  }
  int bpp = dst->format->BytesPerPixel;
  stats.fill_bytes += (Uint32)(c.w * c.h * bpp);
  Uint8 *p = (Uint8 *)dst->pixels + c.y * dst->pitch + c.x * bpp;
  for (int y = 0; y < c.h; y++, p += dst->pitch) {
    if (bpp == 1) {
      memset(p, (int)color, c.w);
    } else {
      for (int x = 0; x < c.w; x++) put_px(p + x * bpp, bpp, color);
    }
  }
  return 0;
}

SDL_Surface *SDL_ConvertSurface(SDL_Surface *src, SDL_PixelFormat *fmt, Uint32 flags) {
  SDL_Surface *d = SDL_CreateRGBSurface(flags, src->w, src->h, fmt->BitsPerPixel, fmt->Rmask, fmt->Gmask, fmt->Bmask,
                                        fmt->Amask);
  if (!d) return NULL;
  if (fmt->palette && d->format->palette) memcpy(d->format->palette->colors, fmt->palette->colors, 256 * sizeof(SDL_Color));
  Uint32 keyflags = src->flags & SDL_SRCCOLORKEY;
  src->flags &= ~SDL_SRCCOLORKEY; // copy every pixel, then carry the key over
  SDL_Rect r = { 0, 0, (Uint16)src->w, (Uint16)src->h };
  SDL_LowerBlit(src, &r, d, &r);
  src->flags |= keyflags;
  if (keyflags) {
    Uint8 cr, cg, cb;
    SDL_GetRGB(src->format->colorkey, src->format, &cr, &cg, &cb);
    SDL_SetColorKey(d, SDL_SRCCOLORKEY, d->format->palette && src->format->palette ? src->format->colorkey
                                                                                   : SDL_MapRGB(d->format, cr, cg, cb));
  }
  return d;
}

SDL_Surface *SDL_DisplayFormat(SDL_Surface *s) {
  if (!screen) {
    SDL_SetError("No video mode has been set");
    return NULL;
  }
  return SDL_ConvertSurface(s, screen->format, SDL_SWSURFACE);
}

SDL_Surface *SDL_DisplayFormatAlpha(SDL_Surface *s) {
  SDL_PixelFormat *f = format_new(32, 0, 0, 0, 0);
  SDL_Surface *d = SDL_ConvertSurface(s, f, SDL_SWSURFACE);
  format_free(f);
  return d;
}

SDL_Surface *SDL_LoadBMP_RW(SDL_RWops *src, int freesrc) {
  if (freesrc && src) SDL_RWclose(src);
  SDL_Unsupported();
  return NULL;
}

int SDL_SaveBMP_RW(SDL_Surface *s, SDL_RWops *dst, int freedst) {
  (void)s;
  if (freedst && dst) SDL_RWclose(dst);
  return SDL_Unsupported();
}

// ---- palette ----

int SDL_SetPalette(SDL_Surface *s, int flags, SDL_Color *colors, int first, int n) {
  (void)flags;
  SDL_Palette *p = s->format->palette;
  if (!p) return 0;
  if (first < 0) first = 0;
  if (first + n > p->ncolors) n = p->ncolors - first;
  if (n <= 0) return 1;
  memcpy(p->colors + first, colors, n * sizeof(SDL_Color));
  if (s == screen) tlut_dirty = true;
  return 1;
}

int SDL_SetColors(SDL_Surface *s, SDL_Color *colors, int first, int n) {
  return SDL_SetPalette(s, SDL_LOGPAL | SDL_PHYSPAL, colors, first, n);
}

int SDL_SetGamma(float r, float g, float b) {
  (void)r, (void)g, (void)b;
  return SDL_Unsupported();
}

static void tlut_update(void) {
  if (!tlut_dirty) return;
  const SDL_Color *c = screen->format->palette->colors;
  for (int i = 0; i < 256; i++) tlut[i] = k64_rgba16(c[i].r, c[i].g, c[i].b, 255);
  if (underlay_key >= 0) tlut[underlay_key] &= ~1;   // alpha 0: dropped by the copy
  k64_dcache_writeback(tlut, 512);
  tlut_dirty = false;
}

// ---- modes ----

static const SDL_VideoInfo *video_info(void) {
  static SDL_VideoInfo vi;
  static SDL_PixelFormat *vf;
  if (!vf) vf = format_new(16, 0, 0, 0, 0);
  vi.blit_sw = vi.blit_sw_CC = vi.blit_fill = 1;
  vi.video_mem = 1024;
  vi.vfmt = screen ? screen->format : vf;
  vi.current_w = screen ? screen->w : 640;
  vi.current_h = screen ? screen->h : 480;
  return &vi;
}

const SDL_VideoInfo *SDL_GetVideoInfo(void) { return video_info(); }

int SDL_VideoModeOK(int w, int h, int bpp, Uint32 flags) {
  (void)flags;
  if (w <= 0 || h <= 0 || w > 640 || h > 480) return 0;
  return bpp == 8 ? 8 : 16;
}

SDL_Rect **SDL_ListModes(SDL_PixelFormat *format, Uint32 flags) {
  (void)format, (void)flags;
  static SDL_Rect m640 = { 0, 0, 640, 480 }, m320 = { 0, 0, 320, 240 };
  static SDL_Rect *modes[] = { &m640, &m320, NULL };
  return modes;
}

int SDL_VideoInit(const char *driver_name, Uint32 flags) {
  (void)driver_name, (void)flags;
  return 0;
}

void SDL_VideoQuit(void) { k64sdl_video_quit(); }

char *SDL_VideoDriverName(char *buf, int maxlen) {
  SDL_strlcpy(buf, "k64rdp", maxlen);
  return buf;
}

SDL_Surface *SDL_GetVideoSurface(void) { return screen; }

void k64sdl_video_quit(void) {
  if (!screen) return;
  SDL_Surface *s = screen;
  screen = NULL;
  SDL_FreeSurface(s);
}

SDL_Surface *SDL_SetVideoMode(int w, int h, int bpp, Uint32 flags) {
  show_pending();   // the RDP may still read the old surface
  if (w <= 0 || h <= 0) w = 640, h = 480;
  if (w > 640 || h > 480) {
    SDL_SetError("Video mode %dx%d too large (640x480 max)", w, h);
    return NULL;
  }
  if (bpp != 8) bpp = 16; // 15/24/32 run as the native 5551 (SDL_ANYFORMAT behaviour)
  u16 dw = (w <= 320 && h <= 240) ? 320 : 640, dh = dw == 320 ? 240 : 480;
  if (!video_up || dw != disp_w) {
    k64_display_cfg_t cfg = { .width = dw, .height = dh, .bpp = K64_BPP16, .buffers = vbuffers, .antialias = false };
    k64_display_init(&cfg);
    if (!video_up) k64_rdp_init();
    disp_w = dw, disp_h = dh, video_up = true;
  }
  if (!tlut) tlut = k64_memalign(16, 512);
  // SDL 1.2 keeps the same SDL_Surface for the video surface across mode changes and games
  // hold on to it (palette target, blit destination): the old contents go first (no 2x peak),
  // the struct stays
  if (screen) {
    k64_free(screen->pixels), screen->pixels = NULL;
    format_free(screen->format), screen->format = NULL;
  }
  SDL_Surface *n = SDL_CreateRGBSurface(flags & (SDL_HWPALETTE | SDL_FULLSCREEN | SDL_DOUBLEBUF), w, h, bpp, 0, 0, 0, 0);
  if (!n) return NULL;
  if (screen) {
    *screen = *n;
    k64_free(n);
  } else {
    screen = n;
  }
  tlut_dirty = true;
  k64_printf("[k64sdl] video %dx%dx%d on %ux%u\n", w, h, bpp, dw, dh);
  // clear both framebuffers so the border around a smaller surface stays black
  for (u32 i = 0; i < k64_display_allocated(); i++) {
    const k64_surface_t *fb = k64_display_surface(i);
    memset(fb->pixels, 0, (size_t)fb->stride * fb->height);
    k64_dcache_writeback(fb->pixels, (u32)fb->stride * fb->height);
  }
  return screen;
}

// ---- presentation ----

// Copies the 8-bit display surface into the shadow (8-bit copy mode, no TLUT) and queues a
// SYNC_FULL after it. False when the shadow cannot be allocated.
static bool shadow_copy(void) {
  const SDL_Surface *s = screen;
  u32 size = (u32)s->pitch * s->h;
  if (shadow_size != size) {
    if (shadow_owned()) k64_free(shadow);
    shadow_banded = false;
    if (band_n > 0 && (u32)band_n * band_rows >= (u32)s->h && band_rows * s->pitch <= band_bytes) {
      shadow = band_buf[0];
      shadow_banded = true;
    } else if (shadow_ext && size <= shadow_ext_size) {
      shadow = shadow_ext;
    } else {
      shadow = k64_memalign_top(64, size);   // lives across frames: keep it out of the way
    }
    shadow_size = shadow ? size : 0;
  }
  if (!shadow) return false;
  u32 words = s->pitch / 8, band = 4096u / s->pitch;
  if (band > (u32)s->h) band = s->h;
  k64_dcache_writeback(s->pixels, size);
  for (int p = 0, np = shadow_pieces(); p < np; p++) {
    u32 y0, rows;
    u8 *dst = shadow_piece(p, &y0, &rows);
    k64_rdp_attach(K64_FMT_I, K64_SIZ_8, s->pitch, rows, dst, NULL);
    k64_rdp_set_other_modes(K64_OM_BASE | K64_OM_COPY);
    k64_rdp_put(k64_rdpc_tex_image(K64_FMT_I, K64_SIZ_8, s->pitch, K64_PHYS(s->pixels)));
    k64_rdp_put(k64_rdpc_set_tile(K64_FMT_I, K64_SIZ_8, words, 0, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    k64_rdp_put(k64_rdpc_set_tile(K64_FMT_I, K64_SIZ_8, words, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    k64_rdp_put(k64_rdpc_tile_size(0, 0, 0, (s->pitch - 1) << 2, (band - 1) << 2));
    for (u32 y = 0; y < rows; y += band) {
      u32 n = rows - y < band ? rows - y : band, sy = y0 + y;   // sy: surface row
      k64_rdp_put(k64_rdpc_sync_load());
      k64_rdp_put(k64_rdpc_load_tile(LOAD_TILE, 0, sy << 2, (s->pitch - 1) << 2, (sy + n - 1) << 2));
      k64_rdp_put2(k64_rdpc_tex_rect0(0, 0, y << 2, (s->pitch - 1) << 2, (y + n - 1) << 2),
                   k64_rdpc_tex_rect1(0, 0, 4 << 10, 1 << 10));
      k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
    }
  }
  k64_rdp_finish();
  k64_rdp_forget();
  k64_rdp_put(k64_rdpc_sync_tile());
  return true;
}

// Underlay + copy of src (the surface or its shadow) into fb. wait: synchronous; otherwise the
// work ends in k64_rdp_finish and show_pending collects it.
static void present_rdp(const k64_surface_t *fb, int ox, int oy, const void *src, bool wait) {
  const SDL_Surface *s = screen;
  bool ci = s->format->BitsPerPixel == 8;
  u32 fmt = ci ? K64_FMT_CI : K64_FMT_RGBA, siz = ci ? K64_SIZ_8 : K64_SIZ_16;
  u32 words = s->pitch / 8;                      // TMEM line, 64-bit words
  u32 band = (ci ? 2048u : 4096u) / s->pitch;   // lines per load (CI: TLUT owns the top 2 KiB)
  if (band > (u32)s->h) band = s->h;
  if (src == s->pixels) k64_dcache_writeback(s->pixels, (u32)s->pitch * s->h);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
  bool under = ci && underlay;
  if (under) {
    underlay(underlay_user, ox, oy);
    k64_rdp_forget();   // also makes the attach below sync the pipe and reset the scissor
    k64_rdp_put(k64_rdpc_sync_tile());
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
  }
  k64_rdp_set_other_modes(K64_OM_BASE | (under ? K64_OM_COPY_ALPHA : K64_OM_COPY) | (ci ? K64_OM_TLUT : 0));
  if (ci) {
    tlut_update();
    k64_rdp_put(k64_rdpc_sync_load());
    k64_rdp_put(k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(tlut)));
    k64_rdp_put(k64_rdpc_set_tile(0, 0, 0, TMEM_TLUT, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    k64_rdp_put(k64_rdpc_load_tlut(LOAD_TILE, 0, 255));
    k64_rdp_put(k64_rdpc_sync_tile());
  }
  k64_rdp_put(k64_rdpc_set_tile(fmt, siz, words, 0, LOAD_TILE, 0, 0, 0, 0, 0, 0, 0, 0, 0));
  k64_rdp_put(k64_rdpc_set_tile(fmt, siz, words, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0));
  k64_rdp_put(k64_rdpc_tile_size(0, 0, 0, (s->w - 1) << 2, (band - 1) << 2));
  // source pieces: the surface or a contiguous shadow is one; a banded shadow one per band
  bool banded = src == shadow && shadow_banded;
  for (int p = 0, np = banded ? shadow_pieces() : 1; p < np; p++) {
    u32 y0 = 0, rows = (u32)s->h;
    const void *base = banded ? shadow_piece(p, &y0, &rows) : src;
    if (p) k64_rdp_put(k64_rdpc_sync_load());   // the last load is done before its image moves
    k64_rdp_put(k64_rdpc_tex_image(fmt, siz, s->pitch / (ci ? 1 : 2), K64_PHYS(base)));
    for (u32 y = 0; y < rows; y += band) {
      u32 n = rows - y < band ? rows - y : band, dy = oy + y0 + y;
      k64_rdp_put(k64_rdpc_sync_load());
      k64_rdp_put(k64_rdpc_load_tile(LOAD_TILE, 0, y << 2, (s->w - 1) << 2, (y + n - 1) << 2));
      // copy mode: inclusive end, 4 texels per x step (s5.10 4.0)
      k64_rdp_put2(k64_rdpc_tex_rect0(0, ox << 2, dy << 2, (ox + s->w - 1) << 2, (dy + n - 1) << 2),
                   k64_rdpc_tex_rect1(0, 0, 4 << 10, 1 << 10));
      k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
    }
  }
  if (wait) {
    k64_rdp_wait_idle();
  } else {
    k64_rdp_finish();   // waits only for a shadow copy queued before (the rest keeps running)
    pending_reads = src == s->pixels;
  }
}

static void present_cpu(const k64_surface_t *fb, int ox, int oy) {
  const SDL_Surface *s = screen;
  u16 pal[256];
  bool ci = s->format->BitsPerPixel == 8;
  if (ci) {
    const SDL_Color *c = s->format->palette->colors;
    for (int i = 0; i < 256; i++) pal[i] = k64_rgba16(c[i].r, c[i].g, c[i].b, 255);
  }
  for (int y = 0; y < s->h; y++) {
    u16 *d = (u16 *)((u8 *)fb->pixels + (oy + y) * fb->stride) + ox;
    const u8 *sp = (const u8 *)s->pixels + y * s->pitch;
    if (ci) {
      for (int x = 0; x < s->w; x++) d[x] = pal[sp[x]];
    } else {
      memcpy(d, sp, (size_t)s->w * 2);
    }
  }
  k64_dcache_writeback(fb->pixels, (u32)fb->stride * fb->height);
}

static void fb_origin(const k64_surface_t *fb, int *ox, int *oy) {
  *ox = (fb->width - screen->w) / 2 & ~1;
  *oy = (fb->height - screen->h) / 2;
}

// Framebuffer part of a shadowed present: waits for a free buffer (k64sdl_video_service calls
// it only once one is), then queues underlay + shadow copy into it.
static void stage2(void) {
  stage2_due = false;   // before the underlay callback, which may flush
  u64 t0 = k64_time();
  const k64_surface_t *fb = k64_display_acquire();
  stats.acquire_us += (Uint32)k64_ticks_to_us(k64_time() - t0);
  int ox, oy;
  fb_origin(fb, &ox, &oy);
  present_rdp(fb, ox, oy, shadow, false);
  pending = fb;
  pending_clk = stage2_clk;
}

static void present(void) {
  if (!screen) return;
  u64 t0 = k64_time();
  show_pending();   // the previous async frame: done and shown before this one
  stats.acquire_us = 0;
  // async needs two buffers or more: the frame is shown later, after the RDP (double
  // buffering defers the swap, k64_display_defer_swap)
  bool later = async && k64_display_buffers() >= 2 && present_mode == K64SDL_PRESENT_RDP;
  if (later && shadow_on && screen->format->BitsPerPixel == 8) {
    // copy the surface into the shadow and hand it back to the app once that is done; the
    // framebuffer part goes now if a buffer is free, else from k64sdl_service (or the next
    // present / k64sdl_present_flush), so the CPU never waits for the field start here
    stage2_clk = DPC_CLOCK;
    if (shadow_copy()) {
      stage2_due = true;
      if (k64_display_acquire_ready()) stage2();   // its finish waits for the copy
      else k64_rdp_wait_idle();                    // the copy only
      stats.present_us = (Uint32)k64_ticks_to_us(k64_time() - t0);
      stats.frames++;
      k64sdl_service();
      K64SDL_Yield();
      return;
    }
  }
  // single buffer: the one VI buffer stays on screen; start the copy at the vblank so it keeps
  // ahead of the beam (show would only wait a second vblank)
  bool single = k64_display_buffers() == 1;
  if (single) k64_vi_wait_vblank();
  const k64_surface_t *fb = k64_display_acquire();
  stats.acquire_us = (Uint32)k64_ticks_to_us(k64_time() - t0);
  int ox, oy;
  fb_origin(fb, &ox, &oy);
  u32 clk0 = DPC_CLOCK;
  if (present_mode == K64SDL_PRESENT_CPU) present_cpu(fb, ox, oy);
  else present_rdp(fb, ox, oy, screen->pixels, !later);
  if (!later) stats.rdp_clk = (DPC_CLOCK - clk0) & 0xFFFFFF;
  stats.present_us = (Uint32)k64_ticks_to_us(k64_time() - t0);
  stats.frames++;
  if (later) {
    pending = fb;
    pending_clk = clk0;
  } else if (!single) {
    k64_display_show(fb);
  }
  k64sdl_service();
  K64SDL_Yield();
}

int SDL_Flip(SDL_Surface *s) {
  if (s == screen) present();
  return 0;
}

void SDL_UpdateRects(SDL_Surface *s, int n, SDL_Rect *r) {
  (void)r;
  if (s == screen && n > 0) present();
}

void SDL_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Uint32 w, Uint32 h) {
  (void)x, (void)y, (void)w, (void)h;
  if (s == screen) present();
}

// ---- window manager ----

void SDL_WM_SetCaption(const char *title, const char *icon) {
  (void)icon;
  k64_free(wm_title);
  wm_title = NULL;
  if (title) {
    size_t n = strlen(title) + 1;
    wm_title = k64_malloc(n);
    if (wm_title) memcpy(wm_title, title, n);
  }
}

void SDL_WM_GetCaption(char **title, char **icon) {
  if (title) *title = wm_title;
  if (icon) *icon = NULL;
}

void SDL_WM_SetIcon(SDL_Surface *icon, Uint8 *mask) { (void)icon, (void)mask; }
int SDL_WM_IconifyWindow(void) { return 0; }
int SDL_WM_ToggleFullScreen(SDL_Surface *s) {
  (void)s;
  return 1;
}
SDL_GrabMode SDL_WM_GrabInput(SDL_GrabMode mode) { return mode == SDL_GRAB_QUERY ? SDL_GRAB_ON : mode; }
