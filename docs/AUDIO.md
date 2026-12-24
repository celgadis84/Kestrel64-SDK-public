# Audio

AI output buffers (`src/audio/audio.c`), a voice mixer whose record lists run on the RSP as
an overlay of the kgfx microcode (`src/rsp/kgfx/audio.S`, `cmd_audio_ovl`) or on the CPU
(`src/audio/mixer.c`), demo `11_audio`. API: `include/k64/audio.h`.

## Output

`k64_audio_init(rate, frames)` sets the DAC divider from the VI clock of the console's TV
type (NTSC 48.681812 MHz, PAL 49.656530, MPAL 48.628316; rounded, so 32000 Hz -> 32006 Hz,
`k64_audio_rate()`), bit rate = divider / 66 capped at 16, as libultra. Three buffers of
`frames` stereo s16 frames rotate through the AI's two-entry DMA queue: while the queue is
not full the AI holds at most the last buffer submitted, so the next one in the rotation is
free. `k64_audio_next()` returns it (NULL when the queue is full), `k64_audio_submit()`
queues it. With one buffer of >= rate/60 frames (32 kHz: 544) per video frame the queue
never starves; the demo fills whatever the queue has room for each frame (kestrel64:
188 buffers in 191 frames, the AI rate).

Variable size: `k64_audio_next_var(&frames)` hands out a buffer sized to what the AI queue
lacks (a multiple of 4, at most the init size), from the averaged time between calls and the
AI level, at the current AI rate (`k64_audio_init` again changes it). A game mixes once per
frame what the AI consumed (32 kHz, 60 fps: ~533 frames) instead of a fixed size, so slow or
30 fps frames do not starve the queue and no catch-up mixes pile up. Init with the largest
buffer wanted (1600 frames at 32 kHz covers 20 fps). `k64_audio_frames()` is the size of the
last buffer handed out; `k64_audio_gaps()` counts calls that found the AI idle after the first
submit (audible gaps). The mixer list build (`k64_mixer_build`) takes any multiple of 4.

## Mixer

Voices: s16 mono samples with one guard sample at `data[len]` (the loop start sample for a
loop), position `idx + frac/65536`, step 16.16 below 4.0, Q15 volume per channel.
`k64_mixer_build` cuts the output into blocks of 128 frames and each voice into records
where it loops or ends, and advances the voices: the CPU owns all voice state, the RSP keeps
nothing between lists (no persistent DMEM zone needed).

`k64_mixer_build_ex` adds a callback before each block (`tick(ctx, frame, n)`): a sequencer
changes the voices there and they are mixed from that block (docs/MUSIC.md). The decode
records of all blocks go first, as with `k64_mixer_build`; so a VADPCM decoder that mixed in
an earlier block of the list may not be restarted later in the same list (asserted with a
start counter in the decoder).

Volume ramps: `k64_voice_volume(v, l, r, frames)` moves the volume linearly to (l, r) over
`frames` output frames. The builder cuts the voice's records where the ramp ends and puts a
RAMP record (src = 3, +4 `dL << 16 | dR`, the per-frame step `(target - current) / frames
left`, recomputed per record) before each voice record of the ramp; the last record lands
on the target exactly (the truncation error, < 1 step per record, is absorbed there).
|target - current| <= 32767 so every step product fits a s16.

Record (16 B, big-endian), list ends with END:

| Offset | Voice record | BLOCK (src = 0) | END (src = 1) |
|--------|--------------|-----------------|---------------|
| +0  u32 | `dma8 << 24 \| phys` of sample `idx`; dma8 = bytes from `phys & ~7` / 8 - 1 | 0 | 1 |
| +4  u32 | step (16.16) | phys address of the block's frames | |
| +8  u16 | frac | frames (multiple of 4, <= 128) | |
| +10 u8  | first frame in the block | | |
| +11 u8  | frames - 1 | | |
| +12 s16 x2 | volume L, R (Q15) | | |

Arithmetic, per frame f: p = frac + (f - start) * step, i = p >> 16, x = p & 0xFFFF:

```
v   = (s[i] * 65536 + (s[i+1] - s[i]) * x) >> 16            linear interpolation
vol = vol0 + (f - start) * d                                 d from a RAMP record, else 0
t   = clamp16((v * vol * 2 + 0x8000) >> 16)                  Q15 volume
out = clamp16(out + t)                                       per channel, saturating
```

## RSP overlay

`AUDIO list` (opcode 0x1B) loads the audio overlay into the kgfx overlay slot (616 B, the
slot that holds VTX or the clip overlay) and jumps to it; END reloads the viewport and sets
the matrix-reload flag, then the command stream continues, so audio runs inside the frame's
kgfx task with no ucode switch and no yield (RSP-RESIDENCY.md "Audio"). It clobbers DMEM
0x100-0x7FF (vertex cache, OUTBUF): a `VTX` must come before the next `TRI`.

DMEM: OUTB 0x100 (one block, 512 B), SRCBUF 0x300 (1120 B: up to 128 frames at step < 4 plus
the guard and the alignment), AUDTMP 0x760, SEGBUF 0x780 (records read 8 at a time).

Per voice record: one DMA of the samples, then 4 frames per iteration: four `llv` gather
the sample pairs (s[i], s[i+1]) of the 4 frames into lanes 2k, 2k+1; the fraction is kept
per lane (both lanes of a frame), so

```
vmudn  acc  = ~x * s0          (u16 x s16)
vmadn  acc += x * s1
vmadn  acc += 1 * s0           -> s0 * 65536 + (s1 - s0) * x
vmadm  v    = clamp(acc >> 16)
vmulf  t    = v * vol          (L in even lanes, R in odd)
vadd   out += t                (saturating; VCO cleared by vsubc after the vaddc of x)
```

with lane masks for a record that starts or ends inside a group of 4 frames. The volume
vector of the first group is vol + (k - (start & 3)) * d per lane (`vmudh`, then `vadd`);
the later groups take a second vector built with offsets k - (start & 3) + 4 and advanced
by 4 * d per group, so lanes before the start (which may saturate) are never carried
forward. 2 vector ops per group, also when d = 0 (the loop is scalar-bound). The scalar
side only does the gather addresses (no multiply on the RSP scalar unit: the position walks
by adding `step`).

## Measured (kestrel64, `11_audio`, 5 voices, 544 frames, ~42 records)

