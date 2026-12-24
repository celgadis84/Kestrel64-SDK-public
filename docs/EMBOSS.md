# Emboss bump mapping (`k64/rdpmode.h`)

Bumps from a height texture with no microcode work: the RDP subtracts the height at the pixel
from the height a little towards the light, `bump = h(s, t) - h(s + ds, t + dt)`, and adds it to
the vertex lighting. Slopes facing the light get brighter, the others darker.

```c
n  = k64_tex_load_cmds(cmds, 0, 0, &height, K64_TEX_WRAP, K64_TEX_WRAP);    // I8 / I4, power of two
n += k64_emboss_cmds(cmds + n, &height, 0, 0, 0, albedo);                    // modes, ENV, tile 1
k64_kgfx_rdp(&l, cmds, n * 8);
k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX, 0, K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING);
// per face (or patch): light in the object's space, the face's tangent (+s) / bitangent (+t)
k64_emboss_offset(light_obj, tangent, bitangent, 1.f, &ds4, &dt4);
c = cmds + n;  n += k64_emboss_face_cmds(c, &height, 0, ds4, dt4, gain * max(N.L, 0));
k64_kgfx_rdp(&l, c, K64_EMBOSS_FACE_CMDS * 8);
k64_kgfx_tri2(...);
```

- 2-cycle combiner `K64_CC_EMBOSS`: cycle 0 = `(TEX0 - TEX1) * PRIM + SHADE`, cycle 1 =
  `COMB * ENV`. PRIM is the bump gain, ENV the surface colour, SHADE the kgfx vertex lighting
  (white vertices). Other modes `K64_OM_2C_TEX` (no LOD: TEX1 is tile + 1).
- Tile + 1 is a second descriptor of the same TMEM with wrap masks; its SL / TL are set to
  `-ds, -dt` (mod the texture size, 10.2), and since the RDP samples `s - SL`, TEX1 reads the
  height `ds, dt` texels further on. Offsets are quarter texels, bilinear filtered.
- The shift is per draw, not per vertex as first planned (WORKPLAN 5a): both tiles take the
  same s, t per pixel, so a vertex offset cannot be expressed. Planar faces get the exact
  offset; curved meshes need patches with about the same tangent frame (a few per object).
- Scale the gain by `max(N.L, 0)` per face, or faces turned away from the light keep bumps.
- Cost: 3 RDP commands per face, 2-cycle fill rate. Texture budget: the height texture alone
  (4 KB = 64×64 I8, or 128×64 I4); the colour is ENV (or vertex colour through SHADE).

Not possible on this hardware: dot3 normal maps (the combiner has no dot product).

## Textured emboss (RGBA32)

