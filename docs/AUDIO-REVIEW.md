# Audio: review of the other SDK's stack and our gaps (2026-10-23)

Read-only review (no code taken). Policy: study ideas, write our own implementation; reuse
code only if a piece is worth it, with attribution, and never anything with unclear licence.

## What it has

| Component | Where it runs | Licence |
|---|---|---|
| Mixer, 32 ch, mono/stereo waveforms, point resampling | RSP mix, CPU builds commands | Unlicense |
| VADPCM (wav64), streams from ROM, loops, seek points | **RSP** decode inside the mixer ucode, into a sample ring | Unlicense |
| Opus (CELT only), ~32 kHz, 20 ms frames | CPU entropy decode; RSP IMDCT/FFT/window/comb filter | BSD-3 (Xiph/CSIRO) |
| XM tracker (libxm) | CPU sequencing, one mixer channel per XM channel, samples streamed | WTFPL |
| YM/AY chiptune | CPU emulation (<5% CPU) | Unlicense; its LZH5 depacker is LHa-derived, licence unclear: **skip** |
| Effects | none (only mono fold) | — |

## What we already have

RSP mixer + VADPCM overlays in kgfx (bit-exact vs CPU), CPU VADPCM `k64_adpcm_decode`,
ROM streams PCM16/VADPCM (CPU decode, ~1 ms per 2048-sample chunk), MIDI sequencer with ADSR.

## Gaps, by value/effort

1. ~~**Stereo streams**~~ (done, `k64_stream2_*`, `--stereo`, demo 43; stereo *waveforms* in the
   mixer: still only as two paired mono voices) — paired voices in the mixer.
2. ~~**RSP-decoded streaming VADPCM**~~ (done, `K64_STREAM_RSP`; no overlay change, IMEM +0) —
   per-stream CPU or RSP. In-place decode into the ring, state slots in the stream. Numbers
   (kestrel64, 2048-sample chunk): CPU 2840 us per chunk, RSP mode 58 us CPU + ~128 us RSP.
   Bit-exact vs the CPU decode (every chunk, loop wrap, after seeks, mid-stream switches).
3. ~~Stream preload mode, seek points~~ (done, `k64_stream_preload`, `k64_stream_seek`; snapshots
   every `--seek-every` samples).
4. **XM tracker** (M-L) — own loader + mapping onto mixer voices; unroll ping-pong loops offline.
5. **Opus/CELT** (L) — own RSP IMDCT/FFT overlay; CELT decoder is BSD-3 (reuse only with notice).
6. Effects low-pass/echo/reverb (L, new overlay) — neither SDK has them.

## Ideas worth taking (our own code)

- Decode in place: compressed input DMA'd to the tail of the output ring, decoded over itself,
  no staging buffer.
- Decoder state snapshots per chunk / seek point → cheap loops and seeks.
- Pad VADPCM to 32-sample (2-frame) groups for DMA alignment.
- Codec split: entropy decode on CPU, DSP-heavy transform on RSP, async with the CPU.
- All heavy conversion offline in the baker.