| | per buffer |
|-|-----------:|
| RSP (kgfx AUDIO, CPU waits) | ~405 us |
| CPU reference | ~2085 us |

RSP and CPU outputs compared every buffer: 188/188 identical.

## VADPCM

Compressed voices (`k64_adpcm_t`, `k64_voice_play_adpcm`): 16-sample frames of 9 bytes
(control byte `scale << 4 | predictor`, then 16 4-bit residuals, even sample in the high
nibble), order-2 predictors (codebook of `npred` entries, each p0[8], p1[8] in Q11: the
responses to s[-2] and s[-1]), 3.56:1 against s16. Per 8-sample half, with
r = clamp16(sign_extend(nibble) << scale):

```
out[j] = clamp16((p0[j] * s6 + p1[j] * s7 + r[j] * 2048 + sum_{k<j} r[k] * p1[j-k-1]) >> 11)
```

s6, s7 = the last two samples of the previous half. The RSP multiplies by `1 << scale` as a
s16, so scale <= 12 (the encoder never emits more).

### Ring

Each ADPCM voice owns a `k64_adpcm_voice_t` (16-aligned, ~8.5 KB): a ring of 4096 decoded
samples (16 groups of 256 = 16 frames) plus a 16-sample mirror of its start (so the mixer's
guard sample and its 4-frame gathers never wrap), a header for the RSP and 17 state slots
(slot 0: the state at the loop start, slot 1 + g: the state before group g). The voice
mixes from the ring as an ordinary looped PCM sample (loop over the whole ring), so the mix
records are unchanged. `k64_mixer_build` first decodes, for each ADPCM voice, every group
the mix of this buffer will read (up to the guard sample) and has not been decoded yet,
then the mix records:

- decoding stays at most one ring ahead of the read position (`dec <= rd + 4096`) and a
  buffer decodes fewer than 15 groups (a 544-frame buffer at step < 4.0 touches <= 10), so no
  group a list reads is overwritten by the same list;
- a group is cut into decode records where the data ends or loops; each record reads its
  start state from a slot and the last part of a group writes the next slot, so lists are
  idempotent (running the same records twice gives the same ring: the CPU reference runs
  them after the RSP in the demo);
- loop start on a frame boundary and loop length a multiple of 16 (the encoder pads the
  start with silence and repeats the loop body until it is), the loop state stored in the
  .k64a; a one-shot voice decodes one frame past `len` (the guard) and ends via `left`.

### Decode record and overlay

`ADPCM list` (opcode 0x1C) loads the ADPCM overlay into the same slot as `AUDIO` and runs its
records, END then returns to the command stream (DMEM as AUDIO). `k64_kgfx_audio` emits the
ADPCM list (when the record list starts with decode records) and then the AUDIO list after
their END. Record (src = 2):

| Offset | Field |
|--------|-------|
| +4 u32 | `(frames - 1) << 24 \| input` (byte address of the first frame), frames <= 16 |
| +8 u32 | `mirror << 31 \| out slot << 24 \| output` (8-aligned); mirror: the record starts at ring[0], also write its first frame to the mirror |
| +12 u32 | `in slot << 24 \| decoder block` |

Per record: header + codebook DMA only when the block differs from the previous record's;
the in-slot state DMA is skipped when the previous record just wrote that slot (the state is
still in DMEM; this also avoids reading back a slot whose write DMA is still queued); one
DMA of the input frames. Per frame the residuals are unpacked with one `lpv` (bytes << 8)
and two multiplies (high nibbles >> 12, low nibbles << 4 then >> 12), scaled by
`1 << scale`, and each half is a matrix product: 8 columns (2048 at lane k, p1 below it,
reloaded per frame from the predictor with 7 shifted `lqv`) times the 8 residuals, plus
p0 * s6 and p1 * s7, `vsar` of the accumulator and `>> 11` with clamping (`vmudn`/`vmadh`
by 32): 14 multiplies per half.

### Assets

`tools/k64bake.py adpcm src.wav dst.k64a [--loop S] [--npred 4]` (`tools/k64adpcm.py`): codebook
by k-means over the frames (assignment by open-loop prediction error, centroid = least
squares predictor, kept stable), then each frame encoded against an exact simulation of the
decoder (all predictors, scales around the open-loop peak, greedy residuals with clamping).
.k64a, big-endian: 'K6A1', rate, len, loop start (0xFFFFFFFF = one-shot), nframes, npred,
codebook offset (48), frames offset, loop state[8]; `k64_adpcm_load` checks it.
Speed: the frame loop runs in `tools/k64adpcm_enc.c` (same output bit for bit), built once
with the host C compiler into `~/.cache/k64sdk` and loaded through ctypes; Python when there
is no compiler (`K64_ADPCM_PY=1` forces it). Above 16384 frames the codebook is designed on
numpy (float sums in another order). A 39 s 44.1 kHz track: 547 s -> 5 s.
CMake: `k64_add_rom(... SOUNDS name=file.wav[:options])` bakes each sound and links it as
`const u8 name[]`.

Demo 11 sounds (`make_sounds.py`, committed WAVs): a Karplus-Strong pluck (12000 samples,
one-shot, SNR 26.0 dB) and an organ (600-sample attack, 120-sample loop, 42.2 dB).

### VADPCM in the tracker

The module player (`k64/tracker.h`) can play VADPCM samples (`k64mod.py bake --adpcm`, docs/TRACKER.md): one
decoder block per playing note from a pool given to `k64_tracker_adpcm`. A decoder that played in a list is not
restarted in the same list (the player marks the decoders in use at the start of each list). Cost with 16
tracker voices + 16 effect voices (2048-frame buffers): RSP mix 4.7 - 5.6 ms, sequencer + records 1.2 - 1.4 ms.
Voice count: `K64_MIXER_VOICES` (CMake, 16 by default) can be 32; the RSP cost follows the voices that play.

## Measured (kestrel64, `11_audio`, 544 frames)

| | 5 PCM voices (~42 records) | + 2 ADPCM voices (~60 records) |
|-|-----------:|-----------:|
| RSP (kgfx AUDIO + ADPCM, CPU waits) | ~405 us | ~726 us |
| CPU reference | ~2085 us | ~5745 us |

RSP and CPU outputs compared every buffer: 187/187 identical (the ADPCM ring also checked
against an independent Python decode, loop wrap included).

