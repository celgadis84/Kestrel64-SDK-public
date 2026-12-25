// kestrel64-sdk — static worlds by sectors: see k64/world.h.
#include <k64/k64.h>
#include <k64/frustum.h>
#include <k64/heap.h>
#include <k64/pi.h>
#include <k64/piq.h>
#include <k64/world.h>

#define LV_MAX 4                         // levels of a lightmapped material's chain that get used (level 0 included)
#ifndef K64_WORLD_FACE_SIGN
// draw box planes (DBOX), in k64_world_t.spl: per sector 28 words: the planes its box straddles (up to 6, packed, each
// with its own s32 offset), the eye in box units as floats at word 24, the number of planes at word 27
#define DBOX_ONE 16384                    // a box unit in the fixed point of the draw box planes (|c| <= DBOX_ONE, x |box| <= 128)
struct k64_world_dpl { s32 d; s16 c[3]; u8 o[3], pad; };
_Static_assert(sizeof(struct k64_world_dpl) == 16, "6 planes = 24 words of spl");
#define K64_WORLD_FACE_SIGN 1.f              // front side of the baked facing normals (k64_world_dbox_t) as seen by the cull modes
#endif

void k64_world_matmode_default(k64_model_matmode_t *d) {
  k64_model_matmode_default(d);
  d->cull = K64_KGFX_CULL_BACK;
}

// Material i is drawn in two cycles with the lightmap: a CI4 base, or any base of a --lm-duo world.
static bool lm_mat(const k64_world_t *w, u32 i, const k64_tex_t *t) {
  return (w->mats[i].flags & K64_WORLD_MAT_LIGHTMAP) && w->lmh && (t->tlut_count == 16 || (w->hdr->flags & K64_WORLD_HDR_DUO));
}

u32 k64_world_mat_build(const k64_world_t *w, u32 i, const k64_tex_t *t, u64 *c) {
  const k64_model_matmode_t *md = &w->mode;
  u32 n = 0;
  u64 om = md->om, cc = md->cc_flat;
  // the texture load starts with its own SYNC_PIPE; a flat material needs one for its modes
  if (!t->pixels) c[n++] = k64_rdpc_sync_pipe();
  else if (lm_mat(w, i, t)) {
    // lightmapped: base on tile 0 (palette 0), lightmap page on tile 1 (palette 1), two cycles:
    // TEXEL0 * TEXEL1, then * (1 + ENV): ENV = 0xFF overbrights x2
    u32 wrap = (w->mats[i].flags & K64_MODEL_MAT_WRAP) ? K64_TEX_WRAP : K64_TEX_CLAMP;
    // level 0 only: a chain is drawn by level selection (k64_world_t.lod_dist)
    n += k64_tex_levels(t) > 1 ? k64_tex_load_cmds_level(c + n, 0, w->lmh->base_tmem, t, 0, wrap, wrap)
                               : k64_tex_load_cmds(c + n, 0, w->lmh->base_tmem, t, wrap, wrap);
    om = ((w->mats[i].flags & K64_WORLD_MAT_XLU) ? w->xlu_om : w->lm_om) | k64_tex_tlut_mode(t);
    cc = K64_CC(CC_TEX0,CC_ZERO,CC_TEX1,CC_D_ZERO, CA_TEX0,CA_ZERO,CA_ONE,CA_ZERO,
                CC_COMB,CC_ZERO,CC_ENV,CC_COMB,    CA_ZERO,CA_ZERO,CA_ZERO,CA_COMB);
    if (w->hdr->flags & K64_WORLD_HDR_DUO) {
      // two tones: lo + base * (hi - lo), then * lightmap. In the second cycle the RDP's TEXEL0 input is tile 1 (and
      // TEXEL1 the next pixel's tile 0), hence CC_TEX0 for the page there. lo, hi: 16 bytes before the texture blob (32-byte header)
      const u32 *d = (const u32 *)((const u8 *)w->tex[i].pixels - 48);
      c[n++] = k64_rdpc_prim_color(d[1], 0, 0);
      c[n++] = k64_rdpc_env_color(d[0]);
      u32 ca = t->flags & K64_TEX_ALPHA ? CA_TEX0 : CA_ONE;
      cc = K64_CC(CC_PRIM,CC_ENV,CC_TEX0,CC_ENV,     CA_ZERO,CA_ZERO,CA_ZERO,ca,
                  CC_COMB,CC_ZERO,CC_TEX0,CC_D_ZERO, CA_ZERO,CA_ZERO,CA_ZERO,CA_COMB);
    } else c[n++] = k64_rdpc_env_color(w->lm_env);
    if (t->flags & K64_TEX_ALPHA) { om |= K64_OM_ALPHA_COMPARE; c[n++] = k64_rdpc_blend_color(0x80); }
  } else {
    u32 wrap = (w->mats[i].flags & K64_MODEL_MAT_WRAP) ? K64_TEX_WRAP : K64_TEX_CLAMP;
    n += k64_tex_load_cmds(c + n, 0, 0, t, wrap, wrap);
    bool mip = k64_tex_levels(t) > 1;
    om = (mip ? md->om_mip : md->om) | k64_tex_tlut_mode(t);
    cc = mip ? md->cc_mip : md->cc_tex;
    if (t->flags & K64_TEX_ALPHA) {     // cutout (grates, fences): alpha compare against 0x80
      om |= K64_OM_ALPHA_COMPARE;
      c[n++] = k64_rdpc_blend_color(0x80);
    }
  }
  for (u32 b = 0; b < w->nbase; b++)
    if (w->base[b] == i) om &= ~K64_OM_Z_COMPARE;   // ground: nothing is behind it, Z is only written
  c[n++] = k64_rdpc_other_modes(om);
  c[n++] = k64_rdpc_combine(cc);
  k64_dcache_writeback(c, n * sizeof(u64));
  return n;
}

void k64_world_lm_apply(k64_world_t *w) { k64_world_set_matmode(w, &w->mode); }

void k64_world_set_matmode(k64_world_t *w, const k64_model_matmode_t *mode) {
  if (mode) w->mode = *mode;
  else k64_world_matmode_default(&w->mode);
  for (u32 i = 0; i < w->hdr->nmats; i++) {
    u64 *c = w->rdp + i * K64_MODEL_MAT_RDP_WORDS;
    w->rdp_n[i] = k64_world_mat_build(w, i, &w->tex[i], c);
    w->rdp_at[i] = c;
    w->at_n[i] = w->rdp_n[i];
    // level blocks of a lightmapped material with a chain (levels >= 1; level 0 is the block above)
    const k64_tex_t *t = &w->tex[i];
    w->nlv[i] = 1;
    if (t->pixels && lm_mat(w, i, t) && k64_tex_levels(t) > 1) {
      u32 nl = k64_tex_levels(t) < LV_MAX ? k64_tex_levels(t) : LV_MAX;
      u32 wrap = (w->mats[i].flags & K64_MODEL_MAT_WRAP) ? K64_TEX_WRAP : K64_TEX_CLAMP;
      for (u32 l = 1; l < nl; l++) {
        u64 *o = w->lv_rdp + (i * (LV_MAX - 1) + l - 1) * K64_TEX_LOAD_CMDS;
        u32 k = k64_tex_load_cmds_level(o, 0, w->lmh->base_tmem, t, l, wrap, wrap);
        for (; k < K64_TEX_LOAD_CMDS; k++) o[k] = k64_rdpc_sync_pipe();
        k64_dcache_writeback(o, K64_TEX_LOAD_CMDS * sizeof(u64));
      }
      w->nlv[i] = (u8)nl;
    }
  }
}

