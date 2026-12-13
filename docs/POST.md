# Post-processing (`k64/post.h`, `src/rsp/kpost.S`)

`kpost` is a separate RSP microcode that filters a finished RGBA5551 frame into another buffer,
row by row. It runs as its own task between kgfx tasks (`k64_post_run` loads it when another
ucode is resident; kgfx reloads itself on its next run). Zero IMEM cost for games that don't
use it. `k64_post_cpu` is a bit-exact CPU reference of the same arithmetic.

```c
k64_post_t p = { .ops = K64_POST_GRADE | K64_POST_EDGE, .src = scene, .dst = fb, .z = zbuf,
                 .w = 320, .h = 240, .edge_thr = 40, .edge_k = 400 };
k64_post_grade_set(&p, 0.45f, 1.15f, 0.02f, 0xFFE0B8FF);   // sat, contrast, brightness, tint
k64_post_run(&p, 0, 240);                                   // async
k64_post_wait();                                            // before reading fb / next RSP task
```

## Steps

Applied in this order when their bit is set (channels unpacked to 0..31744, i.e. 5 bits << 10):

| Op | Effect |
|---|---|
| BLUR | plus-shaped blur `(4c + l + r + u + d) / 8`, mixed in by `w = clamp(blur_base + |z' - focus| · blur_k)` (Q15). `z' = Z >> 1`. Without Z: constant `blur_base`. DOF = Z-weighted, bloom blur = base 32767 |
| BRIGHT | `max(c - thr, 0) · gain` (bloom bright pass) |
| GLOW | adds a same-size image, saturating |
| GRADE | `out = M · in + off`, M 3×3 Q14 (\|m\| < 2), offsets 0..1; `k64_post_grade_set` builds saturation / contrast / brightness / tint |
| CURVE | per-channel cubic `a1 x + a2 x² + a3 x³` (Horner, 3 vmulf + 2 accumulator adds + ×8; \|a\| < 8, intermediate sums saturate at ±1). `k64_post_curve_set(p, mask, y(1/3), y(2/3), y(1))` fits it: gamma, S-curve contrast, lifted / crushed shadows, split toning (different curve per channel) |
| EDGE | darkens by `clamp((max(|dz'| right, |dz'| down) - edge_thr) · edge_k)` (Z outlines) |
| MIX | `c + (prev - c) · mix` (motion trails; prev = last output frame) |

Then round to 5 bits, alpha = 1, store. `ops = 0` is a plain copy.

## Limitations

- No colour LUT: the RSP has no per-lane gather, so a LUT would cost a scalar loop per pixel.
  GRADE (3 × 4 matrix: saturation, tint, contrast, sepia, channel swaps) + CURVE (per-channel
  cubic: the non-linear part a 1D LUT would give) cover the usual looks. No cross-channel
  non-linear looks (hue-selective changes).
- BLUR needs `dst != src` (it reads neighbours); other ops can run in place.
- Inputs written by the CPU must be written back (`k64_dcache_writeback`) by the caller;
  `k64_post_run` invalidates `dst` itself.
- Z is only DMA'd when BLUR or EDGE is set. Rows are processed in strips of 160 px; `w % 8 == 0`.
- Edges clamp (border pixels reuse themselves as neighbours).

## Bloom

The RDP's additive blender overflows (no saturation), so the sum is done in kpost:

```c
k64_post_down4(small0, scene, 320, 240);   // RDP: 80x60, average of each 4x4 block's middle 2x2
k64_rdp_wait_idle();
post(BLUR | BRIGHT, small0 -> small1, blur_base 32767, thr 170, gain 640);
post(BLUR,          small1 -> small0, blur_base 32767);
k64_post_up4(glow, small0, 80, 60);        // RDP bilinear x4, 12-row bands without seams
k64_rdp_wait_idle();
// final pass: ops |= GLOW, .glow = glow
```

`down4` / `up4` attach their target: re-attach the screen after.

## Numbers

kestrel64, demo 53, 320×240 (run_kestrel, no RSP stall model: real cost is higher; the RSP
profile with `--timing` went from 20.5M to 10.9M cycles in the 20-field window after the
jump-table + pipelined pack rework):

| Mode | post time |
|---|---|
| off (copy) | ~6.6 ms |
| grade | ~9.0 ms |
| curve (S-curve + cool shadows) | ~9.6 ms |
| edge | ~10.7 ms |
| dof | ~16.8 ms |
| bloom (whole chain) | ~13.0 ms |
| motion | 15.4 ms (incl. CPU check frame) |
| all (dof + bloom + grade + curve + edge + motion) | ~32.2 ms (measured before CURVE) |

RDP per frame (scene + helpers) ~0.7-1.3M clk, ~2.3M in mode all. All modes RSP == CPU bit-exact (`mismatch 0/70400`).

