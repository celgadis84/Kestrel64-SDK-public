// BSP levels: k64/bsp.h.
#include <k64/k64.h>
#include <k64/bsp.h>

#define NAV_QUEUE 4096u   // navigation flood frontier (a ring; far wider than any level's front)

static bool spr_alloc(k64_bsp_t *b, u32 q);

// A blob offset in memory: in the part holding it (k64_bsp_load_rom), else from the header
// (the blob loaded whole).
static u8 *at(const k64_bsp_t *b, u32 off) {
  for (u32 i = 0; i < b->nparts; i++)
    if (off - b->part_off[i] < b->part_len[i]) return b->part[i] + (off - b->part_off[i]);
  return (u8 *)b->hdr + off;
}

// Things: section pointers, each band's TMEM load recorded once, the render state, buffers.
static bool sprites_load(k64_bsp_t *b) {
  const k64_bsp_sprites_t *s = (const k64_bsp_sprites_t *)at(b, b->hdr->off_sprites);
  b->spr = s;
  b->sthings = (k64_bsp_sthing_t *)at(b, s->off_things);
  b->kinds = (const k64_bsp_kind_t *)at(b, s->off_kinds);
  b->views = (const u16 *)at(b, s->off_views);
  b->images = (const k64_bsp_image_t *)at(b, s->off_images);
  b->bands = (const k64_bsp_band_t *)at(b, s->off_bands);
  b->light = at(b, s->off_light);
  u32 q = 0, mb = 1;
  for (u32 i = 0; i < s->nimages; i++)
    if (b->images[i].nbands > mb) mb = b->images[i].nbands;
  b->image_quads = mb;
  for (u32 i = 0; i < s->nthings; i++) {
    const k64_bsp_kind_t *k = &b->kinds[b->sthings[i].kind];
    u32 m = 0;
    for (u32 v = 0; v < (u32)k->nframes * k->nrot; v++) {
      u32 n = b->images[b->views[k->first_view + v] & ~K64_BSP_VIEW_FLIP].nbands;
      if (n > m) m = n;
    }
    q += m;
  }
  b->things_quads = q;
  b->band_cmds = k64_memalign(16, (s->nbands + 1) * K64_TEX_LOAD_CMDS * sizeof(u64));
  b->band_ncmds = k64_memalign(4, s->nbands + 4);
  b->spr_mtx = k64_memalign(16, 4 * sizeof(k64_mtxfx_t));
  if (!b->band_cmds || !b->band_ncmds || !b->spr_mtx || !spr_alloc(b, q)) return false;
  u64 tlut = 0;
  for (u32 i = 0; i < s->nbands; i++) {
    k64_tex_t t;
    if (!k64_tex_from_blob(&t, at(b, b->bands[i].off_tex))) return false;
    b->band_ncmds[i] = (u8)k64_tex_load_cmds(b->band_cmds + i * K64_TEX_LOAD_CMDS, 0, 0, &t, K64_TEX_CLAMP, K64_TEX_CLAMP);
    tlut = k64_tex_tlut_mode(&t);
  }
  k64_dcache_writeback(b->band_cmds, s->nbands * K64_TEX_LOAD_CMDS * sizeof(u64));
  // cutouts: alpha compare against 0x80, as the world's masked materials
  const k64_model_matmode_t *md = &b->world.mode;
  b->spr_mode[0] = k64_rdpc_sync_pipe();
  b->spr_mode[1] = k64_rdpc_blend_color(0x80);
  b->spr_mode[2] = k64_rdpc_other_modes(md->om | tlut | K64_OM_ALPHA_COMPARE);
  b->spr_mode[3] = k64_rdpc_combine(md->cc_tex);
  b->spr_mode_n = 4;
  for (u32 i = 0; i < 4; i++) b->ovl_mode[i] = b->spr_mode[i];
  b->ovl_mode[2] = k64_rdpc_other_modes((md->om & ~(K64_OM_Z_COMPARE | K64_OM_Z_UPDATE)) | tlut | K64_OM_ALPHA_COMPARE);
  // rectangles: depth from PRIM_DEPTH, the sector light as PRIM_COLOR, no perspective
  for (u32 i = 0; i < 4; i++) b->rect_mode[i] = b->spr_mode[i];
  b->rect_mode[2] = k64_rdpc_other_modes((md->om & ~K64_OM_PERSP_TEX) | K64_OM_Z_SOURCE_PRIM | tlut | K64_OM_ALPHA_COMPARE);
  b->rect_mode[3] = k64_rdpc_combine(K64_CC_TEX_PRIM);
  b->rect_ok = true;
  for (u32 i = 0; i < s->nkinds && b->rect_ok; i++) {
    const k64_bsp_kind_t *k = &b->kinds[i];
    for (u32 v = 0; v < (u32)k->nframes * k->nrot; v++)
      if (b->views[k->first_view + v] & K64_BSP_VIEW_FLIP) b->rect_ok = false;
  }
  k64_dcache_writeback(b->spr_mode, sizeof b->spr_mode);
  k64_dcache_writeback(b->ovl_mode, sizeof b->ovl_mode);
  k64_dcache_writeback(b->rect_mode, sizeof b->rect_mode);
  return true;
}

static bool lights_load(k64_bsp_t *b);
static bool anims_load(k64_bsp_t *b);

static bool is_bsp(const k64_bsp_hdr_t *h) {
  return h->fourcc[0] == 'K' && h->fourcc[1] == '6' && h->fourcc[2] == 'B' && h->fourcc[3] == '1';
}

// The level from its parts: head (header + game data), the world blobs (lod NULL: none), and
// the tail (the sections from tail_off on). b's part[] (freed by k64_bsp_free) set by the caller.
static bool load(k64_bsp_t *b, u8 *world, u8 *lod) {
  u8 *p = (u8 *)b->hdr;
  const k64_bsp_hdr_t *h = b->hdr;
  b->verts = (const k64_bsp_vert_t *)(p + h->off_verts);
  b->lines = (k64_bsp_line_t *)(p + h->off_lines);
  b->sectors = (k64_bsp_sector_t *)(p + h->off_sectors);
  b->nodes = (const k64_bsp_node_t *)(p + h->off_nodes);
  b->leaves = (const k64_bsp_leaf_t *)(p + h->off_leaves);
  b->things = (const k64_bsp_thing_t *)(p + h->off_things);
  b->segs = (const k64_bsp_seg_t *)(p + h->off_segs);
  b->bmap = h->bmap_words >= 4 ? (const s16 *)(p + h->off_bmap) : 0;
  b->stamp = k64_memalign(4, h->nlines * sizeof(u16) + 4);
  if (!b->stamp) return false;
  for (u32 i = 0; i < h->nlines; i++) b->stamp[i] = 0;
  b->lod_dist = 640.f;
  if (!k64_world_load(&b->world, world) ||
      (lod && (!k64_world_load(&b->lod, lod) || b->lod.hdr->nsectors != b->world.hdr->nsectors))) {
    k64_bsp_free(b);
    return false;
  }
  b->seen = k64_memalign(4, b->world.hdr->nsectors);
  if (!b->seen) {
    k64_bsp_free(b);
    return false;
  }
  b->occlude = h->nsegs != 0;
  // clusters with a sky ceiling somewhere: the sky layer is only drawn when one is in view
  b->csky = k64_memalign(4, b->world.hdr->nsectors);
  if (!b->csky) {
    k64_bsp_free(b);
    return false;
  }
  for (u32 i = 0; i < b->world.hdr->nsectors; i++) b->csky[i] = 0;
  for (u32 i = 0; i < h->nleaves; i++)
    if (b->leaves[i].cluster < b->world.hdr->nsectors && b->sectors[b->leaves[i].sector].sky) b->csky[b->leaves[i].cluster] = 1;
  b->sky_vis = true;
  // movers: the shift of their clusters, shared by both versions
  u32 ncl = b->world.hdr->nsectors;
  b->movers = (const k64_bsp_mover_t *)(p + h->off_movers);
  b->mparents = (const u16 *)(p + h->off_mparents);
  b->lift = k64_memalign(4, ncl * sizeof(float));
  b->motion = k64_memalign(4, (h->nmovers + 1) * sizeof(k64_bsp_motion_t));
  b->mover_of = k64_memalign(4, h->nsectors * sizeof(s16));
  if (!b->lift || !b->motion || !b->mover_of) {
    k64_bsp_free(b);
    return false;
  }
  for (u32 i = 0; i < ncl; i++) b->lift[i] = 0.f;
  for (u32 i = 0; i < h->nsectors; i++) b->mover_of[i] = -1;
  for (u32 i = 0; i < h->nmovers; i++) {
    b->motion[i] = (k64_bsp_motion_t){ 0 };
    b->mover_of[b->movers[i].sector] = (s16)i;
  }
  b->world.lift = b->lift;
  if (b->lod.hdr) b->lod.lift = b->lift;
  if (h->sky_size && (!k64_tex_from_blob(&b->sky_tex, at(b, h->off_sky)) || !k64_raster_src_tex(&b->sky, &b->sky_tex)))
    b->sky_tex.pixels = 0;
  if ((h->off_sprites && !sprites_load(b)) || (h->off_lights && !lights_load(b)) ||
      (h->off_anims && !anims_load(b))) {
    k64_bsp_free(b);
    return false;
  }
  // navigation grid: optional (no room: the level loads without it)
  b->nav_start = -1;
  if (h->off_nav) {
    const k64_bsp_nav_t *nv = (const k64_bsp_nav_t *)at(b, h->off_nav);
    u32 n = (u32)nv->w * nv->h;
    if (n && n <= 0x10000) {
      b->nav_from = k64_memalign(4, n + 4);
      b->nav_queue = k64_memalign(4, NAV_QUEUE * sizeof(u16));
      if (b->nav_from && b->nav_queue) {
        b->nav = nv;
        b->nav_cells = (const u8 *)(nv + 1);
      }
    }
  }
  return true;
}

