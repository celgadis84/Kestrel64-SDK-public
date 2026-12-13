// kestrel64-sdk — audio streaming from the cartridge (docs/AUDIO.md, "Streams").
//
// A stream plays a long sound (music, ambience) straight from ROM: PI DMA fills a ring of
// decoded s16 samples (K64_STREAM_RING), one mixer voice plays the ring as a looped sample.
// PCM16 chunks are DMAed into the ring itself; VADPCM chunks are DMAed into a staging buffer
// and decoded by the CPU (k64_adpcm_decode, the same arithmetic as the RSP overlay). The
// format is a .k64s blob (tools/k64bake.py stream, tools/k64stream.py): mono, optional loop.
//
// Use: open once, play on a mixer voice, call k64_stream_update() once per audio tick before
// k64_mixer_build() (it completes the finished DMA, then starts the next chunk without
// waiting: the CPU never stalls on the PI). While the ring keeps at least a few ticks of
// samples ahead nothing is audible; k64_stream_underruns counts the ticks that found less.
// Memory: ~17.8 KB per stream, 16-byte aligned (static or heap). Data in ROM must be at an
// even PI address (k64_add_rom ROM_FILES and romfs files are).
#pragma once
#include "hw.h"
#include "audio.h"
#include "vhuf.h"

// Huffman-compressed VADPCM streams (.k64s format 2, lossless pass of the baker, on by default) are
// inflated per block by the CPU after each DMA; the stream struct carries the decoder tables.
// Memory: ~23 KB per stream then (format 1: 17.8 KB). Old uncompressed blobs play unchanged.

#define K64_STREAM_RING   8192          // decoded samples kept ahead of the voice
#define K64_STREAM_CHUNK  2048          // samples per DMA (a multiple of 16)

typedef struct K64_ALIGN(16) {
  s16 ring[K64_STREAM_RING + 16];       // + the interpolation guard past the end
  u8 stage[1168];                       // VADPCM bytes of one chunk (+ alignment slack)
  s16 codebook[8 * 16];                 // npred x (p0[8], p1[8])
  u8 cstage[1424];                      // format 2: the compressed block record in flight
  k64_vhuf_t huf;                       // format 2: Huffman tables
  u32 comp, nblk, tab_off;              // format 2: compressed, blocks, block table (blob offset)
  u32 cb_blk, cb_off, cb_len;           // record of block cb_blk (data-relative offset, bytes), ~0: unknown
  u32 loop_blk, loop_off, loop_len;     // record of the loop start's block
  u32 pend_skip, pend_bend;             // chunk in flight: frames skipped in its block, ends the block
  struct K64_ALIGN(16) {                // RSP decoder block (same layout as k64_adpcm_voice_t's head)
    u32 codebook, codebook_len1, mirror, self;
    s16 slot[4][8];                     // 0 loop state, 1 seed (CPU), 2/3 decoded states (RSP)
  } dec;
  k64_mixrec_t recs[9];                 // decode records of the chunk in flight (RSP mode) + END
  s16 state[8];                         // decoder state at `sp` (CPU mode)
  s16 loop_state[8];
  u32 rom, data;                        // PI address of the blob, of the data
  u32 fmt, rate, len, loop_start, npred, plen;
  u32 sp;                               // next source sample (0 .. plen)
  u32 wr, rd;                           // samples written into / consumed from the ring (absolute)
  u32 pend_n, pend_o;                   // chunk in flight: samples, ring offset
  u32 pend_stage;                       // VADPCM: byte offset of the frames in `stage`
  u32 end_abs;                          // absolute sample where a one-shot ends (~0: not yet known)
  u32 under;                            // underrun count
  u32 seek_every, seek_off;             // decoder state snapshots (blob offset; 0: none)
  u32 start_pos;                        // seek before play: where play starts
  s16 *pre;                             // preloaded: the whole stream in RAM (no ring)
  k64_voice_t *voice;
  u32 last_idx;                         // voice idx at the last update
  u32 step;
  u8 state_;                            // 0 closed, 1 open, 2 playing, 3 paused, 4 ended
  u8 cur, cur0, ph;                     // RSP mode: state slot after / before the chunk; phase of the
                                        // chunk (0 none, 1 DMA in flight, 2 decode queued)
  bool rsp, submitted;                  // decoder is the RSP; the queued decode is in a kgfx list
  bool looping, pending;
} k64_stream_t;

