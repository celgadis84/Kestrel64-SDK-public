// kestrel64-sdk — fx kit: planar reflections (see k64/fx/mirror.h).
#include <k64/fx/mirror.h>
#include <k64/fmath.h>
#include <k64/mem.h>
#include <k64/rdp.h>
#include <k64/rdpmode.h>
#include <k64/tri.h>
#include <k64/debug.h>

// Layer pass: vertex x, y in quarter pixels and W constant, so x / W * scale is the position
// exactly (integer matrix entries; a 1/w matrix would lose pixels to 16.16 rounding) and texture
// coordinates interpolate linearly on screen. W bounds the coordinates (clip test against W).
#define LAYER_W    4096.f
#define VTX_PER_TILE 12    // a convex polygon of <= 8 sides cut by 4 lines
#define MAX_RDP_HEAD 3     // sync + modes before the first tile
#define TILE_CMDS  8       // list commands per tile at most (RDP, VTX, fan of <= 10 triangles)

void k64_mirror_reflect(k64_mat4_t *out, k64_vec3_t n, float d) {
  const float v[3] = { n.x, n.y, n.z };
  k64_mat4_identity(out);
  for (int c = 0; c < 3; c++) {
    for (int r = 0; r < 3; r++) out->m[c][r] -= 2.f * v[r] * v[c];
    out->m[3][c] = 2.f * d * v[c];
  }
}

void k64_mirror_init(k64_mirror_t *m, u32 w, u32 h, u32 shift) {
  u32 rw = w >> shift, rh = h >> shift;
  K64_ASSERT(rw % 16 == 0 && rh);
  *m = (k64_mirror_t){ .sw = w, .sh = h, .shift = shift, .zbias = 24.f / 32767.f };
  m->color = k64_mem_alloc(K64_ZONE_FB, rw * rh * 2, 64);
  m->z = k64_mem_alloc(K64_ZONE_Z, rw * rh * 2, 64);
  m->tex = (k64_tex_t){ .width = (u16)rw, .height = (u16)rh, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                        .line_bytes = (u16)(rw * 2), .tmem_line = (u16)(rw * 2 / 8), .pixels = m->color };
  k64_viewport_set(&m->vp, rw, rh);
  k64_dcache_writeback(&m->vp, sizeof m->vp);
  // Layer: screen quarter pixels = X * LAYER_W / W with W = LAYER_W, depth z' / 32768.
  k64_viewport_set(&m->layer_vp, w, h);
  for (int i = 0; i < 8; i += 4) {
    m->layer_vp.scale[i] = m->layer_vp.scale[i + 1] = (s16)LAYER_W;
    m->layer_vp.trans[i] = m->layer_vp.trans[i + 1] = 0;
  }
  k64_viewport_wnorm(&m->layer_vp, LAYER_W * 0.5f, LAYER_W * 1.5f);
  k64_dcache_writeback(&m->layer_vp, sizeof m->layer_vp);
  k64_mat4_t lm;
  k64_mat4_identity(&lm);
  lm.m[2][2] = LAYER_W / 32768.f;
  lm.m[3][3] = LAYER_W;
  k64_mtx_to_fixed(&m->layer_mtx, &lm);
  k64_dcache_writeback(&m->layer_mtx, sizeof m->layer_mtx);
  u32 ts = 32u << shift;
  m->cap_tiles = ((w - 1) / ts + 1) * ((h - 1) / ts + 1);
  m->vtx = k64_mem_alloc(K64_ZONE_HEAP, m->cap_tiles * VTX_PER_TILE * sizeof(k64_vtx_t), 16);
  m->rdp = k64_mem_alloc(K64_ZONE_HEAP, (m->cap_tiles * K64_TEX_SUB_CMDS + MAX_RDP_HEAD) * sizeof(u64), 8);
  m->list = k64_mem_alloc(K64_ZONE_HEAP, (m->cap_tiles * TILE_CMDS + 16) * sizeof(u64), 8);
}

void k64_mirror_begin(k64_mirror_t *m, const k64_mat4_t *viewproj, k64_vec3_t n, float d, u32 clear) {
  k64_mat4_t r;
  m->n = n;
  m->d = d;
  k64_mirror_reflect(&r, n, d);
  k64_mat4_mul(&m->viewproj, viewproj, &r);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, m->tex.width, m->tex.height, m->color, m->z);
  k64_rdp_clear(clear, true);
}

// A polygon vertex: screen x, y, depth z (0..1), 1/w and the world position / w, all linear in
// screen space (the world position comes back exact as p / (1/w)).
typedef struct { float x, y, z, iw, px, py, pz; } mv_t;
#define MAXV 16

