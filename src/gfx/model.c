// kestrel64-sdk — baked skinned models (format: include/k64/model.h, baker: tools/k64model.py).
#include <k64/model.h>
#include <k64/mem.h>
#include <k64/tri.h>
#include <k64/cpu.h>
#include <k64/debug.h>
#include <k64/heap.h>

// k64_model_t.mrdp_n: words (bits 0-7), words before the modes (8-15), and these.
enum { MAT_SAME_LOAD = 1u << 16, MAT_SAME_MODES = 1u << 17, MAT_SHORT = 1u << 18 };
// One kgfx RDP command for a block piece of MAT_SHORT batches: <= 256 bytes and no SYNC_FULL (a
// block is a TMEM load or SYNC_PIPE, modes, combiner), so k64_kgfx_rdp's split / scan is not needed.
K64_INLINE void rdp_piece(k64_kgfx_list_t *l, const u64 *c, u32 words) {
  k64_kgfx_cmd(l, ((u32)K64_KGFX_OP_RDP << 24) | (words * sizeof(u64) - 1), K64_PHYS(c));
}

// k64_model_t.mdraw[lod]: the batches with triangles at that LOD, in order, as index (bits 0-15) |
// the AND of the MAT_SAME_* flags of every batch since the one drawn before it (the chain over the
// skipped ones). Rebuilt whenever the flags change (k64_model_set_matmode).
static void mat_draw_lists(k64_model_t *m) {
  if (!m->mdraw[0]) return;
  for (u32 d = 0; d < m->nlods; d++) {
    u32 n = 0, acc = MAT_SAME_LOAD | MAT_SAME_MODES;
    for (u32 i = 0; i < m->nmats; i++) {
      acc &= m->mrdp_n[i];
      if (m->mats[i].count[d] <= 1) continue;   // only its RET: no triangles at this LOD
      m->mdraw[d][n++] = i | acc;
      acc = MAT_SAME_LOAD | MAT_SAME_MODES;
    }
    m->mdraw_n[d] = n;
  }
}

// Per-model buffers: level lifetime (k64_mem_alloc), or the k64_malloc heap for models that
// come and go (k64_model_load_heap; a failed allocation is remembered and fails the load).
static void *model_alloc(k64_model_t *m, u32 size, u32 align) {
  if (!m->heap)
    return k64_mem_alloc(K64_ZONE_HEAP, size, align);
  void *p = k64_memalign(align, size ? size : 16);
  if (!p) m->heap = 2;
  return p;
}

_Static_assert(sizeof(k64_model_hdr_t) == 96, "model header layout");

static void rigid_bodies(k64_model_t *m);

// out = rotation part of a * b (3x3, the rest of out untouched), out distinct from a and b.
static void rot3_mul(k64_mat4_t *restrict out, const k64_mat4_t *restrict a,
                     const k64_mat4_t *restrict b) {
  for (int c = 0; c < 3; c++) {
    float b0 = b->m[c][0], b1 = b->m[c][1], b2 = b->m[c][2];
    for (int r = 0; r < 3; r++)
      out->m[c][r] = a->m[0][r] * b0 + a->m[1][r] * b1 + a->m[2][r] * b2;
  }
}

// out = a * b for affine matrices (bottom row 0 0 0 1), out distinct from a and b. No
// "+ 0" on the rotation columns: without fast-math GCC cannot drop it.
static void affine_mul(k64_mat4_t *restrict out, const k64_mat4_t *restrict a,
                       const k64_mat4_t *restrict b) {
  rot3_mul(out, a, b);
  float b0 = b->m[3][0], b1 = b->m[3][1], b2 = b->m[3][2];
  for (int r = 0; r < 3; r++)
    out->m[3][r] = a->m[0][r] * b0 + a->m[1][r] * b1 + a->m[2][r] * b2 + a->m[3][r];
  out->m[0][3] = out->m[1][3] = out->m[2][3] = 0.f;
  out->m[3][3] = 1.f;
}

// out = a * b for a full matrix a and an affine b.
static void mul_affine(k64_mat4_t *out, const k64_mat4_t *a, const k64_mat4_t *b) {
  for (int c = 0; c < 3; c++) {
    float b0 = b->m[c][0], b1 = b->m[c][1], b2 = b->m[c][2];
    for (int r = 0; r < 4; r++)
      out->m[c][r] = a->m[0][r] * b0 + a->m[1][r] * b1 + a->m[2][r] * b2;
  }
  float b0 = b->m[3][0], b1 = b->m[3][1], b2 = b->m[3][2];
  for (int r = 0; r < 4; r++)
    out->m[3][r] = a->m[0][r] * b0 + a->m[1][r] * b1 + a->m[2][r] * b2 + a->m[3][r];
}

// The 3x3 of a is a rotation times a uniform scale (within 1e-3).
static bool uniform3(const k64_mat4_t *a) {
  const float *x = a->m[0], *y = a->m[1], *z = a->m[2];
  float xx = x[0] * x[0] + x[1] * x[1] + x[2] * x[2], yy = y[0] * y[0] + y[1] * y[1] + y[2] * y[2];
  float zz = z[0] * z[0] + z[1] * z[1] + z[2] * z[2], e = 1e-3f * xx;
  float xy = x[0] * y[0] + x[1] * y[1] + x[2] * y[2], xz = x[0] * z[0] + x[1] * z[1] + x[2] * z[2];
  float yz = y[0] * z[0] + y[1] * z[1] + y[2] * z[2];
  return k64_fabsf(xx - yy) <= e && k64_fabsf(xx - zz) <= e && k64_fabsf(xy) <= e && k64_fabsf(xz) <= e &&
         k64_fabsf(yz) <= e;
}

// Bitwise equal (as words: no FPU compares).
static bool mat_same(const k64_mat4_t *a, const k64_mat4_t *b) {
  const u32 *x = (const u32*)a, *y = (const u32*)b;
  for (int i = 0; i < 16; i++)
    if (x[i] != y[i]) return false;
  return true;
}

// The light template of the last prepare (colours, ambient, normal decode; directions unrotated)
// and its inputs: rebuilt (integer divides, one square root per light) only when they change.
static struct {
  u32 gen, n;
  u8 amb[3];
  k64_kgfx_light_t l[K64_KGFX_LIGHTS];
  k64_vec3_t dir[K64_KGFX_LIGHTS];
  float ratio[K64_KGFX_LIGHTS];           // |dir[0]| / |dir[i]| (k64_kgfx_lights_dir_uni)
  k64_kgfx_lights_t tmpl;
} LC;