bool k64_bsp_load(k64_bsp_t *b, void *blob) {
  u8 *p = blob;
  const k64_bsp_hdr_t *h = blob;
  if (!is_bsp(h)) return false;
  *b = (k64_bsp_t){ .hdr = h };
  return load(b, p + h->off_world, h->lod_size ? p + h->off_lod : 0);
}

// Reads blob bytes [off, off + len) of the ROM level into a heap block of its own, as part n.
static u8 *read_part(k64_bsp_t *b, u32 n, u32 rom, u32 off, u32 len) {
  u8 *m = k64_memalign(16, (len + 15) & ~15u);
  if (!m) return 0;
  k64_pi_read(m, rom + off, (len + 1) & ~1u);
  b->part[n] = m;
  b->part_off[n] = off;
  b->part_len[n] = len;
  return m;
}

#define TAIL_CHUNK (512 * 1024)

bool k64_bsp_load_rom(k64_bsp_t *b, u32 rom, u32 size) {
  k64_bsp_hdr_t hb K64_ALIGN(16);
  k64_pi_read(&hb, rom, sizeof hb);
  if (!is_bsp(&hb) || hb.off_world >= size) return false;
  *b = (k64_bsp_t){ 0 };
  // the tail (sky, lights, animations, things) starts after the world blobs; it is read in
  // chunks of up to TAIL_CHUNK cut where nothing straddles: at a section or a band texture
  u32 tail_off = (hb.lod_size ? hb.off_lod + hb.lod_size : hb.off_world + hb.world_size) & ~15u;
  if (tail_off > size) tail_off = size;
  k64_bsp_sprites_t sh K64_ALIGN(16) = { 0 };
  if (hb.off_sprites) k64_pi_read(&sh, rom + hb.off_sprites, sizeof sh);
  u32 nb = hb.off_sprites ? sh.nbands : 0, ncut = 0;
  u32 *cut = k64_memalign(16, (nb + 8) * sizeof(u32));
  k64_bsp_band_t *bands = nb ? k64_memalign(16, (nb * sizeof(k64_bsp_band_t) + 15) & ~15u) : 0;
  if (!cut || (nb && !bands)) goto fail;
  if (nb) k64_pi_read(bands, rom + sh.off_bands, (nb * sizeof(k64_bsp_band_t) + 1) & ~1u);
  const u32 sect[] = { hb.off_sky, hb.off_lights, hb.off_anims, hb.off_sprites, size };
  for (u32 i = 0; i < K64_ARRAY_LEN(sect); i++)
    if (sect[i] > tail_off && sect[i] <= size) cut[ncut++] = sect[i];
  for (u32 i = 0; i < nb; i++)
    if (bands[i].off_tex > tail_off && bands[i].off_tex < size) cut[ncut++] = bands[i].off_tex;
  if (bands) k64_free(bands);
  bands = 0;
  for (u32 i = 1; i < ncut; i++)                  // insertion sort (the bands come in order)
    for (u32 j = i; j && cut[j - 1] > cut[j]; j--) {
      u32 t = cut[j]; cut[j] = cut[j - 1]; cut[j - 1] = t;
    }
  // largest first: the near world, the tail, the far world (dropped when it does not fit:
  // the near one then draws everything), the head last
  u8 *world = read_part(b, b->nparts++, rom, hb.off_world, hb.world_size);
  if (!world) goto fail;
  for (u32 s = tail_off, c = 0; s < size;) {
    u32 e = 0;
    for (; c < ncut && cut[c] <= s; c++) {}
    for (u32 k = c; k < ncut && (cut[k] - s <= TAIL_CHUNK || !e); k++) e = cut[k];
    if (!e || b->nparts == K64_BSP_PARTS - 2 || !read_part(b, b->nparts++, rom, s, e - s)) goto fail;
    s = e;
  }
  u8 *lod = hb.lod_size ? read_part(b, b->nparts, rom, hb.off_lod, hb.lod_size) : 0;
  if (lod) b->nparts++;
  u8 *head = read_part(b, b->nparts++, rom, 0, hb.off_world);
  if (!head) goto fail;
  k64_free(cut);
  b->hdr = (const k64_bsp_hdr_t *)head;
  return load(b, world, lod);
fail:
  if (cut) k64_free(cut);
  if (bands) k64_free(bands);
  for (u32 i = 0; i < b->nparts; i++)
    if (b->part[i]) k64_free(b->part[i]);
  *b = (k64_bsp_t){ 0 };
  return false;
}

// Vertex spans of cluster `cl` in world `w`: its draws' sublists, VTX by VTX. out NULL: count.
static u32 cluster_spans(const k64_world_t *w, u32 cl, k64_bsp_vspan_t *out) {
  if (!w->hdr || cl >= w->hdr->nsectors) return 0;
  u8 *vb = (u8 *)w->hdr + w->hdr->off_verts;
  u32 vphys = K64_PHYS(vb), n = 0;
  for (u32 i = 0; i < w->hdr->ndraws; i++) {
    if (w->draws[i].sector != cl) continue;
    const u32 *c = (const u32 *)w->draws[i].cmds;
    for (u32 k = 0; k < 4096; k++, c += 2) {
      u32 op = c[0] >> 24;
      if (op == K64_KGFX_OP_RET || op == K64_KGFX_OP_END) break;
      if (op != K64_KGFX_OP_VTX || (c[0] & 0xFF)) continue;
      if (out) out[n] = (k64_bsp_vspan_t){ (k64_vtx_t *)(vb + (c[1] - vphys)), (c[0] >> 8) & 0xFF };
      n++;
    }
  }
  return n;
}

static u32 rnd(k64_bsp_t *b) {
  b->rng = b->rng * 1103515245u + 12345u;
  return (b->rng >> 16) & 0xFF;
}

// Light sectors: their vertices (and the light offset each was baked with), timers.
static bool lights_load(k64_bsp_t *b) {
  const k64_bsp_lights_t *lh = (const k64_bsp_lights_t *)at(b, b->hdr->off_lights);
  b->lights_hdr = lh;
  b->lights = (const k64_bsp_light_t *)(lh + 1);
  u32 ns = 0, nv = 0;
  for (u32 i = 0; i < lh->n; i++)
    ns += cluster_spans(&b->world, b->lights[i].cluster, 0) + cluster_spans(&b->lod, b->lights[i].cluster, 0);
  b->lstate = k64_memalign(4, (lh->n + 1) * sizeof(k64_bsp_lstate_t));
  b->vspans = k64_memalign(4, (ns + 1) * sizeof(k64_bsp_vspan_t));
  if (!b->lstate || !b->vspans) return false;
  ns = 0;
  for (u32 i = 0; i < lh->n; i++) {
    k64_bsp_lstate_t *s = &b->lstate[i];
    u32 cl = b->lights[i].cluster, a = cluster_spans(&b->world, cl, b->vspans + ns);
    a += cluster_spans(&b->lod, cl, b->vspans + ns + a);
    *s = (k64_bsp_lstate_t){ 0, b->sectors[b->lights[i].sector].light, 0, (u16)ns, (u16)a, nv };
    for (u32 k = 0; k < a; k++) nv += b->vspans[ns + k].n;
    ns += a;
  }
  b->vdelta = k64_memalign(4, nv + 4);
  if (!b->vdelta) return false;
  b->rng = 0x1D872B41u;
  for (u32 i = 0; i < lh->n; i++) {
    k64_bsp_lstate_t *s = &b->lstate[i];
    u32 vi = s->first_vert, sp = b->lights[i].special;
    // walls were baked at level + -16, 0 or +16 (their direction): find which by the colour
    for (u32 k = 0; k < s->nspans; k++) {
      const k64_bsp_vspan_t *v = &b->vspans[s->first_span + k];
      for (u32 j = 0; j < v->n; j++) {
        s32 best = 0, bd = 1 << 20;
        for (s32 d = -16; d <= 16; d += 16) {
          s32 l = (s32)s->level + d, e = (s32)lh->curve[l < 0 ? 0 : l > 255 ? 255 : l] - (s32)v->v[j].r;
          if (e * e < bd) { bd = e * e; best = d; }
        }
        b->vdelta[vi++] = (s8)best;
      }
    }
    s->count = (s16)(sp == 1 ? (rnd(b) & 64) + 1 : sp == 8 ? 0 : sp == 17 ? 4 : sp >= 12 ? 1 : (rnd(b) & 7) + 1);
  }
  b->nlights = lh->n;
  return true;
}

// Animated textures: every frame's material block, built once.
static bool anims_load(k64_bsp_t *b) {
  const u16 *ah = (const u16 *)at(b, b->hdr->off_anims);
  const k64_bsp_anim_t *an = (const k64_bsp_anim_t *)(ah + 2);
  u32 n = ah[0], nf = 0;
  for (u32 i = 0; i < n; i++) {
    if (!an[i].nframes) return false;        // k64_bsp_tick takes the frame modulo nframes
    nf += an[i].nframes;
  }
  b->anim_cmds = k64_memalign(16, (nf + 1) * K64_MODEL_MAT_RDP_WORDS * sizeof(u64));
  b->anim_n = k64_memalign(4, nf + 4);
  b->anim_first = k64_memalign(4, (n + 1) * sizeof(u16));
  b->anim_cur = k64_memalign(4, n + 4);
  if (!b->anim_cmds || !b->anim_n || !b->anim_first || !b->anim_cur) return false;
  nf = 0;
  for (u32 i = 0; i < n; i++) {
    const k64_bsp_anim_t *a = &an[i];
    k64_world_t *w = a->world ? &b->lod : &b->world;
    b->anim_first[i] = (u16)nf;
    b->anim_cur[i] = a->phase;
    const u32 *tab = (const u32 *)at(b, a->off_frames);
    for (u32 f = 0; f < a->nframes; f++, nf++) {
      k64_tex_t t;
      b->anim_n[nf] = 0;
      if (!w->hdr || a->mat >= w->hdr->nmats || !k64_tex_from_blob(&t, at(b, tab[f]))) continue;
      b->anim_n[nf] = (u8)k64_world_mat_build(w, a->mat, &t, b->anim_cmds + nf * K64_MODEL_MAT_RDP_WORDS);
    }
  }
  b->anims = an;
  b->nanims = (u16)n;
  return true;
}