With an I height the surface colour is flat (ENV). To keep a colour texture, the height goes
into the alpha of an RGBA32 copy of it (`k64_emboss_rgba32`: from an RGBA16 texture, height =
a given I8 map or the colour's luminance stretched to 0..255, optionally inverted). 32×32
RGBA32 fills TMEM; tile + 1 is the same TMEM as before.

- `K64_CC_EMBOSS_TEX`: cycle 0 RGB = `TEX0 * SHADE` (lit colour), alpha =
  `(TEX0a - TEX1a) * PRIMa + ENVa` with ENVa = `K64_EMBOSS_BIAS` (128) so the signed bump
  survives the clamp between cycles; cycle 1 RGB = `COMB * COMBa + COMB` = lit colour ×
  (1 + (bias + bump) / 256). The texture stores the colour divided by 1 + bias / 256, so a
  flat texel (or gain 0) keeps the plain lit colour and the bump scales with the albedo.
- `k64_emboss_cmds` picks this combiner (and ENV = bias) for an RGBA32 texture; the gain is in
  all four PRIM channels.

## As a material (`k64/mat.h`)

```c
k64_emboss_rgba32(px, &bt, &tex_brick, 0, true);           // luminance height, light mortar sinks
k64_dcache_writeback(px, sizeof px);
k64_mat_init_emboss(&bump, &bt, K64_MAT_FOG, 0, 220);       // I height: pass the albedo instead
bump.bump_texels = 1.5f;                                   // offset length (default 1)
...
bump.gain = 220 * key_light_level;                         // per frame, any time
n += k64_mat_emboss_draw(&l, &bump, quads, nq, light_dir, cmds + n, cap - n);
```

`K64_MAT_EMBOSS` is set by `k64_mat_init_emboss` (flags kept: FOG, TWO, NOZ, ZREAD; WRAP
forced). Fog works: it sits in blender cycle 0 on shade alpha, the bump keeps both combiner
cycles. `k64_mat_emboss_draw` binds the material, takes each k64_geo quad's tangent frame from
vertices 0, 1, 3 (positions + s, t), gain = `gain * max(N.L, 0)`, and only emits a new
3-word block (into `cmds`, which must live until the list ran) when (gain, ds, dt) changes, so
runs of coplanar quads share one. Out of `cmds` it keeps the last block. Non-emboss
materials fall back to `k64_geo_draw`. `k64_emboss_bricks` makes a procedural I8 bond
pattern for the flat-colour mode.

Demos 102 (brick + concrete) and 103 (brick + plaster) use it as the showcase quality option
"Bump mapping" (`SC_BUMP`, on by default), the key light (sun / moon) as light and its level
as gain. kestrel64: 102 CPU +~0.3 ms, RSP +~0.2 ms; 103 CPU +~0.6 ms, RSP and fps unchanged
(1.5 KB command buffer per view). No mips on the bump materials (they would need their own
chain): distant walls alias a little more than with the mipped colour material.

## Compared: SpookyIluha's N64 bump material (renderu blog, post 23631; read 2026-10-30)

Same core (height difference of neighbouring texels, in the alpha channel to dodge the RGB
clamp; no dot3). What differs, and what we could take:

- Light level per vertex in shade alpha (N.L baked, or CPU per frame) instead of our per-face
  `gain * max(N.L, 0)` in PRIM: smooth on curved meshes, no 3-word block per face. Clashes with
  our fog (shade alpha is the fog factor) -- they state bump and fog are exclusive.
- Their offset direction is fixed by the UV layout (bump correct towards one direction,
  inverted the other way); ours shifts tile + 1 towards the light per face, so it stays right.
- Bump applied in the blender (cycle 0: lerp CC colour -> BLEND colour by CC alpha) = a
  coloured bump light, leaving combiner cycle 1 RGB free for a specular env map (TEX1 shifted
  by `SetTileSize` from the camera angles, not texgen, so the UVs stay for the bump) masked by
  the texture alpha. One pass: diffuse + specular + bump.
- One I4 texture as both colour (I) and height (alpha = I) saves TMEM.

Done: the shade-alpha gain (vertex-gain emboss, below). Candidate (not done):
`K64_CC_EMBOSS_SPEC` (blender-lit bump + env specular) as a no-fog material variant.

## Vertex-gain emboss (curved meshes)

`k64_emboss_va_cmds` = `k64_emboss_cmds` with `K64_CC_EMBOSS_VA` (I height: cycle 0 =
`(TEX0 - TEX1) * SHADEa + SHADE`) or `K64_CC_EMBOSS_TEX_VA` (RGBA32: alpha
`(TEX0a - TEX1a) * SHADEa + ENVa`). `k64_emboss_vertex_gain(v, n, light, gain)` writes
`gain * max(N.L, 0)` from each packed normal into the vertex alpha (CPU, per frame when the light
moves). The face block then carries only the offset (gain 0): a new one only where the rounded
quarter-texel offset changes, and the gain is smooth across quads instead of stepping per quad.
Vertex alpha is taken, so no fog with it.

Demo 50, B cycles cube / torus (per-quad PRIM gain) / torus VA, 24 x 12 quads: blocks 257-285
-> 196-224 per frame, RSP ~2.5 -> ~2.4 ms, RDP ~245 k -> ~240 k clocks (kestrel64), CPU the same
(the vertex gain costs what the per-quad gain saved).

## Shine (env-map specular: polished metal, wet)

Emboss alone reads as relief, not as "shiny": the metallic / wet look is a reflection of the
surroundings on top. Shine is a second pass over the surface already drawn (same vertices, z
compare in decal mode, no z write) that adds an environment image (`k64/rdpmode.h`):

- **Texgen shine** (`k64_shine_tg_cmds`, curved meshes): env on one tile, s, t per vertex from
  kgfx texgen (`K64_KGFX_TEXGEN`, `k64_kgfx_texgen_set`: view-space normal -> env texel, a
  sphere map). Combiner `env * PRIM`, 1-cycle. Smooth over the mesh. No gloss mask: both RDP
  tiles take the same vertex s, t, so a mask on the mesh UVs and an env on texgen UVs cannot
  meet in one pass.
  As a material: `k64_mat_init_shine(&m, env, flags, rgba)` (`K64_MAT_SHINE`, k64/mat.h); per
  pass `k64_mat_shine_texgen` + `k64_kgfx_texgen` + `k64_mat_bind`, then the vertices again.
- **Masked per-face shine** (`k64_shine_cmds` + `k64_shine_face_cmds` + `k64_shine_offset`,
  flat faces): gloss mask (I4, `k64_shine_gloss_i4` from a height / spec map) on tile 0 and the
  env on tile 1 share the mesh UVs; per face the env tile is shifted so the face centre lands
  on the env texel its view-space normal points at (`env_shift` sets how many env texels a face
  spans). 2-cycle `env * gloss` then `* PRIM`. Exact on planar faces (wet floor, polished
  wall: the brick tops shine, the mortar does not); on a sphere the per-quad placement shows as
  patches because the UV directions inside a quad do not follow the screen.
- `k64_shine_env`: procedural 32 x 32 RGBA16 env, studio (two soft boxes + a bright strip:
  metal) or sky / horizon / ground (wet).

**The add wraps** (the effect glows use the bounded screen mode instead, `docs/RDP-MODES.md`). With FORCE_BLEND the blender result is truncated to 8 bits, not clamped
(softrdp-ref `blender.c`; kestrel64 shows the same): base + shine above 255 turns into colour
blotches. Budget it: metals get a dark diffuse (physically right too) and PRIM caps the layer
(demo 50: grey 0x585C60 base, PRIM 0xA8A498 metal / 0x8890A0 wet: clean).

Same TMEM split as SpookyIluha's N64 bump material (64 x 64 I4 + 32 x 32 RGBA16). Their sample
textures carry no licence (page: "images belong to their respective authors"), so none is
used; the SDK makes its own procedural ones.

Demo 50 objects 4 / 5: grey sphere (24 x 12 grid), vertex-gain emboss + texgen shine, studio
env (metal) and sky env (wet). kestrel64: cpu ~1.1 ms, rsp ~3.7-4.0 ms (two passes over 288
quads, 26-vertex segments loaded twice), rdp ~340 k clocks.

## Test

Self-tests in 102 (blocks / gains / offsets of a 4-sided box, RGBA32 height range) and 103.
`demos/50_emboss`: rotating cube, 64×64 procedural brick heights, orbiting light. A toggles the
bumps (gain 0 = plain lit colour), also every 256 frames; log `[50] frame N bump on|off ...`.
kestrel64: same RDP time on and off (~83 k clocks for the whole frame).
