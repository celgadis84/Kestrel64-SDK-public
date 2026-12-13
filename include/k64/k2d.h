// kestrel64-sdk — k2d: standalone 2D sprite microcode (docs/K2D.md). Draws a sprite batch
// (k64_kgfx_sprites_t, kgfx.h) as its own RSP task straight into the RDP ring: the same RDP
// commands as k64_2d_sprites (CPU) and kgfx's SPRITES overlay, eight sprites per vector pass.
// Use it for 2D frames (no kgfx list needed) or between kgfx tasks; the RDP state is the one
// k64_2d_sprites_begin / _begin_copy set. Rotated batches (K64_SPR_ROT) go to kgfx's SPRITES
// overlay instead (a one-command kgfx list: triangles), with the same sprites / wait calls.
#pragma once
#include "kgfx.h"

// Starts the RSP task for a batch (KSEG0, written back from D$ here; leave it untouched until
// k64_k2d_wait). The RSP must be idle (no kgfx task running). Coordinates within -16384..16383.
void k64_k2d_sprites(const k64_kgfx_sprites_t *b);
// Waits for the task started by k64_k2d_sprites and takes the RDP ring back. Returns the RSP
// cycles' worth of time in CPU count ticks spent waiting (0 when it had already finished).
u32 k64_k2d_wait(void);

// ---- blit lists ---------------------------------------------------------------------------------
// The RSP turns compact records into RDP commands written to an RDRAM list (not the ring): CI8
// textures drawn in TMEM bands, 32 x 32 tiles drawn as a few clipped rects from one load, fill
// rects. Redundant mode / TLUT / tile commands are left out against the emitter state, which
// the job carries from one batch to the next. Modes: 1 COPY (texrect inclusive ends, 4 texels
// per step), 2 1-cycle texture, 3 FILL, 4 1-cycle rect; the job gives each its SET_OTHER_MODES
// and SET_COMBINE words.

// Record kinds (low bits of k64_k2d_blit_t.tex; addresses are 16-aligned).
#define K64_K2D_TEX       0u   // tex | 0 (mode 1) or K64_K2D_XLU (mode 2)
#define K64_K2D_XLU       1u
#define K64_K2D_TILE      2u   // | K64_K2D_XLU for mode 2
#define K64_K2D_RECT      4u   // mode 4 rect
#define K64_K2D_FILL      8u   // mode 3 rect
#define K64_K2D_FILLCOLOR 9u   // SET_FILL_COLOR (tlut = the colour), mode 3

// One record, 32 bytes:
//  TEX:  tex = CI8 texels | kind, tlut = TLUT (256 RGBA16), (x, y) = texel (0,0) on the surface,
//        a x b texels; c[0] = row pitch (bytes, 8-aligned), c[1] = 2048 / pitch (rows per load),
//        c[2] = log2(pitch) when the pitch is a power of two (bands load with LOAD_BLOCK), else 0.
//  TILE: tex = 32 x 32 CI8 texels | kind, tlut = TLUT | visible halves (bit 0 rows 0-15, bit 1
//        rows 16-31); a = rects in c[], b = first rect of the bottom half; c[k] = y0/4 |
//        (y1/4 - 1) << 4 | x0/4 << 8 | (x1/4 - 1) << 12, top to bottom. A rect never crosses
//        row 16 (rects [0, b) lie in rows 0-15, [b, a) in rows 16-31): a tile wholly inside the
//        view is then emitted without clipping (the RSP fast path).
//  RECT / FILL: (x, y) - (a, b) (s16 in a, b), written as given: in FILL mode the RDP draws the
//        ends inclusive, in a 1-cycle mode (RECT) exclusive (a 1-line RECT needs b = y + 1).
// TEX and TILE are clipped to the job's view, RECT / FILL are not; all are offset by its origin.
typedef struct {
  u32 tex, tlut;
  s16 x, y;
  u16 a, b;
  u16 c[8];
} k64_k2d_blit_t;

// Job: the DMEM parameter block (k2d.S BPARAM), 8-aligned. Physical addresses.
typedef struct K64_ALIGN(8) {
  u32 src, count;     // set by k64_k2d_blits
  u32 dst, dend;      // output: next byte (advanced by each batch), end (exclusive)
  s16 view[4];        // x0 y0 x1 y1 (exclusive), surface coordinates
  s16 org[2], pad[2]; // surface origin on the colour image
  u32 state[4];       // emitter state: mode (0 none), TLUT, pitch, tile size (~0: unknown)
  u32 modes[4][4];    // per mode 1..4: SET_OTHER_MODES hi lo, SET_COMBINE hi lo (hi 0: none)
  u32 out, over;      // results
} k64_k2d_blitjob_t;

// Starts a batch of n records (8-aligned, written back from D$ here) and returns: the batch
// runs on its own. The caller must have written back / invalidated the output range in D$ (the
// RSP writes RDRAM). A batch still running (this job's previous one included) is finished
// first. The batch is the RSP's pending owner (k64_rsp_set_pending): any later RSP user (audio,
// kgfx) waits for it and stores its results in the job, so it can be left running across
// other work; the job and the records must stay put until then.
void k64_k2d_blits(k64_k2d_blitjob_t *j, const k64_k2d_blit_t *r, u32 n);
// True while j's batch still runs.
bool k64_k2d_blits_busy(const k64_k2d_blitjob_t *j);
// Waits for j's batch (if not already finished); updates j->dst / state / over. Returns true
// when the output fitted (else it stops at the last whole chunk that did and j->over is set).
bool k64_k2d_blits_wait(k64_k2d_blitjob_t *j);