bool k64_bsp_sky(const k64_bsp_t *b, k64_raster_t *r, float yaw, float hfov, u32 width, int y0, int y1) {
  static k64_raster_line_t ln[480];
  if (!b->sky_tex.pixels) return false;
  if (y1 - y0 > (int)K64_ARRAY_LEN(ln)) y1 = y0 + (int)K64_ARRAY_LEN(ln);
  u32 tw = b->sky.w, th = b->sky.h;
  // pixels per full turn at the scene's speed, rounded to whole copies of the texture
  float turn = 2.f * K64_PI * (0.5f * (float)width) / (k64_sinf(0.5f * hfov) / k64_cosf(0.5f * hfov));
  u32 copies = (u32)(turn / (float)tw + 0.5f);
  if (!copies) copies = 1;
  float a = yaw * (1.f / (2.f * K64_PI));
  a -= k64_floorf(a);
  int sx = (int)(-a * (float)(copies * tw)) % (int)tw;
  if (sx < 0) sx += (int)tw;
  for (int i = 0; i < y1 - y0; i++)
    ln[i] = (k64_raster_line_t){ (s16)sx, (s16)((u32)i < th ? i : (int)th - 1), 0, 0, 0 };
  k64_raster_layer(r, &b->sky, ln, y0, y1, 255);
  return true;
}

void k64_bsp_free(k64_bsp_t *b) {
  if (b->world.hdr) k64_world_free(&b->world);
  if (b->lod.hdr) k64_world_free(&b->lod);
  b->world.hdr = b->lod.hdr = 0;
  if (b->stamp) k64_free(b->stamp);
  if (b->seen) k64_free(b->seen);
  if (b->csky) k64_free(b->csky);
  if (b->lift) k64_free(b->lift);
  if (b->motion) k64_free(b->motion);
  if (b->mover_of) k64_free(b->mover_of);
  if (b->band_cmds) k64_free(b->band_cmds);
  if (b->band_ncmds) k64_free(b->band_ncmds);
  if (b->spr_vtx[0]) k64_free(b->spr_vtx[0]);
  if (b->spr_vtx[1]) k64_free(b->spr_vtx[1]);
  if (b->spr_mtx) k64_free(b->spr_mtx);
  if (b->lstate) k64_free(b->lstate);
  if (b->vspans) k64_free(b->vspans);
  if (b->vdelta) k64_free(b->vdelta);
  if (b->anim_cmds) k64_free(b->anim_cmds);
  if (b->anim_n) k64_free(b->anim_n);
  if (b->anim_first) k64_free(b->anim_first);
  if (b->anim_cur) k64_free(b->anim_cur);
  if (b->nav_from) k64_free(b->nav_from);
  if (b->nav_queue) k64_free(b->nav_queue);
  b->nav = 0;
  b->nav_from = 0;
  b->nav_queue = 0;
  b->nav_start = -1;
  b->lstate = 0;
  b->vspans = 0;
  b->vdelta = 0;
  b->nlights = 0;
  b->anim_cmds = 0;
  b->anim_n = 0;
  b->anim_first = 0;
  b->anim_cur = 0;
  b->nanims = 0;
  b->band_cmds = 0;
  b->band_ncmds = 0;
  b->spr_vtx[0] = b->spr_vtx[1] = 0;
  b->spr_mtx = 0;
  b->spr = 0;
  b->stamp = 0;
  b->seen = 0;
  b->csky = 0;
  b->lift = 0;
  b->motion = 0;
  b->mover_of = 0;
  // the parts k64_bsp_load_rom read (the level is gone with them)
  bool own = false;
  for (u32 i = 0; i < b->nparts; i++)
    if (b->part[i]) { k64_free(b->part[i]); b->part[i] = 0; own = true; }
  b->nparts = 0;
  if (own) b->hdr = 0;
}

u32 k64_bsp_leaf(const k64_bsp_t *b, float x, float y) {
  if (!b->hdr->nnodes) return 0;
  u32 ch = b->hdr->nnodes - 1u;
  while (!(ch & 0x8000)) {
    const k64_bsp_node_t *n = &b->nodes[ch];
    float s = (y - n->y) * n->dx - (x - n->x) * n->dy;
    ch = n->child[s <= 0.f ? 0 : 1];
  }
  return ch & 0x7FFF;
}

// ---- occlusion: Doom's walk, front to back, closing screen columns behind solid segs

#define OCC_COLS 256                      // screen width in columns of the coverage mask
typedef struct {
  k64_bsp_t *b;
  float r0[4], r3[4];                     // clip x and w of a map point (x, y) at eye height
  float ex, ey;                           // eye on the map
  u32 cov[OCC_COLS / 32];                 // closed columns
  u32 nclosed;
} occ_t;

// Column range [lo, hi] of the map segment a-b (NDC x scaled to columns); false: behind the eye.
static bool occ_span(const occ_t *o, float ax, float ay, float bx, float by, float *lo, float *hi) {
  float xa = o->r0[0] * ax + o->r0[1] * ay + o->r0[3], wa = o->r3[0] * ax + o->r3[1] * ay + o->r3[3];
  float xb = o->r0[0] * bx + o->r0[1] * by + o->r0[3], wb = o->r3[0] * bx + o->r3[1] * by + o->r3[3];
  const float near = 1.f;
  if (wa < near && wb < near) return false;
  if (wa < near) {                        // clip at the near plane
    float t = (near - wa) / (wb - wa);
    xa += (xb - xa) * t;
    wa = near;
  } else if (wb < near) {
    float t = (near - wb) / (wa - wb);
    xb += (xa - xb) * t;
    wb = near;
  }
  float sa = (xa / wa + 1.f) * (OCC_COLS / 2), sb = (xb / wb + 1.f) * (OCC_COLS / 2);
  *lo = sa < sb ? sa : sb;
  *hi = sa < sb ? sb : sa;
  return *hi > 0.f && *lo < OCC_COLS;
}

static u32 col_mask(u32 w, int c0, int c1) {      // bits [c0, c1) of word w
  int a = c0 - (int)w * 32, z = c1 - (int)w * 32;
  if (a < 0) a = 0;
  if (z > 32) z = 32;
  if (a >= z) return 0;
  return (z - a == 32 ? 0xFFFFFFFFu : ((1u << (z - a)) - 1u) << a);
}

// True when some column of [lo, hi] (widened to whole columns) is still open.
static bool occ_open(const occ_t *o, float lo, float hi) {
  int c0 = lo < 0.f ? 0 : (int)lo, c1 = hi >= OCC_COLS ? OCC_COLS : (int)hi + 1;
  for (int w = c0 >> 5; w <= (c1 - 1) >> 5; w++) {
    u32 m = col_mask((u32)w, c0, c1);
    if ((o->cov[w] & m) != m) return true;
  }
  return false;
}

// Closes the columns whose centres [lo, hi] covers.
static void occ_close(occ_t *o, float lo, float hi) {
  float a = lo + 0.5f, z = hi + 0.5f;
  int c0 = a < 0.f ? 0 : (int)a, c1 = z >= OCC_COLS ? OCC_COLS : (int)z;
  for (int w = c0 >> 5; w < OCC_COLS / 32 && w <= (c1 - 1) >> 5; w++) {
    u32 m = col_mask((u32)w, c0, c1);
    o->nclosed += (u32)__builtin_popcount(m & ~o->cov[w]);
    o->cov[w] |= m;
  }
}

// Box {top, bottom, left, right} of a node child: false when every column it covers is closed.
static bool occ_box(const occ_t *o, const s16 *bb) {
  float t = bb[0], bo = bb[1], l = bb[2], r = bb[3];
  if (o->ex >= l && o->ex <= r && o->ey >= bo && o->ey <= t) return true;
  const float cx[5] = { l, r, r, l, l }, cy[5] = { t, t, bo, bo, t };
  float lo = 1e30f, hi = -1e30f;
  for (int i = 0; i < 4; i++) {
    float a, z;
    if (!occ_span(o, cx[i], cy[i], cx[i + 1], cy[i + 1], &a, &z)) continue;
    if (a < lo) lo = a;
    if (z > hi) hi = z;
  }
  return hi >= lo && hi > 0.f && lo < OCC_COLS && occ_open(o, lo, hi);
}

// A seg nothing can be seen through: one-sided, or a closed opening (door shut, lift up).
static bool seg_solid(const k64_bsp_t *b, const k64_bsp_seg_t *sg) {
  const k64_bsp_line_t *ln = &b->lines[sg->line];
  if (ln->back < 0 || ln->front < 0) return true;
  const k64_bsp_sector_t *f = &b->sectors[sg->side ? ln->back : ln->front];
  const k64_bsp_sector_t *k = &b->sectors[sg->side ? ln->front : ln->back];
  return k->ceil <= f->floor || k->floor >= f->ceil || k->ceil <= k->floor;
}