With ramps in the demo (melody attack/release, organ fade in/out, a pan sweep through a
phase flip; ~66 records): RSP ~764 us, CPU ~6190 us, 187/187 identical.

## Streams (`k64/stream.h`, demo 37)

Long sounds play from the cartridge: `k64_stream_open(path)` / `k64_stream_open_rom(addr)`,
`k64_stream_play(s, voice, k64_audio_rate(), vol, pan)`, `pause/resume/stop`, `loop(on)`,
`volume(vol, pan, ramp)`, and `k64_stream_update(s)` once per audio tick before
`k64_mixer_build`. Mono PCM16 or VADPCM from a `.k64s` (`k64bake.py stream src.wav dst.k64s
[--format pcm|adpcm] [--loop S]`, `tools/k64stream.py`; loop start a multiple of 16, a loop
that is not a multiple of 16 samples long is repeated until it is).

Mechanism, the pattern of the video player's PI ring: a ring of 8192 decoded samples
(`k64_stream_t`, ~17.8 KB) is one looped mixer voice. Chunks of 2048 samples (whole 16-sample
groups, never crossing the ring end, so 8-byte DMA alignment and D$ lines hold) are fetched by
one async PI DMA at a time: `update` finishes the previous one (D$ invalidate; VADPCM: decode
the staging buffer with `k64_adpcm_decode`, the CPU form of the overlay, and write back) and
starts the next, never waiting. `wr`/`rd` are absolute sample counts; the voice position
gives `rd`; a chunk starts only if it does not overwrite unread samples, so the ring holds
>= ~6000 samples (~190 ms at 32 kHz) ahead. `k64_stream_underruns` counts ticks that found
less than one buffer. One-shots are followed by zeros and stop the voice at their length.
`play` prefills with blocking DMAs. VADPCM streams are decoded on the CPU by default
(`k64_adpcm_decode`), or on the RSP (below).

### Lossless pass (format 2, `k64/vhuf.h`, `tools/k64vhuf.py`)

The baker entropy-codes the VADPCM frames by default (`--no-compress` keeps the plain format 1;
the runtime plays both, a blob is plain unless its header says format 2, and it falls back to
plain when it would save less than 3 % or a record would exceed `K64_VHUF_MAX_REC`). One static
canonical Huffman pair per stream (frame header byte, 8 payload bytes), codes up to 15 bits.
Every 128 frames (one stream chunk, 1152 bytes plain) is a separate record, so a chunk never
needs the previous one: a block table (offsets from the data start) serves seek and loop, and
each record ends with the byte length of the next one so sequential play needs no lookup. The
chunk DMA lands in a 1424-byte staging area of the stream and `k64_vhuf_decode` inflates it
into the plain frames (CPU decode: the stage; RSP decode: the ring tail, then the overlay as
before), so the decoded PCM is bit-identical. `k64_stream_t` grows by ~5 KB (about 23 KB).
`k64_stream_read_frames` returns a stream's plain frames (tools, tests).

Measured: 6 game-music 22 kHz tracks 0.668-0.774 of the VADPCM size (TRACK_02 0.697, 03 0.725,
04 0.705, 05 0.774, 10 0.668, 12 0.722; zlib per block 0.79-0.84, zlib over the whole stream
0.755-0.794). Decode on the VR4300 (kestrel64, cold tables): ~186 cycles per 16-sample frame,
0.27 % of the CPU per 22 kHz mono voice (about 0.8 % for 32 kHz stereo), against ~1860 cycles
per frame for the ADPCM decode itself. Tests: `tools/test/vhuf_host.py` (host decoder vs baker,
bit-exact) and demos 37 / 43 (compressed vs plain-baked stream, seek, preload, RSP, stereo).

### Stereo, seek, preload, RSP decode (demo 43_audio)

- **Stereo**: `k64bake.py stream --stereo` bakes a `K6S2` (two mono blobs); `k64_stream2_*`
  plays them as two streams on two mixer voices (left channel on the left output only, right on
  the right), started with the same step so the positions stay locked. The update fetches the
  channel that is behind first (one PI DMA at a time).
- **Seek**: the baker stores decoder-state snapshots every `--seek-every` samples (default 8192,
  16 bytes each). `k64_stream_seek(s, ms)` / `_seek_sample` restore the nearest snapshot (or the
  loop state), decode the gap on the CPU and refill the ring: the samples after a seek equal a
  decode from the start. A loop restart already used the stored loop state.