void k64_world_set_base(k64_world_t *w, const u16 *mats, u32 n) {
  w->nbase = 0;
  for (u32 k = 0; k < n && w->nbase < K64_WORLD_MAX_BASE; k++)
    if (mats[k] < w->hdr->nmats) w->base[w->nbase++] = mats[k];
  k64_world_set_matmode(w, &w->mode);
}

void k64_world_mat_use(k64_world_t *w, u32 mat, const u64 *cmds, u32 n) {
  if (mat >= w->hdr->nmats) return;
  w->rdp_at[mat] = cmds ? cmds : w->rdp + mat * K64_MODEL_MAT_RDP_WORDS;
  w->at_n[mat] = cmds ? n : w->rdp_n[mat];
}

void k64_world_stream_free(k64_world_t *w);
void k64_world_free(k64_world_t *w) {
  k64_world_stream_free(w);
  k64_free(w->dl); w->dl = 0;
  k64_free(w->tex); k64_free(w->rdp); k64_free(w->rdp_n);
  k64_free(w->rdp_at); k64_free(w->at_n);
  k64_free(w->lmp); k64_free(w->lm_blk); k64_free(w->lm_n);
  k64_free(w->lod); k64_free(w->lv_rdp); k64_free(w->nlv); w->lod = 0; w->lv_rdp = 0; w->nlv = 0;
  w->lmp = 0; w->lm_blk = 0; w->lm_n = 0;
  for (int q = 0; q < 8; q++) { k64_free(w->mtx[q]); w->mtx[q] = 0; } k64_free(w->vis);
  k64_free(w->smask); w->smask = 0; w->dbox = 0; w->dnorm = 0;
  k64_free(w->dsel); w->dsel = 0;
  k64_free(w->mkey); w->mkey = 0;
  k64_free(w->spl); w->spl = 0;
  w->tex = 0; w->rdp = 0; w->rdp_n = 0; w->rdp_at = 0; w->at_n = 0; w->vis = 0;
}

// Shared set-up of k64_world_load / k64_world_load_rom: header `h`, blob base `b` (offsets of the tables,
// textures and lightmap pages are taken from b; a streamed world never reads the sublist / vertex range there).
static bool world_setup(k64_world_t *w, const k64_world_hdr_t *h, u8 *b) {
  bool lm = h->fourcc[3] == '2';
  *w = (k64_world_t){ .hdr = h, .use_pvs = true, .lm_env = 0, .pass_mask = 3,
                      .xlu_om = K64_OM_BASE | K64_OM_CYCLE_2 | K64_OM_Z_COMPARE | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR |
                                K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ |
                                K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA,
                                             K64_BL_IN, K64_BL_A_FOG, K64_BL_MEM, K64_BL_B_1MA),
                      .lm_om = K64_OM_BASE | K64_OM_CYCLE_2 | K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR |
                               K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA,
                                            K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA) };
  if (lm) {
    w->lmh = (const k64_world_lm_t *)((const u8 *)h + sizeof(k64_world_hdr_t));
    if (w->lmh->off_dpvs) w->dpvs = b + w->lmh->off_dpvs;
    u32 np = w->lmh->npages;
    const u32 *tab = (const u32 *)(b + w->lmh->off_lm);
    w->lmp = k64_memalign(16, (np ? np : 1) * sizeof(k64_tex_t));
    w->lm_blk = k64_memalign(16, (np ? np : 1) * K64_LM_LOAD_CMDS * sizeof(u64));
    w->lm_n = k64_memalign(4, (np ? np : 1) * sizeof(u32));
    if (!w->lmp || !w->lm_blk || !w->lm_n) { k64_world_free(w); return false; }
    for (u32 p = 0; p < np; p++) {
      if (!k64_tex_from_blob(&w->lmp[p], b + tab[p])) { k64_world_free(w); return false; }
      u64 *o = w->lm_blk + p * K64_LM_LOAD_CMDS;
      w->lm_n[p] = k64_lm_load_cmds(o, 1, w->lmh->lm_tmem, 1, &w->lmp[p], w->lmh->shift_s, w->lmh->shift_t);
      k64_dcache_writeback(o, w->lm_n[p] * sizeof(u64));
    }
  }
  w->mats = (const k64_world_mat_t *)(b + h->off_mats);
  w->sectors = (const k64_world_sector_t *)(b + h->off_sectors);
  w->draws = (const k64_world_draw_t *)(b + h->off_draws);
  w->grid = (const u16 *)(b + h->off_grid);
  w->pvs = h->off_pvs ? b + h->off_pvs : 0;
  w->tex = k64_memalign(16, h->nmats * sizeof(k64_tex_t));
  w->rdp = k64_memalign(16, h->nmats * K64_MODEL_MAT_RDP_WORDS * sizeof(u64));
  w->rdp_n = k64_memalign(4, h->nmats * sizeof(u32));
  w->rdp_at = k64_memalign(4, h->nmats * sizeof(u64 *));
  w->at_n = k64_memalign(4, h->nmats * sizeof(u32));
  w->mtx[0] = k64_memalign(16, h->nsectors * sizeof(k64_mtxfx_t));
  for (int q = 4; q < 8; q++) w->mtx[q] = 0;
  w->nsets = 4;
  for (int q = 1; q < 4; q++) w->mtx[q] = k64_memalign(16, h->nsectors * sizeof(k64_mtxfx_t));
  w->vis = k64_memalign(4, h->nsectors);
  w->smask = k64_memalign(4, h->nsectors);
  if (h->flags & K64_WORLD_HDR_DBOX) {
    w->spl = k64_memalign(16, h->nsectors * 28 * sizeof(float));   // a plane entry per 16-byte line
    if (!w->spl) { k64_world_free(w); return false; }
  }
  if (h->flags & K64_WORLD_HDR_DBOX) {
    w->dbox = (const k64_world_dbox_t *)(b + h->off_draws + h->ndraws * sizeof(k64_world_draw_t));
    w->dnorm = (const s8 (*)[4])(w->dbox + h->ndraws);
  }
  w->lod = k64_memalign(4, h->nsectors);
  w->nlv = k64_memalign(4, h->nmats);
  w->lv_rdp = k64_memalign(16, h->nmats * (LV_MAX - 1) * K64_TEX_LOAD_CMDS * sizeof(u64));
  if (!w->lod || !w->nlv || !w->lv_rdp) { k64_world_free(w); return false; }
  for (u32 i = 0; i < h->nsectors; i++) w->lod[i] = 0;
  if (!w->tex || !w->rdp || !w->rdp_n || !w->rdp_at || !w->at_n || !w->mtx[0] || !w->mtx[1] || !w->mtx[2] || !w->mtx[3] || !w->vis || !w->smask) {
    k64_world_free(w);
    return false;
  }
  for (u32 i = 0; i < h->nmats; i++) {
    w->tex[i] = (k64_tex_t){ 0 };
    if ((w->mats[i].flags & K64_MODEL_MAT_TEXTURED) && !k64_tex_from_blob(&w->tex[i], b + w->mats[i].off_tex)) {
      k64_world_free(w);
      return false;
    }
  }
  return true;
}