static u32 lights_gen(const k64_kgfx_light_t *lights, u32 n, u8 ar, u8 ag, u8 ab) {
  bool same = LC.gen && LC.n == n && LC.amb[0] == ar && LC.amb[1] == ag && LC.amb[2] == ab;
  for (u32 i = 0; same && i < n; i++) {
    const u32 *x = (const u32*)&lights[i], *y = (const u32*)&LC.l[i];
    same = x[0] == y[0] && x[1] == y[1] && x[2] == y[2] && lights[i].r == LC.l[i].r &&
           lights[i].g == LC.l[i].g && lights[i].b == LC.l[i].b;
  }
  if (same) return LC.gen;
  K64_ASSERT(n <= K64_KGFX_LIGHTS);
  k64_kgfx_lights_set(&LC.tmpl, lights, n, ar, ag, ab, NULL);
  LC.n = n, LC.amb[0] = ar, LC.amb[1] = ag, LC.amb[2] = ab;
  float l0 = 0;
  for (u32 i = 0; i < n; i++) {
    LC.l[i] = lights[i];
    LC.dir[i] = lights[i].dir;
    const k64_vec3_t *d = &lights[i].dir;
    float len = k64_sqrtf(d->x * d->x + d->y * d->y + d->z * d->z);
    if (i == 0) l0 = len;
    LC.ratio[i] = len > 0 ? l0 / len : 0;
  }
  if (n) LC.ratio[0] = l0;                // > 0: the uniform path may be used
  return ++LC.gen;
}

void k64_model_free(k64_model_t *m) {
  if (!m->heap)
    return;
  void *p[] = { m->mtex, m->mrdp, m->mrdp_n, m->mdraw[0], m->skin, m->skuse, m->joint, m->scratch, m->bones[0], m->bones[1],
                m->sfx[0], m->sfx[1], m->bblk,
                m->cmds[0][1], m->cmds[1][1], m->cmds[2][1], m->cmds[3][1],
                m->rcmds[0], m->rcmds[1], m->rcmds[2], m->rcmds[3],
                m->rbody[0], m->rbody[1], m->rbody[2], m->rbody[3] };
  for (u32 i = 0; i < sizeof(p) / sizeof(p[0]); i++)
    k64_free(p[i]);
  *m = (k64_model_t){ 0 };
}

bool k64_model_load_heap(k64_model_t *m, void *blob) {
  *m = (k64_model_t){ 0 };
  m->heap = 1;
  if (k64_model_load(m, blob) && m->heap == 1)
    return true;
  m->heap = 1;
  k64_model_free(m);
  return false;
}

bool k64_model_load(k64_model_t *m, void *blob) {
  u8 *b = blob;
  const k64_model_hdr_t *h = blob;
  // 'K6M2' fourcc; the blob itself must be 16-byte aligned.
  if (((u32)b & 15) || h->fourcc[0] != 'K' || h->fourcc[1] != '6' || h->fourcc[2] != 'M' ||
      (h->fourcc[3] != '2' && h->fourcc[3] != '3'))
    return false;
  m->hdr = h;
  m->parent = (const s8*)(b + h->off_parent);
  m->invbind = (const k64_mat4_t*)(b + h->off_invbind);
  m->root = (const k64_mat4_t*)(b + h->off_root);
  m->vb = b + h->off_vb;
  m->anim = (const s16*)(b + h->off_anim);
  if (h->off_clips) {
    const k64_model_clips_t *c = (const k64_model_clips_t*)(b + h->off_clips);
    m->nclips = c->nclips;
    m->clips = c->clip;
    m->jhash = (const u32*)(b + c->off_jhash);
    if (!m->nclips)
      return false;
  } else {                                // older blob: the header's frames are the one clip
    m->clip0 = (k64_model_clip_t){ 0, 0, h->nframes };
    m->nclips = 1;
    m->clips = &m->clip0;
    m->jhash = 0;
  }
  m->nmats = 0;
  m->rigid = 0;
  for (u32 d = 0; d < K64_MODEL_LODS; d++)
    m->mdraw[d] = 0, m->mdraw_n[d] = 0, m->rcmds[d] = m->rbody[d] = 0, m->rwarm[d] = 0;
  if (h->fourcc[3] == '3') {              // 'K6M3': material table instead of one atlas texture
    const k64_model_mats_t *mt = (const k64_model_mats_t*)(b + h->off_tex);
    if (!mt->nmats || mt->nmats > K64_MODEL_MAT_MAX)
      return false;
    m->mats = mt->mat;
    m->mtex = model_alloc(m, mt->nmats * sizeof(k64_tex_t), 16);
    m->mrdp = model_alloc(m, mt->nmats * K64_MODEL_MAT_RDP_WORDS * sizeof(u64), 16);
    m->mrdp_n = model_alloc(m, mt->nmats * sizeof(u32), 4);
    if (m->heap == 2) return false;       // heap exhausted: k64_model_load_heap frees what was reserved
    for (u32 i = 0; i < mt->nmats; i++) {
      m->mtex[i] = (k64_tex_t){ 0 };
      if ((mt->mat[i].flags & (K64_MODEL_MAT_TEXTURED | K64_MODEL_MAT_EXTERN)) == K64_MODEL_MAT_TEXTURED
          && !k64_tex_from_blob(&m->mtex[i], b + mt->mat[i].off_tex))
        return false;
    }
    m->nmats = mt->nmats;
    m->tex = m->mtex[0];
    k64_model_set_matmode(m, 0);
  } else if (!k64_tex_from_blob(&m->tex, b + h->off_tex))
    return false;
  m->skin = model_alloc(m, h->njoints * sizeof(k64_mat4_t), 16);
  m->joint = model_alloc(m, h->njoints * sizeof(k64_mat4_t), 16);
  // Joints whose skin some virtual bone reads: the others (helpers, tips, attach points) only
  // need their joint matrix. A one-joint model always uses its skin.
  m->skuse = model_alloc(m, h->njoints, 4);
  if (m->heap == 2) return false;
  for (u32 j = 0; j < h->njoints; j++) m->skuse[j] = h->njoints == 1;
  {
    const u8 *v = (const u8*)(b + h->off_vb);
    for (u32 i = 0; i < h->nvb; i++, v += 4) {
      if (v[0] < h->njoints) m->skuse[v[0]] = 1;
      if (v[2] < 4 && v[1] < h->njoints) m->skuse[v[1]] = 1;
    }
  }
  m->skgen = 0;
  m->scratch = model_alloc(m, 2 * h->njoints * sizeof(k64_mat4_t), 16);
  if (m->heap == 2) return false;
  m->pose_gen = 1, m->a_gen = 0;          // nothing cached yet
  m->pkey[0] = m->pkey[1] = 0, m->pu = 0;
  m->stamp = 1, m->lstamp[0] = m->lstamp[1] = 0;
  m->lgen = m->lcol[0] = m->lcol[1] = 0;
  const k64_model_lod_t *lod = (const k64_model_lod_t*)(b + h->off_lods);
  m->nlods = h->nlods;
  if (m->nlods < 1 || m->nlods > K64_MODEL_LODS)
    return false;
  if (m->nmats) {
    u32 *d = model_alloc(m, m->nlods * m->nmats * sizeof(u32), 4);
    if (!d) return false;
    for (u32 k = 0; k < m->nlods; k++) m->mdraw[k] = d + k * m->nmats;
    mat_draw_lists(m);
  }
  // Two bone sets, so one can be filled while the RSP reads the other.
  for (u32 k = 0; k < 2; k++)
    m->bones[k] = model_alloc(m, h->nvb * sizeof(k64_kgfx_mtxlights_t), 16);
  if (m->heap == 2) return false;
  m->bpend = 0, m->bsmax = 0.f;
  m->sfx[0] = m->sfx[1] = 0, m->bblk = 0;
  if (h->njoints > 1) {
    // The RSP writes the matrices and light directions of the bone blocks: no dirty D$ line
    // may cover them (the CPU writes only the colours, and writes them back).
    for (u32 k = 0; k < 2; k++) {
      m->sfx[k] = model_alloc(m, h->nvb * sizeof(k64_mtxfx_t), 16);
      k64_dcache_writeback_invalidate(m->bones[k], h->nvb * sizeof(k64_kgfx_mtxlights_t));
    }
    m->bblk = model_alloc(m, 2 * sizeof(k64_kgfx_bones_t), 16);
    if (m->heap == 2) return false;
    m->sgen[0] = m->sgen[1] = 0;
  }
  for (u32 d = 0; d < m->nlods; d++, lod++) {
    u32 n = lod->ncmds;
    m->cmds[d][0] = (u64*)(b + lod->off_cmds);
    m->cmds[d][1] = model_alloc(m, n * sizeof(u64), 16);
    if (m->heap == 2) return false;
    for (u32 i = 0; i < n; i++)
      m->cmds[d][1][i] = m->cmds[d][0][i];
    // The baked commands carry indices / offsets in their low word: turn them into addresses,
    // each list with its own matrices and light blocks.
    // Command words hold offsets; make them physical addresses (bone/light blocks, vertex data).
    u32 verts = K64_PHYS(b + lod->off_verts);
    for (u32 k = 0; k < 2; k++) {
      u32 bones = K64_PHYS(m->bones[k]);
      u32 *w = (u32*)m->cmds[d][k];
      for (u32 i = 0; i < n; i++, w += 2) {
        switch (w[0] >> 24) {
        case K64_KGFX_OP_MTX:   w[1] = bones + w[1] * sizeof(k64_kgfx_mtxlights_t); break;
        case K64_KGFX_OP_LIGHT:
          w[1] = bones + w[1] * sizeof(k64_kgfx_mtxlights_t) + offsetof(k64_kgfx_mtxlights_t, lights);
          break;
        case K64_KGFX_OP_VTX:   w[1] += verts; break;
        }
      }
    }
    // The RSP reads these lists from RDRAM.
    k64_dcache_writeback(m->cmds[d][1], n * sizeof(u64));
  }
  m->cur = 1;                             // the first prepare fills set 0
  k64_dcache_writeback(blob, h->off_tex);
  return true;
}

