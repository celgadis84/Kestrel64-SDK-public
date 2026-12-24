// kestrel64-sdk — raster effects: the per-scanline tricks of the 16-bit consoles (docs/K2D.md
// "Raster effects"), drawn by the k2d microcode's blit lists (k64/k2d.h): the CPU writes a few
// 32-byte records per band of lines, the RSP clips them and writes the RDP commands.
//
//   line scroll    each line of a layer has its own horizontal offset (Mega Drive per-line
//                  H scroll, SNES HDMA on BGnHOFS): heat haze, underwater wobble, a floor whose
//                  lines scroll faster towards the viewer (pseudo-perspective parallax), a
//                  wavy title.
//   line select    each line shows any source row (HDMA on BGnVOFS): mirrored water
//                  reflections with ripples, vertical squash / stretch, rolling drums.
//   column scroll  16-pixel columns with their own vertical offset (Mega Drive VSRAM column
//                  scroll): waving flags, melting / dripping screens, falling walls.
//   palette split  each line picks one of four palettes (mid-frame CRAM / CGRAM writes): water
//                  below a line in another palette, colour bars, a sunset per band.
//   windows        per-line spans [left, right) filled or tinted inside or outside (SNES
//                  windows): iris / circle wipes, letterbox, curtains, spotlight, diamond wipes.
//   gradients      one colour per line (HDMA on the backdrop / fixed colour): skies, dithered.
// k64_pal_fade covers palette fades (fade to black / white / any colour through the TLUT) and
// k64_pal_cycle (plane.h) palette cycling; fx/screen.h has full-screen fades, mosaic and
// scanlines, sprite.h the colour modes (blend, tint, additive, flash silhouettes).
//
// A layer is one CI8 image (k64_raster_src_t: rows 16-byte aligned, at most 1024 bytes wide)
// that wraps in both directions. Wider layers (the RDP texture image / tile width fields and
// the texture coordinates hold 1024 texels at most) are baked as vertical strips
// (`k64bake.py tex --format ci8 --strips 1024`) and drawn with k64_raster_layer_wide. Opaque layers draw in COPY mode (4 pixels per clock, colour
// index whose TLUT entry has alpha 0 is transparent), translucent ones in 1-cycle mode.
//
//   static k64_raster_t rs;  static k64_k2d_blit_t recs[512] K64_ALIGN(16);
//   static u64 rlist[8192] K64_ALIGN(16);
//   k64_raster_init(&rs, recs, 512, rlist, 8192, 0, 0, 320, 240);
//   // per frame, after k64_rdp_attach and with the RDP done with the last frame's list:
//   k64_raster_begin(&rs);
//   k64_raster_gradient(&rs, 0, 120, sky, 3);
//   for (int i = 0; i < 100; i++) ln[i] = (k64_raster_line_t){ cam_x * (1 + i / 50.f), i };
//   k64_raster_layer(&rs, &floor, ln, 140, 240, 255);
//   k64_raster_flush(&rs);   // RSP expands the records, then the list goes to the RDP
#pragma once
#include "k2d.h"
#include "tex.h"

// One line of a layer: the source pixel (sx, sy) is drawn at the line's left edge (both wrap);
// pal picks src->tlut[pal]; skip leaves the line out.
typedef struct {
  s16 sx, sy;
  u8 pal, skip;
  u16 pad;
} k64_raster_line_t;

// A source image: CI8 texels (KSEG0, 16-byte aligned rows: pitch % 16 == 0, pitch <= 1024),
// w x h pixels, up to four 256-entry RGBA5551 palettes (8-byte aligned, written back).
typedef struct {
  const u8 *texels;
  const u16 *tlut[4];
  u16 w, h, pitch;
} k64_raster_src_t;

// Per-line span for windows: [l, r) on that line (l >= r: empty).
typedef struct { s16 l, r; } k64_raster_span_t;

// Raster context: records, the blit job and the RDP list they are expanded into.
typedef struct {
  k64_k2d_blitjob_t job;
  k64_k2d_blit_t *rec;
  u32 n, cap;
  u64 *list, *lp, *lend;
  u32 prim, flushes;
  bool over;                // a flush did not fit in the list (the rest of it was dropped)
} k64_raster_t;

