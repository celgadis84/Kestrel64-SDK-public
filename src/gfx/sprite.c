// kestrel64-sdk — 2D sprites: flip / scale / rotate blits, TMEM chunking, 2D mode helpers.
#include <k64/sprite.h>
#include <k64/fmath.h>
#include <k64/debug.h>

#define SPR_TILE 2      // render tile used by the blits (text uses 3, the load tile is 7)

enum { M_COPY, M_BLEND, M_TINT, M_ADD, M_FLASH };
static struct { int mode; u32 prim; } st = { M_COPY, 0 };

void k64_2d_mode_copy(void)          { st.mode = M_COPY; }
void k64_2d_mode_blend(u8 alpha)     { st.mode = M_BLEND; st.prim = 0xFFFFFF00u | alpha; }
void k64_2d_mode_tint(u32 rgba)      { st.mode = M_TINT; st.prim = rgba; }
void k64_2d_mode_additive(u8 alpha)  { st.mode = M_ADD; st.prim = 0xFFFFFF00u | alpha; }
void k64_2d_mode_flash(u32 rgba)     { st.mode = M_FLASH; st.prim = rgba; }

// Other modes + combiner + colors for one blit. `copy` is only passed when COPY is valid.
static void apply_mode(const k64_tex_t *t, bool copy, bool filter) {
  u64 om, cc = K64_CC_TEX_PRIM;
  u32 prim = st.prim;
  u64 blend_in = K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, 0, 0, 0, 0);
  switch (st.mode) {
  case M_BLEND: case M_TINT: om = K64_OM_1C_XLU; break;
  case M_FLASH:                               // silhouette: prim colour, texel alpha x prim alpha
    om = K64_OM_1C_XLU;
    cc = K64_CC_1CYC(CC_ZERO, CC_ZERO, CC_C_ZERO, CC_PRIM, CA_TEX0, CA_ZERO, CA_PRIM, CA_ZERO);
    break;
  case M_ADD:
    om = K64_OM_BASE | K64_OM_CYCLE_1 | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ |
         K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_ONE, 0, 0, 0, 0);
    break;
  default:                                    // copy mode requested: COPY itself or its 1-cycle cutout twin
    om = copy ? K64_OM_COPY_ALPHA : (K64_OM_BASE | K64_OM_CYCLE_1 | K64_OM_ALPHA_COMPARE | blend_in);
    cc = K64_CC_TEX;
    break;
  }
  om |= k64_tex_tlut_mode(t) | (filter ? K64_OM_SAMPLE_BILINEAR : 0);
  k64_rdp_set_other_modes(om);
  k64_rdp_set_combine(cc);
  if (st.mode == M_COPY) k64_rdp_set_blend_color(0x00000001);   // alpha-compare threshold
  else k64_rdp_set_prim_color(prim);
}

static inline int iround(float v) { return k64_floori(v + 0.5f); }
static inline s16 sat16(s32 v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : (s16)v; }

typedef struct {
  float x, y, ox, oy, sx, sy;     // pivot, scaled-sprite pivot, |scale|
  float c, s;                     // cos, sin of the angle
  int rx, ry, rw, rh;             // source rectangle
  bool fx, fy;                    // net flips
  float org_s, org_t;             // texel coordinates of the loaded tile's (0, 0)
  bool copy;
  int fbw, fbh;
} ctx_t;

// Displayed (flipped) coordinate of source texel position u / v.
static inline float disp_x(const ctx_t *k, float u) { return k->fx ? k->rx + k->rw - u : u - k->rx; }
static inline float disp_y(const ctx_t *k, float v) { return k->fy ? k->ry + k->rh - v : v - k->ry; }

