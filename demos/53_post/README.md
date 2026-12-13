# 53 — Post-processing

post-processing (k64/post.h, docs/POST.md): a kgfx scene (lit floor, spinning cube, bobbing sphere, a bright emissive block) is rendered into an offscreen buffer + Z, then the kpost RSP microcode filters it into the screen: 0 off     plain copy 1 grade   warm, desaturated colour grade 2 curve   tone curve: S-curve contrast, cool lifted shadows in blue (split toning) 3 edge    outlines from Z jumps 4 dof     depth of field, autofocus on the screen centre 5 bloom   RDP down x4 -> kpost bright pass + blur -> blur -> RDP up x4 -> kpost glow 6 motion  blend with the previous frame 7 all     bloom + dof + edge + grade + curve + motion A cycles the modes (they also advance every 128 frames). Each kpost pass is checked against k64_post_cpu on a few rows; log `[53] ...` with the mismatch count. Frame 0 first runs a full-image self-test of every mode (also the deterministic kpost profiling window).

## Build and run

`ninja -C build` builds `build/demos/53_post/53_post.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
