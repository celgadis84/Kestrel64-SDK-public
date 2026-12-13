// kestrel64-sdk — baked gameplay level loader (include/k64/level.h, blob from tools/k64level.py).
#include "k64/level.h"
#include "k64/fmath.h"

// Blob records (big-endian = native on the N64, all naturally aligned).
typedef struct {
  u32 verts, idx, normals, stamp, cell_start, cell_tris, tbox;   // offsets from the blob start
  u16 ntri, gw, gd, pad;
  float cell;
  float lo[3], hi[3];
  float qscale;                  // tbox units per metre
} rec_mesh_t;

typedef struct {
  char magic[4];
  u16 version, nkin, npath, ntrig, nspawn, pad;
  rec_mesh_t mesh;
  u32 off_kin, off_path, off_trig, off_spawn;
} rec_head_t;

typedef struct {
  rec_mesh_t mesh;
  float motion[12];              // k64_level_motion_t + 2 spare
  u32 name;
} rec_kin_t;

typedef struct {
  u32 name, pts, cum;
  u16 n, pad;
  float round, len;
} rec_path_t;

typedef struct {
  float lo[3], hi[3];
  s16 kin;
  u16 id;
  u32 name;
} rec_trig_t;

_Static_assert(sizeof(rec_mesh_t) == 68, "k64l mesh record");
_Static_assert(sizeof(rec_head_t) == 100, "k64l header");
_Static_assert(sizeof(rec_kin_t) == 120, "k64l kin record");
_Static_assert(sizeof(rec_path_t) == 24, "k64l path record");
_Static_assert(sizeof(rec_trig_t) == 32, "k64l trigger record");
_Static_assert(sizeof(k64_level_spawn_t) == 20, "k64l spawn record");

#define VERSION 2

static u32 align8(u32 v) { return (v + 7u) & ~7u; }

static bool head_ok(const rec_head_t *h) {
  return h->magic[0] == 'K' && h->magic[1] == '6' && h->magic[2] == '4' && h->magic[3] == 'L' && h->version == VERSION;
}

u32 k64_level_mem_size(const void *blob) {
  const rec_head_t *h = blob;
  if (!head_ok(h)) return 0;
  u32 s = align8(h->nkin * (u32)sizeof(k64_colmesh_t));
  s += align8(h->nkin * (u32)sizeof(k64_colkin_t));
  s += align8(h->nkin * (u32)sizeof(k64_level_motion_t));
  s += align8(h->nkin * 4u);
  s += align8(h->npath * (u32)sizeof(k64_path_t));
  s += align8(h->npath * 4u);
  s += align8(h->ntrig * (u32)sizeof(k64_trigger_t));
  s += align8(h->ntrig * 4u);
  return s ? s : 8;
}

static void mesh_from(k64_colmesh_t *m, u8 *b, const rec_mesh_t *r) {
  m->verts = (const k64_vec3_t *)(b + r->verts);
  m->idx = (const u16 *)(b + r->idx);
  m->ntri = r->ntri;
  m->gw = r->gw;
  m->gd = r->gd;
  m->cell = r->cell;
  m->inv_cell = 1.f / r->cell;
  m->bounds.lo = (k64_vec3_t){r->lo[0], r->lo[1], r->lo[2]};
  m->bounds.hi = (k64_vec3_t){r->hi[0], r->hi[1], r->hi[2]};
  m->normals = (k64_vec3_t *)(b + r->normals);
  m->stamp = (u16 *)(b + r->stamp);
  m->cell_start = (u16 *)(b + r->cell_start);
  m->cell_tris = (u16 *)(b + r->cell_tris);
  m->tbox = (const u16 *)(b + r->tbox);
  m->qscale = r->qscale;
  m->tick = 0;
  m->kin = NULL;
  m->nkin = 0;
  for (u32 i = 0; i < r->ntri; i++) m->stamp[i] = 0;
}

static void *take(u8 **p, u32 bytes) {
  void *r = *p;
  *p += align8(bytes);
  return r;
}