// Opens a .k64s at a PI address (a K64_ROM_DATA symbol / ROM_FILES asset) or a ROM file
// system path (stored, not packed). False if it is not a stream. Reads the header with
// a blocking PI DMA, so call it outside the audio tick.
bool k64_stream_open_rom(k64_stream_t *s, u32 rom_addr);
bool k64_stream_open(k64_stream_t *s, const char *path);
// Starts from the beginning on voice `v` (stopping whatever it played): fills the ring with
// blocking DMAs, then plays at the mixer's `out_rate` (k64_audio_rate()). vol 0..32767,
// pan -32767 (left) .. 32767 (right), linear balance.
void k64_stream_play(k64_stream_t *s, k64_voice_t *v, u32 out_rate, s16 vol, s16 pan);
// Whole-stream loop on/off (default: the file's loop). Takes effect at the next loop end.
void k64_stream_loop(k64_stream_t *s, bool on);
void k64_stream_pause(k64_stream_t *s);
void k64_stream_resume(k64_stream_t *s);
void k64_stream_stop(k64_stream_t *s);
// Ramps volume and pan over `frames` output frames (0: at once).
void k64_stream_volume(k64_stream_t *s, s16 vol, s16 pan, u32 frames);
// Refill: call every audio tick before k64_mixer_build. Returns false once a one-shot
// has ended (the voice is stopped) or when it is stopped.
bool k64_stream_update(k64_stream_t *s);
K64_INLINE bool k64_stream_playing(const k64_stream_t *s) { return s->state_ == 2; }
K64_INLINE u32  k64_stream_underruns(const k64_stream_t *s) { return s->under; }
// Samples of the source played so far (absolute, loops counted).
K64_INLINE u32  k64_stream_position(const k64_stream_t *s) { return s->rd; }

// ---- PI access ----------------------------------------------------------------------------------
// By default the streams drive the PI themselves (k64/pi.h). Code that already runs the bus with
// its own DMA queue (an interrupt-driven manager that would take the streams' interrupts for its
// own) gives the streams its reads instead: read_async(dst, rom, len) queues one read (`rom` a PI
// address as above; dst is already invalidated), busy() is true while the last one is in flight.
// Blocking reads wait on busy(): set it before any stream is opened, from a thread that may wait.
// NULL goes back to k64/pi.h.
typedef struct {
  void (*read_async)(void *dst, u32 rom_addr, u32 len);
  bool (*busy)(void);
} k64_stream_pi_t;
// Sets the PI access of every stream (above); NULL: k64/pi.h.
void k64_stream_set_pi(const k64_stream_pi_t *pi);

// ---- seek and preload ---------------------------------------------------------------------------
// Seek: moves the playback position to `ms` milliseconds / a source sample (rounded down to a
// multiple of 16 samples). A VADPCM decoder state is restored from the baker's snapshots (every
// `--seek-every` samples, default 8192) and the gap to the target is decoded on the CPU and
// dropped, so the samples after a seek equal a decode from the start; a PCM stream just jumps.
// The ring is refilled with blocking DMAs (a few ms): call between audio ticks, not inside one.
// Loop streams wrap a position past the end into the loop. False if the stream is closed or a
// one-shot's position is past its end. Before k64_stream_play it sets where play starts.
// A stream that ended (one-shot) starts again from the position. `rd`/position become the
// sample seeked to.
bool k64_stream_seek(k64_stream_t *s, u32 ms);
bool k64_stream_seek_sample(k64_stream_t *s, u32 sample);
// Preload: reads and decodes the whole stream into RAM before play (a blocking read), so play
// needs no ring and no update (k64_stream_update only tracks the position and the end, the
// voice loops by itself; the loop point is the file's). `buf`: (plen + 16) samples, 16-byte
// aligned, KSEG0, must stay valid while it plays; NULL uses the stream's own ring (streams up to
// K64_STREAM_RING samples, no extra memory). False if it does not fit or the stream is playing.
// Reopen the stream to go back to ring mode.
// The stream's VADPCM frames as the decoder reads them (9 bytes per 16 samples, plen / 16 frames),
// inflated if the blob is Huffman-compressed: a blocking read into `dst` (16-aligned, (plen / 16 * 9
// + 16) bytes), for tools and tests. False if the stream is not an open, idle VADPCM stream.
bool k64_stream_read_frames(k64_stream_t *s, u8 *dst);
K64_INLINE u32 k64_stream_preload_size(const k64_stream_t *s) { return (s->plen + 16) * 2; }
bool k64_stream_preload(k64_stream_t *s, s16 *buf);

