# Baked gameplay levels (.k64l)

Everything a level needs besides its look, cooked offline from the same glTF scene the world
baker (`k64bake.py world`) draws. Nothing is built at load time: the blob carries the collision
grids ready to use and the loader only points the runtime structs at its arrays.

| Piece | Runtime | Notes |
|---|---|---|
| level collision | `k64_colmesh_t` (`k64/col/mesh.h`) | x / z grid prebuilt |
| kinematic bodies | `k64_colkin_t` + local `k64_colmesh_t` | motion: eased ping-pong move + spin |
| paths | `k64_path_t` (`k64/ctl/path.h`) | 2.5D tracks, corner distances baked |
| triggers | `k64_trigger_t` (`k64/col/trigger.h`) | id, may ride a body |
| spawns | `k64_level_spawn_t` | position + yaw |

## Authoring (Blender → glTF)

Object name prefixes (export with custom properties so they arrive as glTF extras):

- `col*` — level collision, world space. With no `col*` object every mesh that is not one of the
  kinds below is collision (`--col-all` forces it).
- `kin_*` — kinematic body. The mesh is baked in the object's own space (origin + yaw; scale and
  tilt go into the vertices). Properties: `move` = [x, y, z] metres, `period` seconds, `spin`
  rad/s, `phase` 0..1.
- `path_*` — chain of loose edges (a curve converted to mesh). Starts at the end with the
  smallest x (`reverse` = 1 flips it); property `round` = corner blend distance (default 1 m).
- `trig_*` — trigger box around its mesh, property `id`. Parented to a `kin_*` it rides it.
- `spawn_*` — empty: position and yaw.

Triangles are one-sided: counter-clockwise seen from the solid side (glTF winding).

## Baking

```sh
python tools/k64level.py level.glb level.k64l [--cell 4] [--col-all]
```

The grid follows `k64_colmesh_build`'s layout exactly (float32 cell math); each triangle goes in
the cells of its box grown by 1 mm, so queries stay conservative. Limits: 65535 triangles /
vertices / cell references per mesh (raise `--cell` if the references overflow).

## Run time

```c
void *blob = ...;                                  // 16-byte aligned, kept in RAM (stamps are written)
u32 sz = k64_level_mem_size(blob);
k64_level_t lv;
k64_level_load(&lv, blob, mem, sz);
const k64_path_t *track = k64_level_path(&lv, "path_main");
const k64_level_spawn_t *sp = k64_level_spawn(&lv, "spawn_start");
// per tick, before moving anything:
k64_level_update(&lv, t);                          // places every body (keeps prev for riding)
k64_colmesh_move(&lv.mesh, &mover, delta, was_ground, &res);   // level + bodies
k64_trigger_update_all(lv.trig, lv.ntrig, &mover, on_trigger, user);
```

Bodies follow `pos = base + move * (1 - cos(2 pi (t / period + phase))) / 2`,
`yaw = base_yaw + spin * t`; a game that wants other motions calls `k64_colkin_set` itself
instead of `k64_level_update`. Lookups hash the node name (FNV-1a 32, `k64_level_hash`).
