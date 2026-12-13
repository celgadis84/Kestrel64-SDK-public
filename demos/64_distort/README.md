# 64 — Screen distortion

screen distortion (k64/fx/distort.h): the demo 53 scene (lit floor, spinning cube, bobbing sphere, a bright block) is rendered into an offscreen buffer, then the RDP draws it into the screen as cells that each sample it at their own offset: 0 off     plain copy (all cells whole-pixel: copy mode) 1 haze    heat shimmer rising over the lower half (rows sway on a moving wave) 2 shock   a blast ring growing from the block, restarting every 64 frames 3 both    haze + two shock rings A cycles the modes (they also advance every 192 frames). Frame 0 self-test (CPU readback): zero offsets copy the scene exactly, a whole-pixel offset (+3, -2) moves it exactly (inside the clamped border), a half-pixel offset averages neighbours. Log `[64] ...`.

## Build and run

`ninja -C build` builds `build/demos/64_distort/64_distort.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