static bool world_magic(const k64_world_hdr_t *h) {
#ifndef K64_KGFX_RAWRUN
  if (h->flags & K64_WORLD_HDR_RAWRUN) return false;   // raw runs need the RAWRUN kgfx piece (0x17 is TEXGEN here)
#endif
  return h->ndraws < 16384 && h->fourcc[0] == 'K' && h->fourcc[1] == '6' && h->fourcc[2] == 'W' && (h->fourcc[3] == '1' || h->fourcc[3] == '2');
}

bool k64_world_load(k64_world_t *w, void *blob) {
  u8 *b = blob;
  const k64_world_hdr_t *h = blob;
  if (!world_magic(h) || !world_setup(w, h, b)) return false;
  // Addresses: vertex loads and the draw table.
  u32 verts = K64_PHYS(b + h->off_verts);
  u32 *c = (u32 *)(b + h->off_cmds);
  for (u32 i = 0; i < h->ncmds; i++, c += 2)
    if (c[0] >> 24 == K64_KGFX_OP_VTX) c[1] += verts;
    // (the per-patch SYNC_TILE + SET_TILE_SIZE of lightmaps are raw 8-byte RDP commands 0xC0|op: no address)
  k64_world_draw_t *d = (k64_world_draw_t *)w->draws;
  for (u32 i = 0; i < h->ndraws; i++) d[i].cmds = (u32)(b + d[i].cmds);
  k64_dcache_writeback(blob, h->flush_end);
  k64_world_set_matmode(w, 0);
  return true;
}

// ---- streamed world ----
// Per draw: its commands at coff (blob offset, up to and with the RET) and its own vertices at voff (vertex
// offset, the VTX operands' base); slot = where they are in the cache (commands, then the vertices on a 16-byte
// boundary, VTX operands patched to there), used = vframe of the last view that drew it.
#define WS_QREQ 64                         // stream: PI reads queued at most (two per draw)
#define WS_PEND 32                         // stream: draws with reads in flight at most
struct k64_world_stream {
  k64_heap_t heap;
  void *arena, *hdr, *tail;
  u32 rom;
  u32 *coff, *voff;
  u16 *clen;                               // command bytes
  u16 *vlen;                               // vertex bytes / 16
  struct { void *slot; u32 used; } *su;   // per draw: slot + vframe of its last view, one line for both
  u32 pf_next;                             // prefetch: next draw to look at
  u16 pf_sector;                           // prefetch: eye sector of the scan in progress (0xFFFF: none)
  bool pf_done;                            // prefetch: the PVS of pf_sector is in (or the cache is full)
  // reads go through a PI queue (k64/piq.h): a draw's slot is handed out at once (its CALL can go in the list) and its
  // VTX operands are patched when both reads are in (stream_retire); k64_world_stream_sync before a list runs
  k64_piq_t q;
  k64_piq_req_t qreq[WS_QREQ];
  u16 pend[WS_PEND];                       // draws waiting for their reads, in queue order
  u32 pend_t[WS_PEND];                     // ticket of each one's last read
  u32 ph, pt;                              // pend ring: head / tail counters
  u8 *busy;                                // per draw: read queued, not patched yet (never evicted)
  u32 full_vf;                             // vframe + 1 whose eviction found nothing: its later misses fail at once
  u32 cache_bytes;                         // size of the cache arena
};

void k64_world_stream_free(k64_world_t *w) {
  struct k64_world_stream *s = w->st;
  if (!s) return;
  k64_piq_flush(&s->q);                    // no DMA into freed memory
  k64_free(s->busy);
  k64_free(s->arena); k64_free(s->hdr); k64_free(s->tail);
  k64_free(s->coff); k64_free(s->voff); k64_free(s->clen); k64_free(s->vlen); k64_free(s->su);
  k64_free(s);
  w->st = 0;
}

bool k64_world_load_rom(k64_world_t *w, u32 rom, u32 size, u32 cache_bytes) {
  k64_world_hdr_t hh K64_ALIGN(16);
  k64_pi_read(&hh, rom, sizeof hh);
  if (!world_magic(&hh) || hh.off_verts > 512 || hh.off_verts < sizeof hh || hh.off_cmds < hh.off_verts || (hh.off_cmds & 7)) return false;
  const u32 cend = hh.off_cmds + hh.ncmds * 8;     // vertices + commands: [off_verts, cend) stays in ROM
  if (cend > size || hh.off_mats < cend || hh.off_sectors < cend || hh.off_draws < cend || hh.off_grid < cend ||
      (hh.off_pvs && hh.off_pvs < cend)) return false;
  if ((hh.flags & K64_WORLD_HDR_DBOX) &&
      hh.off_draws + hh.ndraws * (sizeof(k64_world_draw_t) + sizeof(k64_world_dbox_t)) + 256 * 4 > size) return false;
  struct k64_world_stream *s = k64_calloc(1, sizeof *s);
  if (!s) return false;
  s->rom = rom;
  s->hdr = k64_memalign(16, (hh.off_verts + 15) & ~15u);
  s->tail = k64_memalign(16, (size - cend + 15) & ~15u);
  if (!s->hdr || !s->tail) goto fail;
  k64_pi_read(s->hdr, rom, (hh.off_verts + 15) & ~15u);
  k64_pi_read(s->tail, rom + cend, (size - cend + 1) & ~1u);
  const k64_world_hdr_t *h = s->hdr;
  if (h->fourcc[3] == '2') {
    const k64_world_lm_t *lmh = (const k64_world_lm_t *)((const u8 *)h + sizeof *h);
    if (lmh->off_lm < cend || (lmh->off_dpvs && lmh->off_dpvs < cend)) goto fail;
  }
  u8 *b = (u8 *)s->tail - cend;                    // blob base: only offsets >= cend are read through it
  {
    const k64_world_mat_t *mats = (const k64_world_mat_t *)(b + h->off_mats);
    for (u32 i = 0; i < h->nmats; i++)
      if ((mats[i].flags & K64_MODEL_MAT_TEXTURED) && mats[i].off_tex < cend) goto fail;
  }
  u32 nd = h->ndraws;
  s->coff = k64_memalign(4, nd * 4); s->voff = k64_memalign(4, nd * 4);
  s->clen = k64_memalign(4, nd * 2); s->vlen = k64_memalign(4, nd * 2);
  s->su = k64_calloc(nd, sizeof *s->su); s->busy = k64_calloc(nd, 1);
  k64_piq_init(&s->q, s->qreq, WS_QREQ);
  if (!s->coff || !s->voff || !s->clen || !s->vlen || !s->su || !s->busy) goto fail;
  {
    // each draw's commands, read until their RET: the vertex range they load (the baker gives every draw its own
    // contiguous vertices) and the command bytes
    u64 buf[64] K64_ALIGN(16);
    const k64_world_draw_t *dr = (const k64_world_draw_t *)(b + h->off_draws);
    for (u32 i = 0; i < nd; i++) {
      u32 off = dr[i].cmds, lo = ~0u, hi = 0, n = 0;
      bool ret = false;
      while (!ret) {
        if (off + n * 8 >= cend) goto fail;
        u32 m = (cend - off - n * 8) / 8;
        if (m > 64) m = 64;
        k64_pi_read(buf, rom + off + n * 8, m * 8);
        for (u32 k = 0; k < m && !ret; k++, n++) {
          u32 w0 = (u32)(buf[k] >> 32), w1 = (u32)buf[k];
          if (w0 >> 24 == K64_KGFX_OP_VTX) {
            if (w0 & 0xFF) goto fail;              // packed / indexed-colour vertices: not streamable
            u32 e = w1 + ((w0 >> 8) & 0xFF) * sizeof(k64_vtx_t);
            if (w1 < lo) lo = w1;
            if (e > hi) hi = e;
          }
          ret = w0 >> 24 == K64_KGFX_OP_RET;
        }
      }
      if (lo == ~0u) lo = hi = 0;
      if ((lo & 15) || n * 8 > 0xFFFF || ((hi - lo + 15) >> 4) > 0xFFFF) goto fail;
      s->coff[i] = off; s->clen[i] = n * 8; s->voff[i] = lo; s->vlen[i] = (hi - lo + 15) >> 4;
    }
  }
  {                                        // never more than the whole streamed range (+ heap block overhead per draw)
    u32 all = cend - hh.off_verts + 32 * nd;
    if (cache_bytes > all) cache_bytes = all;
  }
  s->pf_sector = 0xFFFF;
  s->cache_bytes = cache_bytes;
  s->arena = k64_memalign(16, cache_bytes);
  if (!s->arena) goto fail;
  k64_heap_init(&s->heap, s->arena, cache_bytes);
  if (!world_setup(w, h, b)) goto fail;
  w->st = s;
  k64_dcache_writeback(s->tail, (size - cend + 15) & ~15u);
  k64_world_set_matmode(w, 0);
  return true;
fail:
  w->st = s;
  k64_world_stream_free(w);
  return false;
}

