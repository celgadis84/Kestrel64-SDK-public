// kestrel64-sdk — voxel terrain canvas renderer (see k64/voxel.h).
#include <k64/voxel.h>
#include <k64/fmath.h>
#include <k64/sprite.h>
#include <k64/tex.h>
#include <k64/debug.h>

// lg is a constant in the specialised copies below (immediate shift and mask in the inner loop).
K64_INLINE u32 render(const k64_voxel_t *v, const k64_voxel_cam_t *c, u16 *restrict canvas, u32 w, u32 h,
                      const u32 lg) {
  const u16 *restrict map = v->map;
  const u32 m = (1u << lg) - 1, levels = v->fog_levels;
  const float far = v->far;
  s16 *restrict ybuf = v->ybuf;
  for (u32 i = 0; i < w; i++) ybuf[i] = (s16)h;
  float sn = k64_sinf(c->ang), cs = k64_cosf(c->ang);
  s32 camh = (s32)c->h, horizon = (s32)c->horizon;
  s32 scale = (s32)h;                                   // projection: h pixels per unit at z = 1
  u32 samples = 0;
  s32 top = (s32)h;                                     // max of ybuf: stop when every column is full
  // Per depth line invariants hoisted (same values, so the same picture bit for bit).
  const float cx = c->x, cy = c->y, fw = (float)w, kf = (float)(scale << 6);
  const u32 l2 = levels * levels;
  const float l2f = (float)l2, far2 = far * far;
  const u16 *pal = v->pal;
  u32 fog = 0;                                          // fog level: z only grows, so it only steps up
  float z = 1.f, dz = 0.5f;
  while (z < far && top > 0) {
    // left and right ends of this depth line (90 degree field of view)
    float lx = cx + (-cs - sn) * z, ly = cy + (sn - cs) * z;
    float rx = cx + (cs - sn) * z, ry = cy + (-sn - cs) * z;
    s32 px = (s32)(lx * 65536.f), py = (s32)(ly * 65536.f);
    s32 sx = (s32)((rx - lx) * 65536.f / fw), sy = (s32)((ry - ly) * 65536.f / fw);
    s32 k = (s32)(kf / z);                              // 8.8 projection factor, height unit = 1/4 cell
    u32 f = (u32)(s32)(z * z * l2f / far2);             // < l2 while z < far
    if (f >= l2) fog = levels - 1;
    else while ((fog + 1) * levels <= f) fog++;         // = f / levels without the divide
    const u16 *fp = pal + fog * 256;
    top = 0;
    for (u32 i = 0; i < w; i++, px += sx, py += sy) {
      s32 yb = ybuf[i];
      if (yb > 0) {
        u32 cell = map[((((u32)py >> 16) & m) << lg) + (((u32)px >> 16) & m)];
        s32 ys = horizon + (((camh - (s32)(cell >> 8)) * k) >> 8);
        if (ys < 0) ys = 0;
        if (ys < yb) {
          u16 col = fp[cell & 255];
          u16 *p = canvas + (u32)ys * w + i;
          for (s32 y = ys; y < yb; y++, p += w) *p = col;
          ybuf[i] = (s16)ys;
          yb = ys;
        }
        samples++;
      }
      if (yb > top) top = yb;
    }
    z += dz;
    dz += 0.01f * dz + 0.004f;
  }
  u16 skyrow[K64_VOXEL_MAX_H];                          // sky colour per canvas row: one divide per row
  K64_ASSERT(h <= K64_VOXEL_MAX_H);
  for (u32 y = 0; y < h; y++) skyrow[y] = v->sky[y * v->sky_rows / h];
  for (u32 i = 0; i < w; i++) {                         // sky above the terrain
    u16 *p = canvas + i;
    for (s32 y = 0; y < ybuf[i]; y++, p += w) *p = skyrow[y];
  }
  return samples;
}

u32 k64_voxel_render(const k64_voxel_t *v, const k64_voxel_cam_t *c, u16 *canvas, u32 w, u32 h) {
  switch (v->size_log2) {
  case 8:  return render(v, c, canvas, w, h, 8);
  case 9:  return render(v, c, canvas, w, h, 9);
  case 10: return render(v, c, canvas, w, h, 10);
  default: return render(v, c, canvas, w, h, v->size_log2);
  }
}

void k64_voxel_blit(const u16 *canvas, u32 w, u32 h, u32 dst_w, u32 dst_h) {
  k64_tex_t tex = { .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                    .line_bytes = (u16)(w * 2), .tmem_line = (u16)(w * 2 / 8), .pixels = canvas };
  k64_2d_mode_blend(255);
  k64_blit_t b = k64_blit_init(0, 0);
  b.sx = (float)dst_w / (float)w;
  b.sy = (float)dst_h / (float)h;
  if (w != dst_w || h != dst_h) b.flags = K64_BLIT_FILTER;
  k64_2d_blit(&tex, &b);
}

static u16 rgba16(u32 r, u32 g, u32 b) { return (u16)(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | 1); }

void k64_voxel_ramp(u32 *base, const k64_voxel_key_t *keys, u32 nkeys) {
  for (u32 i = 0; i < 256; i++) {
    u32 band = i >> 2, k = 0;
    while (k + 2 < nkeys && keys[k + 1].band < band) k++;
    const k64_voxel_key_t *a = &keys[k], *c = &keys[k + 1];
    u32 span = c->band - a->band, t = band - a->band;
    u32 r = (a->r * (span - t) + c->r * t) / span;
    u32 g = (a->g * (span - t) + c->g * t) / span;
    u32 b = (a->b * (span - t) + c->b * t) / span;
    u32 shade = 120 + (i & 3) * 56;                    // 4 slope shades
    r = r * shade / 256; g = g * shade / 256; b = b * shade / 256;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    base[i] = r << 24 | g << 16 | b << 8 | 255;
  }
}

void k64_voxel_fog(u16 *pal, const u32 *base, u32 levels, u32 fog_rgba) {
  u32 sr = fog_rgba >> 24, sg = fog_rgba >> 16 & 255, sb = fog_rgba >> 8 & 255;
  u32 d = (levels - 1) * (levels - 1);
  for (u32 f = 0; f < levels; f++)
    for (u32 i = 0; i < 256; i++) {
      u32 r = base[i] >> 24, g = base[i] >> 16 & 255, b = base[i] >> 8 & 255;
      u32 w = f * f;                                      // fog grows with depth squared
      r = (r * (d - w) + sr * w) / d; g = (g * (d - w) + sg * w) / d; b = (b * (d - w) + sb * w) / d;
      pal[f * 256 + i] = rgba16(r, g, b);
    }
}

void k64_voxel_pack(u16 *map, const u16 *raw, u32 size_log2, u32 sea) {
  const u32 n = 1u << size_log2, m = n - 1;
  for (u32 y = 0; y < n; y++)
    for (u32 x = 0; x < n; x++) {
      s32 v = raw[(y << size_log2) + x];
      u32 idx, hh;
      if (v < (s32)sea) {                               // water: flat, colour by depth
        hh = sea;
        idx = (u32)v * 15 / sea * 4 + 2;
      } else {
        s32 slope = v - raw[(((y + 1) & m) << size_log2) + ((x + 1) & m)];  // lit from -x,-y
        s32 sh = 2 + slope / 2;
        sh = sh < 0 ? 0 : sh > 3 ? 3 : sh;
        idx = (16 + (u32)(v - (s32)sea) * 47 / (255 - sea)) * 4 + (u32)sh;
        hh = (u32)v;
      }
      map[(y << size_log2) + x] = (u16)(hh << 8 | idx);
    }
}
