// kestrel64-sdk — engine material layer (see k64/material.h, docs/MATERIAL.md).
#include <k64/material.h>
#include <k64/rdpmode.h>
#include <k64/debug.h>

enum { TECH_EMBOSS = 6, TECH_SHINE = 7 };
#define HDR_BYTES 16
#define REC_BYTES 96
#define TAIL_WORDS 8

static u16 rd16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static u32 rd32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u64 rd64(const u8 *p) { return (u64)rd32(p) << 32 | rd32(p + 4); }

u32 k64_material_hash(const char *name) {
  u32 h = 0x811C9DC5u;
  for (; *name; name++) h = (h ^ (u8)*name) * 0x01000193u;
  return h;
}

bool k64_matset_init(k64_matset_t *set, const void *blob, k64_mat_t *mat, k64_matinfo_t *info, u32 cap,
                     const k64_tex_t *const *tex, u32 ntex) {
  const u8 *b = blob;
  set->mat = mat; set->info = info; set->count = 0;
  if (rd32(b) != 0x4B364D54 || rd16(b + 4) != 1 || rd16(b + 10) != REC_BYTES) return false;   // 'K6MT'
  u32 count = rd16(b + 6);
  if (count > cap || rd16(b + 8) > ntex) return false;
  for (u32 i = 0; i < count; i++) {
    const u8 *r = b + HDR_BYTES + i * REC_BYTES;
    k64_mat_t *m = &mat[i];
    u32 flags = rd32(r + 68), ntail = r[86], tech = r[88], texid = rd16(r + 78);
    const k64_tex_t *t = 0;
    if (texid != 0xFFFF) {
      if (texid >= ntex || !tex[texid]) return false;
      t = tex[texid];
    }
    u32 n = 0, nl = 0;
    if (t) {                                        // the one texture-dependent part: the TMEM load
      u32 wrap = (flags & K64_MAT_WRAP) ? K64_TEX_WRAP : K64_TEX_CLAMP;
      n = nl = k64_tex_load_cmds(m->rdp, 0, 0, t, wrap, wrap);
    }
    if (n + ntail > K64_MAT_WORDS || ntail > TAIL_WORDS) return false;
    u32 tile = rd16(r + 74);
    for (u32 k = 0; k < ntail; k++) {
      u64 w = rd64(r + k * 8);
      if ((w >> 56) == 0x2F) {                      // other modes: the baked TLUT bits must match the texture
        K64_ASSERT(((w & K64_OM_TLUT) != 0) == (t && t->tlut_count != 0));
      }
      m->rdp[n++] = w;
    }
    if (tile) K64_ASSERT(t && k64_tex_levels(t) == (tile >> 3) + 1);
    if (tech == TECH_EMBOSS) {                      // SET_TILE of tile + 1 (same TMEM, shifted copy) needs the size
      u64 tmp[K64_EMBOSS_CMDS];
      K64_ASSERT(t);
      u32 ne = k64_emboss_cmds(tmp, t, 0, 0, 0, 0);
      K64_ASSERT(ne == K64_EMBOSS_CMDS);
      m->rdp[n - 1] = tmp[K64_EMBOSS_CMDS - 1];
    }
    m->n = n;
    m->tex = t;
    m->flags = flags;
    m->tri = rd16(r + 72);
    m->tile = tile;
    m->cull = rd16(r + 76);
    m->gain = r[87];
    m->ntex = (u8)((tech == TECH_EMBOSS || tech == TECH_SHINE) ? 0 : nl);   // those redraw per face / differ in modes
    m->bump_texels = 1.f;
    m->root = m->tip = 0;
    m->shells = 0;
    k64_matinfo_t *in = &info[i];
    in->hash = rd32(r + 64);
    in->pass2 = rd16(r + 80);
    in->tech = (u8)tech;
    in->scroll_s = (s16)rd16(r + 82);
    in->scroll_t = (s16)rd16(r + 84);
  }
  set->count = count;
  k64_dcache_writeback(mat, count * sizeof *mat);
  return true;
}

const k64_mat_t *k64_matset_find(const k64_matset_t *set, const char *name) {
  u32 h = k64_material_hash(name);
  for (u32 i = 0; i < set->count; i++)
    if (set->info[i].hash == h) return &set->mat[i];
  return 0;
}

const k64_mat_t *k64_matset_pass2(const k64_matset_t *set, const k64_mat_t *m) {
  u32 i = (u32)(m - set->mat);
  if (i >= set->count || set->info[i].pass2 >= set->count) return 0;
  return &set->mat[set->info[i].pass2];
}

void k64_matset_animate(const k64_matset_t *set, float seconds) {
  for (u32 i = 0; i < set->count; i++) {
    const k64_matinfo_t *in = &set->info[i];
    if (in->scroll_s || in->scroll_t)
      k64_mat_scroll(&set->mat[i], (float)in->scroll_s * (1.f / 256.f) * seconds,
                     (float)in->scroll_t * (1.f / 256.f) * seconds);
  }
}

// ---- bind with a state cache --------------------------------------------------------------------
static const k64_mat_t *last_mat;
static u32 stat_binds, stat_words;

void k64_material_begin(void) { last_mat = 0; stat_binds = stat_words = 0; }

u32 k64_material_bind(k64_kgfx_list_t *l, const k64_mat_t *m) {
  u64 *start = l->cur;
  const k64_mat_t *p = last_mat;
  if (p == m) {
    // nothing to send
  } else if (p && p->n == m->n && p->ntex == m->ntex && p->tex == m->tex) {
    bool same = true;
    for (u32 i = 0; i < m->n; i++) if (p->rdp[i] != m->rdp[i]) { same = false; break; }
    if (same) {
      if (p->tri != m->tri || p->tile != m->tile || p->cull != m->cull) k64_kgfx_geommode(l, m->tri, m->tile, m->cull);
    } else k64_mat_bind_delta(l, m, p);
  } else k64_mat_bind_delta(l, m, p);
  last_mat = m;
  u32 w = (u32)(l->cur - start);
  stat_binds++;
  stat_words += w;
  return w;
}

void k64_material_stats(u32 *binds, u32 *words) {
  if (binds) *binds = stat_binds;
  if (words) *words = stat_words;
}