static void occ_leaf(occ_t *o, u32 li) {
  k64_bsp_t *b = o->b;
  const k64_bsp_leaf_t *lf = &b->leaves[li];
  b->nleaves_seen++;
  if (b->sectors[lf->sector].sky) b->sky_walk = true;
  if (lf->cluster < b->world.hdr->nsectors) b->seen[lf->cluster] = 1;
  for (u32 i = 0; i < lf->nsegs; i++) {
    const k64_bsp_seg_t *sg = &b->segs[lf->firstseg + i];
    if (!seg_solid(b, sg)) continue;
    const k64_bsp_vert_t *va = &b->verts[sg->v1], *vb = &b->verts[sg->v2];
    // the leaf lies right of v1 -> v2: facing the eye only from that side
    if ((float)(vb->x - va->x) * (o->ey - va->y) - (float)(vb->y - va->y) * (o->ex - va->x) > 0.f) continue;
    float lo, hi;
    if (occ_span(o, va->x, va->y, vb->x, vb->y, &lo, &hi)) occ_close(o, lo, hi);
  }
}

static void occ_node(occ_t *o, u32 ch) {
  if (ch & 0x8000) {
    occ_leaf(o, ch & 0x7FFF);
    return;
  }
  const k64_bsp_node_t *n = &o->b->nodes[ch];
  int s = (o->ey - n->y) * n->dx - (o->ex - n->x) * n->dy <= 0.f ? 0 : 1;
  occ_node(o, n->child[s]);
  if (o->nclosed < OCC_COLS && occ_box(o, n->bbox[s ^ 1])) occ_node(o, n->child[s ^ 1]);
}

// Marks b->seen with the clusters the walk reaches from the eye. Assumes a level camera (no
// pitch or roll): the columns of a map point do not depend on its height.
static void occ_walk(k64_bsp_t *b, const k64_mat4_t *vp, k64_vec3_t eye) {
  occ_t o;
  o.b = b;
  // world (x, h, z) = map (x, h, -y): clip = M * (mx, eye.y, -my, 1), rows 0 (x) and 3 (w)
  for (int r = 0; r < 2; r++) {
    float *d = r ? o.r3 : o.r0;
    int row = r ? 3 : 0;
    d[0] = vp->m[0][row];
    d[1] = -vp->m[2][row];
    d[2] = 0.f;
    d[3] = vp->m[1][row] * eye.y + vp->m[3][row];
  }
  o.ex = eye.x;
  o.ey = -eye.z;
  for (u32 i = 0; i < OCC_COLS / 32; i++) o.cov[i] = 0;
  o.nclosed = 0;
  for (u32 i = 0; i < b->world.hdr->nsectors; i++) b->seen[i] = 0;
  b->nleaves_seen = 0;
  b->sky_walk = false;
  if (b->hdr->nnodes) occ_node(&o, b->hdr->nnodes - 1u);
  else occ_leaf(&o, 0);
}

void k64_bsp_view(k64_bsp_t *b, const k64_mat4_t *vp, k64_vec3_t eye) {
  b->vp = *vp;
  b->eye = eye;
  for (u32 i = 0; i < b->hdr->nmovers; i++) {
    const k64_bsp_mover_t *m = &b->movers[i];
    const k64_bsp_sector_t *s = &b->sectors[m->sector];
    b->lift[m->cluster] = (float)((m->plane ? s->ceil : s->floor) - m->base);
  }
  u32 leaf = k64_bsp_leaf(b, eye.x, -eye.z);
  b->leaf = (u16)leaf;
  k64_world_view_at(&b->world, vp, eye, b->leaves[leaf].cluster);
  u32 n = b->world.hdr->nsectors, nnear = 0, nfar = 0;
  if (b->occlude && b->seen) {
    occ_walk(b, vp, eye);
    for (u32 i = 0; i < b->hdr->nmovers; i++) {     // a mover shows when a parent does
      const k64_bsp_mover_t *m = &b->movers[i];
      u8 s = m->nparents ? 0 : 1;
      for (u32 k = 0; k < m->nparents; k++) s |= b->seen[b->mparents[m->first + k]];
      b->seen[m->cluster] = s;
    }
    for (u32 i = 0; i < n; i++) b->world.vis[i] &= b->seen[i];
  }
  if (!b->lod.hdr) {
    bool sky = false;
    for (u32 i = 0; i < n; i++) {
      nnear += b->world.vis[i] != 0;
      sky |= b->world.vis[i] && b->csky[i];
    }
    b->sky_vis = sky && (!(b->occlude && b->seen) || b->sky_walk);
    b->nnear = (u16)nnear;
    b->nfar = 0;
    return;
  }
  // matrices of the far version for its own frustum pass; then each cluster the near pass let
  // through goes to one version by the distance from the eye to its box
  k64_world_view_at(&b->lod, vp, eye, 0xFFFF);
  float d2max = b->lod_dist * b->lod_dist;
  for (u32 i = 0; i < n; i++) {
    u8 nv = b->world.vis[i], fv = b->lod.vis[i];
    if (!nv) {
      b->lod.vis[i] = 0;
      continue;
    }
    const k64_world_sector_t *s = &b->world.sectors[i];
    float d2 = 0.f;
    for (int a = 0; a < 3; a++) {
      float e = (&eye.x)[a], c = e < s->lo[a] ? s->lo[a] - e : e > s->hi[a] ? e - s->hi[a] : 0.f;
      d2 += c * c;
    }
    if (d2 > d2max && fv) {
      b->world.vis[i] = 0;
      nfar++;
    } else {
      b->lod.vis[i] = 0;
      nnear++;
    }
  }
  b->nnear = (u16)nnear;
  b->nfar = (u16)nfar;
  bool sky = false;
  for (u32 i = 0; i < n; i++) sky |= (b->world.vis[i] || b->lod.vis[i]) && b->csky[i];
  b->sky_vis = sky && (!(b->occlude && b->seen) || b->sky_walk);
}

bool k64_bsp_sky_visible(const k64_bsp_t *b) { return b->sky_vis; }

void k64_bsp_draw(k64_bsp_t *b, k64_kgfx_list_t *l) {
  k64_world_draw(&b->world, l);
  if (b->lod.hdr) k64_world_draw(&b->lod, l);
}

// ---- things

// Quad buffers for `q` quads (both halves), keeping nothing.
static bool spr_alloc(k64_bsp_t *b, u32 q) {
  for (int i = 0; i < 2; i++) {
    if (b->spr_vtx[i]) k64_free(b->spr_vtx[i]);
    b->spr_vtx[i] = k64_memalign(16, (q + 1) * 4 * sizeof(k64_vtx_t));
    if (!b->spr_vtx[i]) return false;
  }
  b->max_quads = q;
  return true;
}

bool k64_bsp_reserve(k64_bsp_t *b, u32 n) {
  if (!b->spr) return n == 0;
  return spr_alloc(b, b->things_quads + n * b->image_quads);
}

// Appends the bands of image view `v` as quads standing at map (x, y) parallel to the view
// plane (forward fx, fy), top edge at height `top`, colour c; vertices relative to o. Returns
// the quads used (state words sent before the first one of the frame).
static u32 sprite_quads(k64_bsp_t *b, k64_kgfx_list_t *l, k64_vtx_t *vb, u32 nq, k64_mtxfx_t *mtx, u32 v,
                        float x, float y, float top, float fx, float fy, const float o[3], u8 c) {
  const k64_bsp_image_t *im = &b->images[v & ~K64_BSP_VIEW_FLIP];
  if (nq + im->nbands > b->max_quads) return nq;
  // left and right edges on the map, the origin `left` pixels from the left edge
  float x1 = x - fy * (float)im->left, y1 = y + fx * (float)im->left;
  float x2 = x1 + fy * (float)im->w, y2 = y1 - fx * (float)im->w;
  float fX1 = x1 - o[0], fZ1 = -y1 - o[2], fX2 = x2 - o[0], fZ2 = -y2 - o[2], fT = top - o[1];
  // vertices are s16: beyond +-32000 from the eye the cast would wrap (as sprite_rects drops them)
  if (fX1 < -32000.f || fX1 > 32000.f || fZ1 < -32000.f || fZ1 > 32000.f || fX2 < -32000.f || fX2 > 32000.f ||
      fZ2 < -32000.f || fZ2 > 32000.f || fT < -32000.f || fT > 32000.f) return nq;
  s16 X1 = (s16)fX1, Z1 = (s16)fZ1, X2 = (s16)fX2, Z2 = (s16)fZ2;
  s16 s0 = 0, s1 = (s16)(im->w << 5);
  if (v & K64_BSP_VIEW_FLIP) { s0 = s1; s1 = 0; }
  for (u32 j = 0; j < im->nbands; j++) {
    const k64_bsp_band_t *bd = &b->bands[im->first_band + j];
    s16 yt = (s16)(top - (float)bd->y0 - o[1]), yb = (s16)(top - (float)(bd->y0 + bd->h) - o[1]);
    s16 th = (s16)(bd->h << 5);
    k64_vtx_t *q = vb + nq * 4;
    q[0] = (k64_vtx_t){ X1, yb, Z1, 0, c, c, c, 255, s0, th };
    q[1] = (k64_vtx_t){ X2, yb, Z2, 0, c, c, c, 255, s1, th };
    q[2] = (k64_vtx_t){ X2, yt, Z2, 0, c, c, c, 255, s1, 0 };
    q[3] = (k64_vtx_t){ X1, yt, Z1, 0, c, c, c, 255, s0, 0 };
    if (!nq) {
      k64_kgfx_rdp(l, b->spr_mode, b->spr_mode_n * sizeof(u64));
      k64_kgfx_geommode(l, b->world.mode.tri_flags, K64_KGFX_LEVELS(1), b->world.mode.cull);
      k64_kgfx_mtx(l, mtx);
    }
    u32 bi = im->first_band + j;
    if (bi != b->spr_band) {                // the same band as the last quad is still in TMEM
      k64_kgfx_rdp(l, b->band_cmds + bi * K64_TEX_LOAD_CMDS, b->band_ncmds[bi] * sizeof(u64));
      b->spr_band = bi;
    }
    k64_kgfx_vtx(l, q, 4, 0);
    k64_kgfx_tri2(l, 0, 1, 2, 0, 2, 3);
    nq++;
  }
  return nq;
}