void k64_model_matmode_default(k64_model_matmode_t *d) {
  const u64 common = K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR;
  d->om = K64_OM_1C_OPAQUE | common;
  d->cc_tex = K64_CC_TEX_SHADE;
  d->cc_flat = K64_CC_SHADE;
  d->om_mip = K64_OM_2C_MIP | K64_OM_ZBUF;
  d->cc_mip = K64_CC_2C_MIP_SHADE;
  d->tri_flags = K64_TRI_SHADE | K64_TRI_Z | K64_TRI_TEX;
  d->cull = K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING;
}

// Equal RDP words, compared from the last (the first is often a SYNC_PIPE every block shares).
static inline bool words_eq(const u64 *a, const u64 *b, u32 n) {
  while (n--) if (a[n] != b[n]) return false;
  return true;
}

// Block = [SYNC_PIPE + TMEM load, or SYNC_PIPE alone] [other modes] [combiner]. The load starts
// with its own SYNC_PIPE: earlier batches' triangles may still be in the pipe.
u32 k64_model_mat_block(u64 *c, const k64_model_matmode_t *md, const k64_tex_t *t, u32 matflags) {
  u32 n = 0;
  u64 om = md->om, cc = md->cc_flat;
  if ((matflags & K64_MODEL_MAT_TEXTURED) && t && t->pixels) {   // external, not bound yet: no load
    u32 wrap = (matflags & K64_MODEL_MAT_WRAP) ? K64_TEX_WRAP : K64_TEX_CLAMP;
    n += k64_tex_load_cmds(c + n, 0, 0, t, wrap, wrap);
    bool mip = k64_tex_levels(t) > 1;
    om = (mip ? md->om_mip : md->om) | k64_tex_tlut_mode(t);
    cc = mip ? md->cc_mip : md->cc_tex;
    if (t->flags & K64_TEX_ALPHA) {                              // cutout
      om |= K64_OM_ALPHA_COMPARE;
      // AA modes (ALPHA_CVG_SEL) hand the compare the coverage, not the texel alpha: tex-edge
      if (om & K64_OM_ALPHA_CVG_SEL) om |= K64_OM_CVG_X_ALPHA;
    }
  } else {
    c[n++] = k64_rdpc_sync_pipe();
  }
  u32 pre = n;
  if (om & K64_OM_ALPHA_COMPARE) c[n++] = k64_rdpc_blend_color(0x80);   // threshold
  c[n++] = k64_rdpc_other_modes(om);
  c[n++] = k64_rdpc_combine(cc);
  K64_ASSERT(n <= K64_MODEL_MAT_RDP_WORDS);   // the block must fit its slot (mip textures load more)
  k64_dcache_writeback(c, n * sizeof(u64));
  return n | pre << 8 | (n * sizeof(u64) <= 256 ? MAT_SHORT : 0);
}

K64_INLINE void block_send(k64_kgfx_list_t *l, const k64_model_matmode_t *md, const u64 *c, u32 info,
                           u32 matflags, const k64_tex_t *t, k64_model_batchstate_t *s) {
  u32 n = info & 0xFF, pre = (info >> 8) & 0xFF;
  bool same_load = s->load == c || (s->load && s->nload == pre && words_eq(s->load, c, pre));
  bool same_modes = s->modes == c + pre || (s->modes && s->nmodes == n - pre && words_eq(s->modes, c + pre, n - pre));
  if (!same_load) {
    if (info & MAT_SHORT) rdp_piece(l, c, n);
    else k64_kgfx_rdp(l, c, n * sizeof(u64));
  } else if (!same_modes) {   // same texture, other modes: the load's SYNC_PIPE, then the modes
    rdp_piece(l, c, 1);
    rdp_piece(l, c + pre, n - pre);
  }
  s->load = c; s->nload = pre; s->modes = c + pre; s->nmodes = n - pre;
  bool tex = (matflags & K64_MODEL_MAT_TEXTURED) != 0;
  u32 tri = tex ? md->tri_flags : md->tri_flags & ~(u32)K64_TRI_TEX;
  u32 tile = tex ? K64_KGFX_LEVELS(t ? k64_tex_levels(t) : 1) : 0;
  if (tri != s->tri || tile != s->tile || md->cull != s->cull) k64_kgfx_geommode(l, tri, tile, md->cull);
  s->tri = tri; s->tile = tile; s->cull = md->cull;
}

