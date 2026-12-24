// Demo 04 — kgfx microcode self-test.
//
// Stage A (vertex transform):
// Loads a matrix, a viewport and 32 vertices through a kgfx command list, reads the RSP
// vertex cache back and checks every field against a CPU reference:
//   clip     exact (s64 integer math on the same fixed-point inputs)
//   1/w      error in s15.16 lsb (RSP reciprocal table + one Newton-Raphson step)
//   screen   float reference, error reported in s13.2 units
// Also exercises odd vertex counts (slot 31 must survive a 31-vertex load at slot 0).
//
// Stage B (triangle setup): random triangles over the same vertex cache, emitted by the RSP
// straight into the RDP ring, decoded and compared field by field against k64_rdp_tri fed
// with the very same cached screen vertices. Errors in s15.16 lsb.
//
// Stage C (clipping): a camera inside the vertex cloud, so triangles cross the near plane,
// the guard band and (every other seed) the far plane. The RSP clips them; the reference is a
// float Sutherland-Hodgman clipper here with the same plane order and fan, fed into
// k64_rdp_tri. Clip flags are checked exactly in stage A for these scenes too.
//
// Stage E (lighting): random normals, colors, 2 or 4 lights + ambient and a model rotation;
// the lit vertex colors must match a CPU model of the microcode's fixed-point math exactly,
// and a float evaluation (with the 5.6.5-decoded normal) within 2 levels. Texgen: random
// normals and modelview rotations, s/t against the fixed-point model exactly and a float
// evaluation within 2 s10.5 units.
#include <k64/k64.h>

#define NV 32
static k64_vtx_t verts[NV] K64_ALIGN(16);
static k64_mtxfx_t mtx;
static k64_viewport_t vp;
static u64 list_buf[64] K64_ALIGN(16);
static k64_kgfx_vcache_t vc[NV] K64_ALIGN(16);

static u32 rng = 0x12345678;
static s16 rnd(s16 lo, s16 hi) {
  rng = rng * 1664525u + 1013904223u;
  return (s16)(lo + (s32)((rng >> 8) % (u32)(hi - lo + 1)));
}

typedef struct { s32 max_clip, max_sx, max_sy, max_sz; u32 max_invw; u32 attr_bad, flag_bad, checked, cut; } stats_t;

// Clip flags as the RSP computes them: exact 32-bit compares against +-w and +-4w (4w
// saturates to s32, like the vector unit's clamp).
static u32 clip_flags(const s32 c[4]) {
  s64 w = c[3], w4 = 4 * w;
  if (w4 > 0x7FFFFFFF) w4 = 0x7FFFFFFF;
  if (w4 < -0x7FFFFFFF - 1) w4 = -0x7FFFFFFF - 1;
  u32 f = 0;
  for (int k = 0; k < 3; k++) {
    if (c[k] <= -w) f |= 0x01u << k;
    if (c[k] >= w)  f |= 0x100u << k;
  }
  for (int k = 0; k < 2; k++) {
    if (c[k] <= -w4) f |= 0x10u << k;
    if (c[k] >= w4)  f |= 0x1000u << k;
  }
  return f;
}

static void check_vertex(stats_t *st, int slot, const k64_vtx_t *in) {
  const k64_kgfx_vcache_t *o = &vc[slot];
  s32 clip[4];
  for (int r = 0; r < 4; r++) {
    s64 acc = (s64)((s32)((u32)(u16)mtx.i[3][r] << 16) | mtx.f[3][r]);
    const s16 xyz[3] = { in->x, in->y, in->z };
    for (int c = 0; c < 3; c++)
      acc += (s64)((s32)((u32)(u16)mtx.i[c][r] << 16) | mtx.f[c][r]) * xyz[c];
    clip[r] = (s32)acc;
    s32 got = (s32)(((u32)(u16)o->clip_i[r] << 16) | o->clip_f[r]);
    s32 d = got - clip[r]; if (d < 0) d = -d;
    if (d > st->max_clip) st->max_clip = d;
  }
  bool behind = clip[3] <= 0;
  u32 want = clip_flags(clip);
  if (o->flags != want) {
    if (st->flag_bad++ < 4)
      k64_printf("[04] flags slot %d got %x want %x clip %x %x %x %x\n", slot, o->flags, want, clip[0], clip[1],
                 clip[2], clip[3]);
  }
  if (want & K64_KGFX_CLIP_CUT) st->cut++;
  if (o->s != in->s || o->t != in->t || o->r != in->r || o->g != in->g || o->b != in->b || o->a != in->a)
    st->attr_bad++;
  st->checked++;
  if (behind || clip[3] < 0x8000 || (want & K64_KGFX_CLIP_CUT)) return;   // screen values meaningless / overflow
  float w = clip[3] / 65536.f, iw = 1.f / w;
  s32 got_iw = (s32)(((u32)(u16)o->invw_i << 16) | o->invw_f);
  s32 di = got_iw - k64_floori(iw * 65536.f); if (di < 0) di = -di;
  if ((u32)di > st->max_invw) st->max_invw = (u32)di;
  float nx = clip[0] / 65536.f * iw, ny = clip[1] / 65536.f * iw, nz = clip[2] / 65536.f * iw;
  s32 sx = k64_floori(vp.trans[0] + nx * vp.scale[0]);
  s32 sy = k64_floori(vp.trans[1] + ny * vp.scale[1]);
  s32 sz = k64_floori(vp.trans[2] + nz * vp.scale[2]);
  s32 d;
  d = o->sx - sx; if (d < 0) d = -d; if (d > st->max_sx) st->max_sx = d;
  d = o->sy - sy; if (d < 0) d = -d; if (d > st->max_sy) st->max_sy = d;
  if (nz >= -1.f && nz <= 1.f) { d = o->sz - sz; if (d < 0) d = -d; if (d > st->max_sz) st->max_sz = d; }
}

// Scene 0: camera 4..7 units from a +-1 cloud. Scene 1: camera inside it (clipping).
static int scene;

static bool run_test(u32 seed, stats_t *st, u32 *rsp_us) {
  rng = seed;
  // Model space: +-4096 units = +-1.0 world unit after the 1/4096 scale in the matrix.
  for (int i = 0; i < NV; i++)
    verts[i] = (k64_vtx_t){ rnd(-4096, 4096), rnd(-4096, 4096), rnd(-4096, 4096), 0,
                            (u8)rng, (u8)(rng >> 8), (u8)(rng >> 16), (u8)(rng >> 24),
                            rnd(-1024, 1024), rnd(-1024, 1024) };
  k64_mat4_t proj, view, rot, sc, tmp, vpm, mvp;
  if (scene == 0) {
    k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 1.f, 100.f);
    k64_mat4_lookat(&view, (k64_vec3_t){ 0, 1.5f, 4.f + (seed & 3) }, (k64_vec3_t){ 0, 0, 0 }, (k64_vec3_t){ 0, 1, 0 });
  } else {
    k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 0.25f, (seed & 1) ? 1.5f : 50.f);
    k64_mat4_lookat(&view, (k64_vec3_t){ 0, 0.3f, 0.5f }, (k64_vec3_t){ 0, 0, -1 }, (k64_vec3_t){ 0, 1, 0 });
  }
  k64_mat4_rotate_y(&rot, (seed & 255) * 0.1f);
  k64_mat4_scale(&sc, 1.f / 4096.f, 1.f / 4096.f, 1.f / 4096.f);
  k64_mat4_mul(&vpm, &proj, &view);
  k64_mat4_mul(&tmp, &rot, &sc);
  k64_mat4_mul(&mvp, &vpm, &tmp);
  k64_mtx_to_fixed(&mtx, &mvp);
  k64_viewport_set(&vp, 320, 240);
  k64_dcache_writeback(verts, sizeof verts);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_dcache_writeback(&vp, sizeof vp);

  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_geommode(&l, 0, 0, 0);          // GEOMMODE outlives a task: the boot logo leaves lighting on
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_vtx(&l, &verts[31], 1, 31);     // slot 31 first...
  k64_kgfx_vtx(&l, &verts[0], 31, 0);      // ...odd count must not clobber it
  k64_kgfx_end(&l);
  u32 t0 = k64_count();
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  *rsp_us = K64_US(k64_count() - t0);
  if (status) { k64_printf("[04] kgfx status %x\n", status); return false; }
  k64_kgfx_read_vcache(vc, 0, NV);
  for (int i = 0; i < NV; i++) check_vertex(st, i, &verts[i]);
  return true;
}

// ---- stage B ----------------------------------------------------------------------------
#define NT 64
#define TRI_WORDS 22                         // shade + tex + z
static u64 ref_buf[NT * TRI_WORDS];

typedef struct {
  u32 tris, slivers, hdr_bad, count_bad, rejected, cut, span_w, span_h;
  s32 xend, z_span, edge, slope, shade, shade_d, tex, tex_d, texw, z, z_d;
  u32 rsp_us, cpu_us;
} tstats_t;

static s32 fx(u64 w, int lane) { return (s16)(u16)(w >> (48 - 16 * lane)); }
static s32 attr(const u64 *w, int word_i, int word_f, int lane) {
  return (s32)(((u32)(u16)fx(w[word_i], lane) << 16) | (u16)fx(w[word_f], lane));
}
static void upd(s32 *m, s32 a, s32 b) { s32 d = a - b; if (d < 0) d = -d; if (d > *m) *m = d; }

static void cmp_attr4(const u64 *a, const u64 *b, int lanes, s32 *base, s32 *deriv) {
  for (int i = 0; i < lanes; i++) {
    upd(base, attr(a, 0, 2, i), attr(b, 0, 2, i));
    upd(deriv, attr(a, 1, 3, i), attr(b, 1, 3, i));     // dx
    upd(deriv, attr(a, 4, 6, i), attr(b, 4, 6, i));     // de
    upd(deriv, attr(a, 5, 7, i), attr(b, 5, 7, i));     // dy
  }
}

// Gradients past +-4096 units per pixel (any attribute): a sliver whose planes are numerically
// meaningless (the CPU saturates them differently). Counted, not compared.
static bool sliver(const u64 *b) {
  static const u8 words[] = { 5, 9, 13, 17 };    // dx/dy integer halves of shade + tex
  for (u32 i = 0; i < sizeof words; i++)
    for (int k = 0; k < 4; k++) { s32 v = fx(b[words[i]], k); if (v >= 4096 || v < -4096) return true; }
  return false;
}

static k64_svtx_t svtx_of(const k64_kgfx_vcache_t *c) {
  return (k64_svtx_t){ c->sx / 4.f, c->sy / 4.f, c->sz / 32767.f,
                       (s32)(((u32)(u16)c->invw_i << 16) | c->invw_f) / 65536.f,
                       c->r, c->g, c->b, c->a, c->s / 32.f, c->t / 32.f };
}

static void cmp_tris(tstats_t *st, const u64 *got, const u64 *ref, u32 n);