bool k64_bsp_things_rects(k64_bsp_t *b, const k64_viewport_t *vp) {
  b->rect_vp = vp && b->rect_ok ? vp : 0;
  return b->rect_vp != 0;
}

// The rectangle way (k64_bsp_things_rects): one PARTICLES block per band (32-byte header + one
// 16-byte particle) at its centre in half map units (so odd sizes centre exactly), half extent
// = the image's width; the block's y scale gives the band's height, K its texel width. `cx` =
// the half-unit matrix's x scale (s15.16).
#define RECT_BYTES 48
static u32 sprite_rects(k64_bsp_t *b, k64_kgfx_list_t *l, u8 *blk, u32 nq, k64_mtxfx_t *mtx, u32 v,
                        float x, float y, float top, float fx, float fy, const float o[3], u8 c, float cx) {
  const k64_bsp_image_t *im = &b->images[v & ~K64_BSP_VIEW_FLIP];
  if (nq + im->nbands > b->max_quads || !im->w) return nq;
  // centre of the image's width on the map, in half units from o
  float hw = 0.5f * (float)im->w - (float)im->left;
  float X = 2.f * (x + fy * hw - o[0]), Z = 2.f * (-(y - fx * hw) - o[2]), T = 2.f * (top - o[1]);
  if (X < -32000.f || X > 32000.f || Z < -32000.f || Z > 32000.f || T < -32000.f || T > 32000.f) return nq;
  s16 xs = (s16)k64_floorf(X + 0.5f), zs = (s16)k64_floorf(Z + 0.5f);
  s32 ts = (s32)k64_floorf(T + 0.5f);
  s32 sx = (s32)(cx * 65536.f);
  u32 rgba = (u32)c << 24 | (u32)c << 16 | (u32)c << 8 | 255u;
  for (u32 j = 0; j < im->nbands; j++) {
    const k64_bsp_band_t *bd = &b->bands[im->first_band + j];
    k64_particles_t *p = (k64_particles_t *)(void *)(blk + nq * RECT_BYTES);
    // y half extent = w * sy / W must be h / 2 units = h half units: sy = cx * h / w
    k64_particles_set_scale(p, sx, (s32)(cx * (float)bd->h / (float)im->w * 65536.f));
    p->count = 1;
    p->flags = K64_PART_TEX | K64_PART_Z | K64_PART_COLOR | K64_PART_K;
    p->tile = 0;
    p->tex_shift = 0;
    p->tex_k = (u32)im->w << 12;
    k64_particle_t *q = &p->p[0];
    q->x = xs;
    q->y = (s16)(ts - 2 * (s32)bd->y0 - (s32)bd->h);
    q->z = zs;
    q->size = im->w;
    *(u32 *)(void *)&q->r = rgba;
    q->s = q->t = 0;
    if (!nq) {
      k64_kgfx_rdp(l, b->rect_mode, b->spr_mode_n * sizeof(u64));
      k64_kgfx_mtx(l, mtx);
    }
    u32 bi = im->first_band + j;
    if (bi != b->spr_band) {
      k64_kgfx_rdp(l, b->band_cmds + bi * K64_TEX_LOAD_CMDS, b->band_ncmds[bi] * sizeof(u64));
      b->spr_band = bi;
    }
    k64_kgfx_particles(l, p);
    nq++;
  }
  return nq;
}

// The view of kind k's frame seen from map direction (dx, dy) (eye to thing), facing `angle`.
static u32 kind_view(const k64_bsp_t *b, const k64_bsp_kind_t *k, u32 frame, float dx, float dy, u32 angle) {
  u32 rot = 0;
  if (k->nrot == 8) {
    // Doom: rotation 1 faces the viewer; each one 45 degrees further round the thing
    float a = k64_atan2f(dy, dx) - (float)angle * (K64_PI / 180.f) + K64_PI + K64_PI / 8.f;
    a *= 4.f / K64_PI;
    rot = (u32)(s32)k64_floorf(a) & 7;
  }
  return b->views[k->first_view + (frame % k->nframes) * k->nrot + rot];
}

void k64_bsp_things(k64_bsp_t *b, k64_kgfx_list_t *l, float yaw, u32 tic, const k64_bsp_actor_t *a, u32 n) {
  b->nthings_drawn = b->nquads = 0;
  if (!b->spr) return;
  b->spr_band = ~0u;
  b->spr_cur ^= 1;
  k64_vtx_t *vb = b->spr_vtx[b->spr_cur];
  k64_mtxfx_t *mtx = &b->spr_mtx[b->spr_cur * 2];
  // vertices relative to a whole-unit point at the eye (s16 range): viewproj * translate(o)
  float o[3] = { k64_floorf(b->eye.x), k64_floorf(b->eye.y), k64_floorf(b->eye.z) };
  k64_mat4_t m = b->vp;
  for (int r = 0; r < 4; r++) m.m[3][r] += b->vp.m[0][r] * o[0] + b->vp.m[1][r] * o[1] + b->vp.m[2][r] * o[2];
  bool rect = b->rect_vp != 0;
  float cx = 0.f;
  if (rect) {                                           // half map units in
    for (int c = 0; c < 3; c++)
      for (int r = 0; r < 4; r++) m.m[c][r] *= 0.5f;
    cx = (float)k64_kgfx_particles_scale(&m, b->rect_vp) / 65536.f;
  }
  k64_mtx_to_fixed(mtx, &m);
  k64_dcache_writeback(mtx, sizeof *mtx);
  float ex = b->eye.x, ey = -b->eye.z;                  // eye on the map
  float fx = k64_cosf(yaw), fy = k64_sinf(yaw);         // forward; right = (fy, -fx)
  u32 ncl = b->world.hdr->nsectors, nq = 0, nt = 0;
  for (u32 i = 0; i < b->spr->nthings; i++) {
    const k64_bsp_sthing_t *t = &b->sthings[i];
    if (t->flags & K64_BSP_HIDDEN) continue;
    const k64_bsp_leaf_t *lf = &b->leaves[t->leaf];
    u32 cl = lf->cluster;
    if (cl >= ncl || !(b->world.vis[cl] || (b->lod.hdr && b->lod.vis[cl]))) continue;
    float dx = (float)t->x - ex, dy = (float)t->y - ey;
    if (dx * fx + dy * fy < -64.f) continue;            // behind the eye
    const k64_bsp_kind_t *k = &b->kinds[t->kind];
    u32 v = kind_view(b, k, tic / (k->tics ? k->tics : 1), dx, dy, t->angle);
    const k64_bsp_image_t *im = &b->images[v & ~K64_BSP_VIEW_FLIP];
    const k64_bsp_sector_t *sec = &b->sectors[lf->sector];
    float top = (t->flags & K64_BSP_HANG) ? (float)sec->ceil : (float)sec->floor + (float)im->top;
    if (rect) nq = sprite_rects(b, l, (u8 *)vb, nq, mtx, v, t->x, t->y, top, fx, fy, o, b->light[sec->light], cx);
    else nq = sprite_quads(b, l, vb, nq, mtx, v, t->x, t->y, top, fx, fy, o, b->light[sec->light]);
    nt++;
  }
  for (u32 i = 0; i < n; i++) {
    const k64_bsp_actor_t *t = &a[i];
    float dx = t->x - ex, dy = t->y - ey;
    if (dx * fx + dy * fy < -64.f) continue;
    const k64_bsp_leaf_t *lf = &b->leaves[k64_bsp_leaf(b, t->x, t->y)];
    u32 cl = lf->cluster;
    if (cl >= ncl || !(b->world.vis[cl] || (b->lod.hdr && b->lod.vis[cl]))) continue;
    u32 v = kind_view(b, &b->kinds[t->kind], t->frame, dx, dy, t->angle);
    const k64_bsp_image_t *im = &b->images[v & ~K64_BSP_VIEW_FLIP];
    u8 c = b->light[(t->flags & K64_BSP_BRIGHT) ? 255 : b->sectors[lf->sector].light];
    if (rect) nq = sprite_rects(b, l, (u8 *)vb, nq, mtx, v, t->x, t->y, t->z + (float)im->top, fx, fy, o, c, cx);
    else nq = sprite_quads(b, l, vb, nq, mtx, v, t->x, t->y, t->z + (float)im->top, fx, fy, o, c);
    nt++;
  }
  k64_dcache_writeback(vb, nq * (rect ? RECT_BYTES : 4 * sizeof(k64_vtx_t)));
  b->nthings_drawn = (u16)nt;
  b->nquads = (u16)nq;
}

