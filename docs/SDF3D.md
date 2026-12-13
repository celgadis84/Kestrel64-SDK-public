# SDF 3D meshing (`k64/sdf3d.h`, microcode `ksdf`)

An SDF scene is evaluated on a grid and turned into triangles on the RSP, every frame if
wanted, for clay-like shapes, blobs, deformable or procedurally built geometry. The output is a
vertex buffer plus a kgfx sub-list that a normal kgfx list draws with `k64_kgfx_call`, lit and
textured like any mesh. SDF is for occasional use, so it lives in its own microcode (`ksdf`,
2.6 KB IMEM) run as a separate RSP task between kgfx tasks: zero cost in kgfx.

## Use

```c
k64_sdf3_t s;
k64_sdf3_init(&s, 24, 16, 24, 2048, (k64_vec3_t){ -1.2f, -0.8f, -1.2f }, 0.1f);  // cells, max quads, origin, cell size
// per frame
k64_sdf3_clear(&s);
k64_sdf3_box(&s, K64_SDF3_UNION, 0, centre, half, &rot, 0.06f);      // rounded, rotated
k64_sdf3_sphere(&s, K64_SDF3_UNION, 0.25f, c, 0.45f);                // smooth union (clay)
k64_sdf3_capsule(&s, K64_SDF3_UNION, 0.2f, a, b, 0.1f);
k64_sdf3_sphere(&s, K64_SDF3_SUB, 0.12f, hole, 0.22f);               // smooth subtraction
k64_sdf3_run(&s);  k64_sdf3_wait(&s);                                // RSP (reloads ksdf)
// draw: mtx = viewproj x k64_sdf3_model(&s), lights_set with the same model, then
k64_kgfx_call(&l, s.list);
```

- Primitives: sphere, box (half extents, optional rotation, rounding radius), capsule, plane.
  Ops: union, subtraction, intersection; `smooth` > 0 makes it a polynomial smooth op (width
  rounded down to a power of two of grid units, 1/16..2 cells). Applied in order, at most 32.
- Grid: at most 32 cells per axis. Values in grid space, Q6 (64 per cell), clamped to ±3
  cells; border points are forced outside so the surface always closes.
- Vertices: `s.color` RGBA, normal from the field gradient (5.6.5), s/t triplanar from the
  dominant normal axis × `s.uvscale`. Front faces look outside (CCW).
- `k64_sdf3_run_cpu` gives the same output bit for bit (reference, slow: ~400 ms).

## How it works

Phase A (field): per grid row and group of 8 points, every primitive is evaluated in vector
lanes. Lengths use VRSQ (`r = rsq(|D|²)`, unit vector `D·r`, `|D| = D·unit`), no square root.
Smooth ops: `e = min(|a−b|−k, 0)`, `h = e·−2^(15−kk)`, `t = h²·2^(kk−2)` (= h²k/4); union
`min(a,b)−t`, sub `max(a,−b)+t`, inter `max(a,b)+t`. A primitive whose AABB (widened by clamp +
smooth width) misses the row/group is skipped (an intersection then empties it). 80-byte rows
are DMAed to `field`.

Phase B (surface nets): per cell row the four field rows around it are DMAed in; per group of
8 cells the vertex is the cell centre moved against the gradient by the mean corner value
(clamped to half a cell). Vertex rows go to a DMEM ring and to `scratch` in RDRAM, from where
the next layer reads them back. Every grid edge from a cell corner along +x/+y/+z with a sign
change emits a quad of the 4 cells around it; per 8 quads a VTX of 32 + 8 TRI2 (constant
table) is appended to the list and the vertices to `vbuf`. Past `max_quads` the mesh is cut
and `overflow` is set.

## Numbers (kestrel64, demo 48)