static void run_tri_test(u32 seed, tstats_t *st) {
  stats_t vst = { 0 };
  u32 us;
  if (!run_test(seed, &vst, &us)) { st->count_bad++; return; }   // fills vc[] + mtx/vp
  u8 idx[NT][3];
  for (int i = 0; i < NT; i++)
    do {
      for (int k = 0; k < 3; k++) idx[i][k] = (u8)(rnd(0, NV - 1));
    } while ((vc[idx[i][0]].flags | vc[idx[i][1]].flags | vc[idx[i][2]].flags) & K64_KGFX_CLIP_CUT);
  const u32 flags = K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z;

  // CPU reference, copied out of the ring.
  k64_rdp_wait_idle();
  u64 *start = k64_rdp.cur;
  u32 t0 = k64_count();
  for (int i = 0; i < NT; i++) {
    if (vc[idx[i][0]].flags & vc[idx[i][1]].flags & vc[idx[i][2]].flags & K64_KGFX_CLIP_REJECT) {
      st->rejected++;
      continue;
    }
    k64_svtx_t a = svtx_of(&vc[idx[i][0]]), b = svtx_of(&vc[idx[i][1]]), c = svtx_of(&vc[idx[i][2]]);
    k64_rdp_tri(flags, 0, &a, &b, &c);
  }
  st->cpu_us += K64_US(k64_count() - t0);
  u32 nref = (u32)(k64_rdp.cur - start);
  for (u32 i = 0; i < nref; i++) ref_buf[i] = start[i];

  // RSP: same vertices (reloaded), same triangles.
  k64_rdp_wait_idle();
  start = k64_rdp.cur;
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_vtx(&l, verts, NV, 0);
  k64_kgfx_geommode(&l, flags, 0, 0);
  for (int i = 0; i < NT; i += 2)
    k64_kgfx_tri2(&l, idx[i][0], idx[i][1], idx[i][2], idx[i + 1][0], idx[i + 1][1], idx[i + 1][2]);
  k64_kgfx_end(&l);
  t0 = k64_count();
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  st->rsp_us += K64_US(k64_count() - t0);
  const u64 *got = K64_KSEG1(start);
  u32 ngot = (u32)(k64_rdp.cur - start);
  if (status || ngot != nref || ngot % TRI_WORDS) {
    st->count_bad++;
    k64_printf("[04] tri status %x words rsp %u cpu %u\n", status, ngot, nref);
    return;
  }

  cmp_tris(st, got, ref_buf, ngot / TRI_WORDS);
}

// FNV-1a of every RSP triangle word: a bit-exact fingerprint of the setup / clip output, so a
// ucode change can be checked for identical RDP commands (the tolerances below would hide it).
static u32 g_trihash = 0x811C9DC5u, g_triwords;

static void cmp_tris(tstats_t *st, const u64 *got, const u64 *ref, u32 n) {
  for (u32 w = 0; w < n * TRI_WORDS; w++) {
    u64 v = got[w];
    for (int b = 0; b < 8; b++) g_trihash = (g_trihash ^ (u8)(v >> (56 - 8 * b))) * 0x01000193u;
  }
  g_triwords += n * TRI_WORDS;
  for (u32 t = 0; t < n; t++) {
    const u64 *a = got + t * TRI_WORDS, *b = ref + t * TRI_WORDS;
    st->tris++;
    // The two bits above YL / YM / YH are reserved: kgfx stores the sorted y registers
    // unmasked (d4cd55c), so a negative y (guard band) sets them.
    if ((a[0] ^ b[0]) & ~0x0000C000C000C000ull) { st->hdr_bad++; continue; }
    if (sliver(b)) { st->slivers++; continue; }
    {
      static int dumped;
      s32 de = 0, dt = 0;
      for (int e = 1; e <= 3; e++) { upd(&de, (s32)(a[e] >> 32), (s32)(b[e] >> 32)); upd(&de, (s32)a[e], (s32)b[e]); }
      s32 dd = 0;
      cmp_attr4(a + 12, b + 12, 2, &dt, &dd);
      if ((de > 0x1000 || dt > 0x40000 || dd > 0x40000) && dumped < 6) {
        dumped++;
        k64_printf("[04] bad tri %u edge %d tex %d\n", t, de, dt);
        for (int w = 0; w < TRI_WORDS; w++)
          k64_printf("  %2d %08x%08x %08x%08x\n", w, (u32)(a[w] >> 32), (u32)a[w], (u32)(b[w] >> 32), (u32)b[w]);
      }
    }
    // Edge words: 1 = L (YM..YL), 2 = H (YH..YL), 3 = M (YH..YM). xend = X error at the end
    // of the edge (start error + slope error x height): what the rasterizer actually sees.
    s32 yh = (s32)(b[0] & 0x3FFF), ym = (s32)((b[0] >> 16) & 0x3FFF), yl = (s32)((b[0] >> 32) & 0x3FFF);
    const s32 lines[4] = { 0, (yl - ym + 3) / 4, (yl - yh + 3) / 4, (ym - yh + 3) / 4 };
    for (int e = 1; e <= 3; e++) {
      s32 dx = 0, ds = 0;
      upd(&dx, (s32)(a[e] >> 32), (s32)(b[e] >> 32));
      upd(&ds, (s32)a[e], (s32)b[e]);
      if (dx > st->edge) st->edge = dx;
      if (ds > st->slope) st->slope = ds;
      s32 xe = dx + ds * (lines[e] > 1 ? lines[e] : 1);
      if (xe > st->xend) st->xend = xe;
    }
    cmp_attr4(a + 4, b + 4, 4, &st->shade, &st->shade_d);
    // s/w, t/w (lanes 0, 1); W (lane 2) has its own base tolerance: the CPU scales the largest
    // 1/w to 32767, the RSP to (minW - lsb) times its reciprocal, ~4 lsb lower. S/W carries the
    // same scale, so the ratio the RDP divides out is unaffected. Lane 3 is unused.
    cmp_attr4(a + 12, b + 12, 2, &st->tex, &st->tex_d);
    upd(&st->texw, attr(a + 12, 0, 2, 2), attr(b + 12, 0, 2, 2));
    upd(&st->tex_d, attr(a + 12, 1, 3, 2), attr(b + 12, 1, 3, 2));
    upd(&st->tex_d, attr(a + 12, 4, 6, 2), attr(b + 12, 4, 6, 2));
    upd(&st->tex_d, attr(a + 12, 5, 7, 2), attr(b + 12, 5, 7, 2));
    if ((s32)(b[20] >> 32) != 0x7FFFFFFF)                 // CPU float base saturated at the far plane
      upd(&st->z, (s32)(a[20] >> 32), (s32)(b[20] >> 32));
    upd(&st->z_d, (s32)a[20], (s32)b[20]);
    upd(&st->z_d, (s32)(a[21] >> 32), (s32)(b[21] >> 32));
    upd(&st->z_d, (s32)a[21], (s32)b[21]);
    if (st->span_w) {      // z error at the far side of the polygon, in 1/256 z steps
      s64 db = (s64)(s32)(a[20] >> 32) - (s32)(b[20] >> 32), dx = (s64)(s32)a[20] - (s32)b[20];
      s64 de = (s64)(s32)(a[21] >> 32) - (s32)(b[21] >> 32);
      if ((s32)(b[20] >> 32) == 0x7FFFFFFF) db = 0;
      s64 e = (db < 0 ? -db : db) + (dx < 0 ? -dx : dx) * st->span_w + (de < 0 ? -de : de) * st->span_h;
      if ((s32)(e >> 8) > st->z_span) st->z_span = (s32)(e >> 8);
    }
  }
}

// ---- stage C ----------------------------------------------------------------------------
// One TRI per list, so the RSP's clipped vertices can be read back from its DMEM pool after
// the run. Checked separately:
//   - clipped vertices: RSP pool entries vs the float clipper (clip coords, screen, attributes);
//   - structure: same reject / same number of fan triangles, same order;
//   - setup: the reference fans are built from the RSP's own pool entries (as stage B uses the
//     RSP's cached screen vertices), so the stage B tolerances apply unchanged.
#define NTC 24
static u64 cgot_buf[K64_KGFX_CLIP_POOL * TRI_WORDS];

typedef struct { float c[4], r, g, b, a, s, t; int slot; } cvtx_t;   // slot >= 32: clipper pool
typedef struct { s32 clip, scr, z, color, st; u32 n; } vstats_t;

static k64_kgfx_vcache_t pool[K64_KGFX_CLIP_POOL] K64_ALIGN(8);   // RSP pool after the run
static cvtx_t made[K64_KGFX_CLIP_POOL];                            // CPU clipper, same order
static int nmade;
static bool dropped;

static cvtx_t cvtx_of(int slot) {
  const k64_kgfx_vcache_t *v = &vc[slot];
  cvtx_t o = { .r = v->r, .g = v->g, .b = v->b, .a = v->a, .s = v->s, .t = v->t, .slot = slot };
  for (int k = 0; k < 4; k++) o.c[k] = (s32)(((u32)(u16)v->clip_i[k] << 16) | v->clip_f[k]) / 65536.f;
  return o;
}

// Same planes and order as kgfx.S CLIP_PLANE_TABLE.
static const struct { u16 flag; u8 k, mode; } planes[6] = {
  { K64_KGFX_CLIP_NEAR, 2, 0 }, { K64_KGFX_CLIP_FAR, 2, 1 },
  { K64_KGFX_GUARD_NX, 0, 2 }, { K64_KGFX_GUARD_PX, 0, 3 },
  { K64_KGFX_GUARD_NY, 1, 2 }, { K64_KGFX_GUARD_PY, 1, 3 },
};
static float pdist(const cvtx_t *v, int p) {
  float c = planes[p].mode & 1 ? -v->c[planes[p].k] : v->c[planes[p].k];
  return (planes[p].mode & 2 ? c * 0.25f : c) + v->c[3];   // guard: (4w +- c) / 4, as the RSP
}
static cvtx_t lerp(const cvtx_t *i, const cvtx_t *o, float t) {
  cvtx_t n = { .slot = K64_KGFX_VCACHE + nmade };
  for (int k = 0; k < 4; k++) n.c[k] = i->c[k] + (o->c[k] - i->c[k]) * t;
  n.r = i->r + (o->r - i->r) * t; n.g = i->g + (o->g - i->g) * t;
  n.b = i->b + (o->b - i->b) * t; n.a = i->a + (o->a - i->a) * t;
  n.s = i->s + (o->s - i->s) * t; n.t = i->t + (o->t - i->t) * t;
  if (nmade == K64_KGFX_CLIP_POOL || n.c[3] <= 0) dropped = true;   // the RSP drops the triangle
  else made[nmade++] = n;
  return n;
}
static k64_svtx_t project(const cvtx_t *v) {
  return svtx_of(v->slot < K64_KGFX_VCACHE ? &vc[v->slot] : &pool[v->slot - K64_KGFX_VCACHE]);
}

static const k64_kgfx_vcache_t *fan[10];
static int fan_n;

