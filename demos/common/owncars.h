// The showcase demos' own car models (demos/101_drive/make_cars.py: lofted bodies, a shared detail
// atlas, paint and glass split off the near mesh so a quality mode can give them a sky
// reflection). The 'K6CC' blob lives in ROM; owncars_load copies it to the heap.
//
// Model space: x forward, y up, z right, origin on the ground between the axles. A model is
// normalised by its wheels (x by the half wheelbase, y by the wheel radius, z by the half track);
// owncar_build scales it uniformly to fit a body box and keeps its proportions. Meshes per car:
// OWNCAR_NEAR (the rest of the near body), OWNCAR_FAR (whole body), OWNCAR_WHEEL (unit wheel:
// radius 0.33 m, half width 0.12 m, axle along y, outer face +y), and for split models
// OWNCAR_PAINT / OWNCAR_GLASS (near only). Paint vertices take the car colour.
#pragma once
#include <k64/k64.h>
#include <k64/mat.h>

enum { OWNCAR_SALOON, OWNCAR_HATCH, OWNCAR_ESTATE, OWNCAR_COUPE, OWNCAR_SUPER, OWNCAR_FORMULA };   // make_cars.py ORDER
enum { OWNCAR_NEAR, OWNCAR_FAR, OWNCAR_WHEEL, OWNCAR_PAINT, OWNCAR_GLASS, OWNCAR_MESHES };
#define OWNCAR_PAGES 16

// The loaded blob and the largest model's needs (vertices, list words) for one car slot.
typedef struct { const u8 *blob; u32 n, vmax, wmax; } owncars_t;

// One car slot: its vertices and call lists (heap), the fitted sizes in metres.
typedef struct {
  k64_vtx_t *v;
  u64 *l;
  u64 *list[OWNCAR_MESHES];
  u64 *shine[2];            // paint, glass for a texgen pass (paged: without the page binds)
  u16 tris[OWNCAR_MESHES];
  float hw, wr, tx;         // half wheelbase, wheel radius, half track (m)
  bool textured, split;
  k64_tex_t tex;
  k64_mat_t mat;            // the atlas with fog (textured models; paged: page 0)
  // Paged models (flag 4, modelled in Blender): own CI4 pages, each list binds its pages; the
  // palettes are this slot's copies with the paint entries tinted by the car colour.
  u8 npages;
  const u8 *model;          // the model record (owncar_recolor re-reads its palettes)
  k64_tex_t ptex[OWNCAR_PAGES];
  k64_mat_t pmat[OWNCAR_PAGES];
  u16 K64_ALIGN(16) tlut[OWNCAR_PAGES][16];
} owncar_t;

// Shine pass of the near paint and glass (paged cars: their pages are lit with the lights only):
// a 32 x 32 IA env image mixed over the surface as PRIM by the image's intensity.
// owncar_shine_init once (studio: the indoor light room, else the open sky); per car, after the
// paint and glass lists, with a texgen block for a 32 x 32 image loaded: owncar_shine_draw.
void owncar_shine_init(bool studio);
void owncar_shine_draw(k64_kgfx_list_t *l, const owncar_t *c);

// Loads the blob from ROM (`rom`..`end`) to the heap.
void owncars_load(owncars_t *s, const u8 *rom, const u8 *end);

// Allocates the buffers of one car slot (fits any model of the set).
void owncar_alloc(const owncars_t *s, owncar_t *c);

// Builds slot c as model `model` with paint job `col` (atlas index, wraps), painted `rgb`,
// scaled uniformly to fit a body `len` x `wid` metres, at `unit` model units per metre.
void owncar_build(const owncars_t *s, owncar_t *c, int model, int col, float len, float wid, float unit, const u8 *rgb);

// Repaints a built slot `rgb` by re-tinting the paint entries of its page palettes: no rebuild,
// no per-frame cost (the lists bind the same palettes). Paged models only; returns false for
// the others (vertex-coloured: rebuild them with owncar_build).
bool owncar_recolor(const owncars_t *s, owncar_t *c, const u8 *rgb);
