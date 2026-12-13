# 12 — Static glTF scene on kgfx

A static (unskinned) glTF scene on kgfx.

shrine.glb comes from make_scene.py (committed, regenerate with it): a node hierarchy with rotation, non-uniform and mirrored scales, a textured material and flat colours, a mesh without normals. The baker (k64bake.py model) bakes every node transform into the vertices: one identity joint, one virtual bone, so the command list holds a single MTX + LIGHT and then only VTX / TRI. Per frame the CPU builds that one matrix and light block (the camera orbits); the list is CALLed.

Fog (kgfx FOG + 2-cycle blender, K64_OM_2C_FOG_SHADE) fades the far side into the clear colour.

A stops the orbit, B toggles the fog.

## Build and run

`ninja -C build` builds `build/demos/12_static/12_static.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
