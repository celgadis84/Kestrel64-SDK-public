# 48 — SDF 3D meshing on the RSP

SDF 3D meshing on the RSP (k64/sdf3d.h, microcode ksdf): an animated clay figure (smooth unions of spheres, a capsule and a rounded rotated box, minus a moving sphere) is rebuilt every frame on a 24 x 16 x 24 grid by ksdf and drawn by kgfx as a sub-list, lit.

Self-test every 128 frames: the same scene is meshed on the RSP and by the CPU reference (k64_sdf3_run_cpu) and the field, vertices and list are compared word by word; the CPU mesh is also checked for winding (each triangle's face normal against its vertex normals). A toggles the self-test display; logs go to the console.

## Build and run

`ninja -C build` builds `build/demos/48_sdf3d/48_sdf3d.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
