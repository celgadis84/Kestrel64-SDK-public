# Collision kits

Not one physics engine: small opt-in modules, one per gameplay style. Include only the kit a
game uses (`k64/col/<kit>.h`) or the umbrella `k64/collision.h`; unused kits are dropped by
the linker. Physics (velocities, gravity, response) stays with the game; the kits answer
"where can I go / what did I hit".

| Module | Header | Source | Demo | Use |
|---|---|---|---|---|
| core | `k64/col/core.h` | `src/col/core.c` | (used by all) | shapes and primitive tests |
| tile2d | `k64/col/tile2d.h` | `src/col/tile2d.c` | 56 | platformer / 2D tilemap |
| mesh | `k64/col/mesh.h` | `src/col/mesh.c` | 57, 88 | FPS/TPS/platformer capsule vs triangle mesh + kinematic bodies |
| trigger | `k64/col/trigger.h` | `src/col/trigger.c` | 88 | trigger volumes: enter / stay / exit, can ride a body |
| vehicle | `k64/vehicle.h` | `src/veh/*.c` | 58 | cars: arcade + simulation, see `docs/VEHICLE.md` |
| city | `k64/col/city.h` | `src/col/city.c` | 59 | open city: building boxes in a sector grid + ground plane |
| hash | `k64/col/hash.h` | `src/col/hash.c` | 59 | moving actors: per-frame spatial hash, neighbours, pairs |

## core

- `k64_aabb_t {lo, hi}`, `k64_col_hit_t {t, pos, normal, id}`.
- Inline: `k64_aabb_overlap`, `k64_aabb_contains`, `k64_col_slide(v, n)` (remove the
  component of `v` into the surface).
- `k64_aabb_union`, `k64_aabb_tri` (triangle bounds, padded by r).
- Segment tests return the fraction `t` in [0, 1] and the normal: `k64_col_seg_aabb`
  (starting inside = no hit), `k64_col_seg_tri` (Möller–Trumbore, both faces),
  `k64_col_seg_sphere`.
- Closest point: `k64_col_closest_tri`, `k64_col_closest_aabb`.
- Push-out: `k64_col_sphere_sphere`, `k64_col_sphere_aabb` (centre inside → out through the
  nearest face).

## tile2d

