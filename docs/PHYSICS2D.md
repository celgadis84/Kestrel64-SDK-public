# 2D rigid bodies (`k64/phys/body2d.h`)

Impulse-based 2D physics: circles and convex polygons (up to 8 vertices), static ground,
friction, restitution, warm-started sequential impulses and sleeping islands. Float only, no
allocation, CPU only. Demo: `demos/90_phys2d`.

## Conventions

x right, **y up**, metres (gravity -9.81), angles in radians, counter-clockwise positive. To draw:
`screen_y = origin - y * scale`. A body is its index in the caller's array.

## Memory and setup

```c
static k64_b2body_t bodies[64];
static u16 sweep[64];                       // sorted-by-x list, one u16 per body
static k64_b2contact_t contacts[2 * 160];   // current + previous step
k64_b2world_t w;
k64_b2_init(&w, bodies, 64, sweep, contacts, 160);
```

Defaults are in the struct (`gy`, `iterations` 8, `baumgarte` 0.2, `slop` 5 mm, `sleep_time` 0.5 s...).
A body is ~560 bytes, a manifold ~130 bytes.

## API

| Call | What |
|---|---|
| `k64_b2_add_circle / add_box / add_poly / add_segment` | density 0 = static; segment = thick static box (ramps, floors) |
| `k64_b2_remove`, `k64_b2_clear` | remove one / all |
| `k64_b2_set_material(w, i, friction, restitution)` | pair: `sqrt(fa*fb)`, `max(ea, eb)` |
| `k64_b2_set_pose`, `apply_force`, `apply_impulse`, `wake` | all wake the body |
| `k64_b2_step(w, dt)` | fixed dt (1/60) |
| `k64_b2_raycast` | segment, nearest hit (fraction, point, normal, body) |
| `k64_b2_query_point / query_aabb` | bodies containing a point / overlapping a box (AABB) |
| `w.contacts[0..ncontacts)` | this step's manifolds (normal a -> b, points, impulses) |
| `w.on_contact` | callback per manifold at the end of the step (`is_new`, `p[].jn` = hit strength) |

Per-body fields (`k64_b2_body(w, i)`): position, angle, velocity, `layers` (collide when
`a.layers & b.layers`), `user`, `asleep`.

## Model

1. Sort and sweep on x (insertion sort of the previous order: near O(n)); AABB y test; layers.
2. Narrowphase: circle-circle, circle-polygon (face / vertex regions), polygon-polygon by SAT
   with the reference face favouring body a, incident edge clipping, up to 2 points with
   feature ids.
3. Contacts are matched to last step's by (pair, feature id) through a small hash, copying the
   accumulated impulses (warm start).
4. Semi-implicit Euler for velocities, N iterations (friction, then normal, accumulated and
   clamped), target normal speed = max(Baumgarte push, restitution bounce); the bounce applies
   above `rest_threshold` (1 m/s) approach speed. Poses are integrated after the solve.
5. Sleeping: union-find over dynamic contacts; an island sleeps when every body was below
   `sleep_lin` / `sleep_ang` for `sleep_time`. A contact with an awake body wakes a sleeper.

## Limits

- No continuous collision: keep speed * dt below the body size (`max_speed` clamps at 40 m/s) and
  statics thicker than ~0.3 m.
- No joints, one global gravity, convex polygons only, no rolling resistance.
- Tall piles (> ~10 boxes) need more `iterations`; position correction is Baumgarte (a little
  jitter on deep overlaps, bounded by a 3 m/s push cap).
- Contacts beyond `max_contacts` are dropped; 200 manifolds are warm started at most.
- `k64_b2_remove` wakes everything and drops the contact history for one step.

## Demo numbers (kestrel64, `KESTREL_CACHECOST` off)

Self-test (box settles and sleeps, stack of 5 for 5 s, circle rolling down a ramp, elastic
bounce within 0.2 m of the 2 m drop, raycast / queries, 28 boxes + 2 circles pyramid does not
sink): PASS.

Pile of 30 bodies (28-box pyramid + 2 circles, sleeping disabled, ~50 contacts, 8 iterations):
about 3.5 ms per step as counted by `k64_count` (worst 3.6 ms). The running scene is 0.2-2 ms
depending on how many bodies are awake.