// Axis-aligned chunk [u0,u1) x [v0,v1): one texture rectangle.
static void chunk_rect(const ctx_t *k, float u0, float u1, float v0, float v1) {
  float xa = k->x + k->sx * (disp_x(k, u0) - k->ox), xb = k->x + k->sx * (disp_x(k, u1) - k->ox);
  float ya = k->y + k->sy * (disp_y(k, v0) - k->oy), yb = k->y + k->sy * (disp_y(k, v1) - k->oy);
  int xl = iround(xa < xb ? xa : xb), xr = iround(xa < xb ? xb : xa);
  int yt = iround(ya < yb ? ya : yb), yb2 = iround(ya < yb ? yb : ya);
  if (xr <= xl || yb2 <= yt) return;
  float dudx = (u1 - u0) / (xb - xa), dvdy = (v1 - v0) / (yb - ya);   // texels per pixel, signed
  if (xl < 0) xl = 0;
  if (yt < 0) yt = 0;
  if (xr > k->fbw) xr = k->fbw;
  if (yb2 > k->fbh) yb2 = k->fbh;
  if (xr <= xl || yb2 <= yt) return;
  // Texel position at the centre of the first pixel, relative to the tile origin, s10.5.
  float s0 = u0 + (xl + 0.5f - xa) * dudx - k->org_s;
  float t0 = v0 + (yt + 0.5f - ya) * dvdy - k->org_t;
  s32 dsdx = iround(dudx * 1024.f), dtdy = iround(dvdy * 1024.f);
  int x1 = xr * 4, y1 = yb2 * 4;
  if (k->copy) { x1 -= 4; y1 -= 4; dsdx *= 4; }                // copy: inclusive end, 4 texels / clock
  k64_rdp_put2(k64_rdpc_tex_rect0(SPR_TILE, xl * 4, yt * 4, x1, y1),
               k64_rdpc_tex_rect1(sat16(iround(s0 * 32.f)), sat16(iround(t0 * 32.f)), sat16(dsdx), sat16(dtdy)));
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  k64_rdps.stat_prims++;
}

// Rotated chunk: the quad as two textured triangles.
static void chunk_quad(const ctx_t *k, float u0, float u1, float v0, float v1) {
  const float cu[4] = { u0, u1, u1, u0 }, cv[4] = { v0, v0, v1, v1 };
  // Texture coordinate change per screen pixel, to sample at pixel centres (the RDP evaluates
  // attributes at the pixel's top-left corner).
  float fxs = k->fx ? -1.f : 1.f, fys = k->fy ? -1.f : 1.f;
  float hu = 0.5f * fxs * (k->c + k->s) / k->sx;
  float hv = 0.5f * fys * (k->c - k->s) / k->sy;
  k64_svtx_t v[4];
  for (int i = 0; i < 4; i++) {
    float dx = k->sx * (disp_x(k, cu[i]) - k->ox), dy = k->sy * (disp_y(k, cv[i]) - k->oy);
    v[i] = (k64_svtx_t){ .x = k->x + k->c * dx - k->s * dy, .y = k->y + k->s * dx + k->c * dy,
                         .inv_w = 1.f, .s = cu[i] - k->org_s + hu, .t = cv[i] - k->org_t + hv };
  }
  k64_rdp_tri(K64_TRI_TEX, SPR_TILE, &v[0], &v[1], &v[2]);
  k64_rdp_tri(K64_TRI_TEX, SPR_TILE, &v[0], &v[2], &v[3]);
}

void k64_2d_blit(const k64_tex_t *t, const k64_blit_t *b) {
  ctx_t k;
  int rx = b->rx, ry = b->ry, rw = b->rw ? b->rw : t->width, rh = b->rh ? b->rh : t->height;
  if (b->rw == 0 && b->rh == 0) rx = ry = 0;
  if (rx < 0 || ry < 0 || rx + rw > t->width || ry + rh > t->height || rw <= 0 || rh <= 0) return;
  if (b->sx == 0.f || b->sy == 0.f) return;
  k.rx = rx; k.ry = ry; k.rw = rw; k.rh = rh;
  k.sx = b->sx < 0 ? -b->sx : b->sx; k.sy = b->sy < 0 ? -b->sy : b->sy;
  k.fx = ((b->flags & K64_BLIT_FLIPX) != 0) != (b->sx < 0);
  k.fy = ((b->flags & K64_BLIT_FLIPY) != 0) != (b->sy < 0);
  k.x = b->x; k.y = b->y; k.ox = b->ox; k.oy = b->oy;
  bool axis = b->angle == 0.f;
  k.c = axis ? 1.f : k64_cosf(b->angle); k.s = axis ? 0.f : k64_sinf(b->angle);
  k.fbw = (int)k64_rdps.att_w; k.fbh = (int)k64_rdps.att_h;

  // COPY: 4 texels per clock, so no X scale / X flip / rotation; 16bpp RGBA texels, 16bpp target.
  bool filter = (b->flags & K64_BLIT_FILTER) != 0;
  k.copy = st.mode == M_COPY && axis && k.sx == 1.f && !k.fx && !filter &&
           t->fmt == K64_FMT_RGBA && t->siz == K64_SIZ_16 && k64_rdps.att_siz == K64_SIZ_16;
  apply_mode(t, k.copy, filter);

  bool whole = k64_tex_sub_fits(t, t->width, t->height);
  u32 bits = t->siz == K64_SIZ_4 ? 4 : t->siz == K64_SIZ_8 ? 8 : t->siz == K64_SIZ_16 ? 16 : 32;
  u32 cw = 128 * 8 / bits, ch = 256;                           // chunk: 128-byte rows
  while (ch > 1 && !k64_tex_sub_fits(t, cw, ch)) ch >>= 1;
  if (whole) {
    k64_rdp_load_tex(SPR_TILE, 0, t, K64_TEX_CLAMP, K64_TEX_CLAMP);
    k.org_s = k.org_t = 0.f;
    cw = t->width; ch = t->height;
  }
  for (int gy = whole ? 0 : ry; gy < ry + rh; gy += ch) {
    int v1 = gy + (int)ch < ry + rh ? gy + (int)ch : ry + rh;
    int v0 = gy < ry ? ry : gy;
    for (int gx = whole ? 0 : rx / (int)cw * (int)cw; gx < rx + rw; gx += cw) {
      int u0 = gx < rx ? rx : gx, u1 = gx + (int)cw < rx + rw ? gx + (int)cw : rx + rw;
      if (!whole) {
        k64_rdp_load_tex_sub(SPR_TILE, 0, t, gx, gy, u1 - gx, v1 - gy);
        k.org_s = (float)gx; k.org_t = (float)gy;
      }
      if (axis) chunk_rect(&k, (float)u0, (float)u1, (float)v0, (float)v1);
      else      chunk_quad(&k, (float)u0, (float)u1, (float)v0, (float)v1);
    }
    if (whole) break;
  }
}