- **Preload**: `k64_stream_preload(s, buf)` reads and decodes the whole stream into RAM (or into the
  stream's own ring when it fits); the voice then loops by itself and `update` only tracks position
  and end. No DMA, no ring traffic.
- **RSP decode** (`K64_STREAM_RSP`, `k64_stream_set_decoder`, `k64_stream_rsp_submit`): the chunk's
  compressed bytes are DMAed to the *tail of its own ring region* and decoded in place by the
  existing ADPCM overlay (records of 16 frames; record j writes up to 512 (j+1) bytes while the
  unread input starts at t + 144 (j+1), asserted). Decoder state lives in four slots of a block
  inside the stream (0 loop state, 1 seed written by the CPU, 2/3 alternate as the RSP's output
  slots). No overlay change (IMEM delta 0). The records go in the same kgfx list as the mix; the
  decode is "finished" at the next update, so a chunk needs two ticks (DMA, then decode) and an
  RSP stream refills up to CHUNK/2 samples per tick. Records left out of a list: the update decodes
  that chunk on the CPU, same samples.
  Measured (kestrel64, 2048-sample chunk): CPU decode update ~2840 us per chunk; RSP mode update
  ~58 us per chunk (build 8 records, DMA start) plus ~128 us of RSP task time (kgfx task 245 us with
  the decode vs 117 us for the mix alone).

Demo 37 self-test (headless, CPU mixer): ring == decoded source every tick through loop
wraps and ends (PCM and VADPCM), pitch by zero crossings of a 441 Hz tone, pause/resume,
pan, loop off, one-shot end, open from romfs. Not done: per-channel effects (low-pass/echo):
the mixer runs on the RSP and has no bus stage to hang them on without a new overlay.

## ULC music (`k64/ulc.h`, demo 77)

Music and long streams compressed ~4-8x below VADPCM: ULC (github.com/Aikku93/ulc-codec,
`FormatSpecs.md`, public domain), a full-band MDCT codec with a nibble syntax (no entropy
coding), M/S stereo, sine window, block 2048 with transient sub-blocks. The decoder is our own,
written from the format spec. VADPCM stays the codec for sound effects, instruments and voices
(random access, pitch, many voices); ULC is for one or two music streams.

API, the shape of `k64/stream.h`: `k64_ulc_open(s, path)` / `k64_ulc_open_rom(s, addr)`,
`k64_ulc_play(s, l, r, k64_audio_rate(), vol, pan)` (stereo takes two voices, panned hard
left / right), `loop(on)`, `pause/resume/stop`, `volume(vol, pan, frames)`, and
`k64_ulc_update(s)` once per audio tick before `k64_mixer_build`. `k64_ulc_t` is ~137 KB
(two 8192-sample rings, an 8 KB compressed ring + guard, the decoder state
`K64_ULC_DEC_BYTES`); keep it static, 16-byte aligned.

Baker: `tools/k64ulc.py in.wav out.k64u --kbps 96 [--loop SAMPLE] [--blocksize 2048]`. The
encoding is done by the reference encoder (`ulcencodetool`, built from that repo; path in
`K64_ULCENC`, `--encoder`, or on PATH); the script repacks its stream into a `K6U1` blob
(48-byte header: rate, block size, channels, block count, largest block, length, codec delay,
loop block + byte, data offset / size). Demo 77 commits its baked `data/music.k64u`, so the
build does not need the encoder. Loops restart at a block boundary (the loop point is rounded
down to one) and the decoder keeps its lap across the jump: the seam is an MDCT overlap of
material that was not coded side by side (listen to it on each track).

Mechanism (`src/audio/ulc.c`): compressed bytes come by async PI DMA pieces of 2 KB into an
8 KB ring; a block is decoded once its bytes are in (a block that crosses the ring end is
completed in a guard past it). Each `update` decodes at most one block of n samples per
channel into the s16 rings the voices loop over. The codec delay (2 n samples) is decoded and
skipped at `play`.

Decoder (`src/audio/ulc_dec.c`, plain C, also built by `tools/test/ulc_host.c` on the host):
nibble unpack + noise fill -> IMDCT as a DCT-IV through an N/2-point complex FFT (pre-twiddle
with bit-reverse scatter, radix-2 stages, post-twiddle) -> sine-window overlap-add -> M/S ->
PCM16. Fixed point: samples Q24, twiddles Q31 (one sin table of 4097 entries,
`tools/k64ulc_sin.py`), `mulq` = high word of the 64-bit product << 1 (mult + mfhi + sll, no
rounding). Against the reference float decoder: 74-79 dB SNR, max error 5-6 LSB of PCM16, far
under the codec's own noise. Data cache layout matters most (the VR4300 D-cache is 8 KB,
direct mapped): the FFT runs the stages up to 256 points chunk by chunk (2 KB stays cached),
the larger ones as whole passes with two radix-2 stages per pass; the twiddle / window tables
of the full block are precomputed; every array is padded by 1.5 KB (`ULCD_PAD`) so the ones
walked side by side do not share cache lines.

Measured (kestrel64, demo 77, 44.1 kHz stereo 96 kbps, 2048-sample blocks = 46.4 ms of audio):

| | per block | CPU |
|---|---|---|
| no cache cost | 9.6 ms | 20.7 % |
| `KESTREL_CACHECOST=1` (D-cache misses 60 cycles) | 21.6 ms | 46.5 % |

Most of the time with cache cost is D-cache misses (~12 passes over 8 KB arrays per channel);
the I-cache costs nothing. Steps that got it there (cache cost on): first Q31 build 31 ms ->
chunked FFT + tables 27.8 ms -> padding 22.7 ms -> tables in the state struct, whole-block
IMDCT straight to the output 22.5 ms -> two stages per pass 21.6 ms. A fused post-twiddle /
window / PCM pass was tried and lost (24.0 ms: its scattered writes miss more).

DCT-IV on the RSP (`k64_ulc_rsp(s, mem)`, after open and before play; `mem` is
`K64_ULC_RSP_BYTES` = 48576, 16-byte aligned): every [sub]block transform of 256 coefficients
or more runs on the standalone ucode `kulc` (`src/rsp/kulc.S`, 3.6 KB IMEM); smaller sub-blocks
stay on the CPU. Synchronous like k2d: the decoder loads the ucode, runs it and waits, so the
RSP must be idle whenever `k64_ulc_play` / `k64_ulc_update` run (no graphics task in flight;
the next kgfx task reloads kgfx). The transform is a six-step FFT of n / 2 = M1 x M2 points
(M1 = 32, or 16 for n = 256): 32-bit values in hi / lo planes, 8 columns per vector, Q15
twiddles, products as `(2 (a c + b s)) >> 16` from the doubled 48-bit accumulator, sums as
`vaddc` / `vadd`. The CPU scales the input so the sum of |x| lies in [2^29, 2^30) (no stage can
overflow, none scales), packs it into rows and reads the result back
(`src/audio/ulc_rsp.c`). Step A per group of 8 columns: strided DMA of the M1 rows,
pre-twiddle, M1-point radix-2 DIF, inter twiddle, 8 x 8 transposes (`stv` / `ltv`) into the
middle buffer; step B per 8 rows: M2-point DIF, post-twiddle, back to RDRAM. `ulcr_model()`
is the ucode's arithmetic in C: `ulc_host in.k64u out.wav --rsp` prints the ring hash the
console must give (bit exact in demo 77). Against the CPU path: 79 dB, max 6 LSB of PCM16.

| demo 77, no cache cost | per block | |
|---|---|---|
| CPU transforms | 9.6 ms | 20.7 % CPU |
| RSP transforms (CPU waits) | 6.6 ms | 14.2 % CPU + RSP |
| RSP transforms, stereo overlap | 5.9 ms | 12.6 % CPU + RSP |
| + packing in 32-bit words | 5.6 ms | 12.1 % CPU + RSP |
| + side channel mixed while windowed | 5.5 ms | 11.9 % CPU + RSP (CPU path 9.7 ms) |
| of which RSP runs | ~0.48 ms per run (~3.3 runs per block) | |

Overlap (`ulcd_t` `dct_start` / `dct_end`, 2026-11-06): on a stereo block without
sub-blocks, channel 0's transform runs while the CPU unpacks channel 1's coefficients, and
channel 1's while the CPU windows channel 0 (same results, same hashes). Blocks with
sub-blocks still wait per run. Per run the CPU side cost ~0.38 ms of packing (`ulcr_prep`)
and ~0.24 ms of reading back (`ulcr_fetch`), more than the RSP itself; both now move two
lanes per 32-bit word with branch-free scaling (same bits).

