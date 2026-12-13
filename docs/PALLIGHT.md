# Palette lighting (`k64/pallight.h`)

Per-pixel diffuse + specular with no per-pixel maths: a CI8 texture stores, per texel, the index
of its quantised tangent-space normal; each frame the CPU lights the 256 normals for the current
light and eye and loads the colours as the palette. One TLUT lookup per texel does the rest, and
bilinear filtering blends the lit colours.

```c
k64_pal_from_height(ci, height, 32, 32, 3.f);           // once: normal indices from a height map
tex = (k64_tex_t){ .fmt = K64_FMT_CI, .siz = K64_SIZ_8, .tlut_count = 256, .pixels = ci, .tlut = pal[0], ... };
// per frame, per visible face f: light and eye in its tangent frame
p.light = k64_pal_tangent(light_obj, T[f], B[f], N[f]);
p.view  = k64_pal_tangent(to_eye,    T[f], B[f], N[f]);
k64_pal_light(pal[f], &p);                               // 256 RGBA5551 entries
// kgfx list
n  = k64_tex_load_cmds(cmds, 0, 0, &tex, K64_TEX_WRAP, K64_TEX_WRAP);
n += k64_pal_mode_cmds(cmds + n, 0);
k64_kgfx_geommode(&l, K64_TRI_TEX, 0, K64_KGFX_CULL_BACK);   // no shade, no kgfx lighting
// per face: k64_pal_tlut_cmds(c, pal[f]) through k64_kgfx_rdp, then its triangles
```

- Normal quantisation: octahedral map of the upper hemisphere on a 16×16 grid
  (`k64_pal_normal_index` / `k64_pal_normal`), about 6° between neighbours.
- Colour = `albedo * (ambient + max(N.L, 0) * diffuse) + specular * max(N.H, 0)^(2^shine)`.
- One palette per tangent frame: per planar face, or per patch of a curved mesh. The texture
  is shared; switching palettes costs 5 RDP commands (SYNC_LOAD, SYNC_TILE, image, tile,
  LOAD_TLUT of 512 bytes).
- TMEM: 2 KB of indices (e.g. 32×64 or 64×32 CI8) + the 2 KB TLUT half. The surface colour is
  uniform per palette (albedo), so colour detail has to come from geometry / vertex colour or a
  second pass.
- Several lights or coloured lights are free on the RDP side: only the palette maths grows.

Numbers (kestrel64, demo 51 boot bench: 32 specular palettes, fixed input): `k64_pal_light`
461 → 243 µs per palette on the CPU (float) after 5b, same palettes bit for bit (demo 51
self-test, 128 combinations against the original loop): entries whose normal faces away from
the light are the ambient colour, computed once (about half of them); channels in registers,
converted through s32. Still open: fixed-point / table version or the RSP (256 entries = 32
vector iterations; both change the rounding), a palette cache when light and eye barely move.

## Test

`demos/51_pallight`: rotating cube of riveted plates (32×32 CI8 baked at boot from a procedural
height map), orbiting light, palettes for the faces turned to the eye. A toggles the specular
term (also every 256 frames); log `[51] frame N specular on|off palettes N us ...`.
