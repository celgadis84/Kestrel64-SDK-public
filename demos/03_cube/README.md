# 03 — First 3D

first 3D: Gouraud-shaded, Z-buffered cubes. Transform + triangle setup run on the CPU (k64_rdp_tri, the float reference path); the RDP rasterizes with Z compare/update. Next step moves vertex transform + setup to the kgfx RSP microcode.

## Build and run

`ninja -C build` builds `build/demos/03_cube/03_cube.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
