# 04 — Kgfx microcode self-test

kgfx microcode self-test.

Stage A (vertex transform): Loads a matrix, a viewport and 32 vertices through a kgfx command list, reads the RSP vertex cache back and checks every field against a CPU reference: clip     exact (s64 integer math on the same fixed-point inputs) 1/w      error in s15.16 lsb (RSP reciprocal table + one Newton-Raphson step) screen   float reference, error reported in s13.2 units Also exercises odd vertex counts (slot 31 must survive a 31-vertex load at slot 0).

Stage B (triangle setup): random triangles over the same vertex cache, emitted by the RSP straight into the RDP ring, decoded and compared field by field against k64_rdp_tri fed with the very same cached screen vertices. Errors in s15.16 lsb.

Stage C (clipping): a camera inside the vertex cloud, so triangles cross the near plane, the guard band and (every other seed) the far plane. The RSP clips them; the reference is a float Sutherland-Hodgman clipper here with the same plane order and fan, fed into k64_rdp_tri. Clip flags are checked exactly in stage A for these scenes too.

Stage E (lighting): random normals, colors, 2 or 4 lights + ambient and a model rotation; the lit vertex colors must match a CPU model of the microcode's fixed-point math exactly, and a float evaluation (with the 5.6.5-decoded normal) within 2 levels. Texgen: random normals and modelview rotations, s/t against the fixed-point model exactly and a float evaluation within 2 s10.5 units.

## Build and run

`ninja -C build` builds `build/demos/04_rsp/04_rsp.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
