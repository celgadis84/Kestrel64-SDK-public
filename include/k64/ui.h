// kestrel64-sdk — small UI kit for menus and HUDs, on top of k64/rdp.h, k64/sprite.h, k64/font.h.
//
//   k64_ui_menu_t m;
//   k64_ui_menu_init(&m, items, K64_ARRAY_LEN(items), 8);
//   int r = k64_ui_menu_update(&m, &k64_pads[0]);   // once per frame
//   k64_ui_menu_draw(&m, &font, 40, 40, 240);       // in the 2D part of the frame
//
// Everything draws straight with the RDP like the rest of the 2D API: call it after the 3D of
// the frame finished (k64_kgfx_wait) and after k64_ui_begin, which resynchronises the render
// state the RSP changed behind the CPU's back.
#pragma once
#include "font.h"
#include "hw.h"
#include "pad.h"
#include "sprite.h"

// Forgets the RDP state and TMEM contents the CPU remembers: call it once after the RSP drew,
// before the first UI or 2D call of the frame.
void k64_ui_begin(void);

// Auto-repeat of held buttons (menu navigation).
typedef struct {
  u16 delay, rate;                        // frames before the first repeat / between repeats
  u16 button;                             // button being repeated, 0 = none
  u16 timer;
} k64_ui_repeat_t;

// Default timing: 18 frames of delay, then every 5 (for 60 updates per second).
K64_INLINE void k64_ui_repeat_init(k64_ui_repeat_t *r) {
  *r = (k64_ui_repeat_t){ .delay = 18, .rate = 5 };
}
// Returns the buttons of `mask` that fire this frame: the freshly pressed ones plus the
// auto-repeat of the last one pressed and still held.
u16 k64_ui_repeat(k64_ui_repeat_t *r, const k64_pad_t *pad, u16 mask);

// Kinds of menu item.
typedef enum {
  K64_UI_ACTION,                          // A selects it (k64_ui_menu_update returns its index)
  K64_UI_TOGGLE,                          // *value 0/1, shows On/Off
  K64_UI_CHOICE,                          // *value indexes choices[0..count-1], left/right wrap
  K64_UI_INT,                             // *value in min..max by step, left/right clamp
} k64_ui_kind_t;

// One line of a menu. value, choices, min, max, step: see the kinds above.
typedef struct {
  const char *label;
  k64_ui_kind_t kind;
  int *value;
  const char *const *choices;
  int min, max, step;                     // K64_UI_CHOICE: max = number of choices
} k64_ui_item_t;

// Vertical menu with scrolling. The caller owns the items.
typedef struct {
  const k64_ui_item_t *items;
  u16 count, visible;                     // visible: rows shown at once (scrolls past it)
  u16 cursor, top;
  s16 changed;                            // item whose value the last update changed, -1 = none
  u16 stick;                              // directions the analog stick held at the last update
  k64_ui_repeat_t rep;
  u32 col_text, col_value, col_cursor, col_panel, col_border;
} k64_ui_menu_t;

// k64_ui_menu_update results other than an item index.
enum { K64_UI_NONE = -1, K64_UI_BACK = -2 };

// Sets up a menu with the default colours. `visible` rows at once (0 = all).
void k64_ui_menu_init(k64_ui_menu_t *m, const k64_ui_item_t *items, u32 count, u32 visible);
// Handles one frame of input: stick or D-pad up/down moves, left/right edits, A activates,
// B backs out. Returns the index of the action item activated, K64_UI_BACK or K64_UI_NONE.
int k64_ui_menu_update(k64_ui_menu_t *m, const k64_pad_t *pad);
// Pixel height the menu takes with this font (panel included).
int k64_ui_menu_height(const k64_ui_menu_t *m, const k64_font_t *f);
// Draws the menu in a panel `w` pixels wide with top-left corner at (x, y).
void k64_ui_menu_draw(const k64_ui_menu_t *m, const k64_font_t *f, int x, int y, int w);