void k64_bsp_overlay(k64_bsp_t *b, k64_kgfx_list_t *l, u32 kind, u32 frame, float x, float y, u32 w, u32 h, u8 shade) {
  if (!b->spr) return;
  const k64_bsp_kind_t *k = &b->kinds[kind];
  u32 v = b->views[k->first_view + (frame % k->nframes) * k->nrot];
  const k64_bsp_image_t *im = &b->images[v & ~K64_BSP_VIEW_FLIP];
  u32 nq = b->nquads;
  if (nq + im->nbands > b->max_quads) return;
  k64_vtx_t *vb = b->spr_vtx[b->spr_cur];
  k64_mtxfx_t *mtx = &b->spr_mtx[b->spr_cur * 2 + 1];
  k64_mat4_t m;
  k64_mat4_ortho(&m, 0.f, (float)w, (float)h, 0.f, -1.f, 1.f);   // pixels, y down
  k64_mtx_to_fixed(mtx, &m);
  k64_dcache_writeback(mtx, sizeof *mtx);
  k64_kgfx_rdp(l, b->ovl_mode, b->spr_mode_n * sizeof(u64));
  k64_kgfx_geommode(l, b->world.mode.tri_flags, K64_KGFX_LEVELS(1), 0);
  k64_kgfx_mtx(l, mtx);
  u8 c = (u8)((b->light[255] * shade) >> 8);
  s16 X1 = (s16)(x - (float)im->left), X2 = (s16)(X1 + im->w);
  s16 s0 = 0, s1 = (s16)(im->w << 5);
  if (v & K64_BSP_VIEW_FLIP) { s0 = s1; s1 = 0; }
  k64_vtx_t *first = vb + nq * 4;
  for (u32 j = 0; j < im->nbands; j++) {
    const k64_bsp_band_t *bd = &b->bands[im->first_band + j];
    s16 yt = (s16)(y - (float)im->top + (float)bd->y0), yb = (s16)(yt + bd->h);
    s16 th = (s16)(bd->h << 5);
    k64_vtx_t *q = vb + nq * 4;
    q[0] = (k64_vtx_t){ X1, yb, 0, 0, c, c, c, 255, s0, th };
    q[1] = (k64_vtx_t){ X2, yb, 0, 0, c, c, c, 255, s1, th };
    q[2] = (k64_vtx_t){ X2, yt, 0, 0, c, c, c, 255, s1, 0 };
    q[3] = (k64_vtx_t){ X1, yt, 0, 0, c, c, c, 255, s0, 0 };
    u32 bi = im->first_band + j;
    k64_kgfx_rdp(l, b->band_cmds + bi * K64_TEX_LOAD_CMDS, b->band_ncmds[bi] * sizeof(u64));
    k64_kgfx_vtx(l, q, 4, 0);
    k64_kgfx_tri2(l, 0, 1, 2, 0, 2, 3);
    nq++;
  }
  k64_dcache_writeback(first, (nq - b->nquads) * 4 * sizeof(k64_vtx_t));
  b->nquads = (u16)nq;
}

// ---- blockmap queries

// New query number; every line tested in it gets stamped so it is seen once.
static u16 new_query(k64_bsp_t *b) {
  if (++b->query == 0) {
    for (u32 i = 0; i < b->hdr->nlines; i++) b->stamp[i] = 0;
    b->query = 1;
  }
  return b->query;
}

// Calls fn on every line in the blockmap cells overlapping the box, once each.
typedef void (*line_fn)(k64_bsp_t *b, const k64_bsp_line_t *l, void *ctx);
static void lines_in_box(k64_bsp_t *b, float x0, float y0, float x1, float y1, line_fn fn, void *ctx) {
  u16 q = new_query(b);
  if (!b->bmap) {
    for (u32 i = 0; i < b->hdr->nlines; i++) fn(b, &b->lines[i], ctx);
    return;
  }
  const s16 *bm = b->bmap;
  int ox = bm[0], oy = bm[1], cols = bm[2], rows = bm[3];
  int cx0 = ((int)x0 - ox) >> 7, cy0 = ((int)y0 - oy) >> 7;
  int cx1 = ((int)x1 - ox) >> 7, cy1 = ((int)y1 - oy) >> 7;
  if (cx0 < 0) cx0 = 0;
  if (cy0 < 0) cy0 = 0;
  if (cx1 >= cols) cx1 = cols - 1;
  if (cy1 >= rows) cy1 = rows - 1;
  for (int cy = cy0; cy <= cy1; cy++)
    for (int cx = cx0; cx <= cx1; cx++) {
      const u16 *list = (const u16 *)bm + (u16)bm[4 + cy * cols + cx];
      for (list++; *list != 0xFFFF; list++) {     // skips the leading 0 of every list
        u32 li = *list;
        if (li >= b->hdr->nlines || b->stamp[li] == q) continue;
        b->stamp[li] = q;
        fn(b, &b->lines[li], ctx);
      }
    }
}

// ---- movement

typedef struct {
  float x, y, z;
  const k64_bsp_body_t *body;
  float floor, ceil;
  bool pushed, blocked;
} move_ctx_t;

static bool line_blocks(const k64_bsp_t *b, const k64_bsp_line_t *l, float z, const k64_bsp_body_t *body,
                        float *bottom, float *top) {
  if (l->back < 0 || l->front < 0) return true;
  const k64_bsp_sector_t *f = &b->sectors[l->front], *k = &b->sectors[l->back];
  float lo = f->floor > k->floor ? f->floor : k->floor;
  float hi = f->ceil < k->ceil ? f->ceil : k->ceil;
  *bottom = lo;
  *top = hi;
  if (l->flags & K64_BSP_LINE_BLOCKING) return true;
  return hi - lo < body->height || lo - z > body->step || hi - z < body->height;
}

// Closest point of the segment a-b to (x, y).
static void closest(const k64_bsp_vert_t *a, const k64_bsp_vert_t *c, float x, float y, float *px, float *py) {
  float ex = (float)(c->x - a->x), ey = (float)(c->y - a->y);
  float t = ((x - a->x) * ex + (y - a->y) * ey) / (ex * ex + ey * ey + 1e-6f);
  if (t < 0.f) t = 0.f;
  if (t > 1.f) t = 1.f;
  *px = a->x + ex * t;
  *py = a->y + ey * t;
}

static void push_line(k64_bsp_t *b, const k64_bsp_line_t *l, void *vctx) {
  move_ctx_t *m = vctx;
  const k64_bsp_vert_t *a = &b->verts[l->v1], *c = &b->verts[l->v2];
  float r = m->body->radius, px, py;
  closest(a, c, m->x, m->y, &px, &py);
  float ex = m->x - px, ey = m->y - py, d2 = ex * ex + ey * ey;
  if (d2 >= r * r) return;
  float bottom, top;
  if (!line_blocks(b, l, m->z, m->body, &bottom, &top)) {
    if (bottom > m->floor) m->floor = bottom;
    if (top < m->ceil) m->ceil = top;
    return;
  }
  float d = k64_sqrtf(d2);
  if (d < 1e-3f) {                        // on the line: out along its normal, to the front
    float nx = (float)(c->y - a->y), ny = (float)-(c->x - a->x), nl = k64_sqrtf(nx * nx + ny * ny) + 1e-6f;
    ex = nx / nl;
    ey = ny / nl;
    d = 0.f;
  } else {
    ex /= d;
    ey /= d;
  }
  m->x += ex * (r - d + 0.01f);
  m->y += ey * (r - d + 0.01f);
  m->pushed = m->blocked = true;
}

void k64_bsp_move(k64_bsp_t *b, k64_vec3_t *pos, float dx, float dy, const k64_bsp_body_t *body,
                  k64_bsp_contact_t *out) {
  move_ctx_t m = { .x = pos->x, .y = pos->y, .z = pos->z, .body = body };
  float r = body->radius;
  float len = k64_sqrtf(dx * dx + dy * dy);
  int n = (int)(len / (r * 0.5f)) + 1;
  if (n > 32) n = 32;
  float sx = dx / (float)n, sy = dy / (float)n;
  for (int i = 0; i <= n; i++) {          // the last pass only measures the floor / ceiling
    if (i < n) {
      m.x += sx;
      m.y += sy;
    }
    for (int it = 0; it < 4; it++) {
      const k64_bsp_sector_t *s = k64_bsp_sector_at(b, m.x, m.y);
      m.floor = s->floor;
      m.ceil = s->ceil;
      m.pushed = false;
      lines_in_box(b, m.x - r, m.y - r, m.x + r, m.y + r, push_line, &m);
      if (!m.pushed) break;
    }
  }
  pos->x = m.x;
  pos->y = m.y;
  if (out) {
    out->floor = m.floor;
    out->ceil = m.ceil;
    out->sector = b->leaves[k64_bsp_leaf(b, m.x, m.y)].sector;
    out->blocked = m.blocked;
  }
}

// ---- sight

typedef struct { float x0, y0, x1, y1, z; bool hidden; } sight_ctx_t;

static float cross2(float ax, float ay, float bx, float by) { return ax * by - ay * bx; }

static void sight_line(k64_bsp_t *b, const k64_bsp_line_t *l, void *vctx) {
  sight_ctx_t *s = vctx;
  if (s->hidden) return;
  const k64_bsp_vert_t *a = &b->verts[l->v1], *c = &b->verts[l->v2];
  float dx = s->x1 - s->x0, dy = s->y1 - s->y0, ex = (float)(c->x - a->x), ey = (float)(c->y - a->y);
  float den = cross2(dx, dy, ex, ey);
  if (den == 0.f) return;
  float wx = a->x - s->x0, wy = a->y - s->y0;
  float t = cross2(wx, wy, ex, ey) / den, u = cross2(wx, wy, dx, dy) / den;
  if (t <= 0.f || t >= 1.f || u < 0.f || u > 1.f) return;
  if (l->back < 0 || l->front < 0) {
    s->hidden = true;
    return;
  }
  const k64_bsp_sector_t *f = &b->sectors[l->front], *k = &b->sectors[l->back];
  float lo = f->floor > k->floor ? f->floor : k->floor;
  float hi = f->ceil < k->ceil ? f->ceil : k->ceil;
  if (hi <= lo || s->z <= lo || s->z >= hi) s->hidden = true;
}

bool k64_bsp_sight(k64_bsp_t *b, float x0, float y0, float x1, float y1, float z) {
  sight_ctx_t s = { x0, y0, x1, y1, z, false };
  lines_in_box(b, x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 > x1 ? x0 : x1, y0 > y1 ? y0 : y1, sight_line, &s);
  return !s.hidden;
}

// ---- navigation


// The cell under map (x, y); -1 off the grid.
static s32 nav_cell(const k64_bsp_t *b, float x, float y) {
  const k64_bsp_nav_t *n = b->nav;
  float fx = (x - n->x) / n->cell, fy = (y - n->y) / n->cell;
  if (fx < 0.f || fy < 0.f || fx >= n->w || fy >= n->h) return -1;
  return (s32)fy * n->w + (s32)fx;
}

