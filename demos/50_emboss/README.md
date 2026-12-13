# 50 — Emboss bump mapping

emboss bump mapping (k64/rdpmode.h, docs/EMBOSS.md): a rotating cube with a brick height texture (I8, procedural) under an orbiting directional light. The RDP computes height(s, t) - height(s + ds, t + dt) in 2-cycle mode (same texture on tile 0 and on tile 1 shifted by the light offset) and adds it to the vertex lighting; the offset is set per face.

A toggles the bumps (off = plain lit colour); it also flips by itself every 256 frames so a headless run logs the cost of both.

## Build and run

`ninja -C build` builds `build/demos/50_emboss/50_emboss.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