// CPU reference of one TRI: reject / clip / fan, as the microcode does it.
static void ref_tri(u32 flags, const u8 *ix, tstats_t *st) {
  u32 f0 = vc[ix[0]].flags, f1 = vc[ix[1]].flags, f2 = vc[ix[2]].flags;
  nmade = 0; dropped = false;
  if (f0 & f1 & f2 & K64_KGFX_CLIP_REJECT) { st->rejected++; return; }
  cvtx_t buf[2][10];
  int n = 3, cur = 0;
  for (int k = 0; k < 3; k++) buf[0][k] = cvtx_of(ix[k]);
  u32 cut = (f0 | f1 | f2) & K64_KGFX_CLIP_CUT;
  if (cut) st->cut++;
  for (int p = 0; p < 6 && n >= 3 && !dropped; p++) {
    if (!(cut & planes[p].flag)) continue;
    const cvtx_t *in = buf[cur];
    cvtx_t *out = buf[cur ^ 1];
    int m = 0;
    const cvtx_t *prev = &in[n - 1];
    float dp = pdist(prev, p);
    for (int i = 0; i < n && !dropped; i++) {
      const cvtx_t *c = &in[i];
      float dc = pdist(c, p);
      if ((dp < 0) != (dc < 0))
        out[m++] = dp >= 0 ? lerp(prev, c, dp / (dp - dc)) : lerp(c, prev, dc / (dc - dp));
      if (dc >= 0) out[m++] = *c;
      prev = c; dp = dc;
    }
    n = m; cur ^= 1;
  }
  fan_n = 0;
  if (dropped) return;
  fan_n = n;
  for (int i = 0; i < n; i++) {
    int sl = buf[cur][i].slot;
    fan[i] = sl < K64_KGFX_VCACHE ? &vc[sl] : &pool[sl - K64_KGFX_VCACHE];
  }
  for (int i = 1; i + 1 < n; i++) {
    k64_svtx_t a = project(&buf[cur][0]), b = project(&buf[cur][i]), c = project(&buf[cur][i + 1]);
    k64_rdp_tri(flags, 0, &a, &b, &c);
  }
}

static void vupd(s32 *m, float got, float want) {
  s32 d = (s32)(got - want);
  if (d < 0) d = -d;
  if (d > *m) *m = d;
}

// RSP pool entries vs the float clipper's vertices; errors in s15.16 lsb (clip), s13.2 units
// (screen x/y), z steps, color levels and s10.5 units.
static void cmp_made(vstats_t *vs) {
  for (int k = 0; k < nmade; k++) {
    const k64_kgfx_vcache_t *g = &pool[k];
    const cvtx_t *w = &made[k];
    for (int c = 0; c < 4; c++)
      vupd(&vs->clip, (float)(s32)(((u32)(u16)g->clip_i[c] << 16) | g->clip_f[c]), w->c[c] * 65536.f);
    float iw = 1.f / w->c[3];
    vupd(&vs->scr, g->sx, vp.trans[0] + w->c[0] * iw * vp.scale[0]);
    vupd(&vs->scr, g->sy, vp.trans[1] + w->c[1] * iw * vp.scale[1]);
    vupd(&vs->z, g->sz, vp.trans[2] + w->c[2] * iw * vp.scale[2]);
    vupd(&vs->color, g->r, w->r); vupd(&vs->color, g->g, w->g);
    vupd(&vs->color, g->b, w->b); vupd(&vs->color, g->a, w->a);
    vupd(&vs->st, g->s, w->s); vupd(&vs->st, g->t, w->t);
    vs->n++;
  }
}

static void run_clip_test(u32 seed, tstats_t *st, vstats_t *vs) {
  stats_t vst = { 0 };
  u32 us;
  if (!run_test(seed, &vst, &us)) { st->count_bad++; return; }
  const u32 flags = K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z;
  for (int i = 0; i < NTC; i++) {
    u8 ix[3];
    for (int k = 0; k < 3; k++) ix[k] = (u8)(rnd(0, NV - 1));

    k64_rdp_wait_idle();
    u64 *start = k64_rdp.cur;
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_kgfx_mtx(&l, &mtx);
    k64_kgfx_vtx(&l, verts, NV, 0);
    k64_kgfx_geommode(&l, flags, 0, 0);
    k64_kgfx_tri(&l, ix[0], ix[1], ix[2]);
    k64_kgfx_end(&l);
    k64_kgfx_run(&l);
    u32 status = k64_kgfx_wait();
    u32 ngot = (u32)(k64_rdp.cur - start);
    const u64 *got = K64_KSEG1(start);
    for (u32 w = 0; w < ngot && w < K64_ARRAY_LEN(cgot_buf); w++) cgot_buf[w] = got[w];
    k64_kgfx_read_vcache(pool, K64_KGFX_VCACHE, K64_KGFX_CLIP_POOL);

    k64_rdp_wait_idle();
    start = k64_rdp.cur;
    ref_tri(flags, ix, st);
    u32 nref = (u32)(k64_rdp.cur - start);
    cmp_made(vs);
    if (status || ngot != nref || ngot % TRI_WORDS) {
      if (st->count_bad++ < 4)
        k64_printf("[04] clip tri %d %d %d flags %x %x %x status %x words rsp %u cpu %u\n", ix[0], ix[1], ix[2],
                   vc[ix[0]].flags, vc[ix[1]].flags, vc[ix[2]].flags, status, ngot, nref);
      continue;
    }
    s32 x0 = 0x7FFF, x1 = -0x8000, y0 = 0x7FFF, y1 = -0x8000;
    for (int k = 0; k < fan_n; k++) {
      if (fan[k]->sx < x0) x0 = fan[k]->sx;
      if (fan[k]->sx > x1) x1 = fan[k]->sx;
      if (fan[k]->sy < y0) y0 = fan[k]->sy;
      if (fan[k]->sy > y1) y1 = fan[k]->sy;
    }
    st->span_w = (u32)(x1 - x0 + 3) / 4;
    st->span_h = (u32)(y1 - y0 + 3) / 4;
    cmp_tris(st, cgot_buf, start, ngot / TRI_WORDS);   // CPU wrote it through D$
  }
}

// ---- stage E ----------------------------------------------------------------------------
static k64_kgfx_lights_t lights;

static s32 clamp16(s64 v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : (s32)v; }

// The microcode's lighting of channel `c` of vertex `v`, bit exact.
static u8 light_fixed(const k64_vtx_t *v, int c) {
  u16 p = v->norm;
  s32 n[3] = { (s16)(p & 0xF800), (s16)((p << 5) & 0xFC00), (s16)((p << 11) & 0xF800) };
  s32 dot[K64_KGFX_LIGHTS];
  for (int i = 0; i < K64_KGFX_LIGHTS; i++) {
    s64 acc = 0x8000;
    for (int k = 0; k < 3; k++) acc += (s64)lights.dir[k][i] * n[k] * 2;
    dot[i] = clamp16(acc >> 16);
    if (dot[i] < 0) dot[i] = 0;
  }
  s64 acc = (s64)lights.amb[c] << 16;
  for (int i = 0; i < K64_KGFX_LIGHTS; i++) acc += (s64)lights.col[i][c] * dot[i] * 2;
  s32 l = clamp16(acc >> 16);
  s32 col = (&v->r)[c] << 7;
  s32 r = clamp16(((s64)l * col * 2 + 0x8000) >> 16);
  r = clamp16((s64)r + r);
  return (u8)(r >> 7);
}

static void run_light_test(u32 seed, u32 *bad, u32 *checked, s32 *maxf) {
  rng = seed;
  static const u8 lc[K64_KGFX_LIGHTS][3] = { { 255, 240, 200 }, { 40, 60, 200 }, { 180, 30, 30 }, { 0, 120, 0 } };
  k64_kgfx_light_t lt[K64_KGFX_LIGHTS];
  for (int i = 0; i < K64_KGFX_LIGHTS; i++)
    lt[i] = (k64_kgfx_light_t){ { rnd(-100, 100) / 100.f, rnd(-100, 100) / 100.f, rnd(1, 100) / 100.f },
                                lc[i][0], lc[i][1], lc[i][2] };
  u32 nl = (seed & 1) ? 4 : 2;
  k64_mat4_t model;
  k64_mat4_rotate_y(&model, (seed & 255) * 0.1f);
  u8 amb = (u8)rnd(0, 80);
  k64_kgfx_lights_set(&lights, lt, nl, amb, amb, (u8)(amb / 2), &model);
  for (int i = 0; i < NV; i++) {
    float x = rnd(-1000, 1000), y = rnd(-1000, 1000), z = rnd(-1000, 1000);
    float inv = 1.f / k64_sqrtf(x * x + y * y + z * z + 1.f);
    verts[i] = (k64_vtx_t){ rnd(-4096, 4096), rnd(-4096, 4096), rnd(-4096, 4096),
                            k64_kgfx_pack_normal(x * inv, y * inv, z * inv),
                            (u8)rnd(0, 255), (u8)rnd(0, 255), (u8)rnd(0, 255), (u8)rnd(0, 255), 0, 0 };
  }
  k64_dcache_writeback(verts, sizeof verts);
  k64_dcache_writeback(&lights, sizeof lights);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_lights(&l, &lights);
  k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, K64_KGFX_LIGHTING);
  k64_kgfx_vtx(&l, &verts[31], 1, 31);
  k64_kgfx_vtx(&l, &verts[0], 31, 0);
  k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, 0);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  if (status) { k64_printf("[04] light status %x\n", status); (*bad)++; return; }
  k64_kgfx_read_vcache(vc, 0, NV);
  for (int i = 0; i < NV; i++) {
    const k64_vtx_t *v = &verts[i];
    u16 p = v->norm;
    // decoded normal (as the microcode sees it, unscaled) rotated to world space
    float nd[3] = {(s8)((p >> 8) & 0xF8) / 8 / 15.5f, (s8)((p >> 3) & 0xFC) / 4 / 31.5f,
                   (s8)((p << 3) & 0xF8) / 8 / 15.5f};
    float nw[3];
    for (int r = 0; r < 3; r++) nw[r] = model.m[0][r] * nd[0] + model.m[1][r] * nd[1] + model.m[2][r] * nd[2];
    for (int c = 0; c < 4; c++) {
      u8 got = (&vc[i].r)[c], want = light_fixed(v, c);
      (*checked)++;
      if (got != want) {
        if (*bad < 4) k64_printf("[04] light v%d c%d got %u want %u\n", i, c, got, want);
        (*bad)++;
      }
      float f = c == 3 ? 1.f : (c == 2 ? amb / 2 : amb) / 255.f;
      for (u32 k = 0; k < nl && c < 3; k++) {
        const k64_vec3_t *d = &lt[k].dir;
        float dl = (nw[0] * d->x + nw[1] * d->y + nw[2] * d->z) / k64_sqrtf(d->x * d->x + d->y * d->y + d->z * d->z);
        if (dl > 0) f += dl * lc[k][c] / 255.f;
      }
      if (f > 2.f) f = 2.f;
      float wf = (&v->r)[c] * f;
      if (wf > 255.f) wf = 255.f;
      float e = got - wf;
      if (e < 0) e = -e;
      if ((s32)(e + 0.5f) > *maxf) *maxf = (s32)(e + 0.5f);
    }
  }
}