// The cell under (x, y) or, when that one fails `ok`, a neighbour that passes it.
static s32 nav_near(const k64_bsp_t *b, float x, float y, const u8 *map, u8 mask) {
  static const s8 dx[9] = { 0, 1, -1, 0, 0, 1, -1, 1, -1 }, dy[9] = { 0, 0, 0, 1, -1, 1, 1, -1, -1 };
  float c = b->nav->cell;
  for (u32 i = 0; i < 9; i++) {
    s32 k = nav_cell(b, x + dx[i] * c, y + dy[i] * c);
    if (k >= 0 && (map[k] & mask)) return k;
  }
  return -1;
}

// Step from cell k to cell k2 when one of them carries a door kind: the edge was baked with
// the door open, so look at what lies between the centres now (every 8 units: doors are at
// least that thick) and refuse a shut door this body cannot open.
static bool nav_door_ok(const k64_bsp_t *b, u32 k, u32 k2, u8 kind) {
  if (kind == 1) return true;                                     // opens by hand
  if (kind >= 2 && kind <= 4 && (b->keys & (1u << (kind - 2)))) return true;
  const k64_bsp_nav_t *n = b->nav;
  float c = n->cell;
  float ax = n->x + (float)(k % n->w) * c + c * 0.5f, ay = n->y + (float)(k / n->w) * c + c * 0.5f;
  float dx = ((float)(k2 % n->w) - (float)(k % n->w)) * 0.125f, dy = ((float)(k2 / n->w) - (float)(k / n->w)) * 0.125f;
  for (u32 i = 1; i < 8; i++) {
    const k64_bsp_sector_t *s = k64_bsp_sector_at(b, ax + dx * c * (float)i, ay + dy * c * (float)i);
    if (s->ceil - s->floor < 56) return false;
  }
  return true;
}

bool k64_bsp_flood(k64_bsp_t *b, float x, float y) {
  b->nav_start = -1;
  if (!b->nav) return false;
  s32 c = nav_near(b, x, y, b->nav_cells, K64_BSP_NAV_STAND);
  if (c < 0) return false;
  const u8 *cell = b->nav_cells;
  u8 *from = b->nav_from;
  u16 *q = b->nav_queue;
  u32 w = b->nav->w, n = w * b->nav->h;
  u32 *z = (u32 *)from;
  for (u32 i = 0; i < (n + 3) / 4; i++) z[i] = 0;
  from[c] = 0x80;
  q[0] = (u16)c;
  u32 head = 0, tail = 1;
  // the baker sets no step off the grid; k_ < n still keeps a wrong one (k - w below 0 wraps) inside the arrays
#define NAV_PUSH(k2, d) do { u32 k_ = (k2); \
    if (k_ < n && !from[k_] && tail - head < NAV_QUEUE) { \
      u8 da = (u8)((f & K64_BSP_NAV_DOOR) >> 4), db = (u8)((cell[k_] & K64_BSP_NAV_DOOR) >> 4); \
      u8 dk = da > db ? da : db; \
      if (!dk || nav_door_ok(b, k, k_, dk)) { from[k_] = (d); q[tail++ & (NAV_QUEUE - 1)] = (u16)k_; } \
    } } while (0)
  while (head != tail) {
    u32 k = q[head++ & (NAV_QUEUE - 1)];
    u8 f = cell[k];
    if (f & K64_BSP_NAV_E) NAV_PUSH(k + 1, K64_BSP_NAV_E);
    if (f & K64_BSP_NAV_W) NAV_PUSH(k - 1, K64_BSP_NAV_W);
    if (f & K64_BSP_NAV_N) NAV_PUSH(k + w, K64_BSP_NAV_N);
    if (f & K64_BSP_NAV_S) NAV_PUSH(k - w, K64_BSP_NAV_S);
  }
#undef NAV_PUSH
  b->nav_start = c;
  return true;
}

u32 k64_bsp_route(const k64_bsp_t *b, float tx, float ty, float *pts, u32 max) {
  if (b->nav_start < 0 || !max) return 0;
  // the target's cell; a neighbour only when nobody stands there (a thing against a wall),
  // not when it is a ledge the flood did not reach
  s32 c = nav_cell(b, tx, ty);
  if (c >= 0 && (b->nav_cells[c] & K64_BSP_NAV_STAND)) {
    if (!b->nav_from[c]) return 0;
  } else {
    c = nav_near(b, tx, ty, b->nav_from, 0xFF);
    if (c < 0) return 0;
    // and only when the target's floor is a step from that cell's (not up in a niche)
    const k64_bsp_nav_t *n = b->nav;
    float cx = n->x + (float)(c % n->w) * n->cell + n->cell * 0.5f, cy = n->y + (float)(c / n->w) * n->cell + n->cell * 0.5f;
    if (k64_bsp_sector_at(b, tx, ty)->floor - k64_bsp_sector_at(b, cx, cy)->floor > 24) return 0;
  }
  if (c == b->nav_start) {
    pts[0] = tx;
    pts[1] = ty;
    return 1;
  }
  // walk back to the start keeping the last `max` cells (the ones nearest the start)
  u16 ring[32];
  if (max > 32) max = 32;
  u32 w = b->nav->w, n = w * b->nav->h, len = 0;
  while (b->nav_from[c] != 0x80) {
    ring[len % max] = (u16)c;
    if (++len > n) return 0;
    switch (b->nav_from[c]) {
      case K64_BSP_NAV_E: c -= 1; break;
      case K64_BSP_NAV_W: c += 1; break;
      case K64_BSP_NAV_N: c -= (s32)w; break;
      default: c += (s32)w; break;
    }
  }
  u32 k = len < max ? len : max;
  float cs = b->nav->cell;
  for (u32 i = 0; i < k; i++) {
    u32 cc = ring[(len - 1 - i) % max];
    pts[2 * i] = b->nav->x + ((float)(cc % w) + 0.5f) * cs;
    pts[2 * i + 1] = b->nav->y + ((float)(cc / w) + 0.5f) * cs;
  }
  if (len <= max) {     // the last waypoint is the target itself
    pts[2 * (k - 1)] = tx;
    pts[2 * (k - 1) + 1] = ty;
  }
  return len;
}

// ---- movers

#define DOOR_SPEED 2
#define BLAZE_SPEED 8
#define LIFT_SPEED 4
#define DOOR_WAIT 150
#define LIFT_WAIT 105

// What a special does to a mover: open (and close after a wait), open and stay, close, close
// and open after a wait, lower a lift (and raise it after a wait).
enum { ACT_NONE, ACT_OPEN_CLOSE, ACT_OPEN, ACT_CLOSE, ACT_CLOSE_OPEN, ACT_LIFT };

static u32 action_of(u32 sp, s16 *speed) {
  *speed = DOOR_SPEED;
  switch (sp) {
  case 117: case 105: case 108: case 111: case 114:
    *speed = BLAZE_SPEED; return ACT_OPEN_CLOSE;
  case 1: case 26: case 27: case 28: case 4: case 29: case 63: case 90:
    return ACT_OPEN_CLOSE;
  case 118: case 106: case 109: case 112: case 115: case 99: case 133: case 134: case 135: case 136: case 137:
    *speed = BLAZE_SPEED; return ACT_OPEN;
  case 31: case 32: case 33: case 34: case 2: case 46: case 61: case 86: case 103:
    return ACT_OPEN;
  case 107: case 110: case 113: case 116:
    *speed = BLAZE_SPEED; return ACT_CLOSE;
  case 3: case 42: case 50: case 75:
    return ACT_CLOSE;
  case 16: case 76:
    return ACT_CLOSE_OPEN;
  case 120: case 121: case 122: case 123:
    *speed = BLAZE_SPEED; return ACT_LIFT;
  case 10: case 21: case 62: case 88:
    *speed = LIFT_SPEED; return ACT_LIFT;
  }
  return ACT_NONE;
}

// Manual doors work on the line's back sector; the rest on every sector with the tag.
// The key a locked door special needs (0: not locked).
static u32 key_of(u32 sp) {
  switch (sp) {
  case 26: case 32: case 99: case 133: return K64_BSP_KEY_BLUE;
  case 27: case 34: case 136: case 137: return K64_BSP_KEY_YELLOW;
  case 28: case 33: case 134: case 135: return K64_BSP_KEY_RED;
  }
  return 0;
}

static bool is_manual(u32 sp) { return sp == 1 || (sp >= 26 && sp <= 28) || (sp >= 31 && sp <= 34) || sp == 117 || sp == 118; }
// Walk-over specials (W1 / WR): fired by crossing the line, never pressed.
static bool is_walk(u32 sp) {
  switch (sp) {
  case 2: case 3: case 4: case 16: case 10: case 75: case 76: case 86: case 88: case 90: case 105: case 106: case 107:
  case 108: case 109: case 110: case 120: case 121:
    return true;
  }
  return false;
}
// One-shot specials (W1 / S1 / D1): cleared after their first use.
static bool is_once(u32 sp) {
  switch (sp) {
  case 2: case 3: case 4: case 16: case 10: case 29: case 50: case 103: case 21: case 31: case 32: case 33: case 34:
  case 118: case 108: case 109: case 110: case 111: case 112: case 113: case 121: case 122: case 133: case 135: case 137:
    return true;
  }
  return false;
}

