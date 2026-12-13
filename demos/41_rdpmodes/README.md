# 41 — Spheres through every RDP cycle type

the same spheres through every RDP cycle type (docs/RDP-MODES.md).

1CYC FLAT   flat PRIM colour per quad, no Z, painter's order (far to near) COPY        texture rectangles only: a tiled background + sprites of the sphere pre-rendered once by the RDP (triangles are not usable in COPY, see the doc) 1CYC GOURAUD  1-cycle + Z, lit vertex colours 1CYC TEXTURE  1-cycle + Z, perspective bilinear procedural texture * light 2CYC FOG      2-cycle: fog blender (vertex alpha = fog factor) on the textured sphere 2CYC TRILINEAR 2-cycle: mipmapped trilinear texture * light

Pad: L / R or D-pad left / right = previous / next mode. Without input the demo cycles by itself every 40 frames and logs the per-mode averages (tris, cpu / rsp / rdp us) over ISViewer. HUD: mode, tris, CPU = building the list, RSP = kgfx run, RDP = pipeline busy of the 3D part. RDP time is the emulator's model (docs/RDP-MODES.md), not hardware.

With Z held at boot a self-test draws one triangle per cycle type into a small image and logs how FILL and COPY triangles compare with 1-cycle ones (span ends, texel values).

## Build and run

`ninja -C build` builds `build/demos/41_rdpmodes/41_rdpmodes.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
