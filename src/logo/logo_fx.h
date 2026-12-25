// kestrel64-sdk — what the two boot logos share (src/logo, docs/LOGO.md): relief maps made at
// boot from the label outline and the title glyphs, lit per pixel through the TLUT, and the
// synthesized sound. Nothing here is a baked asset: logo2d_data.h is all the data.
//
// A relief map is CI8: the index of a texel is its surface normal, so a 256-entry TLUT holds the
// lighting of every normal and one TLUT write per frame relights every pixel (diffuse + specular).
//   rows 0..12, columns 0..14   normals: octahedral, rotated 45 degrees; flat = 6 * 16 + 7
//   row 13                      outline texels: 8 directions x 2 coverages (alpha: smooth edges)
//   224                         transparent
//   row 15                      free for a CI4 light map sampled by the second tile (logo2d.c)
#pragma once
#include <k64/k64.h>

#define LFX_FLAT 103
#define LFX_NONE 224
#define LFX_LMAP 240

typedef struct { u8 *px; s16 w, h; } lfx_map_t;

float lfx_sat(float x);
float lfx_smooth(float x);                       // smoothstep, clamped
u32 lfx_rgba(const u8 rgb[3], float k, float a);
// The index of the normal (-gx, -gy, 1), ordered dither by pixel: 15 x 13 levels look continuous.
u8 lfx_normal(float gx, float gy, u32 x, u32 y);
// Coverage maps (0..16 per pixel): the kestrel in a size x size box, the title, added to `cov`.
void lfx_bird(u8 *cov, int w, int h, float x, float y, float size);
void lfx_title(u8 *cov, int w, int x, int y);
void lfx_ring(u8 *cov, int w, int h, float cx, float cy, float r0, float r1);   // r0 < 0: a disc
void lfx_glyph(u8 *cov, int w, float x, float y, float scale, u32 g);           // logo2d_glyph[g]
// Coverage -> relief: rounded edges `r` px wide around a plateau, `depth` = height / width.
void lfx_emboss(lfx_map_t *m, const u8 *cov, int y0, int y1, float r, float depth);

// Lighting of every normal as IA16 entries, in view space (x right, y up, z to the viewer).
//   axes   the map's s, t and outward directions; l = unit vector to the light
//   base   I = amb + dif * N.L + env * E(reflection), A = coverage
//   spec   I = 255, A = spec * ((N.H)^(2^shine) + the lamp in E) * coverage; NULL: none
// E is a small procedural studio (dark ground, bright horizon, sky, a strip lamp) looked up with
// the reflected view vector of the normal: environment mapping per pixel, for free.
typedef struct { k64_vec3_t s, t, n; } lfx_axes_t;
typedef struct { lfx_axes_t ax; k64_vec3_t l; float amb, dif, env, spec; u32 shine; } lfx_light_t;
void lfx_light(u16 *base, u16 *spec, const lfx_light_t *p);
// The same for one normal (vertex colours): tone, *sp = highlight.
float lfx_tone(const lfx_light_t *p, k64_vec3_t n, float *sp);

// 32 x 32 I8: a soft round glow, and a four-point star.
void lfx_glow(u8 *glow, u8 *star);

// Commands of a `size` px glow / star rectangle (32 x 32 texels of `tile`), clipped to w x h.
u64 *lfx_sprite(u64 *p, int w, int h, u32 tile, float x, float y, float size, const u8 rgb[3], float a);
// Loads glow + star (2 KB, consecutive) and sets tile 0 / 1 and the blend mode for lfx_sprite.
u64 *lfx_sprite_mode(u64 *p, const u8 *glow);

// Sound: struck bells (events) over an airy swell. Call lfx_audio every frame.
typedef struct { float t, hz, amp; } lfx_note_t;
void lfx_audio_start(const lfx_note_t *notes, u32 n, float swell_t0, float swell_t1);
void lfx_audio(float master);
