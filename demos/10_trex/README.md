# 10 — Skinned, animated T-Rex on kgfx

a skinned, animated T-Rex on kgfx.

Model: "Tyrannosaurus Rex Lowpoly" by pikabobalex, CC BY 4.0 (https://sketchfab.com/3d-models/tyrannosaurus-rex-lowpoly-516dbe9717554e74b0bfcbb77a431b17), redistributed via LibSaturn — assets/trex/LICENSE.txt.

The baker (k64bake.py model) decimates the 10.9k-triangle glTF to 2.4k, packs its textures into one 64x64 CI4 atlas, splits the skin into "virtual bones" (two joints, weight in quarters) and prebakes the whole draw as a kgfx command list. Per frame the CPU poses 41 joints and builds one matrix + light block per virtual bone; the list is CALLed. The model's buffers are double-buffered, so the CPU poses and prepares frame N+1 while the RSP draws frame N.

Levels of detail (--lods 1600,1100,600): the camera distance picks LOD 0 / 1 / 2 / 3 (thresholds 14000 / 21000 / 25500), all four drawn from the same prepare.

A pauses the animation, B stops the turntable, C-up / C-down move the camera, R cycles the LOD choice (auto, 0, 1, 2, 3).

## Build and run

`ninja -C build` builds `build/demos/10_trex/10_trex.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
