# 49 — SDF raymarcher on the RSP

SDF raymarcher on the RSP (k64/sdf3d.h, microcode ksdfr): an animated scene (ground plane, rounded rotating box, smooth blobs, a capsule, minus a sphere) sphere-traced into a small RGBA5551 image every frame and scaled up to the screen by the RDP (bilinear blit).

Self-test every 128 frames: the same image is rendered by the CPU reference (k64_sdf3_ray_cpu) and compared pixel by pixel. A switches 80x60 / 160x120; logs go to the console.

## Build and run

`ninja -C build` builds `build/demos/49_sdfray/49_sdfray.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
