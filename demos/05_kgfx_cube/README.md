# 05 — Cubes through the kgfx RSP microcode

the demo 03 cubes, now through the kgfx RSP microcode: the CPU only builds one matrix per cube and a short command list; vertex transform, culling and triangle setup run on the RSP, which writes the RDP commands straight into the RDP ring.

A toggles the CPU path (float transform + k64_rdp_tri, as demo 03) for comparison; the demo also switches by itself every 256 frames so a headless run logs both.

## Build and run

`ninja -C build` builds `build/demos/05_kgfx_cube/05_kgfx_cube.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