// ---- stage E: point lights ----------------------------------------------------------------
static k64_kgfx_plights_t plights;
static u16 rsq_tab[512];

// The RSP's inverse square root table (n64brew): entry i is the largest b with a * b^2 < 2^44,
// a = (i + 512) >> (i & 1), halved to 16 bits.
static void rsq_init(void) {
  for (int i = 0; i < 512; i++) {
    u64 a = (u64)(i + 512) >> (i & 1), t = ((1ull << 44) - 1) / a;
    u64 b = (u64)k64_sqrtf((float)t);
    while (b * b > t) b--;
    while ((b + 1) * (b + 1) <= t) b++;
    rsq_tab[i] = (u16)(b >> 1);
  }
}
// VRSQL/VRSQH on a non-negative 32-bit input: ~2^31 / sqrt(q).
static u32 rsq_fixed(u32 q) {
  if (q == 0) return 0x7FFFFFFF;
  u32 shift = (u32)__builtin_clz(q);
  u32 index = ((q << shift) & 0x7FC00000) >> 22;
  u32 r = ((0x10000u | rsq_tab[(index & 0x1FE) | (shift & 1)]) << 14);
  return r >> ((31 - shift) >> 1);
}
static s32 mulf(s32 a, s32 b) { return clamp16(((s64)a * b * 2 + 0x8000) >> 16); }

// The point light overlay's lighting of channel `c` of vertex `v`, bit exact.
static u8 plight_fixed(const k64_vtx_t *v, int c) {
  u16 p = v->norm;
  s32 n[3] = { (s16)(p & 0xF800), (s16)((p << 5) & 0xFC00), (s16)((p << 11) & 0xF800) };
  const s32 vp3[3] = { v->x, v->y, v->z };
  s64 acc = (s64)lights.amb[c] << 16;
  for (int i = 0; i < K64_KGFX_LIGHTS; i++) {
    s64 d = 0x8000;
    for (int k = 0; k < 3; k++) d += (s64)lights.dir[k][i] * n[k] * 2;
    s32 nd = clamp16(d >> 16);
    if (nd < 0) nd = 0;
    acc += (s64)lights.col[i][c] * nd * 2;
  }
  s32 nf[3];
  for (int k = 0; k < 3; k++) nf[k] = clamp16(((s64)n[k] * 65536 + (s64)n[k] * plights.set[0].nfix[k] * 2) >> 16);
  int nl = plights.set[0].nfix[3] ? K64_KGFX_PLIGHTS : K64_KGFX_PLSET;
  for (int jj = 0; jj < nl; jj++) {
    const k64_kgfx_plset_t *ps = &plights.set[jj / K64_KGFX_PLSET];
    int j = jj % K64_KGFX_PLSET;
    if (jj == K64_KGFX_PLSET) acc = (s64)clamp16(acc >> 16) << 16;   // set 1: second pass
    s32 d[3];
    s64 q = 0;
    for (int k = 0; k < 3; k++) {
      d[k] = clamp16(ps->pos[k][j] - vp3[k]) >> 1;
      q += (s64)d[k] * d[k];
    }
    s64 r = rsq_fixed((u32)q);
    s64 nl = 0x8000;
    for (int k = 0; k < 3; k++) nl += (s64)clamp16((d[k] * r) >> 16) * nf[k] * 2;
    s32 nls = clamp16(nl >> 16);
    if (nls < 0) nls = 0;
    s32 s = clamp16((ps->rad[j] * r) >> 16);
    s32 w = mulf(nls, mulf(s, s));
    acc += (s64)ps->col[j][c] * w * 2;
  }
  s32 l = clamp16(acc >> 16);
  s32 r = mulf(l, (&v->r)[c] << 7);
  r = clamp16((s64)r + r);
  return (u8)(r >> 7);
}

static void run_plight_test(u32 seed, u32 *bad, u32 *checked, s32 *maxf) {
  rng = seed;
  static const u8 lc[2][3] = { { 200, 180, 160 }, { 40, 60, 120 } };
  static const u8 pc[K64_KGFX_PLIGHTS][3] = { { 255, 200, 120 }, { 60, 120, 255 }, { 255, 40, 40 }, { 30, 255, 60 },
                                              { 120, 80, 255 }, { 255, 255, 40 }, { 40, 220, 220 }, { 200, 90, 30 } };
  k64_kgfx_light_t lt[2];
  for (int i = 0; i < 2; i++)
    lt[i] = (k64_kgfx_light_t){ { rnd(-100, 100) / 100.f, rnd(-100, 100) / 100.f, rnd(1, 100) / 100.f },
                                lc[i][0], lc[i][1], lc[i][2] };
  k64_kgfx_plight_t pl[K64_KGFX_PLIGHTS];
  for (int i = 0; i < K64_KGFX_PLIGHTS; i++)
    pl[i] = (k64_kgfx_plight_t){ { rnd(-6000, 6000), rnd(-6000, 6000), rnd(-6000, 6000) }, rnd(200, 4000),
                                 pc[i][0], pc[i][1], pc[i][2] };
  u32 nd = seed & 1, np = 1 + (seed >> 1) % K64_KGFX_PLIGHTS;
  k64_mat4_t model;
  k64_mat4_rotate_y(&model, (seed & 255) * 0.1f);
  model.m[3][0] = rnd(-500, 500); model.m[3][1] = rnd(-500, 500); model.m[3][2] = rnd(-500, 500);
  u8 amb = (u8)rnd(0, 60);
  k64_kgfx_lights_set(&lights, lt, nd, amb, amb, amb, &model);
  k64_kgfx_plights_set(&plights, &lights, pl, np, &model);
  for (int i = 0; i < NV; i++) {
    float x = rnd(-1000, 1000), y = rnd(-1000, 1000), z = rnd(-1000, 1000);
    float inv = 1.f / k64_sqrtf(x * x + y * y + z * z + 1.f);
    verts[i] = (k64_vtx_t){ rnd(-4096, 4096), rnd(-4096, 4096), rnd(-4096, 4096),
                            k64_kgfx_pack_normal(x * inv, y * inv, z * inv),
                            (u8)rnd(0, 255), (u8)rnd(0, 255), (u8)rnd(0, 255), (u8)rnd(0, 255), 0, 0 };
  }
  k64_dcache_writeback(verts, sizeof verts);
  k64_dcache_writeback(&lights, sizeof lights);
  k64_dcache_writeback(&plights, sizeof plights);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_lights(&l, &lights);
  k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, K64_KGFX_LIGHTING | K64_KGFX_POINTLIGHTS);
  k64_kgfx_vtx(&l, &verts[31], 1, 31);
  k64_kgfx_vtx(&l, &verts[0], 31, 0);
  k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, 0);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  if (status) { k64_printf("[04] point light status %x\n", status); (*bad)++; return; }
  k64_kgfx_read_vcache(vc, 0, NV);
  for (int i = 0; i < NV; i++) {
    const k64_vtx_t *v = &verts[i];
    u16 p = v->norm;
    // float reference in world space: decoded normal and position through the model matrix
    float nd3[3] = {(s8)((p >> 8) & 0xF8) / 8 / 15.5f, (s8)((p >> 3) & 0xFC) / 4 / 31.5f,
                    (s8)((p << 3) & 0xF8) / 8 / 15.5f};
    float nw[3], pw[3];
    for (int r = 0; r < 3; r++) {
      nw[r] = model.m[0][r] * nd3[0] + model.m[1][r] * nd3[1] + model.m[2][r] * nd3[2];
      pw[r] = model.m[0][r] * v->x + model.m[1][r] * v->y + model.m[2][r] * v->z + model.m[3][r];
    }
    for (int c = 0; c < 4; c++) {
      u8 got = (&vc[i].r)[c], want = plight_fixed(v, c);
      (*checked)++;
      if (got != want) {
        if (*bad < 4) k64_printf("[04] point light v%d c%d got %u want %u\n", i, c, got, want);
        (*bad)++;
      }
      float f = c == 3 ? 1.f : amb / 255.f;
      for (u32 k = 0; k < nd && c < 3; k++) {
        const k64_vec3_t *d = &lt[k].dir;
        float dl = (nw[0] * d->x + nw[1] * d->y + nw[2] * d->z) / k64_sqrtf(d->x * d->x + d->y * d->y + d->z * d->z);
        if (dl > 0) f += dl * lc[k][c] / 255.f;
      }
      for (u32 k = 0; k < np && c < 3; k++) {
        float d[3] = { pl[k].pos.x - pw[0], pl[k].pos.y - pw[1], pl[k].pos.z - pw[2] };
        float dist = k64_sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (dist <= 0) continue;
        float dl = (nw[0] * d[0] + nw[1] * d[1] + nw[2] * d[2]) / dist;
        float s = pl[k].radius / dist;
        if (s > 1) s = 1;
        if (dl > 0) f += dl * s * s * pc[k][c] / 255.f;
      }
      if (f > 2.f) f = 2.f;
      float wf = (&v->r)[c] * f;
      if (wf > 255.f) wf = 255.f;
      float e = got - wf;
      if (e < 0) e = -e;
      if ((s32)(e + 0.5f) > *maxf) *maxf = (s32)(e + 0.5f);
    }
  }
}

static k64_kgfx_texgen_t texgen;

// The microcode's texgen of coordinate `a` (0 = s, 1 = t) of vertex `v`, bit exact.
static s16 texgen_fixed(const k64_vtx_t *v, int a) {
  u16 p = v->norm;
  s32 n[3] = { (s16)(p & 0xF800), (s16)((p << 5) & 0xFC00), (s16)((p << 11) & 0xF800) };
  s64 acc = 0x8000;
  for (int k = 0; k < 3; k++) acc += (s64)texgen.dir[k][a] * n[k] * 2;
  s32 dot = clamp16(acc >> 16);
  acc = ((s64)texgen.off[a] << 16) + (s64)texgen.scale[a] * dot * 2;
  return (s16)clamp16(acc >> 16);
}