void k64_model_block_draw(k64_kgfx_list_t *l, const k64_model_matmode_t *md, const u64 *c, u32 info,
                          u32 matflags, const k64_tex_t *t, k64_model_batchstate_t *s) {
  block_send(l, md, c, info, matflags, t, s);
}

void k64_model_set_matmode(k64_model_t *m, const k64_model_matmode_t *mode) {
  if (mode) m->mode = *mode;
  else k64_model_matmode_default(&m->mode);
  const k64_model_matmode_t *md = &m->mode;
  for (u32 i = 0; i < m->nmats; i++) {
    u64 *c = m->mrdp + i * K64_MODEL_MAT_RDP_WORDS;
    const k64_model_mat_t *mt = &m->mats[i];
    const k64_tex_t *t = &m->mtex[i];
    // Same load / same modes as the batch before: k64_model_draw_mats leaves them out when that
    // batch was the last one drawn (or every batch in between was empty and the same too).
    u32 flags = k64_model_mat_block(c, md, t, mt->flags), n = flags & 0xFF, pre = (flags >> 8) & 0xFF;
    if (i) {
      const u64 *p = c - K64_MODEL_MAT_RDP_WORDS;
      u32 pn = m->mrdp_n[i - 1] & 0xFF, ppre = (m->mrdp_n[i - 1] >> 8) & 0xFF;
      if (ppre == pre && !__builtin_memcmp(p, c, pre * sizeof(u64))) flags |= MAT_SAME_LOAD;
      if (pn - ppre == n - pre && !__builtin_memcmp(p + ppre, c + pre, (n - pre) * sizeof(u64))) flags |= MAT_SAME_MODES;
    }
    m->mrdp_n[i] = flags;
  }
  mat_draw_lists(m);
  if (m->rigid) rigid_bodies(m);          // the instancing lists carry the old blocks
}

void k64_model_bind_tex(k64_model_t *m, u32 i, const k64_tex_t *t) {
  m->mtex[i] = *t;
  const k64_model_matmode_t md = m->mode;
  // rebuild the RDP blocks (all of them: cheap, and keeps one code path)
  k64_model_set_matmode(m, &md);
}

void k64_model_draw_mats(k64_kgfx_list_t *l, const k64_model_t *m, u32 lod) {
  if (lod >= m->nlods) lod = m->nlods - 1;
  // Only the batches with triangles at this LOD (mdraw); one whose load / modes / geometry mode
  // match the last batch drawn sends only what changes (MAT_SAME_* chain over the gap).
  bool first = true;
  u32 g_tri = 0, g_tile = 0;
  const u32 *dl = m->mdraw[lod];
  for (u32 j = 0, nd = m->mdraw_n[lod]; j < nd; j++) {
    u32 e = dl[j], i = e & 0xFFFF;
    const k64_model_mat_t *mt = &m->mats[i];
    u32 f = m->mrdp_n[i];
    bool same_load = (e & MAT_SAME_LOAD) != 0, same_modes = (e & MAT_SAME_MODES) != 0;
    const u64 *c = m->mrdp + i * K64_MODEL_MAT_RDP_WORDS;
    u32 n = f & 0xFF, pre = (f >> 8) & 0xFF;
    if (f & MAT_SHORT) {
      if (first || !same_load) rdp_piece(l, c, n);
      else if (!same_modes) {   // same texture, other modes: the load's SYNC_PIPE, then the modes
        rdp_piece(l, c, 1);
        rdp_piece(l, c + pre, n - pre);
      }
    } else if (first || !same_load) k64_kgfx_rdp(l, c, n * sizeof(u64));
    else if (!same_modes) {
      k64_kgfx_rdp(l, c, sizeof(u64));
      k64_kgfx_rdp(l, c + pre, (n - pre) * sizeof(u64));
    }
    bool tex = (mt->flags & K64_MODEL_MAT_TEXTURED) != 0;
    u32 tri = tex ? m->mode.tri_flags : m->mode.tri_flags & ~(u32)K64_TRI_TEX;
    u32 tile = tex ? K64_KGFX_LEVELS(k64_tex_levels(&m->mtex[i])) : 0;
    if (first || tri != g_tri || tile != g_tile) k64_kgfx_geommode(l, tri, tile, m->mode.cull);
    g_tri = tri; g_tile = tile;
    k64_model_bones(l, m);      // after the geometry mode: the cold overlay is in
    k64_kgfx_call(l, m->cmds[lod][m->cur] + mt->first[lod]);
    first = false;
  }
}

void k64_model_draw_geom(k64_kgfx_list_t *l, const k64_model_t *m, u32 lod) {
  if (lod >= m->nlods) lod = m->nlods - 1;
  const u32 *dl = m->mdraw[lod];
  for (u32 j = 0, nd = m->mdraw_n[lod]; j < nd; j++) {
    k64_model_bones(l, m);
    k64_kgfx_call(l, m->cmds[lod][m->cur] + m->mats[dl[j] & 0xFFFF].first[lod]);
  }
}

void k64_model_draw_batch(k64_kgfx_list_t *l, const k64_model_t *m, u32 lod, u32 i, k64_model_batchstate_t *s) {
  if (lod >= m->nlods) lod = m->nlods - 1;
  const k64_model_mat_t *mt = &m->mats[i];
  block_send(l, &m->mode, m->mrdp + i * K64_MODEL_MAT_RDP_WORDS, m->mrdp_n[i], mt->flags, &m->mtex[i], s);
  k64_model_bones(l, m);
  k64_kgfx_call(l, m->cmds[lod][m->cur] + mt->first[lod]);
}

u32 k64_model_hash(const char *name) {
  u32 h = 2166136261u;
  for (; *name; name++)
    h = (h ^ (u8)*name) * 16777619u;
  return h;
}

int k64_model_clip_find(const k64_model_t *m, const char *name) {
  u32 h = k64_model_hash(name);
  for (u32 i = 0; i < m->nclips; i++)
    if (m->clips[i].name_hash == h)
      return (int)i;
  return -1;
}

