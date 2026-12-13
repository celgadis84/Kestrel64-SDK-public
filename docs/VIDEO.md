# K64V video

K64V is the SDK's own video codec, designed around the N64: the RSP does the per-pixel work
(IDCT, prediction, clamping, colour conversion) and the CPU only parses the bitstream, in
parallel with it. The building blocks are textbook techniques (8x8 DCT, zigzag scan,
Exp-Golomb codes, skip/inter/intra/motion-compensated macroblocks); the format, the transform arithmetic and
the code are written for this SDK, not taken from another decoder.

Tools: `tools/k64vid.py` encodes PNG frames + a 16-bit mono WAV, and `k64vid.py --decode`
is an independent Python decoder that checks every frame CRC. Runtime: `k64/video.h`.
Demo: `29_video`.

## Format

See the docstring of `tools/k64vid.py` for the byte layout. In short:

- YUV 4:2:0, 16x16 macroblocks: Y0 Y1 Y2 Y3 U V blocks of 8x8.
- I frames: every macroblock intra (block + 128). P frames: per macroblock `ue(mode)`:
  0 skip (previous frame), 1 inter (previous frame + residual), 2 intra, 3 motion
  (previous frame displaced by a vector + residual).
- Motion vectors: `se(dx - px) se(dy - py)`, predicted from the macroblock to the left when
  it is a motion macroblock (else 0). Header flag 0: whole pixels, chroma moves by
  `(dx >> 1, dy >> 1)`. Flag 1 (`K64V_HALFPEL`, the encoder's default, `--no-halfpel` for
  0): the vector is in half luma pixels, the chroma vector `(dx >> 1, dy >> 1)` in half
  chroma pixels; a fraction predicts `(a + b + 1) >> 1` with the right / lower neighbour,
  both fractions `(a + b + c + d + 2) >> 2`. The sources, with the extra column / row of a
  fraction, lie inside the frame (the encoder only searches there, the parse rejects the
  rest), so no edge extension is needed. The encoder does a full whole-pixel search (+-12 px
  by default, `--search`) on luma SAD, refines it over the 8 half-pel neighbours and lets
  rate-distortion pick the mode.
- 6-bit coded block pattern; per coded block its tokens in zigzag order (version 4): the
  joint code of (last, run, |level|) then the sign bit, or the escape code then `last
  ue(run) ue(|level|-1) sign`; the token with last set ends the block. The code is a canonical
  Huffman code of at most 10 bits (`tools/k64v_vlc.py`, trained by `tools/k64vid_vlc.py`),
  so the parse decodes a token with one lookup of the next 10 bits. Version 3 files (count
  + Exp-Golomb tokens) are refused: re-encode them. Coefficient = `sat16(level * q * (8+u+v))`.
- Each packet carries the FNV-1a of the decoded Y/U/V planes and of the decoded audio,
  and the frame's audio as VADPCM frames (9 bytes per 16 samples, one codebook for the clip
  in the file header, `--npred` predictors, coded by `tools/k64adpcm.py`): the audio frames
  that end by sample `round((f + 1) * rate / fps)`, the decoder state carried over from
  packet to packet. Demo clip: 172 KB of PCM -> 48 KB, SNR 42.3 dB.

## The transform is defined by the RSP

The IDCT is not "a DCT, rounded somehow": it is the exact integer computation the
microcode performs, so encoder, CPU reference and RSP agree bit for bit and P frames never
drift. With `M` the 8x8 orthonormal DCT basis in Q15 (`video_ref.c`):

    pass 1 (columns, 8 lanes = u):  t[i][u] = sat16((2 * sum_v M[i][v] * x[v][u] + 0x8000) >> 16)
    pass 2 (rows,    8 lanes = i):  p[j][i] = sat16((2 * sum_u M[j][u] * t[i][u] + 0x8000) >> 16)
    pixel delta = (p * 0x2000 + 0x8000) >> 16

which is `vmulf` followed by 7 `vmacf` per output row (the accumulator keeps the full sum,
the rounding constant comes from `vmulf`), and `vmulf` by 0x1000 for the final /8.
Coefficients are in units of 8x the orthonormal DCT of the pixels, so the DC of a block
stays in s16 with room for residuals.

## Stages

    CPU   parse row r          -> work list (mode | cbp, [motion offsets], {count, {byte offset, level}...})
    RSP   reconstruct row r-1  -> Y/U/V planes, RGBA5551 framebuffer