static void run_texgen_test(u32 seed, u32 *bad, u32 *checked, s32 *maxf) {
  rng = seed;
  static const u16 sizes[4][2] = { { 32, 32 }, { 64, 32 }, { 16, 64 }, { 128, 128 } };
  u32 tw = sizes[seed & 3][0], th = sizes[seed & 3][1];
  k64_mat4_t rx, ry, mv;
  k64_mat4_rotate_x(&rx, rnd(-314, 314) / 100.f);
  k64_mat4_rotate_y(&ry, rnd(-314, 314) / 100.f);
  k64_mat4_mul(&mv, &rx, &ry);
  k64_kgfx_texgen_set(&texgen, &mv, tw, th);
  for (int i = 0; i < NV; i++) {
    float x = rnd(-1000, 1000), y = rnd(-1000, 1000), z = rnd(-1000, 1000);
    float inv = 1.f / k64_sqrtf(x * x + y * y + z * z + 1.f);
    verts[i] = (k64_vtx_t){ rnd(-4096, 4096), rnd(-4096, 4096), rnd(-4096, 4096),
                            k64_kgfx_pack_normal(x * inv, y * inv, z * inv), 255, 255, 255, 255,
                            (s16)rnd(-999, 999), (s16)rnd(-999, 999) };
  }
  k64_dcache_writeback(verts, sizeof verts);
  k64_dcache_writeback(&texgen, sizeof texgen);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_texgen(&l, &texgen);
  k64_kgfx_geommode(&l, K64_TRI_TEX, 0, K64_KGFX_TEXGEN);
  k64_kgfx_vtx(&l, &verts[0], 7, 0);        // odd count: the pass rounds up to pairs
  k64_kgfx_vtx(&l, &verts[7], NV - 7, 7);
  k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, 0);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  if (status) { k64_printf("[04] texgen status %x\n", status); (*bad)++; return; }
  k64_kgfx_read_vcache(vc, 0, NV);
  float ax[2][3];
  for (int a = 0; a < 2; a++) {
    float len = k64_sqrtf(mv.m[0][a] * mv.m[0][a] + mv.m[1][a] * mv.m[1][a] + mv.m[2][a] * mv.m[2][a]);
    for (int k = 0; k < 3; k++) ax[a][k] = (a ? -mv.m[k][a] : mv.m[k][a]) / len;
  }
  for (int i = 0; i < NV; i++) {
    const k64_vtx_t *v = &verts[i];
    u16 p = v->norm;
    float nd[3] = {(s8)((p >> 8) & 0xF8) / 8 / 15.5f, (s8)((p >> 3) & 0xFC) / 4 / 31.5f,
                   (s8)((p << 3) & 0xF8) / 8 / 15.5f};
    for (int a = 0; a < 2; a++) {
      s16 got = a ? vc[i].t : vc[i].s, want = texgen_fixed(v, a);
      (*checked)++;
      if (got != want) {
        if (*bad < 4) k64_printf("[04] texgen v%d %c got %d want %d\n", i, a ? 't' : 's', got, want);
        (*bad)++;
      }
      float size = a ? th : tw;
      float f = size * 16.f * (1.f + nd[0] * ax[a][0] + nd[1] * ax[a][1] + nd[2] * ax[a][2]);
      float e = got - f;
      if (e < 0) e = -e;
      if ((s32)(e + 0.5f) > *maxf) *maxf = (s32)(e + 0.5f);
    }
  }
}

// Indexed colours: a CALLed list loads two colour tables (COL) from a base that is 4 bytes
// off an 8-byte boundary and runs VTX_COLIDX after each; every vertex must come out with the
// table entry its `a` names (no lighting or fog: the colour passes through).
static u32 coltab[2 * 64 + 4] K64_ALIGN(16);
static u64 sub_buf[16] K64_ALIGN(16);

static void run_colidx_test(u32 seed, u32 *bad, u32 *checked) {
  rng = seed;
  // (full s16 range: rnd(0, 0xFFFF) took hi as -1, a modulo by zero GCC turned into a trap)
  for (u32 i = 0; i < K64_ARRAY_LEN(coltab); i++)
    coltab[i] = ((u32)(u16)rnd(-32768, 32767) << 16) | (u16)rnd(-32768, 32767);
  const u32 *base = &coltab[1];               // 4 bytes past an 8-byte boundary
  const u32 ofs[2] = { 0, 60 * 4 };            // second table: base + 240 (also misaligned)
  const u32 n = 24;
  u8 idx[NV];
  for (u32 i = 0; i < n; i++) {
    idx[i] = (u8)rnd(0, 62);                   // a = 4 + 4 * index must fit a byte
    u32 mis = (K64_PHYS(base) + ofs[i >= 12]) & 7;
    verts[i] = (k64_vtx_t){ rnd(-4096, 4096), rnd(-4096, 4096), rnd(-4096, 4096), 0,
                            0, 0, 0, (u8)(mis + idx[i] * 4), 0, 0 };
  }
  k64_dcache_writeback(verts, sizeof verts);
  k64_dcache_writeback(coltab, sizeof coltab);
  k64_kgfx_list_t sl;
  k64_kgfx_begin(&sl, sub_buf, K64_ARRAY_LEN(sub_buf));
  k64_kgfx_col(&sl, ofs[0]);
  k64_kgfx_vtx_colidx(&sl, &verts[0], 12, 0);
  k64_kgfx_col(&sl, ofs[1]);
  k64_kgfx_vtx_colidx(&sl, &verts[12], 12, 12);
  k64_kgfx_ret(&sl);
  k64_dcache_writeback(sub_buf, sizeof sub_buf);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, 0);
  k64_kgfx_call_col(&l, sub_buf, base);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  if (status) { k64_printf("[04] colidx status %x\n", status); (*bad)++; return; }
  k64_kgfx_read_vcache(vc, 0, n);
  for (u32 i = 0; i < n; i++) {
    u32 want = base[ofs[i >= 12] / 4 + idx[i]];
    u32 got = (u32)vc[i].r << 24 | (u32)vc[i].g << 16 | (u32)vc[i].b << 8 | vc[i].a;
    (*checked)++;
    if (got != want) {
      if (*bad < 4) k64_printf("[04] colidx v%u got %08x want %08x\n", i, got, want);
      (*bad)++;
    }
  }
}

// Interleaved VTX: the same vertices as 32-byte pairs (k64_kgfx_vtx_ilv) must fill the vertex
// cache exactly as plain VTX does, lighting off and on (normals and colours both read); an odd
// count must leave the slot after its last vertex alone.
static k64_vtx_pair_t pairs[NV / 2];
static k64_kgfx_vcache_t vc_ilv[NV] K64_ALIGN(16);

static u32 run_vtx_list(bool ilv, bool lit, k64_kgfx_vcache_t *out) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_mtx(&l, &mtx);
  if (lit) k64_kgfx_lights(&l, &lights);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX, 0, lit ? K64_KGFX_LIGHTING : 0);
  k64_kgfx_vtx(&l, &verts[7], 1, 7);           // slot 7 first: the 7-vertex loads skip it
  if (ilv) {
    k64_kgfx_vtx_ilv(&l, &pairs[0], 7, 0);
    k64_kgfx_vtx_ilv(&l, &pairs[4], 24, 8);
  } else {
    k64_kgfx_vtx(&l, &verts[0], 7, 0);
    k64_kgfx_vtx(&l, &verts[8], 24, 8);
  }
  k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, 0);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  k64_kgfx_read_vcache(out, 0, NV);
  for (int i = 0; i < NV; i++) out[i].pad = 0;
  return status;
}

static void run_ilv_test(u32 seed, u32 *bad, u32 *checked) {
  rng = seed;
  for (int i = 0; i < NV; i++) {
    float x = rnd(-1000, 1000), y = rnd(-1000, 1000), z = rnd(-1000, 1000);
    float inv = 1.f / k64_sqrtf(x * x + y * y + z * z + 1.f);
    verts[i] = (k64_vtx_t){ rnd(-4096, 4096), rnd(-4096, 4096), rnd(-4096, 4096),
                            k64_kgfx_pack_normal(x * inv, y * inv, z * inv),
                            (u8)rnd(0, 255), (u8)rnd(0, 255), (u8)rnd(0, 255), (u8)rnd(0, 255),
                            rnd(-2048, 2047), rnd(-2048, 2047) };
  }
  for (int i = 0; i < NV / 2; i++) {
    const k64_vtx_t *a = &verts[2 * i], *b = &verts[2 * i + 1];
    pairs[i] = (k64_vtx_pair_t){ a->x, a->y, a->z, a->norm, b->x, b->y, b->z, b->norm,
                                 a->r, a->g, a->b, a->a, b->r, b->g, b->b, b->a, a->s, a->t, b->s, b->t };
  }
  k64_dcache_writeback(verts, sizeof verts);
  k64_dcache_writeback(pairs, sizeof pairs);
  for (int lit = 0; lit < 2; lit++) {
    u32 s0 = run_vtx_list(false, lit, vc);
    u32 s1 = run_vtx_list(true, lit, vc_ilv);
    if (s0 || s1) { k64_printf("[04] ilv status %x %x\n", s0, s1); (*bad)++; return; }
    for (int i = 0; i < NV; i++) {
      (*checked)++;
      if (__builtin_memcmp(&vc[i], &vc_ilv[i], sizeof vc[i])) {
        if (*bad < 4) k64_printf("[04] ilv lit %d slot %d differs\n", lit, i);
        (*bad)++;
      }
    }
  }
}

// ---- matrix stack ------------------------------------------------------------------------
// Random LOAD / MUL (with or without push) / POP sequences on the RSP stack. After every op a
// VTX of 4 vertices goes to its own slots; the reference is a float stack on the CPU, its
// vp x top quantised with k64_mtx_to_fixed and applied with the exact integer transform. The
// difference is the RSP's fixed-point product rounding (one rounding per MUL and one for vp).
// The same lists also carry view-space lights (LIGHTV): after the last op the RSP's LIGHTS.dir
// must match k64_kgfx_lights_dir with the CPU float top as the model matrix.
#define MS_OPS 8
static k64_kgfx_mstack_t mstack;
static k64_mtxfx_t ms_src[MS_OPS];
static k64_kgfx_lights_t ms_lv, ms_lref, ms_lgot;
static s32 ms_lerr;

static void rnd_model(k64_mat4_t *m) {
  k64_mat4_t r, t, s, tmp;
  float a = rnd(-3141, 3141) * 0.001f;
  switch (rnd(0, 2)) {
    case 0: k64_mat4_rotate_x(&r, a); break;
    case 1: k64_mat4_rotate_y(&r, a); break;
    default: k64_mat4_rotate_z(&r, a); break;
  }
  float sc = rnd(750, 1333) * 0.001f;
  k64_mat4_scale(&s, sc, sc, sc);
  k64_mat4_translate(&t, rnd(-32, 32), rnd(-32, 32), rnd(-32, 32));
  k64_mat4_mul(&tmp, &r, &s);
  k64_mat4_mul(m, &t, &tmp);
}

