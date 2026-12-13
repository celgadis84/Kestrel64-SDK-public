# 57 — 3D character vs static mesh

3D character vs static mesh (k64/col/mesh.h): a yard with stairs, a ramp, a too steep ramp, a kerb, a low wall, a tunnel and pillars, all one triangle mesh in a uniform grid. A capsule walks a loop of waypoints by itself (jumps when stuck, skips what it cannot reach); the third person camera (k64/cam/tps.h) uses the mesh ray so walls never hide the runner.

Stick: move (camera relative). A: jump. C buttons: look.

## Build and run

`ninja -C build` builds `build/demos/57_colmesh/57_colmesh.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