Two sets of planes alternate: each frame reads its prediction from the previous one and
writes the other. The RSP DMAs each strip in from the previous frame and out to the
current one, so skip and inter cost nothing extra. A motion macroblock's source starts at
any byte: the RSP has no scalar multiply and DMA wants 8-byte alignment, so the CPU parse
puts the source's byte offsets in the work list and the RSP DMAs the aligned window around
it (16 x 24 luma, 8 x 16 per chroma plane) and moves each row with `lqv` + `lrv`.
Half-pel fractions travel in bits 31 / 30 of those offsets; the window then has one more
row, each row and its copy one byte later go through an aligned scratch to `luv`, and
`vmulf` + `vmacf` with Q15 weights 0x4000 / 0x2000 plus `0x4000 * 128` (half a pixel in the
<< 7 domain) give exactly the rounded means. Single fractions take two-term loops.
`k64_video_reconstruct_cpu` is the reference for the RSP stage. The CPU path measured in
kestrel64 (320x240, demo clip): parse 11 ms/frame, reconstruct 92 ms, YUV->RGB 87 ms: the
CPU alone gives ~5 fps, which is why the last two stages belong on the RSP.

Audio runs before the frame's parse: one kgfx list with the ADPCM command (the mixer's
VADPCM overlay, docs/AUDIO.md) decodes the packet into a one-second ring of samples, in
records of up to 16 frames, split where the ring wraps; the state goes from record to
record through two slots of a small decoder block. The microcode switch kvid -> kgfx -> kvid
is included in its cost: ~0.11 ms per frame in kestrel64 (CPU reference: 1.2 ms).
`k64_video_audio` feeds the AI from the ring. kgfx hands its RDP command ring over, so
`k64_video_open` initialises one when the game has not.

## Status

- [x] format, encoder, Python decoder, CPU reference, demo self-test (C == Python, 96/96)
- [x] RSP reconstruct + colour conversion (microcode kvid), overlapped with the CPU parse; bit-exact with the CPU reference (kestrel64: CPU blit ~87 ms -> RSP share ~3.7 ms per frame)
- [x] whole-pixel motion vectors: demo clip 396 -> 307 KB at the same quality (YUV PSNR
      41.1 vs 41.0 dB); RSP and CPU reference both bit-exact (demo 29 checks both)
