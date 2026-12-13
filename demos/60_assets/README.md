# 60 — Procedural assets

procedural assets: textured world built at load time with k64/geo.h, drawn with per-material RDP blocks (k64/mat.h) in one kgfx list, under a sky dome with distance fog.

Textures come from tools/k64texgen.py (own, deterministic; assets/*.png): road with a dashed centre line, asphalt, pavement slabs, grass, brick, window facade, glass curtain wall, clay roof tiles, flat roof gravel, concrete, leaves (alpha cut-out), tyre tread and wheel hub. A crossing of two roads splits the ground in four blocks: brick houses with gable roofs, apartment blocks, a glass tower on a plaza and a park with trees; kerbs, lamp posts. Three cars (k64_geo_hull side profile + cylinder wheels with hub discs) drive the roads. The world is the shared demo city (demos/common/city.c); the sky is the fx kit's (k64/fx/sky.h) at 15:00. The camera orbits the crossing (stick: turn / zoom; hands off = auto).

Self-test: every geo fits its buffer, the sky at the top of the first frame is blue, the road in front of the camera is not the fog colour.

## Build and run

`ninja -C build` builds `build/demos/60_assets/60_assets.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
