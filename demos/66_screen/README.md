# 66 — Full-screen RDP passes

full-screen RDP passes (k64/fx/screen.h) over a moving 2D scene: 0 off   1 vignette   2 scanlines   3 mosaic (block size breathes 2..16) 4 fade to black and back   5 red damage flash   6 vignette + scanlines + flash A cycles the modes (they also advance every 192 frames). Frame 1 self-test (CPU readback): mosaic blocks equal their centre pixel, a solid black tint and black scanlines clear what they cover and leave the rest, the vignette keeps the centre and darkens the corners; each pass's RDP time. Log `[66] ...`.

## Build and run

`ninja -C build` builds `build/demos/66_screen/66_screen.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