The table predates the 5b optimisation below (−30.5 % modelled RSP cycles); times not re-taken.

### Optimisation (WORKPLAN 5b)

Metric: demo 53's frame-0 bench (`bench()` in `main.c`: every mode once on a fixed frame, plus
the bloom chain) profiled with `KESTREL_RSP_TIMING=1`, `--warmup 0.0167 --fields 50`, the 13
kpost tasks filtered out (`tools/prof_rsp.py --timing`). Deterministic: the same frame every
run. Every step kept the full-image self-test bit-exact (`[53] self-test full image, all modes: OK`).

| Commit | Change | Cycles (13 tasks) | Δ |
|---|---|---|---|
| — | baseline (jump table + pipelined pack) | 8 423 222 | |
| 75d40f8 | blur: neighbour fields summed in the accumulator, channels interleaved | 7 299 714 | −13.3 % |
| 4c51081 | pack in the accumulator, interleaved with the next group's unpack | 6 584 202 | −9.8 % |
| d1fe7d4 | edge: Z → m chain software-pipelined one group ahead | 6 198 465 | −5.9 % |
| a091861 | mix / glow inputs loaded in g_px's free scalar slots | 6 045 130 | −2.5 % |
| f66f2aa | curve: coefficient adds in the multiply's accumulator (vmulf + vmadh 1·A) | 5 968 326 | −1.3 % |
| ddfd27f | row DMA double buffer: row y+2 prefetched while y is filtered | 5 857 371 | −1.9 % |
| 85de749 | RSPL pass: blur and edge reordered by `tools/rsp_sched.mjs` (regions `kblur`, `kedge`) | 5 732 576 | −2.1 % |
| — | re-baseline (kestrel's RSP DMA timing model changed since) | 5 846 560 | |
| (this) | ROW mode for passes without BLUR / EDGE: whole rows as 576-byte chunks, PREV / GLOW prefetched | 5 567 517 | −4.8 % |

Total −31.9 %. RSPL pass (WORKPLAN 5b): every step went through the scheduler (regions
`kpx` .. `kmix`); each step is costed after its possible predecessors (`pre`: g_px and the
earlier steps of the chain), so latency carried across the `jr Jn` is counted. Only blur
(58 -> 54 model cycles alone) and edge gained; px, bright, glow, grade, curve and mix were
already optimal for the model, their remaining stalls are dependency chains with nothing
left to fill them. UNPACK was inlined so glow / mix are visible to the scheduler. After
editing a step, re-run `node tools/rsp_sched.mjs src/rsp/kpost.S k<step> <ms> --write <out.S>`. What is left (per routine): g_px 1.59M (no stalls; 20 vector ops per group),
blur 1.24M (108k stalls), edge 541k, curve 405k, mix 365k (77k stalls: its saturating
`sat(prev - c)` keeps it out of the accumulator), grade 357k, pack epilogue 336k, glow 251k, and
~0.7M of per-row scalar overhead (DMA issue / queue waits, pad fix, pointer setup).

ROW mode (no BLUR, no EDGE: no neighbour pixels, no Z): rows [Y0, Y1) are one contiguous byte
range, filtered in 576-byte chunks (288 pixels) with two buffer sets (source = output in
place, PREV, GLOW). While chunk k is filtered, chunk k+1's source is already in flight and
its PREV / GLOW reads are issued at quarter-chunk boundaries (one DMA queued at a time; once
the queue is not FULL everything but the last one landed); with no input pending the chunk
runs in one go. Halves the DMA count (11 738 -> 9 152) and the DMA stalls (84k -> 41k).
Strip mode (BLUR / EDGE) unchanged: PREV / GLOW rows still not prefetched there (no DMEM for
a second copy at 160-px strips).

## Distortion (heat haze, shockwave) — `k64/fx/distort.h`, `src/fx/distort.c`

Not an RSP step: a per-pixel gather (read the frame at another place) is what the RSP cannot do
cheaply and what the RDP does for free, so the frame is drawn back through TMEM as textured
rectangles. The screen is cut into cells (`cw` x `ch`, demo 64 uses 16 x 4); each cell has an
offset `dx, dy` in s10.5 pixels (`k64_distort_off_t`) and is drawn sampling the frame at its own
position plus that offset.

- `k64_distort_clear` / `k64_distort_add_haze(y0, y1, amp, wavelen, phase)` (horizontal and a
  smaller vertical sine per cell row, faded in and out over the band) /
  `k64_distort_add_shock(cx, cy, r, width, amp)` (radial ring: cells within `width` of radius
  `r` sample towards the centre, `amp * (1 - u^2)^2`; only the ring's bounding box is visited).
  Offsets add up, so effects combine.
- `k64_distort_apply(fb, scratch, ...)`: in place. Only the cells with an offset are drawn
  again, from a copy (copy mode) of the box they read; the rest of the frame is not touched.
  No offset = no RDP work (returns false). `k64_distort_grid(dst, src, ...)`: the whole frame
  from another buffer (zero cells copied).
- Two passes: whole-pixel offsets in copy mode (4 px per clock, exact), sub-pixel ones in
  one-cycle mode with bilinear filtering. In a cell row, runs of equal offsets become one
  rectangle, and consecutive rectangles share one TMEM load while the union of what they read
  fits 4 KB: a load per few cells, not per cell.

Numbers (kestrel64 RDP clocks, 320x240x16, demo 64 scene): shockwave in place 134k (whole-frame
`grid` 214k, 238k before load batching); full-width haze over half the screen 152k in place
(133k with `grid`: the in-place copy of the band costs more than copying the untouched half);
no offset 0 in place, 100k for `grid` (a plain full-frame copy). Rule: `apply` for local effects
(shock, small haze patches), `grid` when most of the frame moves and the scene is already in
another buffer.

Test: `demos/64_distort` (demo 53 scene). Modes off / haze / shock / both, A cycles (also every
192 frames); HUD and `[64]` log show the distort and frame RDP clocks. Frame-0 self-test: zero
offsets copy exactly, whole pixels (+3, -2) move exactly, half a pixel lands between the two
neighbours, untouched rows stay, `apply` equals `grid` bit for bit on a shock + whole-pixel mix,
and no offset does nothing: `[64] self-test ...: OK`.

## Screen passes (RDP) — `k64/fx/screen.h`, `src/fx/screen.c`

Cheap full-screen looks that need no microcode: a few RDP commands into the attached surface.

| Call | How | RDP, 320x240 (demo 66) |
|---|---|---|
| `k64_screen_tint(w, h, rgba)` | one 1-cycle rectangle, PRIM blended by its alpha: fade, flash, damage tint | 3.0 ms |
| `k64_screen_vignette(w, h, rgba)` | 32x32 I8 radial ramp (built once) stretched bilinear; alpha = ramp x PRIM alpha, colour PRIM | 3.0 ms |
| `k64_screen_scanlines(w, h, rgba)` | a 1-pixel rectangle on every odd row, blended | 1.5 ms |
| `k64_screen_mosaic(fb, w, h, n)` | in place: per block row one TMEM load of its centre row, per block one rectangle with dsdx = dtdy = 0 | 1.7 ms (n = 8) |

Blended passes use magic-square dither (without it the vignette ramp shows rings in 5 bits).
Blending reads the frame, so a blended full-screen pass costs about two clocks per pixel.
Self-test in demo 66 (frame 1, CPU readback): mosaic blocks equal their centre pixel, a solid
black tint / black scanlines clear exactly what they cover, the vignette keeps the centre and
darkens the corners.

What the N64 offers for post-processing and where it lives in the SDK:
- kpost (RSP): blur / depth of field, bloom (bright pass + glow), colour grade (saturation,
  tint, contrast, sepia), curves (gamma, S-curve, split toning), Z outlines, motion trails.
- RDP: distortion (heat haze, shockwaves: `fx/distort.h`), the screen passes above, planar
  reflections (`fx/mirror.h`), lens flare (`fx/flare.h`), fog (combiner / blender, kgfx FOG).
- VI (hardware, `k64/vi.h` `antialias`): resample + anti-aliasing (gamma / dither filter).
- Bump mapping: no per-pixel dot product in the combiner, but two real techniques exist —
  emboss (`rdpmode.h`, docs/EMBOSS.md: height map shifted along the light, 2-cycle) and
  palette lighting (`pallight.h`, docs/PALLIGHT.md: a CI8 normal map whose palette the CPU
  lights every frame: true per-pixel diffuse + specular, one TLUT per tangent frame).
- Not done: chromatic aberration (the RDP cannot mask colour channels; on kpost it would be a
  per-channel shifted read), hue-selective grading (no LUT gather on the RSP).

## Test

`demos/53_post`: lit floor, spinning cube, bobbing sphere, emissive lamp cube. A cycles the
modes (also every 128 frames): off, grade, curve, edge, dof (autofocus on the centre Z), bloom,
motion, all. Every 16th frame rows h/2..h/2+4 are recomputed on the CPU and compared; log
`[53] frame N mode X post N us rdp N clk mismatch a/b`. At boot, before the loop, a frame-0
bench runs every mode (and the bloom chain's two small passes) over the full image on the RSP
and on the CPU and compares hashes: `[53] self-test full image, all modes: OK`. It is also the
fixed workload of the optimisation numbers above.