// Draw i's reads are in: patch its VTX operands to where its vertices landed, write it back for the RSP.
static void stream_patch(k64_world_t *w, u32 i) {
  struct k64_world_stream *s = w->st;
  u8 *p = s->su[i].slot;
  u32 cb = (s->clen[i] + 15) & ~15u, vb = (u32)s->vlen[i] << 4;
  u32 *c = (u32 *)p, base = K64_PHYS(p + cb) - s->voff[i];
  for (u32 k = 0; k < s->clen[i] / 8; k++, c += 2)
    if (c[0] >> 24 == K64_KGFX_OP_VTX) c[1] += base;
  k64_dcache_writeback(p, cb + vb);
  s->busy[i] = 0;
}

// Patches the queued draws whose reads have completed (wait: all of them, waiting for the PI). The queue only advances
// when polled, so this also starts the next read.
static void stream_retire(k64_world_t *w, bool wait) {
  struct k64_world_stream *s = w->st;
  if (s->ph == s->pt) return;
  u32 done;
  if (wait) { k64_piq_flush(&s->q); done = s->q.done; }
  else done = k64_piq_poll(&s->q);
  for (; s->ph != s->pt; s->ph++) {
    u32 k = s->ph % WS_PEND;
    if (s->pend_t[k] >= done) break;       // ticket t is complete once done > t
    stream_patch(w, s->pend[k]);
  }
}

// Queues draw i's reads into p (commands, then its vertices); the slot is draw i's from now on. Queue full: waits for
// the queued ones first.
static void stream_issue(k64_world_t *w, u32 i, u8 *p) {
  struct k64_world_stream *s = w->st;
  const k64_world_hdr_t *h = w->hdr;
  if (s->pt - s->ph >= WS_PEND || k64_piq_pending(&s->q) + 2 > WS_QREQ) stream_retire(w, true);
  u32 cb = (s->clen[i] + 15) & ~15u, vb = (u32)s->vlen[i] << 4;
  u32 t = k64_piq_push(&s->q, p, s->rom + s->coff[i], cb);
  if (vb) t = k64_piq_push(&s->q, p + cb, s->rom + h->off_verts + s->voff[i], vb);
  s->su[i].slot = p;
  s->busy[i] = 1;
  s->pend[s->pt % WS_PEND] = (u16)i;
  s->pend_t[s->pt % WS_PEND] = t;
  s->pt++;
}

void k64_world_stream_sync(k64_world_t *w) {
  if (w->st) stream_retire(w, true);
}

u32 k64_world_stream_poll(k64_world_t *w) {
  struct k64_world_stream *s = w->st;
  if (!s) return 0;
  stream_retire(w, false);
  return s->pt - s->ph;
}

u32 k64_world_prefetch(k64_world_t *w, u32 max_draws) {
  struct k64_world_stream *s = w->st;
  if (!s || w->sector == 0xFFFF) return 0;
  stream_retire(w, false);
  const k64_world_hdr_t *h = w->hdr;
  if (w->sector != s->pf_sector) { s->pf_sector = w->sector; s->pf_done = false; s->pf_next = 0; }
  if (s->pf_done) return 0;
  const u8 *srow = w->pvs && w->use_pvs ? w->pvs + w->sector * h->pvs_bytes : 0;
  u32 got = 0;
  for (; s->pf_next < h->ndraws && got < max_draws; s->pf_next++) {
    u32 i = s->pf_next;
    if (s->su[i].slot) continue;
    if (w->drow) { if (!(w->drow[i >> 3] & (0x80 >> (i & 7)))) continue; }
    else if (srow) { u32 sec = w->draws[i].sector; if (!(srow[sec >> 3] & (0x80 >> (sec & 7)))) continue; }
    if (s->pt - s->ph >= WS_PEND || k64_piq_pending(&s->q) + 2 > WS_QREQ) return got;   // queue full: next frame
    u32 cb = (s->clen[i] + 15) & ~15u, vb = (u32)s->vlen[i] << 4;
    u8 *p = k64_heap_memalign(&s->heap, 16, cb + vb);
    if (!p) { s->pf_done = true; return got; }     // cache full: the draws of the views win
    stream_issue(w, i, p);
    s->su[i].used = w->vframe > 8 ? w->vframe - 8 : 0;   // read ahead, not drawn: first to go when room is needed
    got++;
  }
  if (s->pf_next >= h->ndraws) s->pf_done = true;
  return got;
}

