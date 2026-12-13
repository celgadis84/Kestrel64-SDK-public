# Particles (`k64/fx/part.h`)

A ring of point particles drawn as glow sprites (`k64/fx/glow.h`): one camera-facing quad
each, one batch with the scene's other glows. When the ring is full the oldest particle is
overwritten, so a burst never fails, it only shortens the oldest effects.

```c
static k64_part_t buf[128];
k64_part_pool_t parts;
k64_part_init(&parts, buf, 128);
// sparks: ballistic, colour kept, alpha fades with the remaining life
k64_part_add(&parts, hit, vel, 0.4f, 0.05f, 0xFFD080FF, K64_GLOW_STAR, 0);
// smoke: damped, rises, grows; tinted by the scene light
k64_part_add(&parts, hit, mul(n, 0.4f), 0.6f, 0.12f, 0x9A9690FF, K64_GLOW_SOFT, 0);
// fire / muzzle smoke: self-lit (ignores the scene light, stronger alpha)
k64_part_add(&parts, c, up, 0.7f, 0.9f, 0xFF8030FF, K64_GLOW_SOFT, K64_PART_LIT);
// per frame
k64_part_update(&parts, dt);
k64_glow_batch_clear(&glows);
k64_part_glows(&parts, &glows, &glow, 0.3f + 0.7f * sky.day);
// ...street lamps, tracers... then k64_glow_draw
```

| Field | Default | Meaning |
|---|---|---|
| `gravity` | 9.8 | stars: m/s2 down |
| `drag` | 1.5 | smoke: velocity x (1 - drag dt) per step |
| `rise` | 0.8 | smoke: upward drift, m/s2 |
| `grow` | 1.5 | smoke: size x (1 + grow x age) |
| `smoke_a`, `lit_a` | 0.45, 0.8 | smoke start alpha, scene-lit / self-lit |

- Star alpha starts at the colour's own alpha; smoke uses `smoke_a` / `lit_a` and the colour's
  RGB only.
- Cost: CPU, one pass over the ring per update and per glow build (live ones only emit).
  RDP: blended sprite quads, fill-rate bound for big smoke near the camera.
- Particles do not collide; spawn sparks along the surface normal and keep their life short.

Demos: 101_drive (tyre smoke, wet spray), 102_fps and 103_tps (impact sparks and dust, blood,
explosions with self-lit fire), 104_city (sparks, exhaust, fountain spray). 104's self-test
covers ring recycling, star and smoke motion and expiry.