int k64_model_joint_find(const k64_model_t *m, const char *name) {
  if (!m->jhash)
    return -1;
  u32 h = k64_model_hash(name);
  for (u32 j = 0; j < m->hdr->njoints; j++)
    if (m->jhash[j] == h)
      return (int)j;
  return -1;
}

// Locates the two keys around `frame` of a clip: key pointers (njoints * 8 s16 each) and the
// fraction between them. The clip loops, so the key after the last one is the first.
// Returns whether the two keys straddle the loop's wrap (key1 is the first frame).
static float clip_keys(const k64_model_t *m, u32 clip, float frame, const s16 **k0, const s16 **k1, bool *wrap) {
  if (clip >= m->nclips) clip = 0;
  const k64_model_clip_t *c = &m->clips[clip];
  u32 nj = m->hdr->njoints, nf = c->nframes ? c->nframes : 1;   // 0 frames: no divide by zero
  // Integer frame, wrapped into the loop; u is the fraction used for interpolation.
  s32 frame0 = k64_floori(frame);
  float u = frame - (float)frame0;
  frame0 %= (s32)nf;
  if (frame0 < 0) frame0 += (s32)nf;
  u32 frame1 = (u32)frame0 + 1 == nf ? 0 : (u32)frame0 + 1;
  *wrap = frame1 == 0;
  *k0 = m->anim + (c->first_frame + (u32)frame0) * nj * 8;
  *k1 = m->anim + (c->first_frame + frame1) * nj * 8;
  return u;
}

// Interpolates one joint's keys: q = (x y z w) in Q15 units, not normalised (pose_joint
// normalises, so the 1/32767 scale is never applied); t in model units, tu = u * tscale and
// ts = tscale precomputed per pose.
K64_INLINE void key_lerp(const s16 *key0, const s16 *key1, float u, float ts, float tu, bool wrap,
                                float *q, float *t) {
  // nlerp. The baker keeps consecutive frames on one hemisphere, so only the pair across the
  // loop's wrap (a loop that is not seamless) can need the sign flip.
  if (wrap && key0[0] * key1[0] + key0[1] * key1[1] + key0[2] * key1[2] + key0[3] * key1[3] < 0) {
    q[0] = key0[0] - (float)(key1[0] + key0[0]) * u; q[1] = key0[1] - (float)(key1[1] + key0[1]) * u;
    q[2] = key0[2] - (float)(key1[2] + key0[2]) * u; q[3] = key0[3] - (float)(key1[3] + key0[3]) * u;
  } else {
    q[0] = key0[0] + (float)(key1[0] - key0[0]) * u; q[1] = key0[1] + (float)(key1[1] - key0[1]) * u;
    q[2] = key0[2] + (float)(key1[2] - key0[2]) * u; q[3] = key0[3] + (float)(key1[3] - key0[3]) * u;
  }
  // Translation channels are stored scaled by tscale: undo it here.
  t[0] = key0[4] * ts + (float)(key1[4] - key0[4]) * tu;
  t[1] = key0[5] * ts + (float)(key1[5] - key0[5]) * tu;
  t[2] = key0[6] * ts + (float)(key1[6] - key0[6]) * tu;
}

// Builds joint j's model-space matrix from its local rotation q / translation t: parent x
// [R(q) | t], written straight from the quaternion terms (12 products for R instead of a
// local matrix and a general product's loads). The skin (x inverse bind) is left to the draw
// path (skin_update), which builds only the joints a vertex reads.
K64_INLINE void pose_joint(k64_model_t *m, u32 j, const float *q, const float *t) {
  float x = q[0], y = q[1], z = q[2], w = q[3];
  // s = 2 / |q|^2 normalises the lerped quaternion; a zero quaternion gives the identity rotation.
  float len2 = x * x + y * y + z * z + w * w;
  float s = len2 > 0 ? 2.f / len2 : 0;
  float xs = x * s, ys = y * s, zs = z * s;
  float xx = x * xs, yy = y * ys, zz = z * zs, xy = x * ys, xz = x * zs, yz = y * zs;
  float wx = w * xs, wy = w * ys, wz = w * zs;
  // R columns (m[c][0..2] = column c, as k64_mat4_t stores them).
  float r00 = 1 - (yy + zz), r01 = xy + wz, r02 = xz - wy;
  float r10 = xy - wz, r11 = 1 - (xx + zz), r12 = yz + wx;
  float r20 = xz + wy, r21 = yz - wx, r22 = 1 - (xx + yy);
  // Parents come first in the table: compose the local pose down the tree.
  s32 parent = m->parent[j];
  const k64_mat4_t *restrict p = parent < 0 ? m->root : &m->joint[parent];
  k64_mat4_t *restrict o = &m->joint[j];
#pragma GCC unroll 3
  for (int r = 0; r < 3; r++) {
    float p0 = p->m[0][r], p1 = p->m[1][r], p2 = p->m[2][r];
    o->m[0][r] = p0 * r00 + p1 * r01 + p2 * r02;
    o->m[1][r] = p0 * r10 + p1 * r11 + p2 * r12;
    o->m[2][r] = p0 * r20 + p1 * r21 + p2 * r22;
    o->m[3][r] = p0 * t[0] + p1 * t[1] + p2 * t[2] + p->m[3][r];
  }
  o->m[0][3] = o->m[1][3] = o->m[2][3] = 0.f;
  o->m[3][3] = 1.f;
}

// skin = joint x inverse bind for the joints some virtual bone reads, once per pose.
static void skin_update(k64_model_t *m) {
  if (m->skgen == m->pose_gen) return;
  m->skgen = m->pose_gen;
  u32 nj = m->hdr->njoints;
  for (u32 j = 0; j < nj; j++)
    if (m->skuse[j]) affine_mul(&m->skin[j], &m->joint[j], &m->invbind[j]);
}

void k64_model_pose_clip(k64_model_t *m, u32 clip, float frame) {
  u32 nj = m->hdr->njoints;
  const s16 *key0, *key1;
  bool wrap;
  float u = clip_keys(m, clip, frame, &key0, &key1, &wrap);
  // Same keys and blend factor as the pose in place (a static prop, a tick without a new frame):
  // nothing changes, and the prepare caches stay valid.
  union { float f; u32 w; } uw = { u };
  if (key0 == m->pkey[0] && key1 == m->pkey[1] && uw.w == m->pu) return;
  m->pkey[0] = key0, m->pkey[1] = key1, m->pu = uw.w;
  m->pose_gen++;
  m->psrc = 0;
  float ts = m->hdr->tscale, tu = u * ts;
  for (u32 j = 0; j < nj; j++, key0 += 8, key1 += 8) {
    float q[4], t[3];
    key_lerp(key0, key1, u, ts, tu, wrap, q, t);
    pose_joint(m, j, q, t);
  }
}

