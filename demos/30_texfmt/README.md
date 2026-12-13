# 30 — Texture formats

every texture format the baker emits, drawn by the RDP and checked. One 32x32 RGBA gradient (varying alpha) baked as RGBA16, RGBA32, CI4, CI8, I4, I8, IA4, IA8, IA16, YUV16 and CI4/CI8 with IA16 palettes; each is drawn with a 1-cycle point-sampled tex rect, combiner = TEXEL0, no dither, into a 16bpp framebuffer. Self-test: every pixel's RGB equals the texel decoded on the CPU from the baked blob, expanded to 8 bits the way the RDP does it (n64brew "Texture formats": 5 -> 8 bits = c << 3 | c >> 2, I4 = i * 0x11, IA4 intensity = i << 5 | i << 2 | i >> 1; YUV through the filter's conversion, k64/tex.h) and truncated to 5 bits by the colour image write.

## Build and run

`ninja -C build` builds `build/demos/30_texfmt/30_texfmt.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