static void run_mstack_test(u32 seed, u32 *checked, s32 *maxerr, u32 *status) {
  rng = seed;
  for (int i = 0; i < NV; i++) verts[i] = (k64_vtx_t){ rnd(-64, 64), rnd(-64, 64), rnd(-64, 64), 0, 255, 255, 255, 255, 0, 0 };
  k64_mat4_t proj, view, sc, tmp, vpm, stack[K64_KGFX_MSTACK_DEPTH], m;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 1.f, 100.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 1.5f, 4.f + (seed & 3) }, (k64_vec3_t){ 0, 0, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_scale(&sc, 1.f / 64.f, 1.f / 64.f, 1.f / 64.f);
  k64_mat4_mul(&tmp, &proj, &view);
  k64_mat4_mul(&vpm, &tmp, &sc);
  k64_mtxfx_t vpfx, ref[MS_OPS];
  k64_mtx_to_fixed(&vpfx, &vpm);
  k64_mat4_identity(&stack[0]);
  int d = 0;
  k64_viewport_set(&vp, 320, 240);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_geommode(&l, 0, 0, 0);
  k64_kgfx_mstack_init(&l, &mstack, &vpfx);
  k64_vec3_t ldir[K64_KGFX_LIGHTS];
  u32 nl = (u32)rnd(1, K64_KGFX_LIGHTS);
  for (int i = 0; i < K64_KGFX_LIGHTS; i++)
    ldir[i] = (k64_vec3_t){ rnd(-100, 100) / 100.f, rnd(-100, 100) / 100.f, rnd(1, 100) / 100.f };
  k64_kgfx_light_t lt[K64_KGFX_LIGHTS];
  for (int i = 0; i < K64_KGFX_LIGHTS; i++) lt[i] = (k64_kgfx_light_t){ ldir[i], 200, 100, 50 };
  k64_kgfx_lights_set(&ms_lv, lt, nl, 20, 20, 20, NULL);
  k64_kgfx_lights_view_dirs(&ms_lv, ldir, nl);
  k64_dcache_writeback(&ms_lv, sizeof ms_lv);
  k64_kgfx_lights_view(&l, &ms_lv);
  for (int k = 0; k < MS_OPS; k++) {
    int op = rnd(0, 3), push = rnd(0, 1);
    if (op == 3 && d == 0) op = 1;
    if (push && d == K64_KGFX_MSTACK_DEPTH - 1) push = 0;
    if (op == 3) {
      u32 n = (u32)rnd(1, (s16)d);
      d -= (int)n;
      k64_kgfx_mstack_pop(&l, n);
    } else {
      rnd_model(&m);
      k64_mtx_to_fixed(&ms_src[k], &m);
      k64_mat4_t q;                                // the CPU stack sees the quantised input too
      for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
          q.m[c][r] = (s32)(((u32)(u16)ms_src[k].i[c][r] << 16) | ms_src[k].f[c][r]) / 65536.f;
      if (op == 0) {                               // LOAD
        if (push) d++;
        stack[d] = q;
        k64_kgfx_mstack_load(&l, &ms_src[k], push);
      } else {                                     // MUL
        k64_mat4_mul(&tmp, &stack[d], &q);
        if (push) d++;
        stack[d] = tmp;
        k64_kgfx_mstack_mul(&l, &ms_src[k], push);
      }
    }
    k64_mat4_mul(&tmp, &vpm, &stack[d]);
    k64_mtx_to_fixed(&ref[k], &tmp);
    k64_kgfx_vtx(&l, &verts[4 * k], 4, 4 * k);
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(verts, sizeof verts);
  k64_dcache_writeback(ms_src, sizeof ms_src);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_kgfx_run(&l);
  u32 s = k64_kgfx_wait();
  if (s) { *status = s; return; }
  k64_kgfx_read_lights(&ms_lgot);
  k64_kgfx_lights_dir(&ms_lref, ldir, nl, &stack[d]);
  for (int k = 0; k < 3; k++)
    for (int i = 0; i < 8; i++) {
      s32 e = ms_lgot.dir[k][i] - ms_lref.dir[k][i]; if (e < 0) e = -e;
      if (e > ms_lerr) ms_lerr = e;
    }
  k64_kgfx_read_vcache(vc, 0, NV);
  for (int i = 0; i < NV; i++) {
    const k64_mtxfx_t *x = &ref[i / 4];
    for (int r = 0; r < 4; r++) {
      s64 acc = (s64)((s32)((u32)(u16)x->i[3][r] << 16) | x->f[3][r]);
      const s16 xyz[3] = { verts[i].x, verts[i].y, verts[i].z };
      for (int c = 0; c < 3; c++) acc += (s64)((s32)((u32)(u16)x->i[c][r] << 16) | x->f[c][r]) * xyz[c];
      s32 got = (s32)(((u32)(u16)vc[i].clip_i[r] << 16) | vc[i].clip_f[r]);
      s32 e = got - (s32)acc; if (e < 0) e = -e;
      // in 1/16 lsb per matrix entry: the error divided by the input weight |x|+|y|+|z|+1
      s32 n = 1 + (xyz[0] < 0 ? -xyz[0] : xyz[0]) + (xyz[1] < 0 ? -xyz[1] : xyz[1]) + (xyz[2] < 0 ? -xyz[2] : xyz[2]);
      e = e * 16 / n;
      if (e > *maxerr) *maxerr = e;
    }
    (*checked)++;
  }
}

// ---- stage F: sprite batches (SPRITES overlay vs the CPU fixed-point path) ----
// Random sprites (scales, flips, atlas rectangles, partly outside the clip rectangle, some too
// small to draw) are drawn by the RSP and by k64_2d_sprites: the RDP command streams must be
// identical word for word, PRIM_COLOR changes included. A second check compares the CPU
// path with k64_2d_blit (float) one sprite at a time: they must match for power-of-two scales;
// other scales only report how many match (clipped sprites can differ by 1/32 texel).
#define SPR_N 60
static u8 spr_mem[80 + SPR_N * 16] K64_ALIGN(16);
static u64 spr_ref[SPR_N * 3 + 8];
static k64_tex_t spr_tex;

static u32 spr_rnd(u32 n) { return (u32)rnd(0, (s16)(n - 1)); }

static k64_kgfx_sprites_t *spr_make(u32 seed, bool inner, bool pow2, bool copy) {
  static const u16 sc_any[] = { 9, 64, 100, 128, 200, 256, 300, 384, 512, 640, 1000, 1024, 2048 };
  static const u16 sc_p2[] = { 128, 256, 512, 1024, 2048 };
  rng = seed;
  k64_kgfx_sprites_t *b = (k64_kgfx_sprites_t *)spr_mem;
  b->count = SPR_N;
  b->tile = K64_SPRITE_TILE;
  b->flags = copy ? K64_SPR_COLOR | K64_SPR_COPY : K64_SPR_COLOR;
  int w = (int)k64_rdps.att_w, h = (int)k64_rdps.att_h;
  b->clip[0] = inner ? 16 : 0; b->clip[1] = inner ? 12 : 0;
  b->clip[2] = (s16)(inner ? w - 20 : w); b->clip[3] = (s16)(inner ? h - 30 : h);
  for (u32 i = 0; i < 16; i++) b->pal[i] = 0x10203040u * (i + 1) | 0xFF;
  for (u32 i = 0; i < SPR_N; i++) {
    u32 sw = 1 + spr_rnd(32), sh = 1 + spr_rnd(32), sx = spr_rnd(33 - sw), sy = spr_rnd(33 - sh);
    u32 scale = pow2 ? sc_p2[spr_rnd(5)] : sc_any[spr_rnd(13)];
    u32 fl = (spr_rnd(2) ? K64_SPR_FLIPX : 0) | (spr_rnd(2) ? K64_SPR_FLIPY : 0);
    if (copy) { scale = 256; fl &= ~(u32)K64_SPR_FLIPX; }      // COPY: unscaled, no X flip
    b->spr[i] = k64_kgfx_sprite(rnd(-60, (s16)(w + 20)), rnd(-60, (s16)(h + 20)), scale, sx, sy, sw, sh, fl, spr_rnd(4));
  }
  k64_dcache_writeback(spr_mem, sizeof spr_mem);
  return b;
}

// Rectangle commands (op 0x24, two words each) of a stream.
static u32 spr_rects(const u64 *w, u32 n, u64 *out) {
  u32 k = 0;
  for (u32 i = 0; i < n; i++)
    if (((w[i] >> 56) & 0x3F) == 0x24 && i + 1 < n) { out[k++] = w[i]; out[k++] = w[i + 1]; i++; }
  return k;
}

static void spr_begin(bool copy) {
  if (copy) k64_2d_sprites_begin_copy(&spr_tex);
  else k64_2d_sprites_begin(&spr_tex);
}

static void run_sprite_test(u32 seed, bool inner, bool copy, u32 *bad, u32 *checked) {
  k64_kgfx_sprites_t *b = spr_make(seed, inner, false, copy);
  // CPU: the fixed-point path.
  k64_rdp_wait_idle();
  spr_begin(copy);
  u64 *start = k64_rdp.cur;
  k64_2d_sprites(b);
  u32 nref = (u32)(k64_rdp.cur - start);
  for (u32 i = 0; i < nref && i < K64_ARRAY_LEN(spr_ref); i++) spr_ref[i] = start[i];
  // RSP.
  k64_rdp_wait_idle();
  spr_begin(copy);
  start = k64_rdp.cur;
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_sprites(&l, b);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  const u64 *got = K64_KSEG1(start);
  u32 ngot = (u32)(k64_rdp.cur - start);
  if (status || ngot != nref || nref > K64_ARRAY_LEN(spr_ref)) {
    (*bad)++;
    k64_printf("[04] sprites seed %x status %x words rsp %u cpu %u\n", seed, status, ngot, nref);
    return;
  }
  for (u32 i = 0; i < ngot; i++) {
    (*checked)++;
    if (got[i] != spr_ref[i]) {
      if (*bad < 4) k64_printf("[04] sprites seed %x word %u rsp %08x%08x cpu %08x%08x\n", seed, i,
                               (u32)(got[i] >> 32), (u32)got[i], (u32)(spr_ref[i] >> 32), (u32)spr_ref[i]);
      (*bad)++;
    }
  }
}

// CPU fixed point vs k64_2d_blit, one sprite at a time.
// copy: the batch in COPY mode against the blit's own COPY path (unscaled, no X flip).
static void run_sprite_blit_test(u32 seed, bool pow2, bool copy, u32 *equal, u32 *total) {
  k64_kgfx_sprites_t *b = spr_make(seed, false, pow2, copy);
  static u8 one_mem[96] K64_ALIGN(16);
  k64_kgfx_sprites_t *o = (k64_kgfx_sprites_t *)one_mem;
  u64 ra[8], rb[8];
  if (copy) k64_2d_mode_copy(); else k64_2d_mode_blend(255);
  k64_rdp_wait_idle();
  spr_begin(copy);
  for (u32 i = 0; i < SPR_N; i++) {
    for (u32 k = 0; k < 80; k++) one_mem[k] = spr_mem[k];
    o->count = 1;
    o->spr[0] = b->spr[i];
    u64 *start = k64_rdp.cur;
    k64_2d_sprites(o);
    u32 na = spr_rects(start, (u32)(k64_rdp.cur - start), ra);
    // The same sprite through the float blit.
    const k64_kgfx_sprite_t *p = &b->spr[i];
    s32 sq = (s16)p->s, tq = (s16)p->t;
    u32 sw = p->w7 >> 7, sh = p->h7 >> 7;
    k64_blit_t bl = k64_blit_init((float)p->x, (float)p->y);
    bl.sx = (float)p->scale / 256.f; bl.sy = bl.sx;
    bl.flags = (sq < 0 ? K64_BLIT_FLIPX : 0) | (tq < 0 ? K64_BLIT_FLIPY : 0);
    bl.rx = (s16)((sq & 0x3FF) - (sq < 0 ? (s32)sw : 0)); bl.ry = (s16)((tq & 0x3FF) - (tq < 0 ? (s32)sh : 0));
    bl.rw = (s16)sw; bl.rh = (s16)sh;
    start = k64_rdp.cur;
    k64_2d_blit(&spr_tex, &bl);
    u32 nb = spr_rects(start, (u32)(k64_rdp.cur - start), rb);
    (*total)++;
    if (na == nb && (na == 0 || (ra[0] == rb[0] && ra[1] == rb[1]))) (*equal)++;
    else if ((pow2 || copy) && *total - *equal < 4)
      k64_printf("[04] sprite %u x %d y %d scale %u: cpu %u rects %08x%08x %08x%08x blit %u rects %08x%08x %08x%08x\n", i,
                 p->x, p->y, p->scale, na, (u32)(ra[0] >> 32), (u32)ra[0], (u32)(ra[1] >> 32), (u32)ra[1], nb,
                 (u32)(rb[0] >> 32), (u32)rb[0], (u32)(rb[1] >> 32), (u32)rb[1]);
    // The blit changed the combiner / modes; back to the batch state for the next sprite.
    spr_begin(copy);
  }
  k64_rdp_wait_idle();
  k64_2d_mode_blend(255);
}

static bool sprite_tests(void) {
  u16 *px = k64_mem_alloc(K64_ZONE_TEX, 32 * 32 * 2, 64);
  for (u32 i = 0; i < 32 * 32; i++) px[i] = (u16)(i * 2654435761u >> 16) | 1;
  k64_dcache_writeback(px, 32 * 32 * 2);
  spr_tex = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                         .line_bytes = 64, .tmem_line = 8, .pixels = px };
  k64_2d_mode_blend(255);
  u32 bad = 0, checked = 0;
  for (u32 s = 1; s <= 8; s++) run_sprite_test(s * 0x9E3779B1u, (s & 1) != 0, false, &bad, &checked);
  for (u32 s = 1; s <= 4; s++) run_sprite_test(s * 0x85EBCA6Bu, (s & 1) != 0, true, &bad, &checked);
  u32 eq2 = 0, tot2 = 0, eqa = 0, tota = 0, eqc = 0, totc = 0;
  for (u32 s = 1; s <= 4; s++) run_sprite_blit_test(s * 0x7F4A7C15u, true, false, &eq2, &tot2);
  for (u32 s = 1; s <= 4; s++) run_sprite_blit_test(s * 0x7F4A7C15u, false, false, &eqa, &tota);
  for (u32 s = 1; s <= 4; s++) run_sprite_blit_test(s * 0x7F4A7C15u, false, true, &eqc, &totc);
  bool pass = checked > 0 && bad == 0 && eq2 == tot2 && eqc == totc;
  k64_printf("[04] sprites: %u words, %u differ (RSP vs CPU); CPU vs float blit: power-of-two %u/%u, any scale %u/%u, copy %u/%u -> %s\n",
             checked, bad, eq2, tot2, eqa, tota, eqc, totc, pass ? "PASS" : "FAIL");
  return pass;
}

