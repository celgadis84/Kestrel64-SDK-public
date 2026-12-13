# 33 — CPU math

CPU math: vec3, inverse trig, matrix inverse / ortho / project, quaternions, frustum culling and the matrix stack (k64/fmath.h, k64/frustum.h, k64/mtxstack.h). Self-test: checks every function against known values or against an independent path (inverse * M = I, quaternion vs rotate_x/y/z, T * R * S product, stack vs plain products).

## Build and run

`ninja -C build` builds `build/demos/33_math/33_math.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
