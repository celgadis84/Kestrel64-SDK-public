# 72 — VI scan of a foreign buffer

k64_display_scan: the VI scans a buffer the display does not own (a large shared image: lines 1024 pixels apart), on a progressive and on an interlaced display. Self-test of the VI setup: scaler, width and origin registers, and for the interlaced display the per-field origins (k64_vi_field, swapped by the VI interrupt): a window over 240 lines splits into the two fields (field 0 one line down), a shorter one is scanned whole by both; k64_display_show goes back to the display's own buffer and scaler. Ends showing a 640x480 window: even lines a red ramp, odd lines a blue ramp (one field each).

## Build and run

`ninja -C build` builds `build/demos/72_viscan/72_viscan.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
