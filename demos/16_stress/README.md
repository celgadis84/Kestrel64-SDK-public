# 16 — Geometry stress test

geometry stress test: N copies of a parametric object, lit, z-buffered, each with its own matrix, to see how many triangles the machine pushes per frame.

The object is recorded once as a kgfx sub-list (VTX + TRI, ending with RET); each copy costs the main list two commands (matrix+lights, CALL). Rows of 16 vertices alternate between the two halves of the vertex cache, so every vertex is transformed once.

Controls (controller 1): Up / Down        copies x2 / /2         C-Up / C-Down   copies +1 / -1 Right / Left     detail (rows) +1 / -1  A               next shape B                lighting on/off        Z               z-buffer on/off START            restart the automatic sweep With no input the demo sweeps by itself: it doubles the copies every 2 seconds and logs the frame cost of each step over ISViewer, until a frame takes more than 100 ms.

## Build and run

`ninja -C build` builds `build/demos/16_stress/16_stress.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
