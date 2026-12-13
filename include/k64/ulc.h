// kestrel64-sdk — ULC music streams from the cartridge (docs/AUDIO.md, "ULC music").
//
// ULC is an MDCT codec (github.com/Aikku93/ulc-codec, public domain): music at 64-128 kbps,
// ~8-10x smaller than VADPCM at a similar listening quality, so whole soundtracks fit in ROM.
// The SDK's decoder is its own fixed-point implementation (within 1 LSB of the reference). The
// format is a .k64u blob (tools/k64ulc.py, which runs the reference encoder): mono or M/S stereo,
// optional loop (at a block boundary).
//
// Like k64/stream.h: PI DMA brings the compressed blocks into a byte ring, the CPU decodes one
// block (n samples per channel, 2048 by default) into a ring of s16 per channel, and one mixer
// voice per channel plays its ring as a looped sample. Call k64_ulc_update() once per audio tick
// before k64_mixer_build(): it completes the finished DMA, decodes at most one block when the
// ring has room and starts the next DMA without waiting. k64_ulc_underruns counts the ticks that
// found less than a tick of samples ahead.
// Memory: ~94 KB per stream (rings 33 KB, compressed 12 KB, decoder 48 KB), 16-byte aligned.
// Data in ROM at an even PI address (k64_add_rom ROM_FILES and romfs files are).
#pragma once
#include "hw.h"
#include "audio.h"

#define K64_ULC_RING   8192             // decoded samples per channel kept ahead of the voices
#define K64_ULC_CBUF   8192             // compressed bytes ring
#define K64_ULC_GUARD  4096             // largest block (bytes) the ring can decode across its end
#define K64_ULC_PIECE  2048             // bytes per DMA
#define K64_ULC_DEC_BYTES 91712        // decoder state (src/audio/ulc_dec.h)

typedef struct K64_ALIGN(16) {
  s16 ring[2][K64_ULC_RING + 16];       // + the interpolation guard past the end
  u8 cbuf[K64_ULC_CBUF + K64_ULC_GUARD];// compressed blocks; a block across the end is completed
                                        // by a copy of the ring's start past it
  u64 dec[K64_ULC_DEC_BYTES / 8];
  u32 rom, data;                        // PI address of the blob, of the block data
  u32 rate, n, nch, nblocks, maxblock, len, skip, loop_block, loop_byte, data_size;
  u32 blk;                              // next block to decode
  u32 cpos, cfetch;                     // data bytes consumed by the decoder / landed in cbuf
  u32 pend;                             // bytes of the DMA in flight (0: none)
  u32 wr, rd;                           // samples written / consumed per channel (absolute)
  u32 end_abs;                          // one-shot: absolute sample where it ends
  u32 under, last_idx, step;
  u32 decoded;                          // blocks decoded (for profiling)
  k64_voice_t *voice[2];
  void *rsp;                            // k64_ulc_rsp memory (NULL: transforms on the CPU)
  u8 state_;                            // 0 closed, 1 open, 2 playing, 3 paused, 4 ended
  bool looping;
} k64_ulc_t;

// Opens a .k64u at a PI address (K64_ROM_DATA symbol / ROM_FILES asset) or a ROM file system
// path (stored, not packed). False if it is not one. Reads the header with a blocking DMA.
bool k64_ulc_open_rom(k64_ulc_t *s, u32 rom_addr);
bool k64_ulc_open(k64_ulc_t *s, const char *path);
// Starts from the beginning: fills the rings with blocking DMAs and decodes (a few blocks, some
// ms of CPU), then plays at the mixer's `out_rate`. Stereo: voice `l` carries the left channel
// on the left output only, `r` the right one on the right output; mono: `l` only, both outputs
// (r unused, may be NULL). vol 0..32767, pan -32767 .. 32767 (balance).
void k64_ulc_play(k64_ulc_t *s, k64_voice_t *l, k64_voice_t *r, u32 out_rate, s16 vol, s16 pan);
#define K64_ULC_RSP_BYTES 48576         // k64_ulc_rsp memory
// Moves the DCT-IV of every [sub]block of 256 coefficients or more to the RSP (ucode kulc),
// with `mem` (K64_ULC_RSP_BYTES, 16-byte aligned, kept until the stream is closed) for its
// tables and buffers; NULL goes back to the CPU. Call after open, before play. Each decoded
// block then runs the RSP (overlapped with the CPU's work on the other channel) and waits for
// it before returning. The transform goes through the RSP arbiter (k64/rsp.h): k64_ulc_update may
// run while a kgfx task is in flight (queued behind it, no audio underrun; docs/AUDIO.md). Same samples as the CPU path within a few LSB.
void k64_ulc_rsp(k64_ulc_t *s, void *mem);
// Loop on/off (default: the file's loop; no effect on a file without one).
void k64_ulc_loop(k64_ulc_t *s, bool on);
void k64_ulc_pause(k64_ulc_t *s);
void k64_ulc_resume(k64_ulc_t *s);
void k64_ulc_stop(k64_ulc_t *s);
// Persistent shared stream buffer (reserved once, reused per track); stops the previous track synchronously. NULL if no memory.
k64_ulc_t *k64_ulc_shared(void);
// Gives the shared stream a caller-owned permanent buffer (sizeof(k64_ulc_t), 16-aligned) instead of a heap one; call before the first track.
void k64_ulc_shared_use(void *mem);
// Ramps volume and pan over `frames` output frames (0: at once).
void k64_ulc_volume(k64_ulc_t *s, s16 vol, s16 pan, u32 frames);
// Refill: call every audio tick before k64_mixer_build. False once a one-shot has ended (the
// voices are stopped) or when it is stopped.
bool k64_ulc_update(k64_ulc_t *s);
K64_INLINE bool k64_ulc_playing(const k64_ulc_t *s) { return s->state_ == 2; }
K64_INLINE u32  k64_ulc_underruns(const k64_ulc_t *s) { return s->under; }
// Samples of the source played so far (loops counted).
K64_INLINE u32  k64_ulc_position(const k64_ulc_t *s) { return s->rd > s->skip ? s->rd - s->skip : 0; }
