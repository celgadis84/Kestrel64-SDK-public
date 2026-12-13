# Ribbons: light streaks, swooshes, smoke trails (`k64/fx/ribbon.h`)

A ribbon is the recent path of a moving point drawn as a strip that faces the camera, full
width and colour at the emitter, narrowing to 30 % width and alpha 0 at the old end. Uses:
tail-light streaks of fast cars at night, sword / melee swooshes, missile and spark trails,
fast-moving projectiles (tracers). Not for marks on a surface: those are `k64/fx/decal.h`
trails (flat on the ground, lasting).

```c
k64_ribbon_t tail[2];  k64_ribbon_batch_t rb;
k64_ribbon_init(&tail[0], 0.3f, 1.2f);          // points live 0.3 s, one kept every 1.2 m
k64_ribbon_batch_init(&rb, 160, UNIT, true);    // additive (false: alpha blended, for smoke)
// per frame
if (lit) k64_ribbon_push(&tail[0], light_pos, dt); else k64_ribbon_age(&tail[0], dt);
k64_ribbon_batch_begin(&rb, eye);
k64_ribbon_batch_add(&rb, &tail[0], 0.22f, 0xFF1F0FCC);
// in the list, world matrix loaded (scale 1/UNIT), fog off:
k64_ribbon_batch_draw(&l, &rb);
```

- History: a ring of `K64_RIBBON_N` (24) points per emitter. The newest point (the tip) follows
  the emitter every push; once it is `step` from the last kept point it is kept and a new tip
  starts. Points older than `life` drop off the old end; `age` without `push` lets a ribbon
  shrink away when the emitter stops.
- Facing: the width at each point is across the path and across the eye direction
  (`cross(tangent, eye - p)`), so the strip is seen flat from anywhere but along its length.
- Texture: the decal blob (`k64_decal_blob_tex`) with v = 0.5, i.e. its radial profile across
  the width: soft edges with no extra texture.
- Cost: (points - 1) quads per ribbon, built on the CPU each frame; one material bind and one
  `k64_geo_draw` per batch.

Demo: 104_city (tail-light streaks of cars above 6 m/s at night). Self-test covers tip / kept
points, facing and alpha along the strip, expiry.
