# 62 — Open sea

open sea (k64/fx/water.h): a camera-centred grid displaced by six Gerstner waves, shaded per vertex on the CPU (water body, Fresnel sky reflection, sun glint, light through the crests, foam where the waves pinch, haze to the horizon), under the fx sky and weather. A motor boat circles and rides the swell: its height, pitch and roll come from the water height query at bow, stern and both sides; it leaves a foam wake (additive glows on the water). Buoys bob around it and blink at night; the boat shows its running lights.

Controls: stick orbits / zooms the camera, L / R scrub the time, A changes the sea state (calm / moderate / rough / storm, which brings the storm sky), C up / down raise / lower the waves, B the weather (random, then each preset).

Self-test (CPU): the surface stays within the wave amplitudes and averages around sea level, its normals point up, it moves with time, the height query lands on the displaced surface; on the first frame rows behind the camera are skipped and the water below the horizon is drawn (blue-green, not the clear colour).

## Build and run

`ninja -C build` builds `build/demos/62_water/62_water.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