void k64_2d_sprite(const k64_tex_t *t, int x, int y) {
  k64_blit_t b = k64_blit_init((float)x, (float)y);
  k64_2d_blit(t, &b);
}

// ---- sprite batches (same maths as the RSP SPRITES overlay, src/rsp/kgfx/sprites.S) ----
bool k64_2d_sprites_begin(const k64_tex_t *t) {
  if (!k64_tex_sub_fits(t, t->width, t->height)) return false;
  apply_mode(t, false, false);
  k64_rdp_load_tex(SPR_TILE, 0, t, K64_TEX_CLAMP, K64_TEX_CLAMP);
  return true;
}

bool k64_2d_sprites_begin_copy(const k64_tex_t *t) {
  if (!k64_tex_sub_fits(t, t->width, t->height) || t->fmt != K64_FMT_RGBA || t->siz != K64_SIZ_16 ||
      k64_rdps.att_siz != K64_SIZ_16) return false;
  int m = st.mode;
  st.mode = M_COPY;
  apply_mode(t, true, false);
  st.mode = m;
  k64_rdp_load_tex(SPR_TILE, 0, t, K64_TEX_CLAMP, K64_TEX_CLAMP);
  return true;
}

bool k64_kgfx_sprite_rot(k64_kgfx_sprite_rot_t *r, float x, float y, float sx, float sy, float angle,
                         u32 s, u32 t, u32 w, u32 h, u32 color, const s16 *clip) {
  static const s8 du[4] = { -1, 1, 1, -1 }, dv[4] = { -1, -1, 1, 1 };
  float c = k64_cosf(angle), sn = k64_sinf(angle);
  float hw = 0.5f * sx * (float)w, hh = 0.5f * sy * (float)h;
  float ux = c * hw, uy = sn * hw, vx = -sn * hh, vy = c * hh;   // half axes, turned
  s32 x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
  for (int i = 0; i < 4; i++) {
    s32 px = iround((x + du[i] * ux + dv[i] * vx) * 4.f), py = iround((y + du[i] * uy + dv[i] * vy) * 4.f);
    x0 = px < x0 ? px : x0; x1 = px > x1 ? px : x1;
    y0 = py < y0 ? py : y0; y1 = py > y1 ? py : y1;
    r->c[i] = (k64_kgfx_corner_t){ (s16)(px - 2), (s16)(py - 2), (s16)((s + (du[i] > 0 ? w : 0)) << 5),
                                   (s16)((t + (dv[i] > 0 ? h : 0)) << 5) };
  }
  r->color = (u16)(color & 15);
  r->pad[0] = r->pad[1] = r->pad[2] = 0;
  return !clip || (x1 > clip[0] * 4 && x0 < clip[2] * 4 && y1 > clip[1] * 4 && y0 < clip[3] * 4);
}

