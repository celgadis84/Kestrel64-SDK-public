# 42 — Stress test

stress test: how many models per RDP cycle type (docs/RDP-MODES.md).

A / B           add / remove a model (hold to repeat) D-pad left/right  shape: cube, sphere, torus, cylinder      D-pad up/down: rows of the mesh L / R           RDP mode: 1CYC FLAT, 1CYC GOURAUD, 1CYC TEXTURE, 2CYC FOG, MIXED Z               freeze the animation        START   reset

MIXED picks the mode per model from its size on screen (k64_rmode_select): small / far models in FLAT (1-cycle PRIM colour, no Z, painter's order), mid size Gouraud, big textured, drawn as one batch per mode (k64_rmode_batch). Models spread over a grid, layer by layer into the depth. Without any input it cycles the modes by itself (attract) and logs the averages over ISViewer. L+R together: benchmark. Fixed scene (96 spheres, 10 rows, animation stopped at the same time), each mode for BENCH_WARM + BENCH_N frames, averages of the last BENCH_N shown as a table that stays on screen until the next button press (and logged). Meant for photos on real hardware. HUD: models, triangles drawn, fps, CPU = building the list, RSP = kgfx run (it is held up by the RDP FIFO), RDP = pipeline busy time of the 3D part (the emulator's model, not HW).

## Build and run

`ninja -C build` builds `build/demos/42_stress/42_stress.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