// ---- RSP decoding -------------------------------------------------------------------------------
// A VADPCM stream can be decoded by the RSP (the kgfx ADPCM overlay) instead of the CPU. The
// chunk's compressed bytes are DMAed to the tail of its own ring region and the RSP decodes them in
// place (records of 16 frames; the output stays behind the unread input), so the CPU only builds
// 8 records. Per audio tick, in this order:
//     k64_stream_update(s);                 // finishes the decode of the last tick's list, starts a DMA
//     k64_kgfx_begin(&l, ...);
//     k64_stream_rsp_submit(s, &l);         // decode records of the chunk whose DMA has completed
//     k64_mixer_build(...); k64_kgfx_audio(&l, recs);  // the decode runs before the mix, same list
//     k64_kgfx_end(&l); k64_kgfx_run(&l); k64_kgfx_wait();
// A chunk is decoded one tick after its DMA, so an RSP stream refills at most K64_STREAM_CHUNK / 2
// samples per tick (step x frames <= 1024). The decode is "complete" when the next update runs:
// that call must come after k64_kgfx_wait. If a list did not carry the records (no submit) the
// update decodes the chunk on the CPU instead. k64_stream_seek / _play / _set_decoder / _stop also
// need the last list to be finished. Both decoders produce identical samples.
#define K64_STREAM_RSP 1
bool k64_stream_open_rom_ex(k64_stream_t *s, u32 rom_addr, u32 flags);   // flags: K64_STREAM_RSP
// Switches decoder (VADPCM streams only), with the decoder state carried over. False for PCM.
bool k64_stream_set_decoder(k64_stream_t *s, bool rsp);
void k64_stream_rsp_submit(k64_stream_t *s, k64_kgfx_list_t *l);

// ---- stereo streams -----------------------------------------------------------------------------
// A stereo .k64s ('K6S2', k64bake.py stream --stereo) holds two mono streams, one per channel,
// each with its own ring (~35.6 KB in all). They play on two mixer voices started together with
// the same step, so their positions stay locked: voice `l` carries the left channel on the left
// output only, voice `r` the right channel on the right output only. The update fetches a chunk
// for each channel, one after the other (the PI does one DMA at a time: the second waits for the
// first), the one that is behind first. `pan` is a balance: 0 both full, > 0 attenuates the
// left, < 0 the right.
typedef struct { k64_stream_t ch[2]; } k64_stream2_t;
bool k64_stream2_open_rom(k64_stream2_t *s, u32 rom_addr);
bool k64_stream2_open(k64_stream2_t *s, const char *path);
void k64_stream2_play(k64_stream2_t *s, k64_voice_t *l, k64_voice_t *r, u32 out_rate, s16 vol, s16 pan);
void k64_stream2_loop(k64_stream2_t *s, bool on);
void k64_stream2_pause(k64_stream2_t *s);
void k64_stream2_resume(k64_stream2_t *s);
void k64_stream2_stop(k64_stream2_t *s);
void k64_stream2_volume(k64_stream2_t *s, s16 vol, s16 pan, u32 frames);
bool k64_stream2_seek(k64_stream2_t *s, u32 ms);
bool k64_stream2_seek_sample(k64_stream2_t *s, u32 sample);
bool k64_stream2_preload(k64_stream2_t *s, s16 *buf_l, s16 *buf_r);   // NULL: the stream's ring
bool k64_stream2_open_rom_ex(k64_stream2_t *s, u32 rom_addr, u32 flags);
bool k64_stream2_set_decoder(k64_stream2_t *s, bool rsp);
void k64_stream2_rsp_submit(k64_stream2_t *s, k64_kgfx_list_t *l);   // both channels
bool k64_stream2_update(k64_stream2_t *s);
K64_INLINE bool k64_stream2_playing(const k64_stream2_t *s) { return s->ch[0].state_ == 2; }
K64_INLINE u32  k64_stream2_underruns(const k64_stream2_t *s) { return s->ch[0].under + s->ch[1].under; }
K64_INLINE u32  k64_stream2_position(const k64_stream2_t *s) { return s->ch[0].rd; }