// Sets up r: records (16-aligned, cap of them), the RDP list (16-aligned, `words` u64; it is
// written back + invalidated here: the RSP writes it) and the view (x0, y0) - (x1, y1),
// exclusive, every record is clipped to.
void k64_raster_init(k64_raster_t *r, k64_k2d_blit_t *rec, u32 cap, u64 *list, u32 words,
                     int x0, int y0, int x1, int y1);
// Changes the view (flushes pending records first).
void k64_raster_view(k64_raster_t *r, int x0, int y0, int x1, int y1);
// Starts a frame: the list is reused from its start (the RDP must be done with the previous one).
void k64_raster_begin(k64_raster_t *r);
// Expands the pending records on the RSP into the list and sends it to the RDP (in stream order
// with the CPU's own RDP commands). Called automatically when the records fill up or the
// translucency colour changes. Leaves the RDP state unknown to the CPU trackers (rdpmode).
void k64_raster_flush(k64_raster_t *r);
// Flush en dos mitades: kick lanza el job en el RSP y vuelve (la CPU no debe tocar el RDP ni
// usar el RSP hasta finish); finish espera, manda la lista al RDP y deja el estado como flush.
void k64_raster_flush_kick(k64_raster_t *r);
void k64_raster_flush_finish(k64_raster_t *r);
// Como finish pero tira lo dibujado: espera al RSP y no manda la lista al RDP (el kick resulto no hacer falta).
void k64_raster_flush_discard(k64_raster_t *r);

// Next free record of r (flushes first when the records are full); the caller fills all of it
// (c[3] included: it carries the flip bits of TEX records). Used by k64/bsprite.h.
k64_k2d_blit_t *k64_raster_rec(k64_raster_t *r);
// Sets the PRIM colour (RGBA8888; its alpha is the translucency of mode 2 records), flushing the
// pending records first when it changes.
void k64_raster_prim(k64_raster_t *r, u32 rgba);

// Fills s from a CI8 texture (one palette; add more in s->tlut[1..3]). false: not CI8, rows not
// 16-byte aligned, wider than 1024 or the texels not 16-byte aligned.
bool k64_raster_src_tex(k64_raster_src_t *s, const k64_tex_t *t);

// A layer wider than 1024 texels: n vertical strips of strip_w texels (the last one narrower),
// each an independent image with its own pitch (<= 1024), as `k64bake.py tex --format ci8
// --strips W` writes them (.k64st: 'K6SP', u16 w, h, strip_w, n, u32 offsets[n], then one
// 'K6T1' CI8 blob per strip, all with the same palette). A line's span that crosses a strip
// boundary becomes one record per strip: no runtime conversion, the strips stay in the blob.
#define K64_RASTER_MAX_STRIPS 8
typedef struct {
  k64_raster_src_t strip[K64_RASTER_MAX_STRIPS];   // strip[i].w = its texels; tlut[] as in the blob
  u16 w, h, strip_w, n;
  const u16 *tlut[4];     // palettes 0..3 (all strips): set tlut[1..3] after k64_raster_wide_blob
} k64_raster_wide_t;
// Parses a resident .k64st blob into *s (pixels and palette are not copied: the blob stays in
// memory, 16-byte aligned). false: bad header, more than K64_RASTER_MAX_STRIPS strips, or a
// strip that k64_raster_src_tex refuses.
bool k64_raster_wide_blob(k64_raster_wide_t *s, const void *blob);
// k64_raster_layer for a wide image (same line semantics: sx wraps at s->w, sy at s->h).
u32 k64_raster_layer_wide(k64_raster_t *r, const k64_raster_wide_t *s, const k64_raster_line_t *ln,
                          int y0, int y1, u8 alpha);

// Layer with per-line scroll / select / palette: output lines [y0, y1) across the view, line y
// from ln[y - y0]. Runs of lines with the same sx and palette and consecutive sy become one
// record per horizontal copy. alpha 255: COPY mode (opaque, colour alpha 0 = transparent),
// else 1-cycle translucent (texel alpha x alpha / 255). Returns the records written.
u32 k64_raster_layer(k64_raster_t *r, const k64_raster_src_t *s, const k64_raster_line_t *ln,
                     int y0, int y1, u8 alpha);