Packing / unpacking on the RSP (2026-11-28): the CPU only sums |x| for the exponent
(`ulcr_exp`) and writes x back; kulc DMAs x itself and packs it into the IN rows (scalar,
16 rows per batch), and after step B unpacks the OUT rows into natural order (pairs of rows j,
j' with bitrev(j) + bitrev(j') = M2 - 1 fill two whole chunks of 2 M1 words) straight into the
decoder's `dct` array, or back over x itself when the previous result in `dct` may still be read
(x is all packed before step A, so no RSP-only output buffers: `K64_ULC_RSP_BYTES` stays 48576;
`dct` is invalidated at start so no dirty line lands over the output). The decoder reads the
transform there (`ulcd_t dct_out`), so no copy; channel 1's coefficients go to `fft` while
channel 0's run still owns `coef`. Demo 77 `rsp play` (5 blocks): 27.56 ms before, 26.83 ms now. Same bits: demo 77 ring hash ed558a19 = host model.
kulc: 3.6 KB IMEM (of 4), 256 B parameters (0x0C0: P_X .. P_RND, 0x0E0: bitrev table over M2).

| demo 77, rsp 5 s, no cache cost | decode per block | CPU work | CPU waiting on RSP |
|---|---|---|---|
| before (2a86cd8d: CPU packs / unpacks) | 5.51 ms | 4.83 ms | 0.68 ms |
| RSP packs / unpacks (unrolled scalar) | 5.21 ms | 3.70 ms | 1.54 ms |

(CPU work / wait split from `prof_cpu.py`: decoder functions vs `job_complete`, the mixer as
the fixed reference.)

Pipeline, windowing on the RSP, bitstream rework (2026-11-28):
- **Pipeline** (`pipe_begin` / `pipe_finish` in `ulc.c`): a stereo block of whole transforms
  is unpacked (both channels, `ulcd_block_begin`, the l1 sum for the exponent folded into
  `coefs`: no `ulcr_exp` pass) and both transforms go to the RSP as one job (kulc `P_NEXT`
  chain); `k64_ulc_update` returns at once and the next call finishes the block. The CPU only
  waits when the ring is low.
- **kulw** (`src/rsp/kulw.S`, 1.5 KB): when the block has the full overlap (ov = n = 2048),
  kulc's `done` loads kulw over its own IMEM (`P_OVL`: a 64 B DMEM image in the decoder's
  `out[1]` padding + the code), which does lap / sine window / M/S / PCM16 for both channels
  vectorially straight into the s16 rings (exact `mulq`); `pipe_finish` only invalidates the
  ring lines. The next job reloads kulc (`k64_rsp_loaded` cleared).
- **coefs**: tables per quantizer built once (value and l1 term per nybble), byte-aligned runs
  of plain coefficient pairs one byte per step, zero runs unrolled, the l1 sum in 32 bits per
  quantizer run (same bits).
