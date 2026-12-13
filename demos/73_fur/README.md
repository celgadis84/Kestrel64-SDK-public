# 73 — Fur and grass shells

Shell texturing (k64/fx/fur.h): a patch of grass blowing in the wind, a striped bumblebee hovering over it and an animal in it: a fox, a squirrel sitting up or a tabby cat (8-11 furry ellipsoids each plus bare eyes and nose, longer fur on the tail). Each surface is drawn as its skin plus N shells pushed out along the normals; an I8 strand texture, alpha-compared against a threshold that rises shell by shell, keeps only the texels whose strand reaches that height. The grass shells are rebuilt every frame with a wind droop, the bee's once, the animal's when it changes.

A toggles the fur (off = skin only); it also flips by itself every 128 frames so a headless run logs both costs. B switches the animal; it also changes by itself every 256 frames. kestrel64, RDP clocks with fur / without (cpu 2.7 / 1.4 ms): fox 2.73 M / 0.48 M, squirrel 2.59 M / 0.46 M, cat 2.66 M / 0.47 M; the fox adds ~1.0 M with fur, mostly triangle count (5 shells x ~740 triangles), not fill.

## Build and run

`ninja -C build` builds `build/demos/73_fur/73_fur.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
