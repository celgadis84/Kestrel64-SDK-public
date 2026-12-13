// kestrel64-sdk — projected texture shadows (include/k64/shadow.h).
#include <k64/shadow.h>
#include <k64/vi.h>
#include <k64/debug.h>

void k64_shadow_init(k64_shadow_t *s, void *buf, u32 w, u32 h) {
  K64_ASSERT(w * h * 2 <= 4096 && (w * 2) % 8 == 0 && ((u32)buf & 63) == 0);
  s->buf = buf;
  s->w = (u16)w;
  s->h = (u16)h;
  k64_viewport_set(&s->vp, w, h);
  k64_dcache_writeback(&s->vp, sizeof s->vp);
  s->tex = (k64_tex_t){ .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                        .line_bytes = (u16)(w * 2), .tmem_line = (u16)(w * 2 / 8), .pixels = buf };
  k64_mat4_identity(&s->viewproj);
}

void k64_shadow_aim(k64_shadow_t *s, k64_vec3_t light_dir, k64_vec3_t centre, float radius) {
  k64_vec3_t l = k64_vec3_normalize(light_dir);
  k64_vec3_t up = k64_fabsf(l.y) > 0.9f ? (k64_vec3_t){ 1, 0, 0 } : (k64_vec3_t){ 0, 1, 0 };
  k64_mat4_t view, proj;
  k64_mat4_lookat(&view, k64_vec3_add(centre, k64_vec3_scale(l, 2.f * radius)), centre, up);
  // Keep a one-texel white border: the sphere spans w - 2 by h - 2 texels.
  float rx = radius * s->w / (s->w - 2), ry = radius * s->h / (s->h - 2);
  float ax = s->w > s->h ? (float)s->w / s->h : 1.f, ay = s->h > s->w ? (float)s->h / s->w : 1.f;
  k64_mat4_ortho(&proj, -rx * ax, rx * ax, -ry * ay, ry * ay, 0.01f * radius, 4.f * radius);
  k64_mat4_mul(&s->viewproj, &proj, &view);
}

void k64_shadow_begin(k64_shadow_t *s, u32 shadow_rgba) {
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, s->w, s->h, s->buf, NULL);
  k64_rdp_clear(k64_rgba16(255, 255, 255, 255) * 0x10001u, false);
  k64_rdp_set_other_modes(K64_OM_1C_OPAQUE);
  k64_rdp_set_combine(K64_CC_PRIM);
  k64_rdp_set_prim_color(shadow_rgba);
}

void k64_shadow_end(void) { k64_rdp_wait_idle(); }

void k64_shadow_st(const k64_shadow_t *s, k64_vec3_t p, s16 *st, s16 *tt) {
  const float (*m)[4] = s->viewproj.m;   // m[column][row], clip = M (p, 1); orthographic, w = 1
  float x = p.x * m[0][0] + p.y * m[1][0] + p.z * m[2][0] + m[3][0];
  float y = p.x * m[0][1] + p.y * m[1][1] + p.z * m[2][1] + m[3][1];
  // Pixel i covers [i, i + 1); the RDP's bilinear filter centres texel i on s = i, hence -0.5.
  float u = (x * 0.5f + 0.5f) * s->w - 0.5f, v = (0.5f - y * 0.5f) * s->h - 0.5f;
  u = u < -64.f ? -64.f : u > 960.f ? 960.f : u;
  v = v < -64.f ? -64.f : v > 960.f ? 960.f : v;
  *st = (s16)(u * 32.f);
  *tt = (s16)(v * 32.f);
}

u32 k64_shadow_cmds(u64 *out, const k64_shadow_t *s, u32 tile, u32 tmem, u64 om_extra) {
  u32 n = k64_tex_load_cmds(out, tile, tmem, &s->tex, K64_TEX_CLAMP, K64_TEX_CLAMP);
  out[n++] = k64_rdpc_sync_pipe();
  out[n++] = k64_rdpc_other_modes(K64_OM_1C_OPAQUE | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR | om_extra);
  out[n++] = k64_rdpc_combine(K64_CC_TEX_SHADE);
  return n;
}
