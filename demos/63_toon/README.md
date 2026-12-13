# 63 — Toon shading and wind

toon shading and wind (k64/fx/toon.h, k64/fx/wind.h): a meadow under the fx sky with smooth round shapes and a box drawn cel shaded (a CPU-made matcap picked by kgfx texgen from the view-space normal: lit tone, cool shadow, highlight spot, lit rim) and outlined with inverted hulls; grass blades leaning and fluttering in the wind, two flags rippling downwind and wind lines streaking past (some curl into a loop).

Controls: stick orbits / zooms the camera, A toon / Gouraud, B outlines on / off, C up / down wind speed, C left / right turn the wind, L / R scrub the time.

Self-test (CPU): matcap bands face the light, normal pack / unpack round trip, hulls grow outwards, wind push grows with the speed, bending keeps roots and moves tips downwind, flags stay on the pole, wind lines appear only in moving air; on the first frame the outlines show (dark pixels on screen).

## Build and run

`ninja -C build` builds `build/demos/63_toon/63_toon.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