static bool start(k64_bsp_t *b, u32 act, s16 speed, u32 sector, bool manual) {
  s32 mi = sector < b->hdr->nsectors ? b->mover_of[sector] : -1;
  if (mi < 0) return false;
  const k64_bsp_mover_t *m = &b->movers[mi];
  k64_bsp_motion_t *mo = &b->motion[mi];
  if (act == ACT_LIFT) {
    if (m->plane != K64_BSP_FLOOR || mo->state != K64_BSP_IDLE) return false;
    *mo = (k64_bsp_motion_t){ K64_BSP_DOWN, K64_BSP_UP, 0, speed };
    return true;
  }
  if (m->plane != K64_BSP_CEIL) return false;
  if (manual && mo->state != K64_BSP_IDLE && mo->state != K64_BSP_DOWN) {
    // pressing a manual door that is open or opening closes it again (not the stay-open ones)
    if (act != ACT_OPEN_CLOSE) return false;
    *mo = (k64_bsp_motion_t){ K64_BSP_DOWN, K64_BSP_IDLE, 0, speed };
    return true;
  }
  switch (act) {
  case ACT_OPEN_CLOSE: *mo = (k64_bsp_motion_t){ K64_BSP_UP, K64_BSP_DOWN, 0, speed }; break;
  case ACT_OPEN: *mo = (k64_bsp_motion_t){ K64_BSP_UP, K64_BSP_IDLE, 0, speed }; break;
  case ACT_CLOSE: *mo = (k64_bsp_motion_t){ K64_BSP_DOWN, K64_BSP_IDLE, 0, speed }; break;
  case ACT_CLOSE_OPEN: *mo = (k64_bsp_motion_t){ K64_BSP_DOWN, K64_BSP_UP, 0, speed }; break;
  default: return false;
  }
  return true;
}

static bool activate(k64_bsp_t *b, k64_bsp_line_t *l) {
  s16 speed;
  u32 act = action_of(l->special, &speed);
  if (act == ACT_NONE) return false;
  bool any = false;
  if (is_manual(l->special)) any = l->back >= 0 && start(b, act, speed, (u32)l->back, true);
  else if (l->tag)
    for (u32 s = 0; s < b->hdr->nsectors; s++)
      if (b->sectors[s].tag == l->tag) any |= start(b, act, speed, s, false);
  if (any && is_once(l->special)) l->special = 0;
  return any;
}

bool k64_bsp_trigger(k64_bsp_t *b, u32 special, u32 sector) {
  s16 speed;
  u32 act = action_of(special, &speed);
  return act != ACT_NONE && start(b, act, speed, sector, is_manual(special));
}

// One tic of light sector i (Doom's light thinkers); recolours its vertices when the level changes.
static void light_step(k64_bsp_t *b, u32 i) {
  const k64_bsp_light_t *L = &b->lights[i];
  k64_bsp_lstate_t *s = &b->lstate[i];
  s32 lv = s->level, lo = L->lo, hi = L->hi;
  switch (L->special) {
  case 1:                                 // flicker: off for a moment now and then
    if (--s->count > 0) return;
    if (lv == hi) { lv = lo; s->count = (s16)((rnd(b) & 7) + 1); }
    else { lv = hi; s->count = (s16)((rnd(b) & 64) + 1); }
    break;
  case 8:                                 // glow: down and up 8 a tic
    if (s->up) {
      lv += 8;
      if (lv >= hi) { lv -= 8; s->up = 0; }
    } else {
      lv -= 8;
      if (lv <= lo) { lv += 8; s->up = 1; }
    }
    break;
  case 17:                                // fire: a random dip every 4 tics
    if (--s->count > 0) return;
    {
      s32 amount = (s32)(rnd(b) & 3) * 16;
      lv = lv - amount < lo ? lo : hi - amount;
    }
    s->count = 4;
    break;
  default:                                // strobes: bright 5 tics, dark 15 (fast) or 35 (slow)
    if (--s->count > 0) return;
    if (lv == lo) { lv = hi; s->count = 5; }
    else { lv = lo; s->count = (L->special == 3 || L->special == 12) ? 35 : 15; }
    break;
  }
  if (lv < 0) lv = 0;
  if (lv > 255) lv = 255;
  if (lv == s->level) return;
  s->level = (u8)lv;
  b->sectors[L->sector].light = (u8)lv;   // things in the sector follow
  const u8 *curve = b->lights_hdr->curve;
  const s8 *d = b->vdelta + s->first_vert;
  for (u32 k = 0; k < s->nspans; k++) {
    const k64_bsp_vspan_t *v = &b->vspans[s->first_span + k];
    for (u32 j = 0; j < v->n; j++) {
      s32 l = lv + *d++;
      u8 c = curve[l < 0 ? 0 : l > 255 ? 255 : l];
      v->v[j].r = v->v[j].g = v->v[j].b = c;
    }
    k64_dcache_writeback(v->v, v->n * sizeof(k64_vtx_t));
  }
}

void k64_bsp_tick(k64_bsp_t *b, float x, float y) {
  b->tics++;
  for (u32 i = 0; i < b->nlights; i++) light_step(b, i);
  for (u32 i = 0; i < b->nanims; i++) {
    const k64_bsp_anim_t *a = &b->anims[i];
    u32 f = (a->phase + b->tics / (a->tics ? a->tics : 1)) % a->nframes, fi = b->anim_first[i] + f;
    if (f == b->anim_cur[i] || !b->anim_n[fi]) continue;
    b->anim_cur[i] = (u8)f;
    k64_world_mat_use(a->world ? &b->lod : &b->world, a->mat, b->anim_cmds + fi * K64_MODEL_MAT_RDP_WORDS, b->anim_n[fi]);
  }
  u32 here = (u32)k64_bsp_leaf(b, x, y);
  here = b->leaves[here].sector;
  for (u32 i = 0; i < b->hdr->nmovers; i++) {
    const k64_bsp_mover_t *m = &b->movers[i];
    k64_bsp_motion_t *mo = &b->motion[i];
    k64_bsp_sector_t *s = &b->sectors[m->sector];
    s16 *h = m->plane ? &s->ceil : &s->floor;
    switch (mo->state) {
    case K64_BSP_UP:
      *h += mo->speed;
      if (*h >= m->hi) {
        *h = m->hi;
        if (mo->after == K64_BSP_IDLE) mo->state = K64_BSP_IDLE;
        else {
          mo->state = K64_BSP_WAIT;
          mo->timer = m->plane ? DOOR_WAIT : LIFT_WAIT;
        }
      }
      break;
    case K64_BSP_DOWN: {
      s16 floor = m->plane ? s->floor : m->lo;
      if (m->plane && here == m->sector) {          // something under the door: back up
        mo->state = K64_BSP_UP;
        mo->after = K64_BSP_DOWN;
        break;
      }
      *h -= mo->speed;
      if (*h <= floor) {
        *h = floor;
        if (mo->after == K64_BSP_IDLE) mo->state = K64_BSP_IDLE;
        else {
          mo->state = K64_BSP_WAIT;
          mo->timer = m->plane ? DOOR_WAIT : LIFT_WAIT;
        }
      }
      break;
    }
    case K64_BSP_WAIT:
      if (mo->timer && --mo->timer) break;
      // after the wait: the other way, then rest
      mo->state = *h >= m->hi ? K64_BSP_DOWN : K64_BSP_UP;
      mo->after = K64_BSP_IDLE;
      break;
    }
  }
}

typedef struct {
  float x0, y0, x1, y1, best;
  k64_bsp_line_t *hit;
  bool walk, any;
} use_ctx_t;

static void use_line(k64_bsp_t *b, const k64_bsp_line_t *l, void *vctx) {
  use_ctx_t *u = vctx;
  const k64_bsp_vert_t *a = &b->verts[l->v1], *c = &b->verts[l->v2];
  float dx = u->x1 - u->x0, dy = u->y1 - u->y0, ex = (float)(c->x - a->x), ey = (float)(c->y - a->y);
  float den = cross2(dx, dy, ex, ey);
  if (den == 0.f) return;
  float wx = a->x - u->x0, wy = a->y - u->y0;
  float t = cross2(wx, wy, ex, ey) / den, v = cross2(wx, wy, dx, dy) / den;
  if (t < 0.f || t > 1.f || v < 0.f || v > 1.f) return;
  k64_bsp_line_t *ln = &b->lines[l - b->lines];
  if (u->walk) {                          // every crossed walk-over special fires
    if (is_walk(ln->special)) u->any |= activate(b, ln);
    return;
  }
  if (t >= u->best) return;
  // the nearest line with a special, or one that stops the press (wall, closed opening)
  bool stop = l->back < 0 || l->front < 0;
  if (!stop) {
    const k64_bsp_sector_t *f = &b->sectors[l->front], *k = &b->sectors[l->back];
    float lo = f->floor > k->floor ? f->floor : k->floor;
    float hi = f->ceil < k->ceil ? f->ceil : k->ceil;
    stop = hi <= lo;
  }
  if (!stop && !l->special) return;
  u->best = t;
  // pressed from the front side only (Doom)
  u->hit = cross2(ex, ey, u->x0 - a->x, u->y0 - a->y) <= 0.f ? ln : 0;
}

bool k64_bsp_use(k64_bsp_t *b, float x, float y, float angle, float reach) {
  use_ctx_t u = { x, y, x + k64_cosf(angle) * reach, y + k64_sinf(angle) * reach, 2.f, 0, false, false };
  lines_in_box(b, x < u.x1 ? x : u.x1, y < u.y1 ? y : u.y1, x > u.x1 ? x : u.x1, y > u.y1 ? y : u.y1, use_line, &u);
  b->locked = 0;
  if (!u.hit || !u.hit->special) return false;
  u32 k = key_of(u.hit->special);
  if (k && !(b->keys & k)) {
    b->locked = (u8)k;
    return false;
  }
  return !is_walk(u.hit->special) && activate(b, u.hit);
}

bool k64_bsp_cross(k64_bsp_t *b, float x0, float y0, float x1, float y1) {
  if (x0 == x1 && y0 == y1) return false;
  use_ctx_t u = { x0, y0, x1, y1, 2.f, 0, true, false };
  lines_in_box(b, x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 > x1 ? x0 : x1, y0 > y1 ? y0 : y1, use_line, &u);
  return u.any;
}