// K64_SPR_ROT: the same triangles through the CPU setup.
static void sprites_rot(const k64_kgfx_sprites_t *b) {
  const k64_kgfx_sprite_rot_t *q = (const k64_kgfx_sprite_rot_t *)(const void *)b->spr;
  const u32 cmask = (b->flags & K64_SPR_COLOR) ? 15 : 0;
  s32 last = (b->flags & K64_SPR_COLOR) ? -1 : 0;
  for (u32 i = 0; i < b->count; i++, q++) {
    s32 ci = q->color & (s32)cmask;
    if (ci != last) {
      k64_rdp_put(k64_rdpc_prim_color(b->pal[ci], 0, 0));
      k64_rdps.prim_color = b->pal[ci];
      last = ci;
    }
    k64_svtx_t v[4];
    for (int k = 0; k < 4; k++)
      v[k] = (k64_svtx_t){ .x = q->c[k].x * 0.25f, .y = q->c[k].y * 0.25f, .inv_w = 1.f,
                           .s = q->c[k].s * (1.f / 32.f), .t = q->c[k].t * (1.f / 32.f) };
    k64_rdp_tri(K64_TRI_TEX, b->tile, &v[0], &v[1], &v[2]);
    k64_rdp_tri(K64_TRI_TEX, b->tile, &v[0], &v[2], &v[3]);
  }
}

void k64_2d_sprites(const k64_kgfx_sprites_t *b) {
  if (b->flags & K64_SPR_ROT) {
    sprites_rot(b);
    return;
  }
  const s32 cx0 = b->clip[0], cy0 = b->clip[1], cx1 = b->clip[2], cy1 = b->clip[3];
  const u32 tile = (u32)b->tile << 24;
  // COPY: the end pixel is inclusive (x1, y1 one pixel less) and dsdx counts 4 texels a clock
  const u32 op = (b->flags & K64_SPR_COPY) ? 0x24000000u - 0x4004u : 0x24000000u;
  const u32 dsh = (b->flags & K64_SPR_COPY) ? 18 : 16;
  const u32 cmask = (b->flags & K64_SPR_COLOR) ? 15 : 0;
  s32 last = (b->flags & K64_SPR_COLOR) ? -1 : 0;           // colour index sent last
  for (u32 i = 0; i < b->count; i++) {
    const k64_kgfx_sprite_t *p = &b->spr[i];
    s32 W = ((s32)p->scale * p->w7 * 2 + 0x8000) >> 16;     // vmulf: (scale * w + 128) >> 8
    s32 H = ((s32)p->scale * p->h7 * 2 + 0x8000) >> 16;
    if (W == 0 || H == 0) continue;
    s32 xl = p->x, yt = p->y, xr = xl + W, yb = yt + H, dx = 0, dy = 0;
    if (xl < cx0 || yt < cy0 || xr > cx1 || yb > cy1) {     // cut to the clip rectangle
      dx = cx0 - xl > 0 ? cx0 - xl : 0;
      dy = cy0 - yt > 0 ? cy0 - yt : 0;
      xl += dx; yt += dy;
      if (xr > cx1) xr = cx1;
      if (yb > cy1) yb = cy1;
      if (xl >= xr || yt >= yb) continue;
    }
    s32 R = p->step, sq = (s16)p->s, tq = (s16)p->t;
    s32 fxm = sq >> 31, fym = tq >> 31;                      // 0 / -1: flipped
    s32 Tx = (((2 * dx + 1) * R + 32 + fxm) >> 6 ^ fxm) - fxm;   // 1/32 texel past the first
    s32 Ty = (((2 * dy + 1) * R + 32 + fym) >> 6 ^ fym) - fym;
    s32 s0 = ((sq & 0x3FF) << 5) + Tx, t0 = ((tq & 0x3FF) << 5) + Ty;
    s32 dsdx = (R ^ fxm) - fxm, dtdy = (R ^ fym) - fym;
    s32 ci = (sq >> 10) & (s32)cmask;
    if (ci != last) {
      k64_rdp_put(k64_rdpc_prim_color(b->pal[ci], 0, 0));
      k64_rdps.prim_color = b->pal[ci];
      last = ci;
    }
    u64 w0 = ((u64)(op + ((u32)xr << 14 | (u32)yb << 2)) << 32) | (tile | (u32)xl << 14 | (u32)yt << 2);
    u64 w1 = ((u64)((u32)s0 << 16 | ((u32)t0 & 0xFFFF)) << 32) | ((u32)dsdx << dsh | ((u32)dtdy & 0xFFFF));
    k64_rdp_put2(w0, w1);
    k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
    k64_rdps.stat_prims++;
  }
}

