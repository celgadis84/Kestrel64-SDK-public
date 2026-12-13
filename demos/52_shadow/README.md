# 52 — Projected texture shadows

projected texture shadows (k64/shadow.h, docs/SHADOW.md): a spinning cube and a bobbing sphere cast a soft shadow on a lit floor under a moving light. Each frame the two occluders are drawn from the light into a 44 x 44 RGBA16 map (flat colour on white, kgfx with an orthographic matrix), then the floor samples the map through s, t projected from its vertices and multiplies its lighting by it.

A toggles the shadow; it also flips by itself every 256 frames.

## Build and run

`ninja -C build` builds `build/demos/52_shadow/52_shadow.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
