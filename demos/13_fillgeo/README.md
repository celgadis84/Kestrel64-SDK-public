# 13 — Flat-shaded 3D geometry in FILL mode versus 1-cycle

flat-shaded 3D geometry in FILL mode versus 1-cycle.

A Star Fox style scene (floor + a grid of spinning cubes, one flat color per face, lit on the CPU) drawn through kgfx in four modes, switching every 128 frames: Z1C   1-cycle + Z buffer, PRIM color per face, cubes front to back (Z rejects hidden pixels) P1C   1-cycle without Z, PRIM color per face, painter's order (back to front) FILL  FILL cycle without Z, SYNC_PIPE + FILL color per face, painter's order CLR   clear only (baseline) The cubes are convex and do not intersect, so back-face culling + sorting the cubes by depth draws them correctly without Z. Per mode the log prints the RDP busy / wall clocks of the 3D part of the frame (clear included), averaged over 64 frames.

## Build and run

`ninja -C build` builds `build/demos/13_fillgeo/13_fillgeo.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
