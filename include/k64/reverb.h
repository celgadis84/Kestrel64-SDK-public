// kestrel64-sdk — effects bus: low-pass, echo and reverb on the mixer's aux bus (CPU or RSP).
//
//   static k64_reverb_t fx;
//   static s16 aux[FRAMES * 2] K64_ALIGN(16), echo_mem[8000];
//   k64_reverb_init(&fx, k64_audio_rate());
//   k64_reverb_room(&fx, 0.6f, 0.4f, 0.5f);              // size, damping, wet
//   k64_reverb_echo(&fx, echo_mem, 8000, 220, 0.35f, 0.5f, 0.3f);   // optional
//   mixer.aux = aux; mixer.send[i] = 16384;              // voice i sends half
//   ... k64_mixer_build, run the list (RSP or k64_mixer_run_cpu) ...
//   k64_reverb_process(&fx, aux, buf, FRAMES);           // buf += effect(aux)
//   k64_audio_submit(buf);
//
// The aux bus is summed to mono, low-passed (optional), then fed to an echo (one delay line
// with a damped feedback) and a reverb (4 damped comb filters in parallel, then two chains of
// 2 all-pass filters: one for each output channel, so the tail is stereo). Fixed point, s16
// delay lines; tunings from Schroeder / Moorer, scaled to the output rate.
//
// Cost (32 kHz, 544 frames per buffer: CPU 1.71 ms, RSP 0.45 ms): docs/AUDIO.md "Effects bus".
#pragma once
#include "hw.h"
#include "kgfx.h"

#define K64_REVERB_MAXRATE 48000
#define K64_REVERB_COMB_MEM 5400           // the 4 comb lines at 48 kHz
#define K64_REVERB_AP_MEM   2240           // the 4 all-pass lines at 48 kHz

typedef struct {
  s16 comb[K64_REVERB_COMB_MEM];
  s16 ap[K64_REVERB_AP_MEM];
  u16 clen[4], cpos[4], coff[4];          // comb lines: length, position, offset in comb[]
  u16 alen[4], apos[4], aoff[4];          // all-pass: 0-1 left chain, 2-3 right chain
  s32 cf[4];                              // comb damping filter state
  s16 room, damp, wet;                    // Q15 (wet 0: reverb off)
  s16 lpc;                                // Q15 low-pass coefficient (0: off)
  s32 lp;                                 // low-pass state
  s16 *echo;                              // echo line (NULL: off)
  u32 echo_len, echo_pos, echo_delay;
  s32 ef;                                 // echo feedback filter state
  s16 efb, edamp, ewet;                   // Q15
  u32 rate;
  // RSP path (k64_kgfx_reverb): parameter block and its FX record, accessed uncached; the
  // RSP keeps its own filter state and line positions there
  u8 rsp[560] K64_ALIGN(16);
  u32 rsp_rec[4] K64_ALIGN(16);
  u8 rsp_dirty;                           // 1 coefficients, 2 state and lines, 4 echo line
} k64_reverb_t;

// Silent lines, reverb at size 0.5 / damping 0.5 but wet 0 (off), no low-pass, no echo.
void k64_reverb_init(k64_reverb_t *r, u32 rate);
// size 0..1 (feedback 0.70..0.98), damping 0..1 (high cut in the tail), wet 0..1 (0: off).
void k64_reverb_room(k64_reverb_t *r, float size, float damp, float wet);
// One-pole low-pass on the bus input at `hz` (0: off).
void k64_reverb_lowpass(k64_reverb_t *r, u32 hz);
// Echo of delay_ms (<= len samples) on `mem` (len s16, owned while set; NULL: off): feedback
// 0..0.95, damping 0..1 (each repeat darker), wet 0..1. Clears the line.
void k64_reverb_echo(k64_reverb_t *r, s16 *mem, u32 len, u32 delay_ms, float feedback, float damp,
                     float wet);
// Clears the delay lines (tails stop at once).
void k64_reverb_clear(k64_reverb_t *r);
// out[f] += effect(aux[f]) for `frames` stereo frames, saturating. Call after the mixer list
// ran: drops aux and out from D$ first (the RSP wrote them) and writes out back after.
void k64_reverb_process(k64_reverb_t *r, const s16 *aux, s16 *out, u32 frames);
// RSP version: appends to `l` a kgfx AUDIO command that does out += effect(aux) for `frames`
// (multiple of 8) frames; put it after the mixer's AUDIO command in the same list. aux and out
// 8-byte aligned, the echo memory too. Same effect as k64_reverb_process except for rounding
// and saturation inside the filters (each one-pole filter runs 8 samples per step as a
// matrix product; docs/AUDIO.md "Effects bus"). One path per k64_reverb_t: call
// k64_reverb_clear when switching between them.
void k64_kgfx_reverb(k64_kgfx_list_t *l, k64_reverb_t *r, const s16 *aux, s16 *out, u32 frames);
