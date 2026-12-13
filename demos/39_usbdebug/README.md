# 39 — Debug output

debug output: k64_debugf (IS-Viewer + flashcart USB), K64_ASSERT, USB link (k64/usb.h). Without a USB cart (emulators, retail) the lines go to the IS-Viewer port only; on a SummerCart64 / 64drive they also reach the PC: run `python tools/k64usb.py COMx`. Prints a handful of lines and "[39_usbdebug] PASS", then idles.

## Build and run

`ninja -C build` builds `build/demos/39_usbdebug/39_usbdebug.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