bool k64_level_load(k64_level_t *lv, void *blob, void *mem, u32 mem_size) {
  u8 *b = blob;
  const rec_head_t *h = blob;
  if (((u32)(uintptr_t)blob & 15) || !head_ok(h) || mem_size < k64_level_mem_size(blob)) return false;
  u8 *p = mem;
  lv->nkin = h->nkin;
  lv->npath = h->npath;
  lv->ntrig = h->ntrig;
  lv->nspawn = h->nspawn;
  lv->kin_mesh = take(&p, h->nkin * sizeof(k64_colmesh_t));
  lv->kin = take(&p, h->nkin * sizeof(k64_colkin_t));
  lv->motion = take(&p, h->nkin * sizeof(k64_level_motion_t));
  u32 *kin_name = take(&p, h->nkin * 4u);
  lv->path = take(&p, h->npath * sizeof(k64_path_t));
  u32 *path_name = take(&p, h->npath * 4u);
  lv->trig = take(&p, h->ntrig * sizeof(k64_trigger_t));
  u32 *trig_name = take(&p, h->ntrig * 4u);
  lv->kin_name = kin_name;
  lv->path_name = path_name;
  lv->trig_name = trig_name;

  mesh_from(&lv->mesh, b, &h->mesh);
  const rec_kin_t *rk = (const rec_kin_t *)(b + h->off_kin);
  for (u32 i = 0; i < h->nkin; i++) {
    mesh_from(&lv->kin_mesh[i], b, &rk[i].mesh);
    const float *f = rk[i].motion;
    k64_level_motion_t *mo = &lv->motion[i];
    mo->base = (k64_vec3_t){f[0], f[1], f[2]};
    mo->base_yaw = f[3];
    mo->move = (k64_vec3_t){f[4], f[5], f[6]};
    mo->period = f[7] > 1e-3f ? f[7] : 1.f;
    mo->spin = f[8];
    mo->phase = f[9];
    kin_name[i] = rk[i].name;
    k64_colkin_init(&lv->kin[i], &lv->kin_mesh[i], mo->base, mo->base_yaw);
  }
  k64_colmesh_attach(&lv->mesh, lv->kin, h->nkin);

  const rec_path_t *rp = (const rec_path_t *)(b + h->off_path);
  for (u32 i = 0; i < h->npath; i++) {
    k64_path_t *pa = &lv->path[i];
    pa->pts = (const k64_vec3_t *)(b + rp[i].pts);
    pa->cum = (float *)(b + rp[i].cum);
    pa->n = rp[i].n;
    pa->round = rp[i].round;
    pa->len = rp[i].len;
    path_name[i] = rp[i].name;
  }

  const rec_trig_t *rt = (const rec_trig_t *)(b + h->off_trig);
  for (u32 i = 0; i < h->ntrig; i++) {
    k64_trigger_t *t = &lv->trig[i];
    t->box.lo = (k64_vec3_t){rt[i].lo[0], rt[i].lo[1], rt[i].lo[2]};
    t->box.hi = (k64_vec3_t){rt[i].hi[0], rt[i].hi[1], rt[i].hi[2]};
    t->kin = (rt[i].kin >= 0 && rt[i].kin < h->nkin) ? &lv->kin[rt[i].kin] : NULL;
    t->id = rt[i].id;
    t->inside = false;
    trig_name[i] = rt[i].name;
  }
  lv->spawn = (const k64_level_spawn_t *)(b + h->off_spawn);
  return true;
}

void k64_level_update(k64_level_t *lv, float t) {
  for (u32 i = 0; i < lv->nkin; i++) {
    const k64_level_motion_t *mo = &lv->motion[i];
    float ph = t / mo->period + mo->phase;
    float e = 0.5f * (1.f - k64_cosf(6.2831853f * (ph - k64_floorf(ph))));
    k64_vec3_t pos = {mo->base.x + mo->move.x * e, mo->base.y + mo->move.y * e, mo->base.z + mo->move.z * e};
    k64_colkin_set(&lv->kin[i], pos, mo->base_yaw + mo->spin * t);
  }
}

u32 k64_level_hash(const char *name) {
  u32 h = 2166136261u;
  while (*name) h = (h ^ (u8)*name++) * 16777619u;
  return h;
}

static s32 find(const u32 *names, u32 n, const char *name) {
  u32 h = k64_level_hash(name);
  for (u32 i = 0; i < n; i++)
    if (names[i] == h) return (s32)i;
  return -1;
}

s32 k64_level_kin(const k64_level_t *lv, const char *name) { return find(lv->kin_name, lv->nkin, name); }

const k64_path_t *k64_level_path(const k64_level_t *lv, const char *name) {
  s32 i = find(lv->path_name, lv->npath, name);
  return i < 0 ? NULL : &lv->path[i];
}

const k64_level_spawn_t *k64_level_spawn(const k64_level_t *lv, const char *name) {
  u32 h = k64_level_hash(name);
  for (u32 i = 0; i < lv->nspawn; i++)
    if (lv->spawn[i].name == h) return &lv->spawn[i];
  return NULL;
}
