// Fur / grass shells (k64/fx/fur.h).
#include <k64/fx/fur.h>
#include <k64/cpu.h>
#include <k64/debug.h>

void k64_fur_strands(u8 *out, k64_tex_t *tex, u32 size, u32 density, u32 seed) {
  K64_ASSERT(size >= 8 && (size & (size - 1)) == 0 && size * size <= 4096);
  for (u32 i = 0; i < size * size; i++) {
    seed = seed * 1664525u + 1013904223u;
    u32 r = seed >> 24, len = 96 + (seed >> 8 & 0xFF) * 159 / 255;
    out[i] = (u8)(r < density ? len : 0);
  }
  k64_dcache_writeback(out, size * size);
  *tex = (k64_tex_t){ .width = (u16)size, .height = (u16)size, .fmt = K64_FMT_I, .siz = K64_SIZ_8,
                      .line_bytes = (u16)size, .tmem_line = (u16)(size / 8), .pixels = out };
}

void k64_fur_shells(k64_vtx_t *out, const k64_vtx_t *src, u32 n, u32 shells, float length, k64_vec3_t droop) {
  for (u32 k = 1; k <= shells; k++) {
    float f = (float)k / (float)shells, f2 = f * f;
    // packed 5.6.5 normal (k64_kgfx_pack_normal): x and z / 15.5, y / 31.5
    float lx = length * f / 15.5f, ly = length * f / 31.5f, lz = length * f / 15.5f;
    float dx = droop.x * f2, dy = droop.y * f2, dz = droop.z * f2;
    k64_vtx_t *o = out + (k - 1) * n;
    for (u32 i = 0; i < n; i++) {
      u32 p = src[i].norm;
      s32 nx = (s32)(p << 16) >> 27, ny = (s32)(p << 21) >> 26, nz = (s32)(p << 27) >> 27;
      o[i] = src[i];
      o[i].x = (s16)((float)src[i].x + (float)nx * lx + dx);
      o[i].y = (s16)((float)src[i].y + (float)ny * ly + dy);
      o[i].z = (s16)((float)src[i].z + (float)nz * lz + dz);
    }
  }
  k64_dcache_writeback(out, n * shells * sizeof *out);
}

u32 k64_fur_cmds(u64 *out, const k64_tex_t *strands, u32 tile) {
  u32 n = k64_tex_load_cmds(out, tile, 0, strands, K64_TEX_WRAP, K64_TEX_WRAP);
  out[n++] = k64_rdpc_combine(K64_CC_FUR);
  return n;
}

static u32 lerp_rgba(u32 a, u32 b, u32 t) {          // t 0..256
  u32 r = 0;
  for (u32 sh = 0; sh < 32; sh += 8) {
    u32 x = a >> sh & 255, y = b >> sh & 255;
    r |= ((x * (256 - t) + y * t) >> 8) << sh;
  }
  return r;
}

u32 k64_fur_shell_cmds(u64 *out, u32 k, u32 shells, u32 root, u32 tip, u64 om_extra) {
  K64_ASSERT(k <= shells);                          // shells 0: the skin alone
  out[0] = k64_rdpc_sync_pipe();
  out[1] = k64_rdpc_other_modes(K64_OM_FUR | om_extra | (k ? K64_OM_ALPHA_COMPARE : 0));
  out[2] = k64_rdpc_blend_color(k * 255 / (shells + 1));
  out[3] = k64_rdpc_prim_color(lerp_rgba(root, tip, k ? k * 256 / shells : 0), 0, 0);
  return 4;
}