// Filled rectangle, RGBA8888 (alpha blends), exclusive end at (x + w, y + h). Between
// k64_font_target(&list, &buf) and k64_font_target(NULL, NULL) it is recorded into the kgfx list
// like the text (a SPRITES batch of flat rectangles, made by the RSP, in draw order with the
// text), and so are k64_ui_panel, k64_ui_bar and the menu's rectangles.
void k64_ui_rect(int x, int y, int w, int h, u32 rgba);
// Panel: fill plus a one pixel border (border alpha 0 = no border).
void k64_ui_panel(int x, int y, int w, int h, u32 fill, u32 border);
// Panel from a texture cut in 9 parts: corners of `corner` texels drawn as they are, edges and
// centre stretched to (w, h). Under k64_font_target it is recorded in the kgfx list and the edges
// / centre are tiled at 1:1 instead (give them a tileable pattern, parts of >= 8 texels);
// otherwise it uses the current 2D mode.
void k64_ui_panel9(const k64_tex_t *t, int corner, int x, int y, int w, int h);
// Textured bar. The texture has two horizontal bands of height/2 rows: the top one is the fill,
// the bottom one the empty track; `h` is capped to the band height (drawn 1:1, no vertical
// scaling). Draws the track over w pixels then the fill over w * value / max (value clamped), the
// bands with caps of h/2 texels at both ends and the middle tiled (or stretched when not
// recorded). Recorded into the kgfx list under k64_font_target, else k64_2d_blit.
void k64_ui_bar_tex(const k64_tex_t *t, int x, int y, int w, int h, int value, int max);
// Icon row (hearts, gems, lives): the texture is a strip of frames `fw` pixels wide, frame 0 =
// full, frame 1 = empty. Draws `max` icons from (x, y), `gap` pixels apart, the first `n` full.
void k64_ui_icons(const k64_tex_t *t, int fw, int x, int y, int gap, u32 n, u32 max);
// Sub-rectangle of a texture (texels): a skin atlas holds several widgets in ONE texture, so the
// recorded widgets below share one texture load (consecutive widgets of the same texture join the
// open SPRITES batch; draw them before any text to keep it open).
typedef struct { s16 x, y, w, h; } k64_texrect_t;
// k64_ui_panel9 / k64_ui_bar_tex / k64_ui_icons over the region `r` of t (the region plays the
// part of the whole texture: panel corners, the two bar bands, the icon frames; icon frame
// height = r->h).
void k64_ui_panel9_r(const k64_tex_t *t, const k64_texrect_t *r, int corner, int x, int y, int w, int h);
void k64_ui_bar_tex_r(const k64_tex_t *t, const k64_texrect_t *r, int x, int y, int w, int h, int value, int max);
void k64_ui_icons_r(const k64_tex_t *t, const k64_texrect_t *r, int fw, int x, int y, int gap, u32 n, u32 max);
// Horizontal bar: track of width w and height h, filled to value / max in rgba (value clamped).
void k64_ui_bar(int x, int y, int w, int h, int value, int max, u32 rgba, u32 track);
// Dial needle: a sprite rotated around its pivot from angle0 (value 0) to angle1 (value max),
// radians clockwise. b gives position, pivot, scale and source; b->angle is overwritten. Under
// k64_font_target it is recorded as a rotated record the RSP turns (bilinear, not tinted: the
// CPU k64_2d_blit path only draws it outside a list); k64_ui_gauge below is the full dial.
void k64_ui_needle(const k64_tex_t *t, k64_blit_t *b, float value, float max, float angle0, float angle1);
// Integer whose last digit ends at right_x, so a changing value does not move its right edge.
void k64_ui_number(const k64_font_t *f, int right_x, int y, u32 rgba, int value);

// ---- time text, textured digit counters, dials (docs/UI.md "HUD kit") ----------------------------
// Time formats of k64_ui_time_fmt. Minutes are not capped to one digit (up to 99), seconds of
// K64_UI_TIME_SS_MMM go up to 99.
enum {
  K64_UI_TIME_MSS,                        // "M:SS"
  K64_UI_TIME_MSS_CC,                     // "M:SS.cc" (hundredths)
  K64_UI_TIME_SS_MMM,                     // "SS.mmm" (milliseconds)
};
// Writes the time `ms` milliseconds in format `fmt` into out (NUL terminated, at most cap bytes
// with it) without printf; returns the length. Times past 99 minutes (99 s for SS_MMM) show the maximum.
u32 k64_ui_time_fmt(char *out, u32 cap, u32 ms, int fmt);
// Count-up helper: `ticks` of a clock running at `hz` ticks a second, in milliseconds.
K64_INLINE u32 k64_ui_time_up(u32 ticks, u32 hz) { return (u32)((u64)ticks * 1000u / hz); }
// Countdown helper: what is left of `total_ms` after `elapsed_ms`, 0 once it ran out.
K64_INLINE u32 k64_ui_time_down(u32 total_ms, u32 elapsed_ms) { return elapsed_ms >= total_ms ? 0 : total_ms - elapsed_ms; }