// Layer with column scroll: columns of colw pixels (multiple of 16, dividing s->w), the whole
// layer scrolled by (sx, sy) and screen column j (from the view's left edge, the leftmost
// partly visible one being 0) moved down by dy[j] more source rows. Lines [y0, y1).
u32 k64_raster_columns(k64_raster_t *r, const k64_raster_src_t *s, int sx, int sy, const s16 *dy,
                       u32 colw, int y0, int y1, u32 pal, u8 alpha);
// Window: on lines [y0, y1), fills sp[y - y0] (inside) or the rest of the view (outside) with
// rgba (RGBA8888): alpha 255 = solid fill (FILL mode), else blended over (1-cycle rect). Lines
// with the same span merge into one rectangle.
u32 k64_raster_window(k64_raster_t *r, const k64_raster_span_t *sp, int y0, int y1, u32 rgba,
                      bool outside);
// Blender of the translucent records (kind 2 texture and kind 4 rect): false = alpha blend
// (pixel * a + memory * (1 - a), the default), true = additive (pixel * a + memory, clamped:
// glows and light pools). Flushes the pending records first. See k64/light2d.h.
void k64_raster_additive(k64_raster_t *r, bool on);
// Rectangle [x0, x1) x [y0, y1) (clipped to the view) in rgba (RGBA8888): alpha 255 = solid
// fill, else blended over (or added, see k64_raster_additive): a darkness layer, a flash.
u32 k64_raster_rect(k64_raster_t *r, int x0, int y0, int x1, int y1, u32 rgba);
// Vertical gradient over lines [y0, y1) across the view: n >= 1 colours (RGBA8888, alpha
// ignored) spread evenly from top to bottom, 2 x 2 ordered dither to RGBA5551.
u32 k64_raster_gradient(k64_raster_t *r, int y0, int y1, const u32 *rgba, u32 n);

// ---- line tables ----
// ln[i] = { sx, sy + i }: plain scroll.
void k64_raster_lines_set(k64_raster_line_t *ln, u32 n, int sx, int sy);
// Adds amp * sin(2 pi (i / period + phase)) to sx: heat haze, underwater wobble, wavy text.
void k64_raster_wave_x(k64_raster_line_t *ln, u32 n, float amp, float period, float phase);
// Adds the same wave to sy: ripples, a rolling squash.
void k64_raster_wave_y(k64_raster_line_t *ln, u32 n, float amp, float period, float phase);
// sy = top - i * step (mirror image of the rows above `top`, squashed by step >= 1 for a
// reflection seen at an angle).
void k64_raster_mirror(k64_raster_line_t *ln, u32 n, int top, float step);
// Pseudo-perspective floor: line i scrolls by cam_x * (far + (near - far) * i / (n - 1)) (lines
// further down move faster, the 16-bit fighting-game floor).
void k64_raster_floor(k64_raster_line_t *ln, u32 n, float cam_x, float far, float near);
// Sets pal for every line from `first` on (palette split: water below a line).
void k64_raster_pal_from(k64_raster_line_t *ln, u32 n, u32 first, u8 pal);

// ---- window shapes (sp[i] for lines y0 + i) ----
// Circle (iris wipe): radius rad around (cx, cy); outside the circle the span is empty.
void k64_raster_iris(k64_raster_span_t *sp, int y0, u32 n, float cx, float cy, float rad);
// Diamond of half-size rad around (cx, cy).
void k64_raster_diamond(k64_raster_span_t *sp, int y0, u32 n, float cx, float cy, float rad);
// Same span [l, r) on every line (letterbox / curtains: inside or outside).
void k64_raster_band(k64_raster_span_t *sp, u32 n, int l, int r);

// ---- palettes ----
// dst[i] = src[i] faded towards rgba (RGBA8888) by amount (0 = src, 256 = rgba), RGBA5551 with
// the source alpha bit kept; written back from D$. dst may be src.
void k64_pal_fade(u16 *dst, const u16 *src, u32 n, u32 rgba, u32 amount);
