# 40 — Multi-material glTF model on kgfx

a multi-material glTF model on kgfx (k64bake.py model --materials).

materials.glb (make_materials.py): four quads, three batches: a 32x32 RGBA16 texture with four colour quadrants, a 256x256 texture that does not fit TMEM (baked as CI8, so the baker downscales it to 32x32; left half orange, right half purple) and two flat materials (green, red) that share one flat batch. k64_model_draw puts per batch a TMEM load, the other modes / combiner and a CALL of its command list into one kgfx list.

Self-test: the first frame is rendered with a fixed camera and pixels are sampled at the projected centres of the quadrants (the colours must match their materials and the background must stay clear). Then the camera sways forever.

## Build and run

`ninja -C build` builds `build/demos/40_materials/40_materials.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