void k64_model_pose(k64_model_t *m, float frame) { k64_model_pose_clip(m, 0, frame); }

void k64_model_pose_copy(k64_model_t *dst, const k64_model_t *src) {
  K64_ASSERT(dst->hdr->njoints == src->hdr->njoints && dst->hdr->nvb == src->hdr->nvb);
  __builtin_memcpy(dst->joint, src->joint, dst->hdr->njoints * sizeof(k64_mat4_t));
  dst->pose_gen++;
  dst->pkey[0] = dst->pkey[1] = 0;
  dst->psrc = src, dst->psrc_gen = src->pose_gen;
}

void k64_model_pose_blend(k64_model_t *m, u32 clip_a, float frame_a, u32 clip_b, float frame_b, float w) {
  // A full weight is one clip's pose (qa x 0 + qb x 1 is qb, and the sign does not change the
  // normalised rotation): interpolate one clip, and keep the single-clip pose cache.
  if (w >= 1.f) { k64_model_pose_clip(m, clip_b, frame_b); return; }
  if (w <= 0.f) { k64_model_pose_clip(m, clip_a, frame_a); return; }
  u32 nj = m->hdr->njoints;
  const s16 *a0, *a1, *b0, *b1;
  bool wra, wrb;
  float ua = clip_keys(m, clip_a, frame_a, &a0, &a1, &wra);
  float ub = clip_keys(m, clip_b, frame_b, &b0, &b1, &wrb);
  float wa = 1.f - w;
  float ts = m->hdr->tscale, tua = ua * ts, tub = ub * ts;
  m->pose_gen++;
  m->psrc = 0;
  m->pkey[0] = m->pkey[1] = 0;            // not a single-clip pose
  for (u32 j = 0; j < nj; j++, a0 += 8, a1 += 8, b0 += 8, b1 += 8) {
    float qa[4], ta[3], qb[4], tb[3], q[4], t[3];
    key_lerp(a0, a1, ua, ts, tua, wra, qa, ta);
    key_lerp(b0, b1, ub, ts, tub, wrb, qb, tb);
    // Shortest arc: put b on a's hemisphere; pose_joint normalises the nlerp.
    float wb = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3] < 0 ? -w : w;
    for (int i = 0; i < 4; i++) q[i] = qa[i] * wa + qb[i] * wb;
    for (int i = 0; i < 3; i++) t[i] = ta[i] * wa + tb[i] * w;
    pose_joint(m, j, q, t);
  }
}

// Skinned models: the RSP makes the bone blocks (K64_KGFX_MS_BONES, sent by the next draw).
// Per virtual bone: matrix = M x S (M = viewproj x world, S = its skin, blended), light
// directions = those of A = world x S as on the CPU path, from the object-space directions
// world^T L. The CPU only converts the skin to fixed point (once per pose) and blends it.
// A skin matrix to s15.16 (the k64_mtx_to_fixed layout), OR-ing every |word| (|v| - 1 for a
// negative one) into mx over its 3x3 + translation: the OR is >= each operand, so mx + 1 bounds
// max |word| within 2x without a compare per word. The 3x3 is a rotation times the model's scale
// (far below 2^15), so it converts without range checks; only the translation clamps. The 4th
// row is the affine (0 0 0 1).
static u32 skin_to_fixed(k64_mtxfx_t *restrict o, const k64_mat4_t *restrict sk, u32 mx) {
#pragma GCC unroll 4
  for (int c = 0; c < 4; c++) {
#pragma GCC unroll 3
    for (int r = 0; r < 3; r++) {
      s32 v = c < 3 ? k64__floorw(sk->m[c][r] * 65536.f) : k64_f2fx16(sk->m[c][r]);
      o->i[c][r] = (s16)(v >> 16);
      o->f[c][r] = (u16)v;
      mx |= (u32)(v ^ (v >> 31));
    }
    o->i[c][3] = (s16)(c == 3);
    o->f[c][3] = 0;
  }
  return mx;
}

static void prepare_bones(k64_model_t *m, const k64_mat4_t *viewproj, const k64_mat4_t *world,
                          u32 nlights, u32 lg, u32 cur) {
  const k64_model_hdr_t *h = m->hdr;
  // Precision: M = viewproj x world is small when a world scale shrinks big model units (clip
  // w ~ 0.02), and s15.16 keeps only a few significant bits of it: the product loses several
  // pixels. The RSP gets M x 2^s instead and shifts the products right by s (kshift), S stays
  // as converted: the result is as exact as the CPU's float product. s is the largest that keeps
  // every product word (|M| 3 max|S| + |M translation|, times 2^s) inside s15.
  k64_mat4_t mw;
  mul_affine(&mw, viewproj, world);
  float mx = 0.f, mt = 0.f;
  for (int c = 0; c < 4; c++)
    for (int r = 0; r < 4; r++) {
      float a = __builtin_fabsf(mw.m[c][r]);
      if (c < 3) mx = a > mx ? a : mx;
      else mt = a > mt ? a : mt;
    }
  // Each virtual bone's skin S goes to s15.16 once per pose, straight into the set the RSP reads:
  // a bone of one joint converts that joint's skin, a blended one blends the two skins in float
  // (12 multiply-adds, cheaper than converting both joints) and converts the blend.
  k64_mtxfx_t *s = m->sfx[cur];
  const k64_model_t *src = m->psrc;
  if (m->sgen[cur] != m->pose_gen && src && src->pose_gen == m->psrc_gen && src->sgen[src->cur] == src->pose_gen) {
    // k64_model_pose_copy of a model already converted in this pose: its skins are ours.
    m->sgen[cur] = m->pose_gen;
    __builtin_memcpy(s, src->sfx[src->cur], h->nvb * sizeof *s);
    m->bsmax = src->bsmax;
    k64_dcache_writeback(s, h->nvb * sizeof *s);
  } else if (m->sgen[cur] != m->pose_gen) {
    m->sgen[cur] = m->pose_gen;
    skin_update(m);
    const u8 *v = m->vb;
    u32 sm = 0;
    for (u32 i = 0; i < h->nvb; i++, v += 4) {
      // v[2] is joint v[0]'s weight in quarters: 4 means that joint alone, no blending.
      if (v[2] >= 4) { sm = skin_to_fixed(&s[i], &m->skin[v[0]], sm); continue; }
      const k64_mat4_t *a = &m->skin[v[0]], *b = &m->skin[v[1]];
      float ka = v[2] * 0.25f, kb = 1.f - ka;
      k64_mat4_t bl;
#pragma GCC unroll 4
      for (int c = 0; c < 4; c++)
#pragma GCC unroll 3
        for (int r = 0; r < 3; r++) bl.m[c][r] = a->m[c][r] * ka + b->m[c][r] * kb;
      sm = skin_to_fixed(&s[i], &bl, sm);
    }
    m->bsmax = (float)(sm + 1) * (1.f / 65536.f);
    k64_dcache_writeback(s, h->nvb * sizeof *s);
  }
  k64_kgfx_bones_t *b = &m->bblk[cur];
  float bound = 3.f * mx * m->bsmax + mt;
  u32 sh = 16;
  while (sh > 1 && bound * (float)(1u << sh) >= 16384.f) sh--;
  float ks = 65536.f * (float)(1u << sh); // s15.16 times 2^s in one multiply; bound keeps it in range (65536u << 16 would wrap to 0)
  for (int c = 0; c < 4; c++)
#pragma GCC unroll 4
    for (int r = 0; r < 4; r++) {
      s32 v = k64__floorw(mw.m[c][r] * ks);
      b->m.i[c][r] = (s16)(v >> 16);
      b->m.f[c][r] = (u16)v;
    }
  u32 len = 63;
  if (nlights) {
    k64_vec3_t d[K64_KGFX_LIGHTS];
    for (u32 k = 0; k < nlights; k++) {
      const k64_vec3_t *w = &LC.dir[k];
      d[k].x = world->m[0][0] * w->x + world->m[0][1] * w->y + world->m[0][2] * w->z;
      d[k].y = world->m[1][0] * w->x + world->m[1][1] * w->y + world->m[1][2] * w->z;
      d[k].z = world->m[2][0] * w->x + world->m[2][1] * w->y + world->m[2][2] * w->z;
    }
    k64_kgfx_lights_t t;
    k64_kgfx_lights_view_dirs(&t, d, nlights);
    __builtin_memcpy(b->dir, t.dir, sizeof b->dir);
    len = 111;
  }
  if (m->lcol[cur] != lg) {               // colours, ambient, normal decode: the CPU's part
    m->lcol[cur] = lg;
    k64_kgfx_mtxlights_t *bo = m->bones[cur];
    u32 n = sizeof(k64_kgfx_lights_t) - offsetof(k64_kgfx_lights_t, col);
    for (u32 i = 0; i < h->nvb; i++) {
      __builtin_memcpy(bo[i].lights.col, LC.tmpl.col, n);
      k64_dcache_writeback_invalidate(bo[i].lights.col, n);
    }
  }
  b->dst = K64_PHYS(m->bones[cur]);
  b->src = K64_PHYS(s);
  b->nvb = h->nvb;
  b->len = len;
  b->kshift = (u16)(65536u >> sh);
  k64_dcache_writeback(b, sizeof *b);
  m->bpend = 1;
}

