# 3D props physics (k64/phys/body3d.h, verlet.h)

Rigid spheres and oriented boxes (16-32 bodies) against the static triangle mesh (`k64_colmesh_t`),
against kinematic bodies and against each other, plus Verlet particles with distance constraints
(ropes, cloth strips). Own implementation, no third-party code. Demo: `demos/91_props`.

Convention: y up, metres, fixed dt (1/60), quaternion orientation, diagonal inverse inertia in body
space, caller-owned memory (like the 2D kit: `k64_b3_*` mirrors `k64_b2_*`).

## API

- `k64_b3_init(w, bodies, max_bodies, sweep, contacts, max_contacts)`: contacts array needs
  `2 * max_contacts` entries (current + previous step for warm start), `max_contacts <= 512`.
- `k64_b3_add_sphere(w, pos, r, density)`, `k64_b3_add_box(w, pos, half, q, density)`, `k64_b3_remove`,
  `k64_b3_set_pose`, `k64_b3_wake`, `k64_b3_refresh`, `k64_b3_set_material(w, i, friction, restitution)`,
  `k64_b3_apply_force/impulse`, `k64_b3_local_to_world`.
- `k64_b3_step(w, dt)`, `k64_b3_raycast(w, from, to, &hit)` (bodies + mesh), `k64_b3_query_aabb`.
- World tunables in `k64_b3world_t`: gravity, damping, `iterations` (8), `baumgarte` (0.2), `slop`,
  `margin` (speculative, 2 cm), `rest_threshold` (1 m/s), sleep thresholds/time, `on_contact` callback.
- Verlet (`verlet.h`): `k64_vl_init/add/link/pin/unpin/chain/grid/attach/step/chain_length`.
  Call `k64_vl_step` after `k64_b3_step`; `k64_vl_attach` ties a particle to a body point (PBD joint).

## Model

- Broadphase: sort-and-sweep on x (insertion sort, nearly sorted every frame), y/z/layer tests.
- Contacts: sphere-mesh (closest point on triangle, one-sided), box-mesh (8 corners against triangle
  planes + triangle vertices inside the box), sphere-sphere, sphere-box (closest point in box space),
  box-box (SAT over 15 axes; face axes of A preferred, B faces and edge axes need a margin to win to
  avoid flicker; incident face clipped against the 4 side planes of the reference face, reduced to 4
  points; edge-edge gives one point from the closest points of both lines).
- Solver: sequential impulses, accumulated impulses, two tangents on a circular friction cone, then
  normal. Speculative contacts (approach speed allowed up to depth/dt), restitution above the
  threshold only, Baumgarte on penetration beyond slop. Warm start matches the previous step by
  feature id (or by position within 5 cm for mesh contacts).
- Sleeping: union-find islands (static contacts do not join islands); an island sleeps when all its
  bodies stayed under the thresholds for `sleep_time`. Contacts or moving kinematic bodies wake it.
- Kinematic bodies (`inv_m == 0`, yaw + position): their mesh is moved by rot_y; surface velocity is
  used in friction and restitution.
- Fast step (optional): `k64_vfast_t` / `k64_vf_init/group/build/step` (`verlet.h`): same integration, link order, sweeps, attachments and mesh collision as `k64_vl_step`, with the Jakobsen link form (no sqrt / div up to 10 % stretch), shares folded per link and one mesh query per group (rope, cloth) reused while it stays in the box. Engine ropes / cloth 1225 -> 485 us per step (40 particles, 98 links).
- Mesh contacts of spheres / capsules: an edge or vertex contact (closest point off the triangle's face) is dropped when the same sphere has a face contact at least as deep, so the diagonal seam of a quad no longer yields leaning normals like (0.36, 0.86, 0.36); a lone edge contact (convex corner) stays.
- Verlet: position Verlet, alternating forward/backward sweeps over links, rope links only pull,
  particles collide with the level as small spheres (first and last iteration).

## Limits

- At most 48 triangles per body query and 12 contacts per body and surface.
- Mesh is one-sided (back faces do not collide); thin meshes can be tunnelled above `max_speed` (20 m/s).
- Particles do not collide with each other or with rigid bodies.
- A rope loaded with a body much heavier than its particles stretches: demo rope uses 24 iterations,
  a 1 kg crate and a 1 kg end particle (1.5 % stretch; with 0.1 kg end particle and 4 kg crate: 6 %).
- Box-box stacks above ~4 high need more iterations.

## Measured (kestrel64, 2026-11-15, no cache cost)

Self-test (`[91] self-test PASS`): resting box drift 0 mm and asleep; 3-stack stays (y 249/748/1248 mm);
ball rolling the ramp reaches 2.4 m/s; elastic ball apex 2070 mm for 2000 mm drop; sliding box stops;
rope stretch 1.5 %; 20-body drop minimum y 194 mm (floor-contact height).
Step cost, 20 bodies + rope, 300 steps from a drop: average 1.8 ms, worst step 6.4 ms (the moment
everything lands at once). Structs: body 220 B, contact 220 B.
