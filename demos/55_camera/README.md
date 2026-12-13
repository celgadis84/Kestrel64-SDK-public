# 55 — Camera kit

camera kit (k64/camera.h): one scene, every camera type in turn with an eased blend between them. A runner circles an arena of boxes; the third person camera pulls in when a box comes between it and the runner (ray against the box AABBs).

Stick: move the runner (camera relative; autopilot when idle). C buttons: look. A: next camera. Z: shake. Cameras also advance by themselves every 6 s.

## Build and run

`ninja -C build` builds `build/demos/55_camera/55_camera.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