24×16×24 grid, 7 primitives, ~1350 quads (2700 triangles): ksdf ~19.7 ms, kgfx 14 ms (lit;
kestrel64's task time without the RSP timing model, i.e. instruction count). Phase A
dominates (about 1700 point groups × primitives).

### Optimisation (WORKPLAN 5b)

Measured with the RSP timing model (`tools/prof_rsp.py --timing`, latencies, dual issue,
stalls) over a deterministic window: demo 48's two frame-0 self-test runs (coverage scene +
figure, fixed inputs), `--warmup 0.0167 --fields 50` — the window ends during the CPU
reference run, so it holds exactly those two ksdf tasks. Every step is bit-identical (both
self-test scenes compare field, vertices and list word by word against the CPU path).

| Commit | Change | Modelled cycles | Δ |
|---|---|---:|---:|
| (before 5b) | | 4 353 126 | |
| a521dcf | per-row primitive list: the y/z half of the AABB cull runs once per row | 3 952 120 | −9.2% |
| 6dacd30 | shorter smooth-combine chain, one-sided clamp, op in the row list | 3 754 852 | −5.0% |
| dc02c5c | surface-nets group (`b_g`) scheduled for the 4-cycle vector latency | 3 568 228 | −5.0% |
| 856b293 | edge loop: four corner loads up front, one early-out per cell | 3 365 776 | −5.7% |
| 9ad0d38 | combine chain prefetches the next primitive; `e` from `a ± k` (one link less) | 3 117 682 | −7.4% |
| cb4cb4f | stalls of the primitive evaluation (LEN3 gap, capsule / box temporaries) | 3 069 215 | −1.6% |
| (this) | RSPL pass: `b_g` and `a_box` rescheduled by `tools/rsp_sched.mjs` (regions `bg`, `abox`); quad copies through four registers | 2 984 169 | −2.8% |

Total −31.4%. RSPL pass (WORKPLAN 5b): LEN3 / RSQ8 / STVP / STVT were inlined so the
scheduler sees the code; regions `asph`, `abox`, `acaps`, `ac1` (costed after the three
distance tails that feed it) and `bg`. Only `b_g` (160 -> 141 model cycles per group) and the
box tail (69 -> 67) gained; sphere, capsule and the combine were already optimal for the
model. The pass found a scheduler bug: an unaligned `lqv` + `lrv` pair into one register
was taken as two full writes, so the `lqv` could sink below a reader; `lrv` now also reads
its target. The combine chain (`a_c1`, 8 dependent vector ops ≈ 32 cycles per evaluated
primitive) is now at its latency floor; its gaps already hold the next primitive's fetch.
Measured and left open:

- Fold the radius into the chain (`b = |D| − r` is exact, so `(a − k + r) − |D|` saves the
  `vsub vb` link and its stalls, ~3%); needs per-op (sub negates b) and per-type (box adds the
  inside term) variants of the precomputed terms.
- Two point groups per pass (halves the remaining chain latency per group) — needs about 14
  more vector registers than phase A has free.
- Skip empty groups with a coarse pass / interval bound per primitive, overlap the field DMA
  with compute, share vertices between quads (4 per quad today), per-region re-mesh.

## Raymarcher (`ksdfr`)

The same primitive table can be sphere-traced on the RSP into a small RGBA5551 image that the
RDP scales up (`k64_2d_blit` with `K64_BLIT_FILTER`): effects, backgrounds, few primitives.
Separate microcode (`ksdfr`, 1.4 KB IMEM), loaded over kgfx like ksdf.

```c
k64_sdf3_t s;
k64_sdf3_init_scene(&s, (k64_vec3_t){ -4, -2, -4 }, 0.125f);   // table only, no grid
// add primitives as above, then
k64_sdf3_cam_t c = { .eye = e, .target = t, .up = { 0, 1, 0 }, .fov = 1.05f, .light = l, .far = 9.f,
                     .color = 0xD8A070FF, .sky = 0x5078B0FF, .ambient = 70, .steps = 20 };
k64_sdf3_ray_run(&s, &c, img, 80, 60, 0, 60);  k64_sdf3_ray_wait();
```

- Image width a multiple of 8, at most 160; rows `[y0, y1)` per run, so one image can be
  spread over several runs / frames. Output buffer KSEG0, 8-byte aligned.