// Raw RDP words (opcodes 0xC0..0xFF) go to the ring as they are; GBI op 7 replaces one row
// of the lights in DMEM.
static bool gbi_tests(void) {
  static u32 row[4] K64_ALIGN(16) = { 0x11112222, 0x33334444, 0x55556666, 0x77778888 };
  k64_dcache_writeback(row, sizeof row);
  k64_rdp_wait_idle();
  u64 *start = k64_rdp.cur;
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_cmd(&l, 0xF7000000u, 0x12345678u);   // SET_FILL_COLOR
  k64_kgfx_cmd(&l, 0xC0000000u, 0);             // RDP NOP
  k64_kgfx_gbi_lightcol(&l, 0x40, row);
  k64_kgfx_end(&l);
  k64_kgfx_gbi_mode(true);
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  k64_kgfx_gbi_mode(false);
  const u64 *got = K64_KSEG1(start);
  u32 ngot = (u32)(k64_rdp.cur - start);
  bool raw = status == 0 && ngot == 2 && got[0] == 0xF700000012345678ull && got[1] == 0xC000000000000000ull;
  bool col = true;
  for (int i = 0; i < 4; i++) col = col && k64_dmem_read(0xE80 + 0x40 + 4 * i) == row[i];
  k64_printf("[04] gbi: raw rdp status %x words %u %s, light colour %s -> %s\n", status, ngot, raw ? "ok" : "bad",
             col ? "ok" : "bad", raw && col ? "PASS" : "FAIL");
  return raw && col;
}