// Frees cached draws, oldest first by the view that last drew them, until at least `want` bytes (~0u: all) are freed.
// Never those of the last nsets views (lists in flight read them) nor those with reads in flight. Two scans: the bytes per
// age class, then the frees from the class that reaches `want`. False if nothing could go.
static bool stream_evict(k64_world_t *w, u32 want) {
  struct k64_world_stream *s = w->st;
  const k64_world_hdr_t *h = w->hdr;
  // age classes: 4-7, 8-15, 16-31, 32-63, 64-127, 128-255, >= 256 views
  u32 bytes[7] = { 0 };
  const u32 vf = w->vframe;
  for (u32 j = 0; j < h->ndraws; j++) {
    if (!s->su[j].slot || s->busy[j]) continue;
    u32 age = vf - s->su[j].used;
    if (age < w->nsets || s->su[j].used > vf) continue;
    u32 c = age >= 256 ? 6 : 31 - __builtin_clz(age) - 2;
    bytes[c] += ((s->clen[j] + 15) & ~15u) + ((u32)s->vlen[j] << 4);
  }
  u32 got = 0, cls = 7;
  while (cls > 0 && got < want) got += bytes[--cls];
  if (!got) return false;
  const u32 min_age = 4u << cls > w->nsets ? 4u << cls : w->nsets;
  for (u32 j = 0; j < h->ndraws; j++)
    if (s->su[j].slot && !s->busy[j] && s->su[j].used <= vf && vf - s->su[j].used >= min_age) { k64_heap_free(&s->heap, s->su[j].slot); s->su[j].slot = 0; }
  return true;
}

// Draw i in the cache (queued for reading on a miss: k64_world_stream_sync before the list runs); NULL when the cache
// has no room besides in-flight draws.
static const u64 *stream_get(k64_world_t *w, u32 i) {
  struct k64_world_stream *s = w->st;
  s->su[i].used = w->vframe;
  if (s->su[i].slot) return s->su[i].slot;
  u32 cb = (s->clen[i] + 15) & ~15u, vb = (u32)s->vlen[i] << 4;
  u8 *p = k64_heap_memalign(&s->heap, 16, cb + vb);
  if (!p && s->full_vf == w->vframe + 1) { w->nsfail++; return 0; }   // this view already found nothing to evict
  // no room: drop the least recently drawn ones, at least an eighth of the cache at once so the next misses find room
  // without another scan; then, if the heap is too fragmented for this draw, every one that may go
  if (!p && stream_evict(w, s->cache_bytes / 8 > 2 * (cb + vb) ? s->cache_bytes / 8 : 2 * (cb + vb))) p = k64_heap_memalign(&s->heap, 16, cb + vb);
  if (!p && stream_evict(w, ~0u)) p = k64_heap_memalign(&s->heap, 16, cb + vb);
  if (!p) { s->full_vf = w->vframe + 1; w->nsfail++; return 0; }
  stream_issue(w, i, p);
  w->nsloads++;
  return (const u64 *)p;
}

static u32 eye_sector(const k64_world_t *w, k64_vec3_t eye) {
  const k64_world_hdr_t *h = w->hdr;
  int x = (int)((eye.x - h->x0) / h->cell), z = (int)((eye.z - h->z0) / h->cell);
  if (eye.x < h->x0) x = 0;
  if (eye.z < h->z0) z = 0;
  if (x >= h->grid_w) x = h->grid_w - 1;
  if (z >= h->grid_h) z = h->grid_h - 1;
  return w->grid[z * h->grid_w + x];
}

bool k64_world_views(k64_world_t *w, u32 per_frame) {
  const u32 want = per_frame * 2 < 4 ? 4 : per_frame * 2 > 8 ? 8 : per_frame * 2;
  for (u32 q = 4; q < want; q++)
    if (!w->mtx[q] && !(w->mtx[q] = k64_memalign(16, w->hdr->nsectors * sizeof(k64_mtxfx_t)))) return false;
  w->nsets = want;
  w->cur = 0;
  return true;
}

void k64_world_view(k64_world_t *w, const k64_mat4_t *vp, k64_vec3_t eye) {
  k64_world_view_at(w, vp, eye, eye_sector(w, eye));
}

// True when any of the n floats is NaN or infinite. Looks at the exponent bits only: a float
// compare on a NaN traps to the FPU emulation on the VR4300 (~30 ms for a whole world view).
static bool any_nonfinite(const float *f, u32 n) {
  const u32 *b = (const u32 *)f;
  for (u32 i = 0; i < n; i++)
    if ((b[i] & 0x7F800000u) == 0x7F800000u) return true;
  return false;
}