- Per ray (8 per vector op): direction from a Q13 camera basis computed on the CPU
  (`F + x DX + y DY`, fov up to ~90°), normalised with VRSQ; `steps` sphere-tracing steps
  (`t = clamp(t + scene(p), 0, far)`, positions clamped to ±12000 grid units); shading by the
  directional derivative towards the light (one extra evaluation a quarter cell along it):
  `I = ambient + max(d(p + L/4) − d(p), 0)·(1 − ambient)`; linear fog `t / far` into the sky
  colour, which is also what a ray that reaches `far` gets.
- `scene(p)` is ksdf's phase A per point without AABB culling and without the ±M clamp
  (empty = 0x4000). Smooth ops behave the same.
- `k64_sdf3_ray_cpu` is the bit-exact CPU reference.

Numbers (kestrel64, demo 49): 80×60, 7 primitives (plane, rounded box, 4 spheres, capsule,
one subtraction), 20 steps: ksdfr 99 ms at first (~67 RSP cycles per primitive evaluation,
600 groups × 22 evaluations × 7). CPU reference ~3.8 s. Optimisation (WORKPLAN 5b), both exact
(the image stays identical to the CPU reference):
- early stop: a group leaves the step loop when no lane's t changed in a step (every later
  step would be the same): 99 → 65 ms.
- per-group primitive culling: h[15] = K = bounding radius + blend width + 32 (sphere r, box
  |half| + round + 1, capsule length + r + 1 from end a; -1 for planes, intersections or K >
  16000). The primitive is skipped for the 8 points when all |p - c| >= acc + K (union) or
  K - acc (subtraction), tested as |p - c|² - T² without a square root; its distance is then
  >= acc + k, so min/max and the blend term are unchanged: 65 → 42 ms.

Instruction level, modelled RSP cycles (`KESTREL_RSP_TIMING=1`, `--warmup 0.0167 --fields 50`:
the window holds one ksdfr task of demo 49), every step bit-exact (self-test RSP == CPU):

| step | cycles | Δ |
|------|-------:|--:|
| after culling (baseline) | 4 327 820 | |
| cull test reordered into the record loads; combine as in ksdf, `e = min(max((a − k) − b, b − (a + k)), 0)` (CPU reference uses the same form) | 3 889 900 | −10.1% |
| cull as T² − \|D\|² > 0: −\|D\|² summed while T is clamped, T² last | 3 737 206 | −3.9% |
| next record's `lqv` / `lh` in the gaps of the combine chain | 3 718 554 | −0.5% |
| dispatch: constant registers for 1 / 2, no `andi 0xFF` after compares (VLT / VEQ clear VCC's upper byte), plane / capsule D·n in the dispatch delay slots | 3 664 941 | −1.4% |
| RSPL pass: `r_step` ray point rescheduled (region `rstep`, 26 → 16 model cycles) | 3 599 394 | −1.8% |

Total −16.8% (42 → 41 ms RSP at this point of the demo). RSPL regions `rsph`, `rbox`, `rcaps`, `rc1`
were already optimal for the model; LEN3 / RSQ3 / RSQ8 and the step's RAYPOS were inlined so
the scheduler sees them (RAYPOS / CHAN stay macros in the shading). What is left is the two
serial chains per primitive (cull test → `cfc2` → branch, and the smooth-combine chain), about
6 + 12 stall cycles each.
Still open: a coarse pre-pass at lower resolution to start rays close to the surface, shared
RSQ batches, spreading rows over frames.

## Test

`demos/49_sdfray`: every 128 frames the image is rendered on the RSP and the CPU and compared
pixel by pixel (`[49] selftest frame N ...: OK`). A switches 80×60 / 160×120.

`demos/48_sdf3d`: every 128 frames the scene is meshed on the RSP and on the CPU and the
field, vertices and list are compared word by word; the winding of every CPU triangle is
checked against its vertex normals. Log `[48] selftest frame N: OK`.
