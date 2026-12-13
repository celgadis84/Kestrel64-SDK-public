# 51 — Palette lighting

palette lighting (k64/pallight.h, docs/PALLIGHT.md): a rotating cube of riveted metal plates lit per pixel (diffuse + specular) under an orbiting light. The texture (CI8, 32 x 32) holds quantised normal indices baked from a procedural height map; every frame the CPU lights the 256 normals for each visible face (light and eye in the face's tangent frame) and loads the result as that face's palette.

A toggles the specular term; it also flips by itself every 256 frames.

## Build and run

`ninja -C build` builds `build/demos/51_pallight/51_pallight.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