void k64_world_view_at(k64_world_t *w, const k64_mat4_t *vp, k64_vec3_t eye, u32 cs) {
  const k64_world_hdr_t *h = w->hdr;
  if (++w->cur >= w->nsets) w->cur = 0;
  w->vframe++;
  k64_mtxfx_t *mtx = w->mtx[w->cur];
  // No camera yet (zero fov, eye == at, a matrix never filled in): nothing is visible, and the
  // world is not walked with NaNs.
  if (any_nonfinite(&vp->m[0][0], 16) || any_nonfinite(&eye.x, 3)) {
    for (u32 i = 0; i < h->nsectors; i++) w->vis[i] = 0;
    w->drow = 0;
    w->sector = 0xFFFF;
    w->nvisible = 0;
    w->npvs = 0;
    return;
  }
  k64_frustum_t f;
  k64_frustum_from_matrix(&f, vp);
  if (cs >= h->nsectors) cs = 0xFFFF;
  const u8 *row = w->pvs && w->use_pvs && cs != 0xFFFF ? w->pvs + cs * h->pvs_bytes : 0;
  float sc = h->scale;
  // Seams that cannot open: a vertex two sectors share reaches them with different lattice
  // coordinates, and rounding each sector's translation on its own parts the copies by up to a
  // pixel. Every translation is rebuilt from the rounded 3x3 coefficients around the lattice
  // point under the eye, so coef * (G - ref) + base is the same number in all of them.
  const float e[3] = { eye.x, eye.y, eye.z };
  s32 ref[3], coef[3][4], base[4];
  for (int j = 0; j < 3; j++) ref[j] = (s32)(e[j] / sc + (e[j] >= 0.f ? 0.5f : -0.5f));
  for (int r = 0; r < 4; r++) {
    float t = vp->m[3][r];
    for (int j = 0; j < 3; j++) {
      coef[j][r] = k64_f2fx16(vp->m[j][r] * sc);
      t += vp->m[j][r] * ((float)ref[j] * sc);
    }
    base[r] = k64_f2fx16(t);
  }
  // draw boxes (draw_skip): the frustum planes in fixed point, the same for every sector: a box unit is DBOX_ONE, a
  // coefficient P x DBOX_ONE (|P| <= 1) and the far corner along each normal as byte offsets into k64_world_dbox_t (lo
  // 0..2, hi 3..5), no select; per sector only the offset (dq: the planes scaled to those units)
  float dq[6][4], dis = 0.f;
  struct k64_world_dpl C[6];
  if (w->dbox) {
    dis = 1.f / (sc * (float)(1u << K64_WORLD_HDR_DBOX_SHIFT(h->flags)));
    for (int k = 0; k < 6; k++) {
      const float *P = f.p[k];
      for (int a = 0; a < 4; a++) dq[k][a] = P[a] * dis * (float)DBOX_ONE;
      C[k].d = 0;
      for (int a = 0; a < 3; a++) {
        C[k].c[a] = (s16)(P[a] * (float)DBOX_ONE + (P[a] >= 0.f ? 0.5f : -0.5f));
        C[k].o[a] = (u8)(a + (P[a] >= 0.f ? 3 : 0));
      }
    }
  }
  u32 nv = 0, np = 0;
  for (u32 i = 0; i < h->nsectors; i++) {
    const k64_world_sector_t *s = &w->sectors[i];
    w->vis[i] = 0;
    if (row && !(row[i >> 3] & (0x80 >> (i & 7)))) continue;
    np++;
    float oy = w->lift ? w->lift[i] : 0.f;
    if (w->use_ymin && s->hi[1] + oy < w->ymin) continue;
    if (w->use_rad) {                     // sector box farther than rad from the eye: out
      float dx = eye.x < s->lo[0] ? s->lo[0] - eye.x : eye.x > s->hi[0] ? eye.x - s->hi[0] : 0.f;
      float dz = eye.z < s->lo[2] ? s->lo[2] - eye.z : eye.z > s->hi[2] ? eye.z - s->hi[2] : 0.f;
      if (dx * dx + dz * dz > w->rad * w->rad) continue;
    }
    u32 pm = 0x3F;                        // the planes the box straddles: its draws' boxes (inside it) test only those
    if (!k64_frustum_aabb_mask(&f, (k64_vec3_t){ s->lo[0], s->lo[1] + oy, s->lo[2] }, (k64_vec3_t){ s->hi[0], s->hi[1] + oy, s->hi[2] }, &pm))
      continue;
    w->smask[i] = (u8)pm;
    w->vis[i] = 1;
    if (w->dbox) {                        // the draws' tests in this sector's box units (draw_skip)
      // per sector only the planes its box straddles, packed (draw_skip walks them without a mask), each with its
      // offset: P . origin + P3 in the fixed point of the shared coefficients (dq, set up once per view), rounded up by
      // the rounding of the three products
      struct k64_world_dpl *D = (struct k64_world_dpl *)(w->spl + i * 28);
      const float ox = s->origin[0], oyy = s->origin[1] + oy, oz = s->origin[2];
      u32 n = 0;
      for (int k = 0; k < 6; k++) {
        if (!(pm & (1u << k))) continue;
        const float *Q = dq[k];
        float d = Q[0] * ox + Q[1] * oyy + Q[2] * oz + Q[3];
        D[n] = C[k];
        D[n++].d = d > 1e9f ? 1000000000 : d < -1e9f ? -1000000000 : (s32)d + 1 + 3 * 64;
      }
      ((u32 *)w->spl)[i * 28 + 27] = n;
      float *E = w->spl + i * 28 + 24;
      E[0] = (eye.x - ox) * dis; E[1] = (eye.y - oyy) * dis; E[2] = (eye.z - oz) * dis;
    }
    nv++;
    u8 lv = 0;
    if (w->lod_dist > 0.f) {              // mip level of the lightmapped materials: log2 of the box centre's distance
      float dx = 0.5f * (s->lo[0] + s->hi[0]) - eye.x, dy = 0.5f * (s->lo[1] + s->hi[1]) - eye.y, dz = 0.5f * (s->lo[2] + s->hi[2]) - eye.z;
      float r = (dx * dx + dy * dy + dz * dz) / (w->lod_dist * w->lod_dist);   // squared ratio: level k from 4^k
      while (r >= 4.f && lv < LV_MAX - 1) { r *= 0.25f; lv++; }
    }
    w->lod[i] = lv;
    s32 d[3];                             // viewproj * translate(origin) * scale(lattice)
    for (int j = 0; j < 3; j++) {
      float o = s->origin[j] + (j == 1 ? oy : 0.f);
      d[j] = (s32)(o / sc + (o >= 0.f ? 0.5f : -0.5f)) - ref[j];
    }
    k64_mtxfx_t *o = &mtx[i];
    for (int r = 0; r < 4; r++) {
      for (int j = 0; j < 3; j++) { o->i[j][r] = (s16)(coef[j][r] >> 16); o->f[j][r] = (u16)coef[j][r]; }
      s64 v = (s64)base[r] + (s64)coef[0][r] * d[0] + (s64)coef[1][r] * d[1] + (s64)coef[2][r] * d[2];
      o->i[3][r] = (s16)(v >> 16);
      o->f[3][r] = (u16)v;
    }
  }
  k64_dcache_writeback(mtx, h->nsectors * sizeof(k64_mtxfx_t));
  w->fr = f;
  w->eye = eye;
  w->drow = w->dpvs && row ? w->dpvs + cs * ((h->ndraws + 7) / 8) : 0;
  w->sector = (u16)cs;
  w->nvisible = (u16)nv;
  w->npvs = (u16)np;
}

// The draws of one draw-PVS row, by material (seg[i] .. seg[i + 1] of idx, ascending: the order of the full scan), so
// a frame visits only the draws the eye sector can see (Vortex2: ~400 of 1069) instead of every draw of every material
// with a bit test each. Built once per eye-sector change, in one block (seg, then idx). An entry is the draw | its
// sector << 16: a draw whose sector is not visible is dropped without reading its record. The block grows to the largest
// row seen (cap entries).
struct k64_world_dl { const u8 *row; u16 *seg; u32 *idx; u32 cap; };

static const struct k64_world_dl *draw_list(k64_world_t *w) {
  const k64_world_hdr_t *h = w->hdr;
  if (!w->drow || h->ndraws > 0xFFFF) return 0;
  struct k64_world_dl *dl = w->dl;
  if (dl && dl->row == w->drow) return dl;
  const u8 *row = w->drow;
  u32 n = 0;
  for (u32 b = 0, nb = (h->ndraws + 7) / 8; b < nb; b++) {   // bits set per byte, in line (no libgcc __popcountdi2)
    u32 v = row[b];
    v = v - ((v >> 1) & 0x55u);
    v = (v & 0x33u) + ((v >> 2) & 0x33u);
    n += (v + (v >> 4)) & 0x0Fu;
  }
  if (!dl || n > dl->cap) {
    k64_free(dl);
    w->dl = dl = k64_malloc(sizeof *dl + ((h->nmats + 2) & ~1u) * sizeof(u16) + n * sizeof(u32));
    if (!dl) return 0;
    dl->seg = (u16 *)(dl + 1); dl->idx = (u32 *)(dl->seg + ((h->nmats + 2) & ~1u)); dl->cap = n;
  }
  n = 0;
  for (u32 i = 0; i < h->nmats; i++) {
    dl->seg[i] = (u16)n;
    for (u32 di = w->mats[i].first_draw, e = di + w->mats[i].ndraws; di < e; di++)
      if (row[di >> 3] & (0x80 >> (di & 7))) dl->idx[n++] = di | (u32)w->draws[di].sector << 16;
  }
  dl->seg[h->nmats] = (u16)n;
  dl->row = row;
  return dl;
}

