# 08 — Camera inside geometry

camera inside geometry: a walk through a textured, lit room with pillars. The near plane (0.1) cuts walls, floor and pillars every frame, so kgfx's RSP clipping runs under load; the far walls rely on the guard band.

Every surface is a grid of 1x1 quads drawn row by row between the two vertex cache halves. A pauses the walk.

## Build and run

`ninja -C build` builds `build/demos/08_kgfx_room/08_kgfx_room.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
