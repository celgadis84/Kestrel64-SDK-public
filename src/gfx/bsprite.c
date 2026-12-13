// kestrel64-sdk — big sprites (k64/bsprite.h): sheet loader and one TEX record per sprite.
#include <k64/bsprite.h>
#include <k64/cpu.h>
#include <k64/debug.h>

typedef struct {
  u8 magic[4];
  u16 version, frames, palettes, colours;
  u32 ftab, poff, size, reloc;
  u16 base;
  u8 blk[4];
} bspr_hdr_t;

bool k64_bspr_sheet_init(k64_bspr_sheet_t *s, void *blob) {
  bspr_hdr_t *h = blob;
  if (h->magic[0] != 'K' || h->magic[1] != '6' || h->magic[2] != 'B' || h->magic[3] != 'S' ||
      h->version != 1 || ((u32)blob & 15))
    return false;
  k64_bspr_frame_t *fr = (k64_bspr_frame_t *)((u8 *)blob + h->ftab);
  // Pitch of every frame: 8..1024, multiple of 8 (k2d.S: TEX_IMAGE width is 10 bits, `2048 / pitch`
  // rows per band must be >= 1); lg is 0 or log2(pitch) (LOAD_BLOCK dxt needs lg >= 3).
  for (u32 i = 0; i < h->frames; i++) {
    u32 p = fr[i].pitch, lg = fr[i].lg;
    if (p < 8 || p > 1024 || (p & 7) || (lg && (lg > 10 || (1u << lg) != p))) return false;
  }
  if (!h->reloc) {
    for (u32 i = 0; i < h->frames; i++) fr[i].tex += K64_PHYS(blob);
    h->reloc = 1;
    k64_dcache_writeback_invalidate(blob, h->size);
  }
  s->fr = fr;
  s->pal = (const u16 *)((u8 *)blob + h->poff);
  s->nframes = h->base;
  s->npal = h->palettes;
  for (u32 i = 0; i < 4; i++) s->blk[i] = h->blk[i];
  return true;
}

u32 k64_bspr_draw_a(k64_raster_t *r, const k64_bspr_sheet_t *s, u32 f, int x, int y, u32 pal,
                    u32 flags, u8 alpha) {
  K64_ASSERT(f < s->nframes && pal < s->npal && (flags & 3) < 4);
  K64_ASSERT((flags & 3) == 0 || s->blk[flags & 3]);   // the sheet must bake that mirror
  const k64_bspr_frame_t *fr = &s->fr[f + s->nframes * s->blk[flags & 3]];
  int tx = x + fr->ox, ty = y + fr->oy;
  if (tx >= r->job.view[2] || tx + fr->w <= r->job.view[0] || ty >= r->job.view[3] ||
      ty + fr->h <= r->job.view[1])
    return 0;
  const bool xlu = alpha != 255;
  if (xlu) k64_raster_prim(r, 0xFFFFFF00u | alpha);
  k64_k2d_blit_t *b = k64_raster_rec(r);
  b->tex = fr->tex | K64_K2D_TEX | (xlu ? K64_K2D_XLU : 0);
  b->tlut = K64_PHYS(s->pal + 256 * pal);
  b->x = (s16)tx; b->y = (s16)ty;
  b->a = fr->w; b->b = fr->h;
  K64_ASSERT(fr->pitch >= 8 && fr->pitch <= 1024);   // sheet_init lo valida; el emisor no divide por 0
  b->c[0] = fr->pitch;
  b->c[1] = (u16)(2048 / fr->pitch);
  K64_ASSERT(b->c[1] >= 1);                          // 0 filas por banda: el RSP no termina
  b->c[2] = fr->lg;
  b->c[3] = b->c[4] = b->c[5] = b->c[6] = b->c[7] = 0;
  return 1;
}

u32 k64_bspr_draw(k64_raster_t *r, const k64_bspr_sheet_t *s, u32 f, int x, int y, u32 pal,
                  u32 flags) {
  return k64_bspr_draw_a(r, s, f, x, y, pal, flags, 255);
}
