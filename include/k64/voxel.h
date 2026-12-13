// kestrel64-sdk — voxel terrain (Comanche-style height-map ray caster) as a canvas renderer.
//
// The CPU ray-casts a wrapping height map into a small RGBA5551 canvas, front to back with a
// y-buffer per column (depth outer, columns inner: the cells of one depth line are neighbours in
// the map, so the D$ keeps up), fog by depth through pre-fogged palettes, integer inner loop; the
// RDP then scales the canvas up to the screen (k64_voxel_blit). ~16 ms CPU for 160 x 120 on a
// 256 x 256 map (demo 71); 320 x 240 costs ~4x.
//
// Map cell: height << 8 | colour index (u16). The helpers below build the usual layout (index =
// height band * 4 + slope shade, flat water under a sea level) and its palettes, but any 256
// colour scheme works with k64_voxel_render.
//
//   k64_voxel_ramp(base, keys, nkeys);                      // 256 colours: 64 bands x 4 shades
//   k64_voxel_fog(pal, base, 16, 0x96B4D7FF);               // 16 fog levels towards the sky
//   k64_voxel_pack(map, raw, 8, 50);                        // raw heights 0..255 -> cells
//   k64_voxel_t v = { map, 8, pal, 16, 400.f, sky, 240, ybuf };
//   k64_voxel_render(&v, &cam, canvas, 160, 120);
//   k64_dcache_writeback(canvas, 160 * 120 * 2);
//   k64_rdp_attach(...); k64_voxel_blit(canvas, 160, 120, 320, 240);
#pragma once
#include "hw.h"

#define K64_VOXEL_MAX_H 480     // tallest canvas k64_voxel_render takes

typedef struct {
  const u16 *map;       // (1 << size_log2)^2 cells, row-major, wrapping
  u32 size_log2;
  const u16 *pal;       // fog_levels x 256 RGBA5551 (level 0 = nearest)
  u32 fog_levels;
  float far;            // view distance in cells; fog level grows with (depth / far)^2
  const u16 *sky;       // sky_rows RGBA5551, top to bottom, stretched over the canvas height
  u32 sky_rows;
  s16 *ybuf;            // scratch, >= canvas width; after a render: top terrain row per column
} k64_voxel_t;

typedef struct {
  float x, y;           // map position (cells)
  float h;              // eye height (map height units)
  float ang;            // heading, radians (0 = towards -y)
  float horizon;        // canvas row of the horizon (pitch)
} k64_voxel_cam_t;

// Ray-casts the map into canvas (w x h RGBA5551, CPU writes: write it back before the RDP reads
// it). 90 degree horizontal field of view. Returns the number of map samples taken.
u32 k64_voxel_render(const k64_voxel_t *v, const k64_voxel_cam_t *c, u16 *canvas, u32 w, u32 h);

// Height of the cell under (x, y) (wrapping), for collisions / following the ground.
K64_INLINE u32 k64_voxel_height(const k64_voxel_t *v, float x, float y) {
  u32 m = (1u << v->size_log2) - 1;
  return v->map[(((u32)(s32)y & m) << v->size_log2) + ((u32)(s32)x & m)] >> 8;
}

// Scales the canvas onto the attached colour image at (0, 0), dst_w x dst_h (bilinear unless
// 1:1). Uses k64_2d (mode blend 255).
void k64_voxel_blit(const u16 *canvas, u32 w, u32 h, u32 dst_w, u32 dst_h);

// --- Building the usual map layout ---------------------------------------------------------

// Height ramp keypoint: band 0..63 and its colour.
typedef struct { u8 band, r, g, b; } k64_voxel_key_t;

// 256 base colours (RGBA8888): index = band * 4 + shade, band coloured by interpolating the keys
// (sorted by band, first 0, last 63), shade 0..3 = slope from dark to bright (x 120..288 / 256).
void k64_voxel_ramp(u32 *base, const k64_voxel_key_t *keys, u32 nkeys);

// levels x 256 RGBA5551 palettes: level f mixes the base colours towards fog_rgba by
// (f / (levels - 1))^2.
void k64_voxel_fog(u16 *pal, const u32 *base, u32 levels, u32 fog_rgba);

// Raw heights (0..255 per cell, u16) -> cells: below `sea` a flat water cell (height sea, index
// band 0..15 by depth, shade 2); above, band 16..63 by height and the slope shade from the
// diagonal neighbour (lit from -x, -y). map and raw may not alias.
void k64_voxel_pack(u16 *map, const u16 *raw, u32 size_log2, u32 sea);
