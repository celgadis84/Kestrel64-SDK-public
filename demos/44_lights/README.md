# 44 — Kgfx point lights

kgfx point lights: four coloured lights circle over a tessellated floor and a sphere, lit per vertex on the RSP (K64_KGFX_POINTLIGHTS) on top of a dim directional light and ambient. Per object the CPU moves the world-space lights into model space (k64_kgfx_plights_set); the small unlit cubes mark the lights.

A toggles the point lights (off = directional + ambient only); it also flips by itself every 256 frames so a headless run logs the RSP cost of both.

## Build and run

`ninja -C build` builds `build/demos/44_lights/44_lights.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
