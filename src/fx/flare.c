// kestrel64-sdk — fx kit: lens flare (see k64/fx/flare.h).
#include <k64/fx/flare.h>
#include <k64/fx/glow.h>
#include <k64/rdp.h>
#include <k64/tex.h>

static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }

void k64_flare_update(k64_flare_t *f, const k64_mat4_t *vp, k64_vec3_t d, const u16 *zbuf, int w, int h,
                      float dt) {
  // a direction projects like a point at infinity: w = 0 in the input
  float cx = vp->m[0][0] * d.x + vp->m[1][0] * d.y + vp->m[2][0] * d.z;
  float cy = vp->m[0][1] * d.x + vp->m[1][1] * d.y + vp->m[2][1] * d.z;
  float cw = vp->m[0][3] * d.x + vp->m[1][3] * d.y + vp->m[2][3] * d.z;
  float target = 0.f;
  f->on = false;
  if (cw > 0.01f) {
    float sx = (cx / cw * 0.5f + 0.5f) * (float)w;
    float sy = (0.5f - cy / cw * 0.5f) * (float)h;
    if (sx > -w * 0.25f && sx < w * 1.25f && sy > -h * 0.25f && sy < h * 1.25f) {
      f->on = true;
      f->sx = sx; f->sy = sy;
      if (!zbuf) {
        target = 1.f;
      } else {
        // 3x3 samples, 4 px apart: still at the cleared depth = sky = sun visible there
        const u16 *z = K64_KSEG1(zbuf);
        int seen = 0, total = 0;
        for (int j = -1; j <= 1; j++)
          for (int i = -1; i <= 1; i++) {
            int x = (int)sx + i * 4, y = (int)sy + j * 4;
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            total++;
            if (z[y * w + x] >= 0xFFF0) seen++;
          }
        target = total ? (float)seen / 9.f : 0.f;
      }
    }
  }
  float k = dt * 8.f;
  if (k > 1.f) k = 1.f;
  f->vis += (target - f->vis) * k;
  if (f->vis < 0.002f) f->vis = 0.f;
}

// One additive sprite of the atlas centred at (x, y), `size` px across, colour rgb x a.
static void sprite(int id, float x, float y, float size, u32 rgb, float a, int w, int h) {
  if (size < 2.f || a <= 0.004f) return;
  int sz = (int)size, x0 = (int)(x - size * 0.5f), y0 = (int)(y - size * 0.5f);
  if (x0 >= w || y0 >= h || x0 + sz <= 0 || y0 + sz <= 0) return;
  u32 al = (u32)(sat(a) * 255.f);
  k64_rdp_set_prim_color((rgb & 0xFFFFFF00u) | al);
  int st = (int)(32.f * 1024.f / size);
  k64_rdp_tex_rect(0, x0, y0, sz, sz, (id & 1) * 32, (id >> 1) * 32, st, st);
}

void k64_flare_draw(const k64_flare_t *f, const k64_glow_t *g, float strength, int w, int h) {
  if (!f->on || f->vis <= 0.f) return;
  float s = sat(strength) * f->vis;
  if (s <= 0.01f) return;
  k64_rdp_set_other_modes(K64_OM_BASE | K64_OM_CYCLE_1 | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ |
                          K64_OM_SAMPLE_BILINEAR |
                          K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_ONE, 0, 0, 0, 0));
  k64_rdp_set_combine(K64_CC_TEX_PRIM);
  k64_rdp_load_tex(0, 0, &g->atlas, K64_TEX_CLAMP, K64_TEX_CLAMP);
  float cx = w * 0.5f, cy = h * 0.5f;
  float vx = cx - f->sx, vy = cy - f->sy;           // sun -> centre
  float off = k64_sqrtf(vx * vx + vy * vy) / (w * 0.5f);
  float centre = sat(1.f - off);                    // 1 at the centre of the screen
  // the sun: soft halo + star burst
  sprite(K64_GLOW_SOFT, f->sx, f->sy, 70.f, 0xFFE6B000u, s * 0.55f, w, h);
  sprite(K64_GLOW_STAR, f->sx, f->sy, 48.f + 24.f * centre, 0xFFF8E800u, s * 0.9f, w, h);
  // ghosts along the line through the centre
  static const struct { float k, size; u8 id; u32 rgb; float a; } gh[] = {
    { 0.35f, 14.f, K64_GLOW_RING, 0x90FFA000u, 0.35f },
    { 0.60f, 6.f,  K64_GLOW_SOFT, 0xFFC08000u, 0.5f },
    { 0.85f, 10.f, K64_GLOW_SOFT, 0x80FF8000u, 0.4f },
    { 1.25f, 30.f, K64_GLOW_RING, 0x80A0FF00u, 0.3f },
    { 1.60f, 8.f,  K64_GLOW_SOFT, 0xFF80C000u, 0.4f },
    { 2.00f, 22.f, K64_GLOW_RING, 0xA0FFC000u, 0.25f },
  };
  float boost = 0.6f + 0.6f * centre;
  for (u32 i = 0; i < K64_ARRAY_LEN(gh); i++)
    sprite(gh[i].id, f->sx + vx * gh[i].k, f->sy + vy * gh[i].k, gh[i].size * (1.f + 0.5f * centre), gh[i].rgb,
           gh[i].a * s * boost, w, h);
  // veil: the whole picture washes out a little when looking into the sun
  float veil = s * centre * centre * 0.3f;
  if (veil > 0.02f) {
    k64_rdp_set_combine(K64_CC_PRIM);
    k64_rdp_set_prim_color(0xFFE0B000u | (u32)(veil * 255.f));
    k64_rdp_fill_rect(0, 0, w, h);
  }
}