- [x] faster parse: bit position + unaligned 8-byte loads (ldl/ldr), table-driven leading
      zeros (the VR4300 has no clz; `__builtin_clzll` was a libgcc call) and a 9-bit table
      that decodes a whole {run, level, sign} token (91% of the demo clip's tokens):
      8.7 -> 3.6 ms per 320x240 frame in kestrel64. The RSP share (~6.8 ms with the colour
      conversion) is now the longer stage.
- [x] half-pixel motion (2026-10-30): header flag 1, bilinear on the RSP, CPU reference and
      Python decoder, all bit-exact (demo 29 self-test PASS, 96/96 CRCs, 12 RGB frames).
      Demo clip 307 -> 303 KB, YUV PSNR 41.02 -> 41.39 dB (procedural clip, motion mostly
      whole-pixel). Cost: kvid 6.32 -> 6.84 M modelled cycles (+8%, table below), RSP wall
      share ~6.2 -> 6.8 ms/frame; IMEM 3936 / 4096 (the single-fraction loops are ~690
      bytes for 1.3% of the cycles: drop them first if IMEM is needed)
- [x] VADPCM audio through the existing RSP decoder (kgfx ADPCM overlay), CRC-checked per packet
- [x] audio CRC failures in demo 29 ("81 of 96 packets decoded audio", 2026-10-24): the
      self-test passes run slower than real time (CRCs, CPU blit), so `k64_video_audio` ran
      once per frame and could refill at most the AI's two buffers; at 1/60 s each that is
      742 samples against ~919 per packet, the ring filled by frame 58, packets were dropped
      and the next one decoded from a stale VADPCM state. AI buffers of one video frame
      (`rate / fps`) fix it: self-test PASS, 0 drops (2026-10-30). A player must give the AI
      at least one video frame of audio per call when it can fall behind.

## Optimisation (WORKPLAN 5b)

Modelled RSP cycles (`KESTREL_RSP_TIMING=1`, `tools/prof_rsp.py`, demo 29, warmup 1 s,
30 fields, kvid tasks only). Every step bit-exact: demo 29's RGB self-test, 12 frames, 0
fails.

| Step | kvid cycles | Change |
|---|---:|---:|
| baseline | 12 886 656 | |
| colour: expand chroma once per group (vmudh + 3 vmadh over lane masks), channels by saturating `vadd` | 8 221 056 | -36.2% |
| colour: half 1 computed while half 0 is clamped and packed, next group's U/V loaded in the body | 7 213 056 | -12.3% |
| colour loop `c_grp` ordered by RSPL (`tools/rsp_sched.mjs` region `cgrp`) | 7 018 656 | -2.7% |
| IDCT + reconstruction: one prediction register per row, block ordered by RSPL (region `rows`, 319 -> 208 cycles per block) | 6 486 223 | -7.6% |
| motion copies: two rows in flight, ordered by RSPL (regions `mcy`, `mcc`) | 6 316 663 | -2.6% |
| **total** | | **-51.0%** |
| half-pel motion (half-pel clip; loops `mc_yil`, `mc_cil`, ... not yet ordered by RSPL) | 6 842 908 | +8.3% |

Now `c_grp` is 47% of kvid (IPC 1.00, no model stalls in the loop) and `blk_rows` 19%.
The coefficient scatter loop (5%) is already optimal for the scheduler at 8 cycles per
coefficient; storing byte offsets instead of indices in the work list would save the `sll`
(done since, with two pairs per iteration: see "Entropy, dequantisation and SD prefetch"). kestrel64 without the timing model does not see these
latency gains: its wall "rest" (RSP share per frame) went 7164 -> ~6200 us, all from the
first step's fewer instructions.

The scheduled regions (`c_grp`, `blk_rows`, `mc_y`, `mc_c`) carry a header comment with
the logical steps: their instruction order comes from the scheduler. After editing one,
re-run `node tools/rsp_sched.mjs src/rsp/kvid.S <region> <ms> --write <out.S>` and the
self-test.

## Entropy, dequantisation and SD prefetch (2026-11-28)

Demo 29 built with a real clip (`-DK64_VID_CLIP=<.k64v>`, a 320x160 game FMV at q2, 315 frames,
ROM source), wall time per frame in kestrel64; every step bit-exact (plane + audio CRCs of
all frames, 40 RGB frames, CPU pass PASS). Same bitstream throughout.

| Step | parse (CPU) | rest (RSP not hidden) |
|---|---:|---:|
| baseline | 8 961 us | 2 660 us |
| S1: 64-bit unaligned peek (one load per token), branch-light Exp-Golomb | 8 128 | 2 888 |
| S2: 9-bit lookup `tok9` (length, run + 1, signed level) for the common tokens | | |
| S3: dequantisation moved to kvid (`vmudh` by the STEPM row per coefficient row), work list carries {byte offset, level}, scatter 2 pairs per iteration | **6 291** (-30%) | 3 647 |

parse + rest 11.6 -> 9.9 ms. The CPU now waits more for the RSP (its share grew because it
dequantises). Scatter loop: the first store moved 3 cycles after the last load (a store 2
cycles after a load stalls 1 in the model): its 1 stall per iteration is gone.

CPU/RSP map per frame after the steps (prof_rsp, timing model): kvid ~0.69 M cycles
(blk_rows IDCT + reconstruct 36%, c_grp colour 27%, scatter 11%, the rest DMA/motion < 2%
each); CPU parse 6.3 ms = 60% of the 10.4 ms decode.

**SD source.** `k64_video_use_sd(v, k64_sdfile_t *)` (src/video/video_sd.c) sets `read` =
`k64_sd_pread` and the new `read_async` = `k64_sd_pread_async`: the next packet's whole
sectors are requested in <= 32 KiB pieces while the frame decodes (the packet sits at
`pofs` in its buffer), falling back to the synchronous read if refused. Demo 29 plays
`29_video.k64v` (async) or `29_vsync.k64v` (sync) found next to the ROM. Decode per frame:
ROM 10 417 us, SD sync 13 024 us, SD async 10 493 us. kestrel64 completes SC64 commands at
once, so this is the CPU cost (FatFs, D$ writeback) that the prefetch hides; on hardware
the card -> cart SDRAM copy inside `k64_sd_pread_async` is still synchronous (CPU polls the
SC64), only the PI DMA to RDRAM overlaps. Pending: split the card read into per-row pieces
issued between RSP waits.

**Version 4: joint coefficient code.** v3 sent `ue(count - 1)` per block then
`{ue(run), ue(|level| - 1), sign}` per token. v4 sends one canonical Huffman code per token
for (last, run, |level|), at most 10 bits, then the sign; rare tokens use a 5-bit escape +
`last ue(run) ue(|level| - 1) sign`. The table (192 codes) is trained by
`tools/k64vid_vlc.py` on v3 statistics (length-limited Huffman by package-merge) and
shipped as `tools/k64v_vlc.py` (encoder, rate-distortion costs) and `src/video/k64v_vlc.h`
(parse). The parse expands it into `vlc10[1024]`: one lookup of the next 10 bits gives
length, run + 1, last and the level *with its sign* for codes of up to 9 bits (the sign is
the 10th bit of the index); 10-bit codes and the escape take the slow path. Same clip, q2,
same encoder otherwise:

| | bytes | PSNR | parse (CPU) | rest | decode |
|---|---:|---:|---:|---:|---:|
| v3 | 4 307 776 | 48.483 dB | 6 291 us | 3 647 us | 10 417 us |
| v4 | 4 171 632 (-3.2%) | 48.566 dB | **5 988** (-4.8%) | 3 832 | **10 297** |

SD async source with v4: 10 371 us. Bit-exact (plane + audio CRCs, 40 RGB frames, CPU pass
PASS). A first v4 parse that kept the sign out of the table (sign bit read after the
lookup, branch or branch-free) was slower than v3 (6 786-6 839 us): v3's 9-bit table had
the sign folded in. The CPU now waits for the RSP on part of the frame (rest grew), so the
next gains are on the RSP. v3 files are refused by `k64_video_open` and `k64vid.py`:
re-encode them.

Pending, by estimated gain (decode is ~10.3 ms of a 66 ms frame at 15 fps, so none of
it is urgent):

- **F2, butterfly IDCT in kvid**: today two 8-tap matrix passes (vmulf + 7 vmacf per output
  row, 16 accumulator chains per block). A factorised (AAN / Loeffler style) 8-point IDCT
  on vectors, 8 columns at a time, then transposed: estimated blk_rows -40..50%, kvid
  -15..18%. Changes the decoded pixels (the IDCT defines the transform), so the encoder's
  reference must change with it and every stream must be re-encoded; high effort
  (scheduling, bit-exact CPU reference, rounding analysis).
- **F3, work list without the scatter**: the RSP clears COEF (8 sqv) and stores the
  {offset, level} pairs (scatter, ~11% of kvid). Sending dense natural-order coefficient
  rows instead (CPU writes them, kvid `lqv`s them straight from the window) removes both,
  but multiplies the work list by ~4 and the window refill (`ensure`) is a synchronous DMA:
  net estimate only ~10-20 cycles per coded block unless the window is double-buffered
  first. Does not touch the bitstream. Do it together with a double-buffered window.
- **F4, entropy decoding on the RSP**: only after F2 + F3, when the RSP has room; would move
  the remaining ~6 ms of CPU parse to the RSP (bit reader + vlc10 table in DMEM).

## Deferred: the RDRAM 9th bit

Idea (deferred, may lead nowhere): keep video metadata (overlay mask, chroma key, changed
blocks) in the 9th bit of each RDRAM byte. What is documented (n64brew RDRAM / RDP / VI):

- Only the RDP's colour/Z image accesses and the VI use the bit. In a 16bpp colour image the
  RDP keeps a 3-bit coverage value per pixel in the alpha bit + the two hidden bits; in the
  Z buffer they hold part of dz. TMEM loads, CPU and RSP DMA do not expose it (whether RSP
  DMA preserves or clears it on write is undocumented: hardware test pending).
- So its only consumers are the blender (memory coverage with IMAGE_READ: CVG_DEST
  clamp/wrap/zap/save, COLOR_ON_CVG) and the VI anti-alias / divot filters. The CPU parse and
  the RSP reconstruct cannot read it, so it cannot carry delta-frame or motion data.
- No bandwidth gain: the RDP reads/writes those bits on every colour access anyway, but
  writing metadata there takes an extra RDP pass (fill time) over the whole frame, while the
  video itself is written by RSP DMA (kvid) without going through the RDP.
- Masking video against 2D/3D overlays already works with ordinary means: Z compare (UI
  drawn with near Z, video rect with Z test), alpha compare, or drawing the overlay after the
  video. A coverage-based mask would only reproduce that through COLOR_ON_CVG tricks.
- Real side effect to check: the VI AA filter reads the coverage of RSP-written video pixels
  (whatever DMA leaves in the hidden bits). For video, run the VI with AA off (resample only)
  unless the hardware test shows DMA writes full coverage.

Verdict for now: nothing it offers that Z/alpha masking does not; revisit only if the
hardware test turns up something (e.g. RSP DMA writing the bit).