// MORPH (VIEWPORT sub-op 9): n vertices' first 8 bytes from random packed frames (chunks of up to 32 vertices with
// random source windows and maps; odd runs add a second MORPH with a = 0, the three-frame tween), against a CPU model
// of the unpack and the lane arithmetic (vsub / vadd saturate, vmulf rounds, vmrg by mask); bytes 8..15 must stay.
static s16 m_sat(s32 v) { return (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
static void m_word(const u8 *fr, u32 src, s16 w[4]) {
  for (u32 k = 0; k < 4; k++) w[k] = (s16)(fr[8 * src + 2 * k] << 8 | fr[8 * src + 2 * k + 1]);
}
static bool morph_tests(void) {
  enum { NS = 300 };
  static u8 fr[3][NS * 8] K64_ALIGN(16);
  static u8 vtx[160 * 16] K64_ALIGN(16);
  static k64_kgfx_morph_chunk_t ct[5] K64_ALIGN(16);
  static struct { k64_kgfx_morph_hdr_t h; k64_kgfx_morph_t e[2]; } mb;
  k64_kgfx_morph_t *mp = mb.e;
  u32 bad = 0, checked = 0, seed = 0x9E3779B9u;
#define MRND() (seed = seed * 1664525u + 1013904223u, seed >> 8)
  for (u32 run = 0; run < 12; run++) {
    const u32 n = 1 + (run * 37 + 5) % 160;   // 1..160: one or several chunks, odd counts
    const bool three = run & 1;
    const u32 nch = (n + 31) / 32;
    for (u32 c = 0; c < nch; c++) {
      ct[c].nv = (u16)(n - 32 * c < 32 ? n - 32 * c : 32);
      ct[c].cnt = (u16)(1 + MRND() % 100);
      ct[c].lo = (u16)(MRND() % (NS - ct[c].cnt + 1));
      ct[c].pad = 0;
      for (u32 i = 0; i < 32; i++) ct[c].map[i] = (u8)(MRND() % ct[c].cnt);
    }
    for (u32 f = 0; f < 3; f++)
      for (u32 i = 0; i < sizeof fr[f]; i++) fr[f][i] = (u8)MRND();
    for (u32 i = 0; i < n * 16; i++) vtx[i] = (u8)(i * 7 + run);
    k64_dcache_writeback(fr, sizeof fr);
    k64_dcache_writeback(vtx, sizeof vtx);
    k64_dcache_writeback(ct, sizeof ct);
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    for (u32 s2 = 0; s2 < (three ? 2u : 1u); s2++) {
      const u32 r = MRND();
      k64_kgfx_morph_set(&mp[s2], (float)(r & 0xFFFF) / 65535.f, (r >> 16) & 1);
      mp[s2].dst = K64_PHYS(vtx); mp[s2].a = s2 ? 0 : K64_PHYS(fr[0]); mp[s2].b = K64_PHYS(fr[1 + s2]);
      mp[s2].chunks = K64_PHYS(ct); mp[s2].n = (u16)nch;
    }
    mb.h.count = three ? 2 : 1;                 // one batch: both entries (the tween's second reads the first's result)
    k64_dcache_writeback(&mb, sizeof mb);
    k64_kgfx_morph(&l, &mb.h);
    k64_kgfx_end(&l);
    k64_kgfx_run(&l);
    if (k64_kgfx_wait()) bad++;
    const u8 *got = K64_KSEG1(vtx);
    for (u32 v = 0; v < n; v++) {
      const k64_kgfx_morph_chunk_t *ch = &ct[v / 32];
      const u32 src = ch->lo + ch->map[v % 32];
      s16 w[3][4];
      for (u32 f = 0; f < 3; f++) m_word(fr[f], src, w[f]);
      for (u32 k = 0; k < 4; k++) {
        const u32 ln = (v & 1) * 4 + k;
        s16 rr = w[0][k], b = w[1][k];
        rr = m_sat(rr + (s16)(((s32)m_sat(b - rr) * mp[0].w[ln] * 2 + 0x8000) >> 16));
        if (mp[0].m[ln] >= 0) rr = b;
        if (three) {
          const s16 c = w[2][k];
          rr = m_sat(rr + (s16)(((s32)m_sat(c - rr) * mp[1].w[ln] * 2 + 0x8000) >> 16));
          if (mp[1].m[ln] >= 0) rr = c;
        }
        const s16 g = (s16)(got[16 * v + 2 * k] << 8 | got[16 * v + 2 * k + 1]);
        if (g != rr) bad++;
        checked++;
      }
      for (u32 k = 8; k < 16; k++) if (got[16 * v + k] != (u8)((16 * v + k) * 7 + run)) bad++;
    }
  }
#undef MRND
  k64_printf("[04] morph: %u words, %u wrong -> %s\n", checked, bad, bad ? "FAIL" : "PASS");
  return !bad;
}

// JUMP: main CALLs A, A jumps to B, B's RET comes back to main.
static bool jump_tests(void) {
  static u64 a[4] K64_ALIGN(16), b[4] K64_ALIGN(16);
  k64_kgfx_list_t la, lb, l;
  k64_kgfx_begin(&lb, b, K64_ARRAY_LEN(b));
  k64_kgfx_cmd(&lb, 0xC0000000u, 2);
  k64_kgfx_ret(&lb);
  k64_kgfx_begin(&la, a, K64_ARRAY_LEN(a));
  k64_kgfx_cmd(&la, 0xC0000000u, 1);
  k64_kgfx_jump(&la, b);
  k64_kgfx_cmd(&la, 0xC0000000u, 9);           // never reached
  k64_dcache_writeback(a, sizeof a);
  k64_dcache_writeback(b, sizeof b);
  k64_rdp_wait_idle();
  u64 *start = k64_rdp.cur;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_call(&l, a);
  k64_kgfx_cmd(&l, 0xC0000000u, 3);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  u32 status = k64_kgfx_wait();
  const u64 *got = K64_KSEG1(start);
  u32 ngot = (u32)(k64_rdp.cur - start);
  bool pass = status == 0 && ngot == 3 && got[0] == 0xC000000000000001ull && got[1] == 0xC000000000000002ull &&
              got[2] == 0xC000000000000003ull;
  k64_printf("[04] jump: status %x words %u -> %s\n", status, ngot, pass ? "PASS" : "FAIL");
  return pass;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();

  // The triangle test makes the RDP draw: give it a surface first.
  const k64_surface_t *fb0 = k64_display_acquire();
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb0->width, fb0->height, fb0->pixels, NULL);

  stats_t st = { 0 };
  u32 rsp_us = 0, runs = 0;
  bool ok = true;
  for (u32 s = 1; s <= 16 && ok; s++, runs++) ok = run_test(s * 2654435761u, &st, &rsp_us);
  u32 rsp_us1 = 0;
  scene = 1;
  for (u32 s = 1; s <= 8 && ok; s++, runs++) ok = run_test(s * 2654435761u, &st, &rsp_us1);
  scene = 0;
  // Tolerances: clip exact; 1/w within 2 lsb; screen within 1 s13.2 unit (0.25 px); z within 4.
  bool pass = ok && st.max_clip == 0 && st.attr_bad == 0 && st.flag_bad == 0 && st.max_invw <= 2 &&
              st.max_sx <= 1 && st.max_sy <= 1 && st.max_sz <= 4;
  k64_printf("[04] runs %u verts %u (cut %u) clip %d invw %u lsb sx %d sy %d sz %d attr %u flags %u rsp %u us -> %s\n",
             runs, st.checked, st.cut, st.max_clip, st.max_invw, st.max_sx, st.max_sy, st.max_sz, st.attr_bad,
             st.flag_bad, rsp_us, pass ? "PASS" : "FAIL");

  tstats_t ts = { 0 };
  for (u32 s = 1; s <= 8; s++) run_tri_test(s * 0x9E3779B9u, &ts);
  k64_printf(
      "[04] tris %u (slivers %u, rejected %u) hdr %u count %u edge %d slope %d shade %d/%d tex %d/%d w %d z %d/%d "
      "(base/deriv) rsp %u us cpu %u us\n",
      ts.tris, ts.slivers, ts.rejected, ts.hdr_bad, ts.count_bad, ts.edge, ts.slope, ts.shade, ts.shade_d, ts.tex,
      ts.tex_d, ts.texw, ts.z, ts.z_d, ts.rsp_us, ts.cpu_us);
  // Tolerances (s15.16 lsb): edges/slopes 1/256 px; shade 1/64 and 1/16 of a level; tex 4 units
  // of s10.5, W base 8 of 32767 (a scale difference, see cmp_tris); z 1/16 and 1/8 of a step.
  bool tpass = ts.tris > 0 && ts.hdr_bad == 0 && ts.count_bad == 0 && ts.edge <= 256 && ts.slope <= 256
               && ts.shade <= 1024 && ts.shade_d <= 4096 && ts.tex <= 0x40000 && ts.tex_d <= 0x40000
               && ts.texw <= 0x80000 && ts.z <= 0x1000 && ts.z_d <= 0x2000;
  k64_printf("[04] triangle setup -> %s\n", tpass ? "PASS" : "FAIL");
  k64_printf("[04] setup rsp words %u hash %08x\n", g_triwords, g_trihash);
  g_trihash = 0x811C9DC5u, g_triwords = 0;

  tstats_t cs = { 0 };
  vstats_t vs = { 0 };
  scene = 1;
  for (u32 s = 1; s <= 16; s++) run_clip_test(s * 0x85EBCA6Bu, &cs, &vs);
  scene = 0;
  k64_printf("[04] clip: %u verts made: clip %d lsb, screen %d, z %d, color %d, st %d\n",
             vs.n, vs.clip, vs.scr, vs.z, vs.color, vs.st);
  k64_printf(
      "[04] clip: %u tris cut, %u rejected -> %u out (slivers %u) hdr %u count %u edge %d slope %d (x at edge end %d) "
      "shade %d/%d tex %d/%d w %d z %d/%d (span %d/256 steps)\n",
      cs.cut, cs.rejected, cs.tris, cs.slivers, cs.hdr_bad, cs.count_bad, cs.edge, cs.slope, cs.xend, cs.shade,
      cs.shade_d, cs.tex, cs.tex_d, cs.texw, cs.z, cs.z_d, cs.z_span);
  // Clipped vertices: clip within 16 lsb, screen 1 s13.2 unit, z 8, color and st 2 (both
  // truncate). z: t comes from the vector reciprocal (D normalised to 17 bits, one Newton
  // step), +-2 lsb of 0.16 against an exact division, which shows as up to 7 z steps on
  // vertices cut right at the near plane (4 with the old restoring division).
  // Setup with the RSP's own vertices: stage B tolerances, except edges are judged by the X
  // error at the edge end (<= 1/16 px), z base 1/8 step and the z error at the far side of the
  // polygon (<= 128 steps): guard-band triangles span up to 4x the screen,
  // near-horizontal edges have slopes of 100 px/line and near the near plane z changes by
  // ~2000 steps per pixel, where the 15-16 bit 1/NZ' (~4e-5 relative) shows.
  bool cpass = cs.cut > 0 && cs.tris > 0 && vs.n > 0 && cs.hdr_bad == 0 && cs.count_bad == 0 &&
               vs.clip <= 16 && vs.scr <= 1 && vs.z <= 8 && vs.color <= 2 && vs.st <= 2 &&
               cs.edge <= 256 && cs.xend <= 0x1000 && cs.shade <= 1024 && cs.shade_d <= 4096 &&
               cs.tex <= 0x40000 && cs.tex_d <= 0x40000 && cs.texw <= 0x80000 && cs.z <= 0x2000 && cs.z_span <= 0x8000;
  k64_printf("[04] clipping -> %s\n", cpass ? "PASS" : "FAIL");
  k64_printf("[04] clip rsp words %u hash %08x\n", g_triwords, g_trihash);

  u32 lbad = 0, lchecked = 0;
  s32 lmaxf = 0;
  for (u32 s = 1; s <= 8; s++) run_light_test(s * 0x27D4EB2Fu, &lbad, &lchecked, &lmaxf);
  bool lpass = lchecked > 0 && lbad == 0 && lmaxf <= 2;
  k64_printf("[04] lighting: %u channels, %u differ from the fixed-point model, float error %d -> %s\n",
             lchecked, lbad, lmaxf, lpass ? "PASS" : "FAIL");

  u32 pbad = 0, pchecked = 0;
  s32 pmaxf = 0;
  rsq_init();
  for (u32 s = 1; s <= 8; s++) run_plight_test(s * 0x7FEB352Du, &pbad, &pchecked, &pmaxf);
  bool ppass = pchecked > 0 && pbad == 0 && pmaxf <= 2;
  k64_printf("[04] point lights: %u channels, %u differ from the fixed-point model, float error %d -> %s\n",
             pchecked, pbad, pmaxf, ppass ? "PASS" : "FAIL");

  u32 gbad = 0, gchecked = 0;
  s32 gmaxf = 0;
  for (u32 s = 1; s <= 8; s++) run_texgen_test(s * 0x9E3779B9u, &gbad, &gchecked, &gmaxf);
  bool gpass = gchecked > 0 && gbad == 0 && gmaxf <= 2;
  k64_printf("[04] texgen: %u coordinates, %u differ from the fixed-point model, float error %d -> %s\n",
             gchecked, gbad, gmaxf, gpass ? "PASS" : "FAIL");

  u32 cbad = 0, cchecked = 0;
  for (u32 s = 1; s <= 8; s++) run_colidx_test(s * 0x165667B1u, &cbad, &cchecked);
  bool cipass = cchecked > 0 && cbad == 0;
  k64_printf("[04] indexed colours: %u vertices, %u wrong -> %s\n", cchecked, cbad, cipass ? "PASS" : "FAIL");

  u32 ibad = 0, ichecked = 0;
  for (u32 s = 1; s <= 8; s++) run_ilv_test(s * 0x61C88647u, &ibad, &ichecked);
  bool ipass = ichecked > 0 && ibad == 0;
  k64_printf("[04] interleaved VTX: %u vertices, %u differ from plain VTX -> %s\n", ichecked, ibad,
             ipass ? "PASS" : "FAIL");

  u32 mchecked = 0, mstatus = 0;
  s32 merr = 0;
  for (u32 s = 1; s <= 32 && !mstatus; s++) run_mstack_test(s * 0x2545F491u, &mchecked, &merr, &mstatus);
  // Tolerance: 4 lsb of s15.16 per entry of vp x top. Each product truncates its four f x f
  // partial products (< 4 lsb, always downwards) and the chain carries earlier truncations
  // through later translations; measured 3.1 lsb over up to 8 products.
  bool mpass = mchecked > 0 && mstatus == 0 && merr <= 64;
  k64_printf("[04] matrix stack: %u vertices, clip error %d/16 lsb per entry vs CPU float stack, status %x -> %s\n",
             mchecked, merr, mstatus, mpass ? "PASS" : "FAIL");
  // View lights: 16-bit products on the scaled-down dirs and the 32-bit rsq vs float.
  bool lvpass = mstatus == 0 && ms_lerr <= 48;
  k64_printf("[04] view lights: dir error %d lsb (Q14) vs k64_kgfx_lights_dir -> %s\n", ms_lerr,
             lvpass ? "PASS" : "FAIL");
  mpass = mpass && lvpass;
  bool spass = sprite_tests();
  morph_tests();
  gbi_tests();
  jump_tests();
  k64_rdp_wait_idle();
  k64_display_show(fb0);

  for (;;) {
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_rdp_clear(k64_rgba16(16, 20, 40, 255) * 0x10001u, false);
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  04 kgfx self-test");
    k64_text_printf(8, 32, 0xC0C0C0FF, "%u runs, %u vertices", runs, st.checked);
    k64_text_printf(8, 48, 0xC0C0C0FF, "clip err  %d (exact)", st.max_clip);
    k64_text_printf(8, 60, 0xC0C0C0FF, "1/w err   %u lsb", st.max_invw);
    k64_text_printf(8, 72, 0xC0C0C0FF, "screen    x %d  y %d  z %d", st.max_sx, st.max_sy, st.max_sz);
    k64_text_printf(8, 84, 0xC0C0C0FF, "attr %u  flags %u", st.attr_bad, st.flag_bad);
    k64_text_printf(8, 100, 0xC0C0C0FF, "32 verts on RSP: %u us", rsp_us);
    k64_text_printf(8, 124, pass ? 0x40FF40FF : 0xFF4040FF, "vertices  %s", pass ? "PASS" : "FAIL");
    k64_text_printf(8, 148, 0xC0C0C0FF, "%u tris (+%u slivers) vs CPU setup", ts.tris - ts.slivers, ts.slivers);
    k64_text_printf(8, 160, 0xC0C0C0FF, "edge %d slope %d  shade %d/%d", ts.edge, ts.slope, ts.shade, ts.shade_d);
    k64_text_printf(8, 172, 0xC0C0C0FF, "tex %d/%d  z %d/%d lsb", ts.tex, ts.tex_d, ts.z, ts.z_d);
    k64_text_printf(8, 184, 0xC0C0C0FF, "64 tris: RSP %u us  CPU %u us", ts.rsp_us / 8, ts.cpu_us / 8);
    k64_text_printf(8, 200, tpass ? 0x40FF40FF : 0xFF4040FF, "triangles %s", tpass ? "PASS" : "FAIL");
    k64_text_printf(8, 212, spass ? 0x40FF40FF : 0xFF4040FF, "sprites   %s", spass ? "PASS" : "FAIL");
    k64_rdp_wait_idle();
    k64_display_show(fb);
  }
}
