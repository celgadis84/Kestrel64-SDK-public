// kestrel64-sdk — 2D lights (k64/light2d.h): additive soft discs as k2d blit records.
#include <k64/light2d.h>
#include <k64/fmath.h>
#include <k64/mem.h>
#include <k64/cpu.h>
#include <k64/debug.h>

void k64_light2d_init(k64_light2d_t *l, const u16 *diam, u32 nd) {
  K64_ASSERT(nd >= 1 && nd <= K64_LIGHT2D_MAXSIZES);
  *l = (k64_light2d_t){ 0 };
  for (u32 k = 0; k < nd; k++) {
    const u32 d = diam[k];
    K64_ASSERT(d >= 16 && d <= 256 && (d & 15) == 0);
    u8 *t = k64_mem_alloc(K64_ZONE_TEX, d * d, 64);
    const float c = (float)d * 0.5f;
    for (u32 y = 0; y < d; y++)
      for (u32 x = 0; x < d; x++) {
        float dx = ((float)x + 0.5f - c) / c, dy = ((float)y + 0.5f - c) / c;
        float v = 1.f - k64_sqrtf(dx * dx + dy * dy);
        if (v < 0.f || x == 0 || y == 0 || x == d - 1 || y == d - 1) v = 0.f;   // dark border: no bleed
        v = v * v * (3.f - 2.f * v);                                              // smoothstep
        t[y * d + x] = (u8)(v * 255.f + 0.5f);
      }
    k64_dcache_writeback(t, d * d);
    l->disc[k].d = (u16)d;
    l->disc[k].texels = t;
  }
  l->ndisc = nd;
  l->pal = k64_mem_alloc(K64_ZONE_TEX, K64_LIGHT2D_PALS * 512, 64);
}

void k64_light2d_begin(k64_raster_t *r) {
  k64_raster_additive(r, true);
  k64_raster_prim(r, 0xFFFFFFFFu);
}
void k64_light2d_end(k64_raster_t *r) { k64_raster_additive(r, false); }

// Slot of the palette for the colour (RGB555 of colour x intensity), built on a miss.
static u32 pal_slot(k64_raster_t *r, k64_light2d_t *l, u32 rgb, u32 inten) {
  u32 cr = ((rgb >> 16) & 255) * inten / 255, cg = ((rgb >> 8) & 255) * inten / 255,
      cb = (rgb & 255) * inten / 255;
  u16 key = (u16)(0x8000u | ((cr >> 3) << 10) | ((cg >> 3) << 5) | (cb >> 3));
  for (u32 i = 0; i < K64_LIGHT2D_PALS; i++)
    if (l->key[i] == key) return i;
  u32 s = l->next;
  l->next = (s + 1) % K64_LIGHT2D_PALS;
  if (l->stamp[s] == r->flushes && r->n) k64_raster_flush(r);   // still referenced by pending records
  u16 *p = l->pal + 256 * s;
  const u32 R = (cr >> 3) & 31, G = (cg >> 3) & 31, B = (cb >> 3) & 31;
  for (u32 i = 0; i < 256; i++)
    p[i] = (u16)((((R * i + 127) / 255) << 11) | (((G * i + 127) / 255) << 6) | (((B * i + 127) / 255) << 1) | 1);
  k64_dcache_writeback(p, 512);
  l->key[s] = key;
  return s;
}

u32 k64_light2d_draw(k64_raster_t *r, k64_light2d_t *l, int cx, int cy, float radius, u32 rgb,
                     u32 intensity) {
  if (intensity == 0) return 0;
  if (intensity > 255) intensity = 255;
  u32 k = 0;
  while (k + 1 < l->ndisc && (float)l->disc[k].d * 0.5f < radius) k++;
  const k64_light2d_disc_t *d = &l->disc[k];
  const int x = cx - d->d / 2, y = cy - d->d / 2;
  if (x >= r->job.view[2] || x + d->d <= r->job.view[0] || y >= r->job.view[3] || y + d->d <= r->job.view[1])
    return 0;
  u32 s = pal_slot(r, l, rgb, intensity);
  l->stamp[s] = r->flushes;
  k64_k2d_blit_t *b = k64_raster_rec(r);
  b->tex = K64_PHYS(d->texels) | K64_K2D_TEX | K64_K2D_XLU;
  b->tlut = K64_PHYS(l->pal + 256 * s);
  b->x = (s16)x; b->y = (s16)y;
  b->a = d->d; b->b = d->d;
  b->c[0] = d->d;
  b->c[1] = (u16)(2048 / d->d);
  u32 lg = 0;
  while ((1u << lg) < d->d) lg++;
  b->c[2] = (d->d & (d->d - 1)) ? 0 : (u16)lg;
  b->c[3] = b->c[4] = b->c[5] = b->c[6] = b->c[7] = 0;
  l->stamp[s] = r->flushes;
  return 1;
}
