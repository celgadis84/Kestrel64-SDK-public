# Decals: blob shadows, marks, skid trails (`k64/fx/decal.h`)

A pool of translucent quads laid on a surface, lifted `lift` (0.03 m) along its normal, drawn
alpha blended with depth test and no depth write (`K64_MAT_XLU | ZREAD | UNLIT | TWO`) after the
opaque world. Texture: a generated 32x32 I8 soft blob (flat core, smooth rim, zero border so the
clamp does not bleed) or the caller's texture. Vertex colour = mark colour, vertex alpha = its
strength (XLU combiner: alpha = texel x shade alpha).

```c
k64_decal_t shadows, skids;
k64_decal_init(&shadows, 32, UNIT, 0.f, 0);    // life 0: no ageing, rebuilt each frame
k64_decal_init(&skids, 384, UNIT, 20.f, 0);    // ring of 384 quads, fade over the last 30 % of 20 s
k64_decal_trail_t tr[2] = { 0 };               // one per emitter (rear wheels)
// per frame
k64_decal_reset(&shadows);
k64_decal_add(&shadows, ground_pos, up, car_fwd, 1.1f, 2.6f, 0x00000090);   // black, alpha 0x90
k64_decal_trail(&skids, &tr[0], wheel_ground, up, 0.13f, 0x16161490, sliding);
k64_decal_update(&skids, dt);
// in the list, world matrix loaded (scale 1/UNIT), fog off:
k64_decal_draw(&l, &skids);
k64_decal_draw(&l, &shadows);
```

- `add`: quad centred at `pos` in the plane of `n`, half length along `fwd` projected on that
  plane, half width across. Blob shadow = black with alpha 0x60-0xA0; scorch, puddle, bullet
  hole = a colour or a texture of your own.
- `trail`: while `on`, every `seg` (0.5 m) of travel lays a quad from the last point to the new
  one; its start edge is the previous quad's end edge, so the strip stays closed through
  turns. The texture runs across the width (v = 0.5), so the blob's profile softens the
  edges. `on = false` ends the strip; a jump over 8 x `seg` (respawn, teleport) restarts it.
- Ring: when full, the oldest quad is overwritten. `update` ages the quads and scales their
  alpha to 0 over the last `fade` (0.3) of `life`.
- Cost: CPU writes 4 vertices per mark; `draw` writes back `count` x 64 bytes and issues one
  material bind + `k64_geo_draw`. RDP: one blended, z-read pass per covered pixel.
- On non-flat ground lay the mark on the surface the collision ray hit (point + normal); a quad
  larger than the flat patch under it will float or clip.

Demos: 101_drive (blob shadow under every car; skid trails from the rear wheels, 256-quad ring fading after 30 s); 102_fps and 103_tps (bullet holes on walls and floor, 48-quad ring fading after 40 s; 103 also blob shadows under the soldiers and the player); 104_city (shadows under cars and people, faded by day light and fog; skid marks from the
rear wheels when sliding, handbraking or locking up). Self-test covers ring wrap, corner
placement, trail segmentation and fade.