// ---- big scaled sprites in TMEM bands ----
u32 k64_sprite_band_plan(k64_band_t *out, u32 max_out, int y, u32 rows, u32 scale, u32 max_rows) {
  u32 n = 0;
  if (!max_rows) max_rows = 1;
  for (u32 r0 = 0; r0 < rows && n < max_out; r0 += max_rows) {
    u32 r1 = r0 + max_rows < rows ? r0 + max_rows : rows;
    out[n].y0 = (s16)(y + (int)((r0 * scale + 128) >> 8));
    out[n].y1 = (s16)(y + (int)((r1 * scale + 128) >> 8));
    out[n].row = (u16)r0;
    out[n].rows = (u16)(r1 - r0);
    n++;
  }
  return n;
}

void k64_2d_blit_bands(const k64_tex_t *t, int x, int y, int rx, int ry, int rw, int rh, u32 scale_x,
                       u32 scale_y, u32 flags, const s16 *clip) {
  if (rw <= 0 || rh <= 0 || rx < 0 || ry < 0 || rx + rw > t->width || ry + rh > t->height ||
      !scale_x || !scale_y || scale_x > 16383 || scale_y > 16383) return;
  int cx0 = 0, cy0 = 0, cx1 = (int)k64_rdps.att_w, cy1 = (int)k64_rdps.att_h;
  if (clip) {
    if (clip[0] > cx0) cx0 = clip[0];
    if (clip[1] > cy0) cy0 = clip[1];
    if (clip[2] < cx1) cx1 = clip[2];
    if (clip[3] < cy1) cy1 = clip[3];
  }
  int W = (int)((scale_x * (u32)rw + 128) >> 8);
  int xl = x, xr = x + W;
  if (xr <= cx0 || xl >= cx1 || W <= 0) return;
  bool fx = (flags & K64_BLIT_FLIPX) != 0;
  int x0 = rx & ~15, lw = rx + rw - x0;                    // columns loaded: from the 16-aligned start
  u32 bits = t->siz == K64_SIZ_4 ? 4 : t->siz == K64_SIZ_8 ? 8 : t->siz == K64_SIZ_16 ? 16 : 32;
  // Rows per band: the most that fit TMEM for this width.
  u32 max_rows = 0;
  for (u32 r = 1; r <= (u32)rh && k64_tex_sub_fits(t, (u32)lw, r); r++) max_rows = r;
  (void)bits;
  if (!max_rows) return;                                   // one row does not fit: too wide
  k64_band_t bands[64];
  u32 nb = k64_sprite_band_plan(bands, 64, y, (u32)rh, scale_y, max_rows);
  apply_mode(t, false, false);
  const float dudx = 256.f / (float)scale_x, dvdy = 256.f / (float)scale_y;   // texels per pixel
  const s32 dsdx = iround(dudx * 1024.f), dtdy = iround(dvdy * 1024.f);
  int ya = y;
  (void)ya;
  for (u32 i = 0; i < nb; i++) {
    const k64_band_t *b = &bands[i];
    int yt = b->y0, yb = b->y1;
    if (yb <= yt) continue;
    if (yt < cy0) yt = cy0;
    if (yb > cy1) yb = cy1;
    if (yb <= yt) continue;
    int xa = xl < cx0 ? cx0 : xl, xb = xr > cx1 ? cx1 : xr;
    // Texel row (relative to the band's first row) at the centre of line yt: exact position
    // of the sprite's row `b->row` is y + row * scale / 256.
    float rowy = (float)y + (float)b->row * (float)scale_y * (1.f / 256.f);
    float tt = ((float)yt + 0.5f - rowy) * dvdy;
    if (tt < 0.f) tt = 0.f;
    float ss;
    if (!fx) ss = (float)(rx - x0) + ((float)xa + 0.5f - (float)xl) * dudx;
    else ss = (float)(rx + rw - x0) - ((float)xa + 0.5f - (float)xl) * dudx;
    k64_rdp_load_tex_sub(SPR_TILE, 0, t, (u32)x0, (u32)(ry + b->row), (u32)lw, b->rows);
    k64_rdp_put2(k64_rdpc_tex_rect0(SPR_TILE, (u32)(xa * 4), (u32)(yt * 4), (u32)(xb * 4), (u32)(yb * 4)),
                 k64_rdpc_tex_rect1(sat16(iround(ss * 32.f)), sat16(iround(tt * 32.f)),
                                    sat16(fx ? -dsdx : dsdx), sat16(dtdy)));
    k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
    k64_rdps.stat_prims++;
  }
}