void k64_model_prepare(k64_model_t *m, const k64_mat4_t *viewproj, const k64_mat4_t *world,
                       const k64_kgfx_light_t *lights, u32 nlights, u8 amb_r, u8 amb_g, u8 amb_b) {
  // Linear blend skinning is linear in the matrices, so each joint is taken to clip space
  // once (P = viewproj * world * skin) and the virtual bones only blend: 16 + 9 multiply-adds
  // per virtual bone instead of a matrix product. A (world * skin) gives the light rotation and
  // is kept in the scratch: rebuilt only when the world or the pose changed (a static prop pays
  // one viewproj product per frame). The light directions of a buffer set are rewritten only
  // when A or the lights changed since that set was filled, the colours only when the lights did.
  const k64_model_hdr_t *h = m->hdr;
  u32 nj = h->njoints;
  k64_mat4_t *A = m->scratch, *P = m->scratch + nj;
  // Fill the set the RSP is not reading (cur flips on every prepare).
  u32 cur = m->cur ^= 1;
  k64_kgfx_mtxlights_t *bones = m->bones[cur];
  u32 lg = lights_gen(lights, nlights, amb_r, amb_g, amb_b);
  if (nj > 1) {
    prepare_bones(m, viewproj, world, nlights, lg, cur);
    return;
  }
  skin_update(m);
  if (m->a_gen != m->pose_gen || !mat_same(&m->wlast, world)) {
    m->wlast = *world;
    m->a_gen = m->pose_gen;
    m->wuni = uniform3(world) && uniform3(m->root);
    m->stamp++;
    for (u32 j = 0; j < nj; j++) affine_mul(&A[j], world, &m->skin[j]);
  }
  if (m->lgen != lg) m->lgen = lg, m->stamp++;
  for (u32 j = 0; j < nj; j++) mul_affine(&P[j], viewproj, &A[j]);
  bool ldirs = m->lstamp[cur] != m->stamp, lcols = m->lcol[cur] != lg;
  m->lstamp[cur] = m->stamp, m->lcol[cur] = lg;
  // Skin matrices without scale keys keep A a rotation x uniform scale when world and root are:
  // then one square root per bone (k64_kgfx_lights_dir_uni).
  bool uni = m->wuni && LC.ratio[0] > 0;
  const u8 *v = m->vb;
  for (u32 i = 0; i < h->nvb; i++, v += 4) {
    const k64_mat4_t *pa = &P[v[0]], *wa = &A[v[0]];
    if (lcols) bones[i].lights = LC.tmpl;
    // v[2] is joint v[0]'s weight in quarters: 4 means that joint alone, no blending.
    if (v[2] >= 4) {
      if (ldirs) {
        if (uni) k64_kgfx_lights_dir_uni(&bones[i].lights, LC.dir, LC.ratio, nlights, wa);
        else k64_kgfx_lights_dir(&bones[i].lights, LC.dir, nlights, wa);
      }
      k64_mtx_to_fixed(&bones[i].mtx, pa);
      continue;
    }
    const k64_mat4_t *pb = &P[v[1]], *wb = &A[v[1]];
    // Blend the two joints with weights ka (joint v[0]) and kb (joint v[1]).
    float ka = v[2] * 0.25f, kb = 1.f - ka;
    k64_mat4_t blend;
    if (ldirs) {
      for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++)
          blend.m[c][r] = wa->m[c][r] * ka + wb->m[c][r] * kb;
      k64_kgfx_lights_dir(&bones[i].lights, LC.dir, nlights, &blend);
    }
    for (int c = 0; c < 4; c++)
      for (int r = 0; r < 4; r++)
        blend.m[c][r] = pa->m[c][r] * ka + pb->m[c][r] * kb;
    k64_mtx_to_fixed(&bones[i].mtx, &blend);
  }
  // The RSP reads the bone blocks from RDRAM: all of them, or only the matrices.
  if (ldirs || lcols) k64_dcache_writeback(bones, h->nvb * sizeof(k64_kgfx_mtxlights_t));
  else
    for (u32 i = 0; i < h->nvb; i++) k64_dcache_writeback(&bones[i].mtx, sizeof bones[i].mtx);
}

