# 29 — K64V video playback

K64V video playback (k64/video.h): a procedural 320x240 clip with VADPCM audio, encoded at build time by tools/k64vid.py. CPU parse, RSP reconstruct + colour conversion straight into the framebuffer, RSP audio decode (kgfx ADPCM overlay). Self-test (first pass): every frame's Y/U/V planes and every packet's audio samples hash to the CRCs the encoder stored (bit-exact with the encoder), and every 8th frame the RSP's RGBA5551 output equals the CPU reference (k64_video_blit). Second pass: the same CRCs with the CPU reconstruct and audio decode (k64_video_reconstruct_cpu, k64_adpcm_run_cpu). Prints per-frame timings, then loops the clip.

## Build and run

`ninja -C build` builds `build/demos/29_video/29_video.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