// Digit skin: ONE horizontal strip region of a texture, the frames in this order, every one as
// tall as the region: '0'..'9' (dw texels wide each), then ':', '.', '-', '/' (sw wide each). The art is
// best a grey ramp (CI4 works well): the colour passed at draw time tints it. Digits are fixed
// width (dw), so a changing number does not wobble.
typedef struct {
  const k64_tex_t *tex;
  k64_texrect_t r;                        // x, y of the first frame, w (ignored), h = digit height
  u8 dw, sw;
} k64_ui_digits_t;
// Sheet x (texels) of the frame of character `ch` ('0'..'9', ':', '.', '-', '/'), -1 when it has none (a
// space or anything else leaves a gap of dw).
int k64_ui_digits_frame(const k64_ui_digits_t *d, char ch);
// Width in pixels of the string s (digits dw, separators sw, other characters dw).
int k64_ui_digits_width(const k64_ui_digits_t *d, const char *s);
// Draws s with its top-left corner at (x, y), tinted rgba; returns the x after the last character.
// Recorded under k64_font_target as one SPRITES record per visible character (in the batch of
// the same texture when it is the open one), else drawn with k64_2d_blit.
int k64_ui_digits(const k64_ui_digits_t *d, int x, int y, u32 rgba, const char *s);
// k64_ui_counter flag: leading zeros (default: blanks).
enum { K64_UI_ZEROS = 1 };
// Number in exactly `digits` (1..10) cells, last digit ending at right_x, clamped to 0..10^digits - 1.
// roll 0..255: odometer: the last digit scrolls towards the next one by roll / 256 of its height
// (the digits to its left follow on a carry, 9 -> 0); 0 = still. Costs two records for each rolling
// digit instead of one.
void k64_ui_counter(const k64_ui_digits_t *d, int right_x, int y, u32 rgba, int value, int digits, u32 flags, int roll);
// Time text (k64_ui_time_fmt) with its left edge at x.
void k64_ui_timer(const k64_ui_digits_t *d, int x, int y, u32 rgba, u32 ms, int fmt);

// Rotated region of a texture, drawn by the RSP as two triangles (a K64_SPR_ROT batch, bilinear
// filtered so the edges are smooth: pad the art with a transparent texel). Texel (px, py) of the
// region r lands on the screen point (x, y); the sprite is scaled by sx, sy (negative flips) and
// turned by `angle` radians clockwise around that point; rgba tints. Recorded under
// k64_font_target; otherwise k64_2d_blit (CPU).
void k64_ui_sprite_rot_r(const k64_tex_t *t, const k64_texrect_t *r, int px, int py, float x, float y,
                         float sx, float sy, float angle, u32 rgba);
// Dial: a background, a needle and a hub in one texture (pad them with a transparent texel; one
// batch, one texture load). The needle points up at angle 0.
typedef struct {
  const k64_tex_t *tex;
  k64_texrect_t dial, needle, hub;        // hub.w = 0: none
  s16 npx, npy;                           // needle pivot, texels inside its region
  float scale;                            // draw scale of everything (1.6: 38 texels -> 61 pixels)
  float angle0, angle1;                   // needle angle at value 0 and at max, radians clockwise
} k64_ui_gauge_t;
// Draws the gauge centred at (cx, cy) with the needle at value / max (clamped): dial, needle, hub.
void k64_ui_gauge(const k64_ui_gauge_t *g, int cx, int cy, float value, float max);
// Segmented arc (tachometer, boost): `n` segments on a circle of `radius` pixels around (cx, cy),
// from angle a0 to a1 (radians clockwise, 0 = up; the segments' top points outward). The texture
// region is a strip of two frames fw wide: lit, then unlit. The first `lit` are lit (tinted
// rgba_on), the rest unlit (rgba_off). Rotated records like k64_ui_sprite_rot_r. A straight
// segmented bar is k64_ui_icons_r (frame 0 full, 1 empty).
void k64_ui_seg_arc_r(const k64_tex_t *t, const k64_texrect_t *r, int fw, float cx, float cy, float radius,
                      float a0, float a1, u32 n, u32 lit, u32 rgba_on, u32 rgba_off);
