# 56 — 2D tile collision kit

2D tile collision kit (k64/col/tile2d.h): a platformer room with solid blocks, one-way platforms ('-') and 45-degree slopes. A runner patrols on its own (jumps at walls, sometimes drops through platforms); the stick takes over, A jumps, down + A drops. Drawn with RDP fill rectangles; the view scrolls with the runner.

## Build and run

`ninja -C build` builds `build/demos/56_tile2d/56_tile2d.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