// Draw i of sector si (visible) with its box + facing (K64_WORLD_HDR_DBOX): 1 when its box is outside the frustum of the
// last view, 2 when, under backface (cull_back) / frontface culling, every one of its triangles faces away from the eye:
// the eye lies behind the plane through the box corner nearest along the shared normal, by a margin that covers the
// normal's 8-bit rounding (the box's coarse rounding only widens it). All in the sector's box units (k64_world_view_at
// leaves per visible sector its frustum planes and the eye in those units): no conversion of the box to world space.
// Only the planes the sector's box straddles are tested (a draw's box lies inside its sector's box up to the lattice
// rounding, so skipping a plane only keeps a draw).
static int draw_skip(k64_world_t *w, u32 i, u32 si, u32 cull) {
  const k64_world_dbox_t *b = &w->dbox[i];
  const s8 *bb = b->lo;                   // lo[3] then hi[3]: the planes' corner offsets index it
  const struct k64_world_dpl *P = (const struct k64_world_dpl *)(w->spl + si * 28);
  for (u32 n = ((const u32 *)w->spl)[si * 28 + 27]; n; n--, P++)   // far corner along each plane's normal: behind it = outside
    if (P->d + P->c[0] * bb[P->o[0]] + P->c[1] * bb[P->o[1]] + P->c[2] * bb[P->o[2]] < 0) return 1;
  if (w->cull_flip || !(cull & (K64_KGFX_CULL_BACK | K64_KGFX_CULL_FRONT)) ||
      (cull & (K64_KGFX_CULL_BACK | K64_KGFX_CULL_FRONT)) == (K64_KGFX_CULL_BACK | K64_KGFX_CULL_FRONT) || !b->n)
    return 0;
  const float lx = b->lo[0], ly = b->lo[1], lz = b->lo[2], hx = b->hi[0], hy = b->hi[1], hz = b->hi[2];
  const float *E = w->spl + si * 28 + 24;
  const s8 *N = w->dnorm[b->n];
  float nx = N[0] * K64_WORLD_FACE_SIGN, ny = N[1] * K64_WORLD_FACE_SIGN, nz = N[2] * K64_WORLD_FACE_SIGN;
  float e = nx * E[0] + ny * E[1] + nz * E[2];
  float dx = E[0] - 0.5f * (lx + hx), dy = E[1] - 0.5f * (ly + hy), dz = E[2] - 0.5f * (lz + hz);
  // margin (units of n x127, box units): |n - n_true| x127 <= ~2.7 (8-bit rounding + the facing tolerance of the baker)
  // over |eye - p| <= L1 distance to the centre + half the box, plus slack for the lattice rounding of a vertex
  float d = (dx < 0.f ? -dx : dx) + (dy < 0.f ? -dy : dy) + (dz < 0.f ? -dz : dz) + 0.5f * ((hx - lx) + (hy - ly) + (hz - lz));
  float mg = 3.f * d + 254.f;
  if (cull & K64_KGFX_CULL_BACK) {         // all back facing: eye behind every plane (n . eye < min over the box of n . p)
    float pmin = (nx >= 0.f ? nx * lx : nx * hx) + (ny >= 0.f ? ny * ly : ny * hy) + (nz >= 0.f ? nz * lz : nz * hz);
    return e < pmin - mg ? 2 : 0;
  }
  float pmax = (nx >= 0.f ? nx * hx : nx * lx) + (ny >= 0.f ? ny * hy : ny * ly) + (nz >= 0.f ? nz * hz : nz * lz);
  return e > pmax + mg ? 2 : 0;            // frontface culling: all front facing
}

// Order of the opaque materials for sort_near: insertion sort by the keys of the last draw (almost sorted already, so
// about one compare per material). NULL: file order.
static const u16 *near_order(k64_world_t *w) {
  const u32 n = w->hdr->nmats;
  if (!w->sort_near) return 0;
  if (!w->mkey) {
    if (!(w->mkey = k64_malloc(n * (sizeof(float) + sizeof(u16))))) return 0;
    u16 *o = (u16 *)(w->mkey + n);
    for (u32 i = 0; i < n; i++) { w->mkey[i] = 0.f; o[i] = (u16)i; }
  }
  u16 *o = (u16 *)(w->mkey + n);
  for (u32 i = 1; i < n; i++) {
    const u16 m = o[i];
    const float k = w->mkey[m];
    u32 j = i;
    for (; j && w->mkey[o[j - 1]] > k; j--) o[j] = o[j - 1];
    o[j] = m;
  }
  return o;
}

// Adds draw di to its material's sums: a[0] its size on screen (box area / squared distance from the eye to the box
// centre; its sector's centre and no area without boxes), a[1] that times the distance.
static void draw_near(const k64_world_t *w, u32 di, u32 sec, float a[2]) {
  float x, y, z, s = 1.f;
  if (w->dbox) {
    const k64_world_dbox_t *b = &w->dbox[di];
    const float *E = w->spl + sec * 28 + 24;
    const float u = (float)(b->hi[0] - b->lo[0]), v = (float)(b->hi[1] - b->lo[1]), t = (float)(b->hi[2] - b->lo[2]);
    s += u * v + v * t + t * u;
    x = E[0] - 0.5f * (float)(b->lo[0] + b->hi[0]); y = E[1] - 0.5f * (float)(b->lo[1] + b->hi[1]); z = E[2] - 0.5f * (float)(b->lo[2] + b->hi[2]);
  } else {
    const k64_world_sector_t *c = &w->sectors[sec];
    x = w->eye.x - 0.5f * (c->lo[0] + c->hi[0]); y = w->eye.y - 0.5f * (c->lo[1] + c->hi[1]); z = w->eye.z - 0.5f * (c->lo[2] + c->hi[2]);
  }
  // 1/sqrt(d2) by the exponent trick + one Newton step (~0.2 % off): a sort key, no div.s + sqrt.s per drawn draw
  // (~60 FPU cycles each, a tenth of k64_world_draw)
  const float d2 = x * x + y * y + z * z + 1.f;
  union { float f; u32 i; } u = { d2 };
  u.i = 0x5F3759DFu - (u.i >> 1);
  const float r = u.f * (1.5f - 0.5f * d2 * u.f * u.f), sr = s * r;
  a[0] += sr * r;                         // s / d2
  a[1] += sr;                             // s / d2 * sqrt(d2)
}

