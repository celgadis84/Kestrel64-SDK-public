# 09 — RDP mode bench

RDP mode bench: what FILL and COPY can draw and what each mode costs.

Every test draws into the back buffer, framed by full syncs, and is timed with DPC_CLOCK (GCLK, 62.5 MHz). Results go to the log ([09] lines) and stay on screen, so the same ROM gives hardware numbers on a flashcart. The last test frame (FILL triangles + COPY sprites + a 1-cycle upscaled low-res canvas) is left visible as a visual check.

## Build and run

`ninja -C build` builds `build/demos/09_rdp_bench/09_rdp_bench.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