- **Noise signs**: the fill / decay sign generator is internal to the decoder (not in the
  bitstream), so it now gives 32 signs per xorshift step instead of folding one sign per
  coefficient into a serial chain; the decay magnitude runs on its own (`mulq` is sign
  symmetric: the same magnitudes). Files unchanged; output differs only in the noise bands'
  signs. Checked on the host (`ulc_host`, demo 77's track): with the noise level forced to 0
  old and new are bit-identical; the noise part (output minus the noise-free output) has the
  same RMS (0.0000 dB), and over every decay band (level x quantizer x decay, 16..2048
  coefficients) the band energy is identical. New hashes: ring 772d9e33 (CPU path, was
  84f02658), rsp ring 2ead2f22 (was ed558a19), console = host model.

| demo 77, rsp 5 s, no cache cost | all decoder calls per block | |
|---|---|---|
| 2c617e8d (demo "decode" figure: calls that decode a block) | 5.37 ms | CPU waits on each run |
| non-blocking pipeline | 3.87 ms | |
| + kulw windowing on the RSP | 2.81 ms | |
| + coefs tables / pairs | 2.59 ms | |
| + noise signs 32 per step | 2.33 ms | demo "decode" 2.12 ms, max call 6.7 ms, 0 underruns |
| sub-block transforms overlapped (one in flight while the next unpacks) | 2.18 ms | demo "decode" 1.98 ms |
| + last sub-block windowed in the finishing call (async) | 2.10 ms | demo "decode" 1.67 ms, max call 5.0 ms |
| + kulw for ov < n (flat part, window table per overlap) | 1.86 ms | demo "decode" 1.63 ms, max call 5.0 ms, 0 underruns |

"All decoder calls" is every `k64_ulc_update` tick's decoder time divided by the blocks
decoded (the finishing calls included; demo 77 prints it as `all`). CPU path: 9.5 ms. Demo 83
(15 cubes in flight): 0 underruns, ~2.1 ms per update on average (was ~6.0 ms per decoded block
call). Transients and short overlaps (2026-11-28):
- **Sub-block blocks** (`ulcd_block_split`): `sub_blocks` keeps one transform on the RSP while
  the CPU unpacks the next; the last one is not waited for: `ulcd_block_begin` leaves it in
  flight (`a_sub`: channel, transform size, position) and `ulcd_block_end` windows it
  (`sub_win`) and mixes (`mixout`) in the next update call, like a whole block.
- **kulw for ov < n**: a whole block with ov = 0 or 64 .. n / 2 also goes to kulw. `W_FC` =
  (n - ov) / 64 flat chunks skip the window DMA and only do M/S + PCM16 (128 (x + 256) in the
  accumulator); the rest uses a (cos, sin) table of that overlap that `ulcd_win` writes into
  `d->dct` (free at that point). Track mix: 347 blocks = 212 full overlap, 66 ov < n, 69
  with sub-blocks: now only the sub-block ones window on the CPU.
- Checks: `ulc_host --pipe` (sub-block blocks through begin / end) equals `--rsp`; demo 77 adds
  a **stream hash** of the 96 blocks decoded after the RSP fill (pipeline + kulw path):
  3729784b, console = host model.

Demo 83 (15 cubes): ~1.62 ms per update on average (was ~2.1), max ~5.3 ms, 0 underruns.
Decoder CPU share now (`prof_cpu.py`, samples): coefs 4.65M (~46 %, ~0.85 ms per block),
`job_complete` 1.22M, lapwin 1.09M + sub_win 0.96M (sub-block blocks only), mixout 0.68M,
cache ops 1.03M, ulcd_win 0.10M; `ms_lapwin` no longer shows. Left, by impact: the bitstream
(coefs) itself; windowing of sub-block blocks on the RSP (kulw with a sub-block layout).

**Bitstream decode on the scalar RSP (estimate, not prototyped).** Events per stereo block on
demo 77's track (instrumented host copy of `coefs`, 555 B, 3.2 coefs calls): 139 byte pairs,
239 single nybbles, 161 zero runs (932 zeros), 36 noise fills (1141 coefficients), 1181
decay coefficients, 54 quantizer changes. Scalar RSP cost (no MULT on the SU: every `mulq`
goes through a VU op and its latency):

| part | RSP cycles / block (est.) |
|---|---|
| pairs (~14 each) | ~1.9k |
| single nybbles (~19 each) | ~4.5k |
| zero runs (stores, 2 coefs / sw pair) | ~4.2k |
| noise fill (~5.5 / coefficient) | ~7.8k |
| decay chain (serial `mulq` through the VU, ~16 / step) | ~18.9k |
| quantizer changes + overhead | ~1.8k |
| **total** | **~39k = ~0.63 ms at 62.5 MHz** (~0.32 ms without the decay chain) |

vs ~0.85 ms of CPU for coefs. Fit: DMEM ~2 KB (input ~600 B, pair table 256 B, small
per-quantizer tables instead of the 1.8 KB `q_tab`, 2 x 512 B output chunks DMA'd to the
existing coefficient buffers in RDRAM): fits in DMEM, no `K64_ULC_RSP_BYTES` growth. IMEM:
kulc is 3.6 KB, so it is a third ucode loaded like kulw (`P_OVL`) or a separate job.
Coexistence with kgfx: one more arbiter job per block; its ~0.6 ms adds to the RSP's frame
budget (kulc ~0.48 ms per run already) and a kgfx task queued behind it waits that long. The
decay chain is serial on either side: moving only pairs / nybbles / zero runs / fills (~0.3 ms
RSP) and keeping decay on the CPU (its share of the 0.85 ms not measured separately) is the
cheaper split. The 0.3 ms CPU target per
block needs the bitstream off the CPU.

Demo 77 self-test: decodes 5 blocks and compares a hash of the ring with the host decoder's
(`ulc_host`), then plays 20 s and reports decode time, underruns and the ring peak. Size: the
16 s demo track is 188 KB at 96 kbps (PCM16 2.8 MB, VADPCM ~790 KB).

### RSP arbiter (`k64/rsp.h`, demo 83)

Standalone ucodes (ULC's `kulc`) share the RSP with kgfx through one SDK-wide arbiter. A
standalone task is a `k64_rsp_job_t` (`start` loads its ucode and starts it without waiting,
optional `finish`); `k64_rsp_submit` starts it at once when the RSP is idle, else queues it
(FIFO) behind the task in flight. No preemption: tasks interleave at task boundaries.
- `k64_kgfx_run` first drains the running and queued jobs (audio priority: a job never
  starves), then owns the RSP; the next job reloads its own ucode, the next kgfx task reloads
  kgfx (`k64_rsp_loaded`). The kgfx ucode and list format are unchanged.
- `k64_rsp_job_wait` (ULC's `dct_end`) blocks until the job has run. If it is queued behind a
  kgfx task, that task is completed first and `k64_kgfx_wait` then just returns its status.
- Any other RSP user (k2d blits, direct `k64_rsp_load`) finishes a running job first through the
  existing `k64_rsp_set_pending` / `k64_rsp_claim` hook.
- Caveat: kgfx DMEM readbacks after `k64_kgfx_wait` (vcache, lights) must come before any
  job runs (a ULC update in between replaces DMEM).
So `k64_ulc_update` may be called while a kgfx task is in flight (demo 83 does it every frame
with 15 shaded cubes); the CPU fallback (no `k64_ulc_rsp`) is untouched. Cost: nothing extra on
the RSP (same kulc task, unchanged); the update that overlaps a kgfx task waits for it (demo 83:
~6.0 ms per decoded block call, avg, vs 5.5 ms in demo 77 without graphics).


## Procedural effects (`k64/sfx.h`)

Loops built at boot on the CPU, no sample data in the ROM. `k64_sfx_engine` lays `fires`
exhaust pulses (a decaying resonance of `res` cycles per firing interval, two harmonics) into
one loop with per-event jitter of time and strength (`rough`), adds a crank-turn rumble
(`sub`), low-passes it twice round the loop (`tone`, seamless) and soft-saturates; play it at a
firing rate with `k64_sfx_engine_step` (16 firings in 1024 samples keeps the step well under
4.0 up to ~1.3 kHz at 22 kHz). The jitter is what stops it sounding like a buzzer: the old
demo engines were a 64-sample saw + pulse, one fixed period. A second voice on the same loop
at half the rate (another start offset) gives body. `k64_sfx_noise` is seamless low-passed
noise. Demos 100 (outboard two-stroke: dark, rough), 101 and 104 (car four-stroke).

## Effects bus (`k64/reverb.h`, demo 22)

`k64_mixer_t.aux` (NULL: off) adds a second stereo bus. Each block of a list is mixed twice:
the voices into `out` as before, then the voices with a non-zero `send[i]` (Q15) into
`aux`, the same records with volumes and ramp steps scaled by the send (`aux_records` in
`mixer.c`). No new record type: the RSP and CPU mixers run it unchanged, and `aux` is written
for every block (zeros when nobody sends). The music player sets `send` from MIDI CC 91.

After the list ran, `k64_reverb_process(fx, aux, out, frames)` adds the effect to `out` on
the CPU: aux summed to mono, optional one-pole low-pass, echo (one delay line, damped
feedback, caller-owned memory), reverb (4 damped combs in parallel, then two chains of 2
all-pass, one per output channel, so the tail is stereo). Fixed point, s16 lines; comb and
all-pass lengths are the Freeverb/Moorer tunings scaled to the output rate (13.3 KiB of
lines in `k64_reverb_t` covers 48 kHz).

Measured (kestrel64, demo 22, 32 kHz, 544 frames, reverb + low-pass + 375 ms echo): 1.71 ms
CPU per 17 ms buffer (~10% of a frame), constant (per sample, not per voice). The aux pass
adds the sending voices' records to the RSP list again (demo 22 peak 129 records; RSP == CPU
on all buffers).

**RSP version** (`k64_kgfx_reverb(l, fx, aux, out, frames)`, kgfx overlay `fx`): one AUDIO
command (header 2) after the mixer's, in the same list. The CPU keeps nothing per buffer:
`k64_kgfx_reverb` writes (uncached) a 560-byte parameter block inside `k64_reverb_t` (overlay
address, buffers, Q15 gains, filter state, line descriptors, three 8x9 matrices) and only
refreshes the parts flagged in `rsp_dirty`; the RSP DMAs it in, runs the bus in chunks of 64
frames and writes state and line positions back. Each one-pole filter (low-pass, echo damping,
comb damping) is recursive, so 8 samples per step are done as a matrix product: column j < i
holds (1-a)a^(i-j), the diagonal the input term, column 8 a^(i+1) times the previous output
(one vmudh + 8 vmacf). The comb and all-pass lines are walked 8 samples at a time (lengths
rounded down to multiples of 4 frames, so a step never straddles the delay); the echo line is
DMAed in and out per chunk. Out = saturate(out + wet tail), interleaved like the CPU path.

Measured (kestrel64, demo 22, same setup): 0.45 ms RSP per buffer vs 1.71 ms CPU; the
mixer's AUDIO path pays one extra branch. A bit-exact C model of the RSP arithmetic in demo
22 (`fx_model`) matches the RSP output on every buffer (192/192, echo included). It differs
from `k64_reverb_process` by rounding inside the filters (matrix coefficients in Q15).
Constraints: frames multiple of 8; aux, out and the echo memory 8-byte aligned; echo delay
>= 64 frames; one path per `k64_reverb_t` (call `k64_reverb_clear` when switching).

## Mixer list build on the CPU: where the time goes (2026-12-15)

The mix and the VADPCM decode already run on the RSP (overlays `AUDIO` / `ADPCM` above). What the CPU
pays per mix is only the record list build (`k64_mixer_build` -> `build_whole`). Measured in the
engine (plat3d, `K64E_AUDIO_PROF_LEVEL=2`, 9 voices of which 8 ADPCM, 532 frames, 5 blocks, ~64 records,
kestrel64 without cache cost): build ~121 us = scan ~6, decode records ~26, mix records ~90, writeback ~2
(the mix records are ~2 us each, ~50 of them; no voice ramps in the engine sfx).
Tried: block-major build writing each record in its final place with D$ create-dirty (no scratch copy
and interleave): 133 us, slower (the per-block reload of voice state costs more than the 16-byte copy
it removes); with or without the create-dirty op the same. Reverted.

Then (same day, same bench): the time was instructions, not memory (kestrel64 runs ~1 instruction per
cycle here: 10000 iterations of a 4-instruction loop = 447 us), so the build was made to do less work:
- `build_whole` sorts voices first: a voice with no ramp whose position stays before its end / loop
  wrap over the whole list (one multiply to check) has exactly one record per block, written straight
  into its slot of the final list by `direct_records` (an add and a few shifts per block, plain 32-bit
  stores: GCC's store merging into `sd` added shifts, turned off there). Only the other voices (a ramp,
  a stop or a wrap inside the list: ~1 per list) still go through the tail + copy; the interleave pass
  is gone (slots are prefix sums per block).
- `adpcm_records` keeps the decoder fields in locals (the u32 record stores aliased them, so every
  field was reloaded per record) and computes the RDRAM addresses once.
Same records and voice / decoder state as before, checked bit for bit: a CPU-only A/B in demo 11
(4000 random lists, 1794 whole-list builds, 214620 records, voices / ramps / one-shots / loops / both
ADPCM samples, old builder vs new on copies of the state: 0 mismatches), and demo 11's RSP == CPU
reference still 0 bad. The RSP work is unchanged (rsp avg 427 / max ~1100 us per mix, as before).
Engine plat3d level 2 (9 voices, 532 frames): build avg 52 -> 39 us, max 122 -> 82-85 us; whole audio
CPU per mix avg 71 -> 58, max 155 -> 114-116 us (music tick 23 of it). Still above the 80 us goal: what
is left is one record per voice per block (45 at 9 voices) plus ~18 decode records; fewer records
needs the overlay change above (a record covering several blocks, the RSP deriving each block's source
address and fraction from `step`), not started.

Follow-up (same day): where the remaining 114-116 us go, and what was ruled out.
- Music: the engine opens its stream with `K64_STREAM_RSP`, so the chunk decode already runs on the
  `ADPCM` overlay. A timed wrapper around every CPU `k64_adpcm_decode` in `stream.c` counted 0 calls
  in steady state (120 mixes); the CPU profile hit came from the blocking prefill / seek at start.
  Nothing to move. The music tick (avg 13, max 23 us) is the chunk bookkeeping (DMA, `rsp_queue`).
- The engine always takes `build_whole` (120 / 120 mixes, no fall back to the block by block build).
  Split of the worst build (81 us, 9 voices all direct, 18 decode records, 70 records): scan + decode
  records 34, the non-direct tail 7, slots + `direct_records` + copies 35, BLOCK/END 1, writeback 2.
  `direct_records` is ~30 instructions per record (objdump); reading the whole record buffer and the
  voices first (warm D$) did not shorten any phase, so it is instruction count, not misses.
- Decode records cannot be merged: the overlay takes at most 16 frames (one group) per record.
So the 80 us goal needs fewer records, i.e. the overlay change above (a voice table in DMEM and the RSP
looping blocks x voices, deriving each block's source and fraction from `step`). It needs DMEM for the
table (OUTB, SRCBUF, AUDTMP and SEGBUF fill 0x100-0x7FF today) and IMEM in the overlay slot: not done.

## Persistent voices: MIXPV (2026-12-15)

The RSP now walks the direct voices itself: one record per voice per list instead of one per voice
per block (`K64_MIXER_PV`, default 1 in `mixer.c`; 0 builds the old `direct_records` path).
- `build_whole` writes each direct voice (no ramp, no end or wrap inside the list) once, at its
  block-0 position, into a table placed after the list's END (`pv_record`: count1 = 127, DMA
  length code for the worst block). Every block starts with a MIXPV record (src = 4):
  w1 = table, w2 = block << 16 | voices << 8 | frames - 1, w3 = `pv_work` (RDRAM, never touched by
  the CPU after one invalidate). The other voices (ramp, stop or wrap inside the list) keep their
  per-block records after the MIXPV record.
- The `AUDIO` overlay, on MIXPV: reads the table (block 0) or `pv_work` (later blocks) in 128-byte
  chunks into SEGBUF, mixes each voice through the ordinary record path with count1 = frames - 1,
  then advances it in place (`frac += 128 * step`, `src += 2 * carry`; scalar only, the RSP has no
  scalar multiply so 128 * step is a shift), writes the chunk to `pv_work` and finally re-reads the
  list chunk it left. The list itself is never written, so `k64_mixer_run_cpu` runs it again: it
  copies the table to a local array at block 0 and advances that the same way.
- Registers: $s6 / $s7 (table read / write pointers), $a0 (voices left, frames), $a1 (list read
  pointer to resume, 0 outside MIXPV). DMEM unchanged (the table goes through SEGBUF). Overlay
  856 -> 1088 bytes (the slot holds 1144).
- Order inside a block: table voices first, then the per-block ones. The sum is the same unless a
  partial sum saturates (clamp per record): only then can the output differ from the old order.

Validation: demo 11 gets a second, silent mixer on long loops (6 voices + a ramp, a one-shot that
stops inside a list, a 2048-sample loop at step ~4 that wraps) that always takes the whole-list
build: every buffer RSP == CPU reference AND == the block by block build of the same voices
(`k64_mixer_build_ex` on a copy, output and voice idx / frac / volumes): 3769 lists with MIXPV,
0 differences; the original demo mixer still 3840 / 3840 ok.

Engine plat3d level 2 (paired runs, same build, PV 0 vs 1, 6 windows of 120 mixes, ~535 stress
mixes with the same nf / voices in both):

| | PV 0 | PV 1 |
|---|---|---|
| build avg (stress mixes, nf < 600) | 62.9 us | 51.2 us |
| build avg (nf 600-1100 / 1100-2000) | 97 / 106 | 79 / 85 |
| build max per window | 130-169 | 111-151 |
| audio CPU avg / max per window | 65-75 / 167-220 | 61-70 / 144-205 |
| RSP avg per mix | 468-611 | 480-623 (+2-3 %) |
| RSP max per mix | 1700-2303 | 1722-2334 |

What is left of the build (probe, worst mixes): ADPCM decode records 25-46 us (15-39 records,
capped at 16 frames each by the `ADPCM` overlay), and the non-direct voices: in plat3d 1-5 voices
per list wrap or stop inside it (short looped sfx: 452 wraps and 329 stops in 1199 lists, no ramps)
and they still cost one or two records per block. The worst builds are the catch-up mixes with
nf 1000-1600 frames (8-13 blocks). Next steps for the 80 us goal: wrap handling in the table
(the RSP subtracting the loop length when the position passes `len`, splitting the block), and
decode records of more than one group.

### Block ranges and multi-group decode (2026-12-15, second pass)

- **Table entries over block ranges.** An entry is a voice over a run of whole blocks with no end
  or wrap in them. The table is in chunks of 8 records: 7 entries, then a header record with
  (first block, last block) per entry, 2 bytes each. The overlay reads the header byte pair of
  the entry (`SEGBUF + 112 + (aptr - SEGBUF) / 8`) and skips an entry outside its blocks: not
  mixed, not advanced. A voice that wraps or stops inside the list (short looped sfx, an ADPCM
  ring wrap, a one-shot end) has one entry per run, and ordinary records only in the block where
  it wraps or stops. The run is found by adds (a block is in it while
  `frames_to_its_end * step < ((lim - idx) << 16) - frac`), not per-block records.
  Overlay 1088 -> 1136 bytes (slot 1144). Same position arithmetic as the per-block records, so
  the same output.
- **Decode records of several groups.** The `ADPCM` overlay loops over a record in passes of 16
  frames (input +144 bytes, output +512 bytes per pass, the state kept in ADST); w1's frame
  field allows 256 frames (16 groups). The mirror copy is of the record's first frame, the state
  stored in the out slot is the one after its last frame. `adpcm_records` merges the groups of
  one input run (no loop jump, no ring wrap) into one record, and takes whole groups up to the
  ring's end / the sample's end / `need` in O(1) (one record write instead of a loop per group).
  The intermediate slots are no longer written: a list starts at the group after the previous
  list's last one, whose slot is written. Overlay 672 -> 736 bytes.

Validation (demo 11's whole-list check, now with two ADPCM voices too, a one-shot and a looped
one at steps 2-2.5 so a list decodes several groups, on copies of their decoders): RSP == CPU
reference and == the block by block build (output, voice and decoder state of playing voices)
on 1625 lists of 3392, 3258 decode records of 17-256 frames, 0 differences; demo mixer 3392 /
3392 ok. (A one-shot ADPCM voice that has ended keeps a different `dec` in the two builds: the
whole-list build asks for the groups up to the list's end; nothing reads it.)

plat3d level 2, base c1dbed7e (`aud4_base_c1dbed7e.txt`) vs this pass, unpaired (the faster
build changes the frame timing, so the mixes are not the same after a few seconds):

| | base | block ranges + multi-group |
|---|---|---|
| build avg / max, nf < 600 | 53.4 / 89 us | 46.2 / 82 us |
| build avg / max, nf 600-1100 | 69.6 / 124 | 57.1 / 105 |
| build avg / max, nf 1100-2000 | 99.0 / 154 | 66.2 / 97 |
| audio CPU per mix, avg of 30 windows | 59.0 | 55.0 |
| audio CPU per mix, window maxima (median / max) | 169 / 259 | 129 / 162 |
| RSP per mix, window averages (median) | 495 | 498 (+0.6 %) |

Still above 80 us at the peak. What is left in the worst builds (nf 900-1500, 7-10 voices,
probe): decode records 16-28 us (7-12 records), voices 28-53 us (a table voice ~1.7 us, a voice
that wraps or stops inside the list ~6.5 us, of which ~1 us per block it wraps in), list layout
26-37 us (slots, BLOCK + MIXPV records per block, copies), scan 6, writeback 2; plus the music
tick (up to 44 us) in the audio CPU time. The divides are not it (37 cycles each; replacing the
run's divide by adds changed nothing measurable).