void k64_world_draw(k64_world_t *w, k64_kgfx_list_t *l) {
  const k64_world_hdr_t *h = w->hdr;
  const k64_mtxfx_t *mtx = w->mtx[w->cur];
  u32 drawn = 0, loads = 0, pl = 0, page = K64_WORLD_NOPAGE, nbc = 0, nfc = 0;
  w->nsloads = 0; w->nsfail = 0;
  if (w->st) stream_retire(w, false);
  const k64_mtxfx_t *lastm = 0;
  u32 gm0 = 0, gm1 = 0;                   // last GEOMMODE of this call (tile / levels, K64_TRI_*); cull is fixed per call
  bool gm_set = false;
  u32 cull = w->mode.cull;
  if (w->no_far_clip) cull |= K64_KGFX_NO_FAR_CLIP;
  if (w->cull_flip) cull = cull == K64_KGFX_CULL_BACK ? K64_KGFX_CULL_FRONT : cull == K64_KGFX_CULL_FRONT ? K64_KGFX_CULL_BACK : cull;
  // opaque materials first (the ground ones of k64_world_set_base ahead of the rest), then the translucent ones
  const u32 nord = h->nmats + w->nbase;
  const struct k64_world_dl *dl = draw_list(w);
  // the drawn draws of one material, index | level << 14 (draws < 16384: k64_world_load / load_rom refuse more)
  // followed by the sector of every draw, packed: a world without draw PVS tests the sector of all of them each frame, and
  // the 8-byte records of a big one (14 KB in the engine's city) sweep the whole data cache
  if (!w->dsel) {
    if (!(w->dsel = k64_malloc(2 * h->ndraws * sizeof(u16)))) return;
    for (u32 k = 0; k < h->ndraws; k++) w->dsel[h->ndraws + k] = w->draws[k].sector;
  }
  u16 *sel = w->dsel;
  const u16 *dsec = sel + h->ndraws;
  const u16 *near = near_order(w);
  for (u32 pi = 0; pi < 2 * nord; pi++) {
    u32 j = pi < nord ? pi : pi - nord, i = j < w->nbase ? w->base[j] : j - w->nbase;
    if (near && pi < nord && j >= w->nbase) i = near[i];
    if (dl && dl->seg[i + 1] == dl->seg[i]) continue;   // none of its draws in the eye sector's row: not even its record
    if (j >= w->nbase) {
      bool base = false;
      for (u32 b = 0; b < w->nbase; b++) base |= w->base[b] == i;
      if (base) continue;
    }
    const k64_world_mat_t *mt = &w->mats[i];
    if (!(w->pass_mask & ((mt->flags & K64_WORLD_MAT_XLU) ? 2 : 1)) || (pi >= nord) != ((mt->flags & K64_WORLD_MAT_XLU) != 0)) continue;
    const k64_world_draw_t *d = w->draws + mt->first_draw;
    bool tex = (mt->flags & K64_MODEL_MAT_TEXTURED) != 0, first = true;
    u32 nl = w->nlv[i] > 1 && w->lod_dist > 0.f ? w->nlv[i] : 1;
    // One pass over the material's draws picks the ones drawn (sector visible, box in the frustum, not facing away) with
    // their level; then one emission per level (a chain: the level's texture load once, then its draws). A sector whose
    // level is past the material's chain takes the chain's last level.
    const u8 *drow = w->drow;
    // the eye sector's draws of this material (draw_list), else every draw with the draw-PVS bit test
    const u32 *dq = dl ? dl->idx + dl->seg[i] : 0;
    const u32 nq = dl ? (u32)(dl->seg[i + 1] - dl->seg[i]) : mt->ndraws;
    u32 ns = 0, lvmask = 0;
    float ns2[2] = { 0.f, 0.f };
    // the sort key of a material moves slowly with the eye: each one is refreshed one view in four (in turn), not every view
    // (draw_near was a seventh of this function)
    const bool key = near && ((w->vframe + i) & 3) == 0;
    for (u32 k = 0; k < nq; k++) {
      u32 di, sec;
      if (dq) { di = dq[k] & 0xFFFF; sec = dq[k] >> 16; }
      else {
        const u16 *ds = dsec + mt->first_draw;
        if (!drow) {
          const u8 *vis = w->vis;
          while (k < nq && !vis[ds[k]]) k++;
          if (k == nq) break;
        }
        di = mt->first_draw + k;
        if (drow) {                       // draw PVS of the eye sector first: a zero byte skips up to 8 draws at once
          u32 bits = drow[di >> 3];
          if (!bits) {
            u32 skip = 7 - (di & 7), left = mt->ndraws - 1 - k;
            if (skip > left) skip = left;
            k += skip;
            continue;
          }
          if (!(bits & (0x80 >> (di & 7)))) continue;
        }
        sec = ds[k];
      }
      if (!w->vis[sec]) continue;
      if (w->dbox) {
        int sk = draw_skip(w, di, sec, cull);
        if (sk) { if (sk == 1) nbc++; else nfc++; continue; }
      }
      u32 lv = 0;
      if (nl > 1) { lv = w->lod[sec]; if (lv >= nl) lv = nl - 1; }
      sel[ns] = (u16)(di | lv << 14);
      lvmask |= 1u << lv;
      ns++;
      if (key) draw_near(w, di, sec, ns2);
    }
    if (key && ns) w->mkey[i] = ns2[1] / ns2[0];   // mean distance weighted by size on screen
    for (u32 lvl = 0; lvl < nl && lvmask; lvl++) {
      if (!(lvmask & (1u << lvl))) continue;
      bool open = false;
      for (u32 k = 0; k < ns; k++) {
        if ((u32)(sel[k] >> 14) != lvl) continue;
        d = w->draws + (sel[k] & 0x3FFF);
        if (!open) {
          if (first) {                    // block of the material (level 0); our own blocks hold only 8-byte setup commands
            if (w->rdp_at[i] == w->rdp + i * K64_MODEL_MAT_RDP_WORDS) k64_kgfx_rdp8(l, w->rdp_at[i], w->at_n[i] * sizeof(u64));
            else k64_kgfx_rdp(l, w->rdp_at[i], w->at_n[i] * sizeof(u64));   // k64_world_mat_use: the caller's commands
          }
          if (lvl) k64_kgfx_rdp8(l, w->lv_rdp + (i * (LV_MAX - 1) + lvl - 1) * K64_TEX_LOAD_CMDS, K64_TEX_LOAD_CMDS * sizeof(u64));
          first = false;
          u32 tf = w->mode.tri_flags;
          if (tex && (mt->flags & K64_WORLD_MAT_LIGHTMAP) && w->lmh) tf &= ~(u32)K64_TRI_SHADE;   // the lightmap is the light
          // GEOMMODE runs in the cold overlay (and the next VTX reloads VTX): only when the mode changes. Nothing between two
          // materials here changes it (RDP blocks, MTX, world sublists hold none); the first one of the call always goes.
          const u32 g0 = tex ? K64_KGFX_LEVELS((mt->flags & K64_WORLD_MAT_LIGHTMAP) && w->lmh ? 1 : k64_tex_levels(&w->tex[i])) : 0;
          const u32 g1 = (tex ? tf : w->mode.tri_flags & ~(u32)K64_TRI_TEX) & 7;
          if (!gm_set || g0 != gm0 || g1 != gm1) {
            k64_kgfx_geommode(l, g1, g0, cull);
            gm0 = g0; gm1 = g1; gm_set = true;
          }
          if (tex && !(mt->flags & K64_WORLD_MAT_LIGHTMAP)) page = K64_WORLD_NOPAGE;   // its texture load overwrites the page's TMEM
          open = true;
          loads++;
        }
        if (d->page != K64_WORLD_NOPAGE && d->page != page && w->lmh) {   // lightmap page switch (kept across materials)
          page = d->page;
          k64_kgfx_rdp8(l, w->lm_blk + page * K64_LM_LOAD_CMDS, w->lm_n[page] * sizeof(u64));   // texture load commands
          pl++;
        }
        if (&mtx[d->sector] != lastm) {   // RDP blocks / GEOMMODE keep MTX: same sector as the last draw, no reload
          lastm = &mtx[d->sector];
          k64_kgfx_mtx(l, lastm);
        }
        const u64 *sub = (const u64 *)d->cmds;
        if (w->st && !(sub = stream_get(w, (u32)(d - w->draws)))) continue;   // streamed: in the cache or read now
        k64_kgfx_call(l, sub);
        drawn++;
      }
    }
  }
  w->ndrawn = (u16)drawn;
  w->nboxcull = (u16)nbc;
  w->nfacecull = (u16)nfc;
  w->nloads = (u16)loads;
  w->npageloads = (u16)pl;
}
