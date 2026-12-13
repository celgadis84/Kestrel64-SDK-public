# 77 — ULC music from ROM

16 s of procedural stereo music (`mkmusic.py`) baked as ULC at 96 kbps (`data/music.k64u`,
188 KB; VADPCM would be ~775 KB), played from ROM through `k64/ulc.h` on mixer voices 0/1 and
mixed by the CPU reference mixer into AI buffers. See `docs/AUDIO.md`, "ULC music".

Self-test:

- after `k64_ulc_play` the sample rings hash to the host decoder's value
  (`tools/test/ulc_host.c` on the same file: the fixed-point decoder is bit exact between host
  and console);
- ~20 s of play through the loop point: no underruns, output not silent on both channels;
- CPU cost of the decoder (us per block of 2048 stereo samples, % of real time);
- loop off: the music ends by itself;
- RSP transforms (`k64_ulc_rsp`, ucode `kulc`): the rings hash to the host's RSP model
  (`ulc_host --rsp`), 5 s without underruns, cost per block.

## Build and run

`ninja -C build` builds `build/demos/77_ulc/77_ulc.z64`; it runs on hardware (flashcart) and
in emulators. The baked `data/music.k64u` is committed; `tools/k64ulc.py` rebuilds it with the
reference encoder (`K64_ULCENC`).
