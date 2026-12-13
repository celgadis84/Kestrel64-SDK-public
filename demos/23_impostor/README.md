# 23 — Impostors

impostors: a herd of T-Rexes as Y billboards (include/k64/impostor.h).

The 10.9k-triangle glTF of demo 10 is baked into 8 views of 64x32 RGBA16 (k64bake.py impostor, IMPOSTORS in CMakeLists.txt); each of the NHERD animals is then 2 triangles with the view closest to the direction the camera sees it from. k64_impostor_draw groups the quads by view: one TMEM load per view in use, from inside the kgfx list.

Self-test first: view choice against yaw and eye direction, and one impostor seen head-on, pixel by pixel against the alpha of its view's texels.

Model: "Tyrannosaurus Rex Lowpoly" by pikabobalex, CC BY 4.0 — assets/trex/LICENSE.txt.

## Build and run

`ninja -C build` builds `build/demos/23_impostor/23_impostor.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
