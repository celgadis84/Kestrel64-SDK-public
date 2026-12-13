# Projected texture shadows (`k64/shadow.h`)

The occluders are drawn from the light, orthographic, as a flat colour on white into a small
RGBA16 map (one TMEM load, e.g. 44×44). Receivers sample the map as a texture through s, t
projected from their world positions and multiply their shading by it (`TEX0 * SHADE`).
Bilinear filtering softens the edge; a one-texel white border plus clamping keeps everything
outside the map lit.

```c
k64_shadow_init(&sh, shadow_buf, 44, 44);              // buf: KSEG0, 64-byte aligned
// per frame
k64_shadow_aim(&sh, light_dir, centre, radius);         // sphere the map covers
k64_shadow_begin(&sh, 0x585868FF);                      // attach map, clear white, flat PRIM
//   kgfx list: viewport sh.vp, mtx = sh.viewproj x model, geommode(0, 0, 0), occluder tris
//   k64_kgfx_run + k64_kgfx_wait
k64_shadow_end();                                       // SYNC_FULL: map in RDRAM
// attach the screen; receivers:
k64_shadow_st(&sh, world_pos, &v.s, &v.t);              // per vertex, then write back
n = k64_shadow_cmds(cmds, &sh, 0, 0, K64_OM_ZBUF);      // load + 1-cycle bilinear TEX0 * SHADE
k64_kgfx_rdp(&l, cmds, n * 8);
k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z, 0, ...);
```

- s, t are computed on the CPU per receiver vertex (s10.5, clamped to ±1000 texels). Receivers
  should be tessellated enough that the affine/perspective interpolation of s, t follows the
  projection; for an orthographic light it is linear in world space, so any planar receiver is
  exact.
- The map holds no depth: a receiver between the light and the occluder is shadowed too, and the
  occluders do not self-shadow. Use it for objects over ground / walls (blob-plus-silhouette
  shadows), not for general scenes.
- One map per occluder group; the colour sets the darkness (`shadow_rgba` multiplies the
  receiver). Several maps = one receiver pass per map, or merge occluders in one map.
- The shadow pass costs one small attach + clear + the occluders' triangles (flat, no Z) and a
  SYNC_FULL wait before the receivers use the map.

Overlap: `k64_shadow_begin` and the shadow task's start are the only things that must come
first. While the RSP/RDP draw the map, the CPU can record the main pass (receiver s, t only need
`sh.viewproj`, set by `k64_shadow_aim`) into a second list buffer; then `k64_kgfx_wait` +
`k64_shadow_end`, attach the screen and run it. No CPU RDP command in between: the RDP ring
belongs to the RSP while a task runs. Demo 52 does this.

Numbers (kestrel64, demo 52, cube + 15×11 sphere, 44×44 map): shadow pass ~1.4 ms wall (CPU
waits for the RSP/RDP), main pass ~3.8 ms → 3.15 ms with the overlap above (its recording is
hidden behind the shadow task); frame 5.15 → 4.55 ms (−11.7%), same picture (scene CRC of
frames 100 and 200 identical). RDP ~375k clk per frame (320×240 textured floor dominates).

## Test

`demos/52_shadow`: spinning cube and bobbing sphere over a 16×16 checker floor, orbiting light.
A toggles the shadow (also every 256 frames); log `[52] frame N shadow on|off pass N us ...`.