static mv_t lerp(const mv_t *a, const mv_t *b, float t) {
  return (mv_t){ a->x + (b->x - a->x) * t, a->y + (b->y - a->y) * t, a->z + (b->z - a->z) * t,
                 a->iw + (b->iw - a->iw) * t, a->px + (b->px - a->px) * t, a->py + (b->py - a->py) * t,
                 a->pz + (b->pz - a->pz) * t };
}

// Clips a screen polygon to x (axis 0) or y (axis 1) >= v (sign 1) or <= v (sign -1).
static u32 clip(mv_t *out, const mv_t *in, u32 n, int axis, float v, float sign) {
  u32 k = 0;
  for (u32 i = 0; i < n; i++) {
    const mv_t *a = &in[i], *b = &in[(i + 1) % n];
    float da = ((axis ? a->y : a->x) - v) * sign, db = ((axis ? b->y : b->x) - v) * sign;
    if (da >= 0.f) out[k++] = *a;
    if ((da >= 0.f) != (db >= 0.f) && k < MAXV) out[k++] = lerp(a, b, da / (da - db));
    if (k >= MAXV) break;
  }
  return k;
}

void k64_mirror_emit(k64_mirror_t *m, k64_kgfx_list_t *l, const k64_mat4_t *viewproj, k64_vec3_t eye,
                     const k64_vec3_t *poly, u32 n, float f0, float f90, u8 r, u8 g, u8 b) {
  K64_ASSERT(n >= 3 && n <= 8);
  m->tris = 0;
  // Clip space, cut at the near plane (z >= -w); the world position is linear there.
  float c[MAXV][4], cc[MAXV][4];
  k64_vec3_t p[MAXV], pc[MAXV];
  const k64_mat4_t *M = viewproj;
  for (u32 i = 0; i < n; i++) {
    k64_vec3_t q = poly[i];
    for (int k = 0; k < 4; k++) c[i][k] = M->m[0][k] * q.x + M->m[1][k] * q.y + M->m[2][k] * q.z + M->m[3][k];
    p[i] = q;
  }
  u32 k = 0;
  for (u32 i = 0; i < n; i++) {
    u32 j = (i + 1) % n;
    float da = c[i][2] + c[i][3], db = c[j][2] + c[j][3];
    if (da >= 0.f) { for (int e = 0; e < 4; e++) cc[k][e] = c[i][e]; pc[k++] = p[i]; }
    if ((da >= 0.f) != (db >= 0.f)) {
      float t = da / (da - db);
      for (int e = 0; e < 4; e++) cc[k][e] = c[i][e] + (c[j][e] - c[i][e]) * t;
      pc[k++] = k64_vec3_add(p[i], k64_vec3_scale(k64_vec3_sub(p[j], p[i]), t));
    }
  }
  if (k < 3) return;
  mv_t s[MAXV];
  float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
  for (u32 i = 0; i < k; i++) {
    float iw = 1.f / (cc[i][3] > 1e-4f ? cc[i][3] : 1e-4f);
    s[i] = (mv_t){ (cc[i][0] * iw * 0.5f + 0.5f) * m->sw, (0.5f - cc[i][1] * iw * 0.5f) * m->sh,
                   cc[i][2] * iw * 0.5f + 0.5f - m->zbias, iw, pc[i].x * iw, pc[i].y * iw, pc[i].z * iw };
    if (s[i].x < minx) minx = s[i].x;
    if (s[i].x > maxx) maxx = s[i].x;
    if (s[i].y < miny) miny = s[i].y;
    if (s[i].y > maxy) maxy = s[i].y;
  }

  // Screen tiles of 32 x 32 reflection texels: with the bilinear neighbour a load of 48 x 33
  // texels (16-bit) = 3168 bytes of TMEM.
  const u32 T = 32;
  u32 ts = T << m->shift, rw = m->tex.width, rh = m->tex.height;
  float sc = 1.f / (float)(1u << m->shift);
  int tx0 = (int)k64_floorf(minx / ts), tx1 = (int)k64_floorf(maxx / ts);
  int ty0 = (int)k64_floorf(miny / ts), ty1 = (int)k64_floorf(maxy / ts);
  if (tx0 < 0) tx0 = 0;
  if (ty0 < 0) ty0 = 0;
  if (tx1 > (int)((m->sw - 1) / ts)) tx1 = (int)((m->sw - 1) / ts);
  if (ty1 > (int)((m->sh - 1) / ts)) ty1 = (int)((m->sh - 1) / ts);
  if (tx1 < tx0 || ty1 < ty0) return;

  u64 *rd = m->rdp;
  k64_vtx_t *vt = m->vtx;
  rd[0] = k64_rdpc_sync_pipe();
  rd[1] = k64_rdpc_other_modes(K64_OM_1C_XLU | K64_OM_SAMPLE_BILINEAR | K64_OM_Z_COMPARE);
  rd[2] = k64_rdpc_combine(K64_CC_1CYC(CC_TEX0, CC_ZERO, CC_SHADE, CC_D_ZERO, CA_ZERO, CA_ZERO, CA_ZERO, CA_SHADE));
  k64_kgfx_rdp(l, rd, 3 * sizeof(u64));
  rd += MAX_RDP_HEAD;
  k64_kgfx_viewport(l, &m->layer_vp);
  k64_kgfx_mtx(l, &m->layer_mtx);
  k64_kgfx_geommode(l, K64_TRI_Z | K64_TRI_TEX | K64_TRI_SHADE, 0, K64_KGFX_NO_FAR_CLIP);
  for (int ty = ty0; ty <= ty1; ty++)
    for (int tx = tx0; tx <= tx1; tx++) {
      mv_t a[MAXV], bb[MAXV];
      u32 q = clip(a, s, k, 0, (float)(tx * ts), 1.f);
      q = clip(bb, a, q, 0, (float)((tx + 1) * ts), -1.f);
      q = clip(a, bb, q, 1, (float)(ty * ts), 1.f);
      q = clip(bb, a, q, 1, (float)((ty + 1) * ts), -1.f);
      if (q < 3) continue;
      u32 lx = (u32)tx * T, ly = (u32)ty * T;
      u32 lw = lx + T + 16 <= rw ? T + 16 : rw - lx, lh = ly + T + 1 <= rh ? T + 1 : rh - ly;
      u32 nc = k64_tex_sub_cmds(rd, 0, 0, &m->tex, lx, ly, lw, lh);
      k64_kgfx_rdp(l, rd, nc * sizeof(u64));
      rd += nc;
      for (u32 i = 0; i < q; i++) {
        const mv_t *e = &bb[i];
        float iw = e->iw;
        k64_vec3_t w = { e->px / iw, e->py / iw, e->pz / iw };
        k64_vec3_t dv = k64_vec3_normalize(k64_vec3_sub(eye, w));
        float cs = k64_fabsf(k64_vec3_dot(dv, m->n)), u = 1.f - cs, u2 = u * u;
        float al = f0 + (f90 - f0) * u2 * u2 * u;
        // reflection texel under this pixel: its screen position >> shift (pixel centres)
        float zc = (e->z * 2.f - 1.f) * 32767.f;
        vt[i] = (k64_vtx_t){ (s16)k64_floorf(e->x * 4.f + 0.5f), (s16)k64_floorf(e->y * 4.f + 0.5f),
                             (s16)k64_clampf(zc, -32767.f, 32767.f), 0, r, g, b,
                             (u8)(k64_clampf(al, 0.f, 1.f) * 255.f),
                             (s16)k64_floorf(((e->x + 0.5f) * sc - 0.5f - lx) * 32.f + 0.5f),
                             (s16)k64_floorf(((e->y + 0.5f) * sc - 0.5f - ly) * 32.f + 0.5f) };
      }
      k64_kgfx_vtx(l, vt, q, 0);
      vt += q;
      for (u32 i = 1; i + 1 < q; i += 2) {
        if (i + 2 < q) { k64_kgfx_tri2(l, 0, i, i + 1, 0, i + 1, i + 2); m->tris += 2; }
        else           { k64_kgfx_tri(l, 0, i, i + 1); m->tris++; }
      }
    }
  k64_dcache_writeback(m->vtx, (u32)((u8 *)vt - (u8 *)m->vtx));
  k64_dcache_writeback(m->rdp, (u32)((u8 *)rd - (u8 *)m->rdp));
}

void k64_mirror_draw(k64_mirror_t *m, const k64_mat4_t *viewproj, k64_vec3_t eye, const k64_vec3_t *poly,
                     u32 n, float f0, float f90, u8 r, u8 g, u8 b) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, m->list, m->cap_tiles * TILE_CMDS + 16);
  k64_mirror_emit(m, &l, viewproj, eye, poly, n, f0, f90, r, g, b);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  k64_kgfx_wait();
  k64_rdp_forget();
  k64_rmode_forget();
  k64_tex_tmem_forget();
}
