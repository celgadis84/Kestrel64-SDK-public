// kestrel64-sdk — palette lighting (include/k64/pallight.h).
#include <k64/pallight.h>
#include <k64/debug.h>

u8 k64_pal_normal_index(k64_vec3_t n) {
  float z = n.z > 0.f ? n.z : 0.f;
  float s = k64_fabsf(n.x) + k64_fabsf(n.y) + z;
  if (s <= 0.f) return 16 * 8 + 8;
  float px = n.x / s, py = n.y / s;
  // Diamond |px| + |py| <= 1 rotated 45 degrees onto the square [-1, 1]^2.
  int iu = (int)((px + py + 1.f) * 8.f), iv = (int)((px - py + 1.f) * 8.f);
  iu = iu < 0 ? 0 : iu > 15 ? 15 : iu;
  iv = iv < 0 ? 0 : iv > 15 ? 15 : iv;
  return (u8)(iv * 16 + iu);
}

k64_vec3_t k64_pal_normal(u32 index) {
  float u = ((index & 15) + 0.5f) / 8.f - 1.f, v = (((index >> 4) & 15) + 0.5f) / 8.f - 1.f;
  float px = (u + v) * 0.5f, py = (u - v) * 0.5f;
  float z = 1.f - k64_fabsf(px) - k64_fabsf(py);
  return k64_vec3_normalize((k64_vec3_t){ px, py, z > 0.f ? z : 0.f });
}

void k64_pal_from_height(u8 *ci, const u8 *height, u32 w, u32 h, float depth) {
  float k = depth / (2.f * 255.f);
  for (u32 y = 0; y < h; y++)
    for (u32 x = 0; x < w; x++) {
      float ds = (float)height[y * w + ((x + 1) % w)] - height[y * w + ((x + w - 1) % w)];
      float dt = (float)height[((y + 1) % h) * w + x] - height[((y + h - 1) % h) * w + x];
      ci[y * w + x] = k64_pal_normal_index(k64_vec3_normalize((k64_vec3_t){ -ds * k, -dt * k, 1.f }));
    }
}

static k64_vec3_t normals[K64_PAL_ENTRIES];
static bool normals_ready;

static u32 chan(u32 rgba, int sh) { return (rgba >> sh) & 255; }

void k64_pal_light(u16 *tlut, const k64_pal_light_t *p) {
  if (!normals_ready) {
    for (u32 i = 0; i < K64_PAL_ENTRIES; i++) normals[i] = k64_pal_normal(i);
    normals_ready = true;
  }
  K64_ASSERT(p->shine <= 7);
  k64_vec3_t hv = k64_vec3_normalize(k64_vec3_add(p->light, p->view));
  // Per channel: c = base + nl * dif + sp * spec, in 0..255 units; albedo folded in.
  float base[3], dif[3], spc[3];
  for (int c = 0; c < 3; c++) {
    float a = chan(p->albedo, 24 - 8 * c) / 255.f;
    base[c] = a * chan(p->ambient, 24 - 8 * c);
    dif[c] = a * chan(p->diffuse, 24 - 8 * c);
    spc[c] = (float)chan(p->specular, 24 - 8 * c);
  }
  // Same arithmetic as the plain loop (demo 51 checks it bit for bit), arranged to cost less:
  // a normal facing away (nl <= 0) gets no diffuse and no specular, so its entry is the ambient
  // colour, computed once (about half the entries); the channels convert through s32 (v is
  // below 255 there; an unsigned conversion makes GCC add a range check per channel) and stay
  // in registers (an rgb[3] array went through the stack).
  u16 amb = k64_rgba16((u8)(s32)base[0], (u8)(s32)base[1], (u8)(s32)base[2], 255);
  float b0 = base[0], b1 = base[1], b2 = base[2], d0 = dif[0], d1 = dif[1], d2 = dif[2];
  float s0 = spc[0], s1 = spc[1], s2 = spc[2];
  k64_vec3_t l = p->light;
  u32 shine = p->shine;
  for (u32 i = 0; i < K64_PAL_ENTRIES; i++) {
    k64_vec3_t n = normals[i];
    float nl = n.x * l.x + n.y * l.y + n.z * l.z;
    if (!(nl > 0.f)) {
      tlut[i] = amb;
      continue;
    }
    float sp = 0.f;
    if (shine) {
      sp = n.x * hv.x + n.y * hv.y + n.z * hv.z;
      sp = sp > 0.f ? sp : 0.f;
      for (u32 k = 0; k < shine; k++) sp *= sp;
    }
    float r = b0 + nl * d0 + sp * s0, g = b1 + nl * d1 + sp * s1, b = b2 + nl * d2 + sp * s2;
    tlut[i] = k64_rgba16(r >= 255.f ? 255 : (u8)(s32)r, g >= 255.f ? 255 : (u8)(s32)g,
                         b >= 255.f ? 255 : (u8)(s32)b, 255);
  }
}

u32 k64_pal_mode_cmds(u64 *out, u64 om_extra) {
  out[0] = k64_rdpc_sync_pipe();
  out[1] = k64_rdpc_other_modes(K64_OM_1C_OPAQUE | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR | K64_OM_TLUT | om_extra);
  out[2] = k64_rdpc_combine(K64_CC_TEX);
  return 3;
}

u32 k64_pal_tlut_cmds(u64 *out, const u16 *tlut) {
  out[0] = k64_rdpc_sync_load();
  out[1] = k64_rdpc_sync_tile();
  out[2] = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(tlut));
  out[3] = k64_rdpc_set_tile(0, 0, 0, 0x100, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0);   // TLUT half of TMEM
  out[4] = k64_rdpc_load_tlut(7, 0, K64_PAL_ENTRIES - 1);
  return 5;
}
