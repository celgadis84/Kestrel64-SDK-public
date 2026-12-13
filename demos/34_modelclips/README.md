# 34 — Model animation clips

model animation clips: several clips per model, cross-fade blending and joint matrices for attaching props (k64/model.h). Self-test, CPU only. clips.glb comes from make_clips.py (committed): a root / arm / hand chain, clip "idle" (arm 0 -> 40 -> 0 deg over 30 frames) and clip "wave" (arm 80 deg, hand 30 deg, 15 frames).

## Build and run

`ninja -C build` builds `build/demos/34_modelclips/34_modelclips.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