Screen convention: x right, y down, row 0 at the top. Tile kinds: EMPTY, SOLID, ONEWAY
(solid from above unless dropping), SLOPE_R (`/`), SLOPE_L (`\`). Outside the map is SOLID.
`kinds` maps tile ids to kinds (NULL: the id is the kind).

`k64_tile2d_move(map, &x, &y, hw, hh, dx, dy, drop, snap, &res)`:

- The move is split into steps of at most half a tile (no tunnelling); each step moves x
  then y.
- x: solid tiles block (`wall_l` / `wall_r`). A solid tile in the bottom row whose top is
  within `snap` of the box's bottom is climbed (stairs, slope tops). Slopes and one-way
  tiles never block sideways.
- y up: SOLID and slope tiles are ceilings. y down: floor is the slope line under the box
  centre, else the highest SOLID / ONEWAY top under the box.
- `snap > 0` (pass ~tile_size/2 while grounded) keeps the box glued going down slopes and
  steps.
- Result: `ground`, `ceiling`, `wall_l`, `wall_r`, `ground_kind`.

`k64_tile2d_ray` walks the grid (DDA) against SOLID tiles and returns the fraction and tile.

Demo 56: a 40×15 room drawn with RDP fill rects, an autopilot runner (jumps at walls,
turns when stuck, random drops through one-way platforms). Self-test covers landing, one-way
up / land / drop, walls, slope foot / up / top / down, rays. Move cost about 5–8 µs per frame.

## mesh

Static level as a triangle soup (y up, ~1 m units) bucketed in a uniform x/z grid, built at
load time into a caller buffer (`k64_colmesh_mem_size` then `k64_colmesh_build`). Triangles
are one-sided: the winding gives the solid side.

- `k64_colmesh_query`: unique triangles overlapping a box (visit stamps, no allocation).
- `k64_colmesh_ray`: grid walk, nearest front face; `k64_colmesh_cam_ray` has the camera
  kit's `k64_cam_ray_fn` signature (`tps.ray = k64_colmesh_cam_ray; tps.ray_user = &mesh`).
- `k64_colmesh_move`: upright capsule (feet position, radius, height) as stacked spheres.
  Sub-steps of radius/2, up to 3 push-out passes each. Walkable contacts lift straight up
  (no sliding while standing on slopes); edges and near-vertical faces under `step` are
  climbed; other walls push sideways only (steep slopes block); ceilings push down. Ground
  snap (ray down `snap`) when it was grounded and the move does not rise.
- Defaults: step 0.3, snap 0.35, walkable up to ~46 degrees.

Demo 57: 176 quads / 348 triangles, 21×21 grid (2 m cells), 10.9 KB build buffer. Route
over stairs, an 18° ramp, a kerb, a low wall, a tunnel, a 55° ramp (blocks walking). The
self-test covers landing, step up/down, walls, 30° / 60° ramps, ceiling, rays. Move cost
~40–110 µs per frame on flat ground and ramps, ~220 µs on the stairs (many small boxes):
per-triangle planes and capsule-level culling are the next optimisation.

**Kinematic bodies** (moving / turning platforms, lifts, doors). A body is a small mesh built
in its own local space (`k64_colmesh_build` as usual) placed with a position + yaw:
`k64_colkin_init(&k, &local_mesh, pos, yaw)`, `k64_colmesh_attach(&level, kins, n)`, then each
tick `k64_colkin_set(&k, pos, yaw)` before moving anything (the old placement is kept as
`prev`). `k64_colmesh_move` then:
1. carries a mover that stood on a body (`mover.ride`, set by the previous move) by the body's
   motion since the last tick: its feet in the old local frame are put back through the new
   placement (translation + turn about y); `res.carry` / `res.carry_yaw` report it (turn the
   character's heading by `carry_yaw`; `carry / dt` is the platform's velocity, for a game that
   wants jumps to inherit it);
2. moves it against the level (no ground snap while riding, so a thin platform cannot be
   snapped through);
3. pushes it out of every body near it (bounds reject first) in the body's local space and
   rotates the contacts back; standing on a body sets `res.ride` / `mover.ride`.
`k64_colmesh_ray` also hits the bodies (normals in world space), so cameras, ledge rays and
wheel rays see them. Vanishing / crumbling platforms: `k.on = false`. Yaw only (no tilting
bodies); a body moving faster than the capsule radius per tick can pass through it, and one
pushing the mover into a level wall is not resolved (no crushing). One-way floors need no
body: a one-sided floor is passed from below and stood on from above. Demo 88 self-test: a
lift going up and sideways (feet within 1 cm every tick), a disc turned 1.5 rad (end position
within 1 cm, carry_yaw summed), rays, the lift vanishing.

Vehicle adapters (callbacks of `k64/veh/core.h`, user = the mesh): `k64_colmesh_hit_ray`
(wheel ground rays) and `k64_colmesh_sphere_push` (body spheres out of the non-walkable
triangles, normal.y <= 0.7, 2 passes; floors are left to the wheels).

**Swept sphere** (`k64_colmesh_sweep_sphere(mesh, from, to, r, &hit)`): the centre of a sphere
of radius r travels from -> to; the first front-facing contact over the level and the attached
bodies comes back (`hit.t` = fraction of the centre's travel, `hit.pos` = point on the surface,
`hit.normal` facing the sphere, `hit.id` = triangle, plus `(body + 1) << 16` for a kinematic
body). It is continuous, not sub-stepped: per triangle the sphere is tested against the plane
offset by r (point inside the triangle), then against each edge (ray vs cylinder) and each
vertex (ray vs sphere), keeping the smallest t. It walks the x/z grid cells of the swept box
grown by r (each triangle once, by the query stamp); bodies are done in their local space
(segment brought in with `k64_colkin_to_local`, normal turned back by the yaw). One-sided like
the rest: starting behind a face gives no hit, starting inside the front side and moving into
it gives t = 0. Uses: projectiles that must not tunnel at any speed, camera booms (sweep the
pivot -> eye with the lens radius and pull in to `t * length`), thick rays. Cost grows with the
cells touched: about 30-95 us on the emulated CPU for 6 m booms and 18 m/s orbs per call in
demo 95 (docs/PLATFORMER3D.md); keep sweeps short. Demo 95 self-test: wall distance against the
analytic value, an edge contact, a 5 cm fence never crossed at 30 - 1500 m/s, hits on the
sliding and the turning body.

## trigger

Boxes that report a capsule entering, staying in and leaving them (checkpoints, doors, damage,
camera switches, exits). `k64_trigger_t { box, kin, id, inside }`: with `kin` set the box is in
that kinematic body's local space and follows it (and is off while the body is off). The test
is the capsule's upright cylinder vs the box (circle vs rectangle on x/z, span on y), exact
under any yaw. `k64_trigger_overlap` is stateless; `k64_trigger_update` keeps `inside` for one
mover and returns `K64_TRIG_ENTER / STAY / EXIT / OUT`; `k64_trigger_update_all` runs a list and
calls back on enter / exit. Demo 88 self-test: a volume on the turning disc, a world volume
walked through.

## city

Static world as axis-aligned boxes (buildings, walls, props) over a flat ground plane at
`ground_y`, bucketed in a uniform x/z sector grid built into a caller buffer
(`k64_city_mem_size` then `k64_city_build`; the boxes stay referenced). A box test is a few
compares, so hundreds of buildings and many actors stay cheap; outside the grid only the
ground exists.

- `k64_city_query`: unique boxes overlapping a box (visit stamps).
- `k64_city_ray`: ground plane + grid walk, nearest box face; `id` = box or `K64_CITY_GROUND`.
- `k64_city_sphere_push`: sphere out of the boxes (2 passes); the ground is left to the caller
  / the wheels.
- Adapters: `k64_city_cam_ray` (camera kit), `k64_city_hit_ray` + `k64_city_sphere_push`
  (vehicle kit, user = the city).

## hash

Moving actors as x/z circles in a spatial hash rebuilt each frame (caller memory,
`k64_hash_mem_size`). Each entry goes in its centre's cell, so radius <= cell / 2; buckets are
a power of two, keyed by the packed cell (x | z << 16), and the stored key filters bucket
collisions.

- `k64_hash_insert(id, pos, r)`, `k64_hash_clear`.
- `k64_hash_query(pos, r, skip, out, max)`: ids touching a circle over the 3x3 cells.
- `k64_hash_pairs(fn, user)`: every touching pair once (own cell + 4 cells ahead).

Demo 59: 6×6 blocks of 30 m (20 m blocks, 10 m roads), 129 buildings + 4 town walls = 133
boxes, 14×14 grid of 15 m, 1.3 KB build buffer; 801 static quads in 269 render groups culled by
distance (110 m) and behind the eye. Eight arcade cars drive the road grid on the right lane
(random turn at each crossing, braking for the car or the pedestrian ahead via
`k64_hash_query`); 24 pedestrians walk around the blocks and cross at corners; the hash pairs
give car-car contacts (`k64_veh_arcade_collide`) and run-overs. Self-test: rays (top, sides,
ground between / outside the grid, miss), camera ray, sphere push, hash query / pairs, a car
stopping at a building, a car knocking a pedestrian over. Cost per frame: hash (32 actors,
build + pairs) ~160 µs, 8 cars + 24 pedestrians ~1.1 ms, RSP 2–8.5 ms at 400–700 quads.