// ---- rigid instancing ----
// Is the command an MTX / LIGHT (the bone block loads k64_model_inst_draw replaces)?
K64_INLINE bool bone_cmd(u64 c) {
  u32 op = (u32)(c >> 56);
  return op == K64_KGFX_OP_MTX || op == K64_KGFX_OP_LIGHT;
}

// Index in rcmds[d] of command `first` of the LOD list (the bone loads before it dropped).
static u32 rigid_index(const k64_model_t *m, u32 d, u32 first, u32 *pos, u32 *kept) {
  if (first < *pos) *pos = 0, *kept = 0;  // batches out of order: count again from the start
  const u64 *c = m->cmds[d][0];
  for (; *pos < first; (*pos)++)
    if (!bone_cmd(c[*pos])) (*kept)++;
  return *kept;
}

// Records each LOD's body: what k64_model_draw_mats sends for a first draw, with CALLs into
// rcmds. Into the buffers of an earlier build when there are some (k64_model_set_matmode).
static void rigid_bodies(k64_model_t *m) {
  for (u32 d = 0; d < m->nlods; d++) {
    u64 *rc = m->rcmds[d];
    if (!m->nmats) { m->rbody[d] = rc; m->rwarm[d] = rc; continue; }
    u32 nd = m->mdraw_n[d], words = nd * (K64_MODEL_MAT_RDP_WORDS / 16 + 8) + 2;
    if (!m->rbody[d]) m->rbody[d] = model_alloc(m, words * sizeof(u64), 16);
    if (!m->rbody[d]) return;
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, m->rbody[d], words);
    u32 g_tri = 0, g_tile = 0, pos = 0, kept = 0;
    const u64 *warm = 0;
    for (u32 j = 0; j < nd; j++) {
      u32 e = m->mdraw[d][j], i = e & 0xFFFF;
      const k64_model_mat_t *mt = &m->mats[i];
      u32 f = m->mrdp_n[i], n = f & 0xFF, pre = (f >> 8) & 0xFF;
      const u64 *c = m->mrdp + i * K64_MODEL_MAT_RDP_WORDS;
      bool first = j == 0, same_load = (e & MAT_SAME_LOAD) != 0, same_modes = (e & MAT_SAME_MODES) != 0;
      if (f & MAT_SHORT) {
        if (first || !same_load) rdp_piece(&l, c, n);
        else if (!same_modes) { rdp_piece(&l, c, 1); rdp_piece(&l, c + pre, n - pre); }
      } else if (first || !same_load) k64_kgfx_rdp(&l, c, n * sizeof(u64));
      else if (!same_modes) { k64_kgfx_rdp(&l, c, sizeof(u64)); k64_kgfx_rdp(&l, c + pre, (n - pre) * sizeof(u64)); }
      bool tex = (mt->flags & K64_MODEL_MAT_TEXTURED) != 0;
      u32 tri = tex ? m->mode.tri_flags : m->mode.tri_flags & ~(u32)K64_TRI_TEX;
      u32 tile = tex ? K64_KGFX_LEVELS(k64_tex_levels(&m->mtex[i])) : 0;
      if (first || tri != g_tri || tile != g_tile) k64_kgfx_geommode(&l, tri, tile, m->mode.cull);
      g_tri = tri; g_tile = tile;
      const u64 *sub = rc + rigid_index(m, d, mt->first[d], &pos, &kept);
      k64_kgfx_call(&l, sub);
      if (first) warm = sub;
    }
    k64_kgfx_ret(&l);
    k64_dcache_writeback(m->rbody[d], (u32)(l.cur - l.base) * sizeof(u64));
    // One batch: a repeat finds its texture, modes and geometry mode in place.
    m->rwarm[d] = nd == 1 ? warm : m->rbody[d];
  }
}

bool k64_model_rigid(k64_model_t *m) {
  if (m->rigid) return true;
  const k64_model_hdr_t *h = m->hdr;
  if (h->njoints != 1 || h->nvb != 1) return false;
  const k64_model_lod_t *lod = (const k64_model_lod_t*)((const u8*)h + h->off_lods);
  for (u32 d = 0; d < m->nlods; d++, lod++) {
    u32 n = lod->ncmds, k = 0;
    const u64 *c = m->cmds[d][0];
    u64 *rc = m->rcmds[d] = model_alloc(m, n * sizeof(u64), 16);
    if (!rc) return false;
    for (u32 i = 0; i < n; i++)
      if (!bone_cmd(c[i])) rc[k++] = c[i];
    k64_dcache_writeback(rc, k * sizeof(u64));
  }
  rigid_bodies(m);
  for (u32 d = 0; d < m->nlods; d++)
    if (!m->rbody[d]) return false;
  m->rskin_gen = m->pose_gen - 1;         // checked by the first draw
  m->rigid = 1;
  return true;
}

void k64_model_inst_lights(const k64_kgfx_light_t *lights, u32 nlights, u8 amb_r, u8 amb_g, u8 amb_b) {
  lights_gen(lights, nlights, amb_r, amb_g, amb_b);
}

void k64_model_inst_draw(k64_kgfx_list_t *l, k64_model_t *m, k64_model_inst_t *in, const k64_mat4_t *viewproj,
                         const k64_mat4_t *world, u32 lod, const u64 **last) {
  K64_ASSERT(m->rigid);
  if (lod >= m->nlods) lod = m->nlods - 1;
  skin_update(m);
  if (m->rskin_gen != m->pose_gen) {
    k64_mat4_t id;
    k64_mat4_identity(&id);
    m->rskin_gen = m->pose_gen;
    m->rskin_id = mat_same(&m->skin[0], &id);
  }
  // A = world x skin (the light rotation), MVP = viewproj x A.
  k64_mat4_t a, p;
  const k64_mat4_t *A = world;
  if (!m->rskin_id) { affine_mul(&a, world, &m->skin[0]); A = &a; }
  mul_affine(&p, viewproj, A);
  k64_mtx_to_fixed(&in->ml.mtx, &p);
  // Only the matrix and the directions change while the lights stay.
  u32 bytes = offsetof(k64_kgfx_mtxlights_t, lights) + sizeof in->ml.lights.dir;
  if (in->lgen != LC.gen) {
    in->lgen = LC.gen;
    in->ml.lights = LC.tmpl;
    bytes = sizeof in->ml;
  }
  if (LC.n) {
    if (LC.ratio[0] > 0 && uniform3(A)) k64_kgfx_lights_dir_uni(&in->ml.lights, LC.dir, LC.ratio, LC.n, A);
    else k64_kgfx_lights_dir(&in->ml.lights, LC.dir, LC.n, A);
  }
  k64_dcache_writeback(&in->ml, bytes);
  k64_kgfx_mtx_lights(l, &in->ml);
  const u64 *body = m->rbody[lod];
  k64_kgfx_call(l, last && *last == body ? m->rwarm[lod] : body);
  if (last) *last = body;
}
