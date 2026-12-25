# Worlds in sectors

`k64/world.h` draws a big static scene (a circuit, a city, a level) through baked kgfx sublists.
The CPU only decides which sectors to draw and emits one matrix and CALL per block; the RSP
transforms everything and generates the RDP commands. Nothing is converted at run time.

## Baking

```sh
k64bake.py world scene.glb scene.k64w --cell 50 --eye 2 --eye-mat Road \
    --mat-fmt default=ci8,Ground=ci8+split,Road=ci8+split
```

The baker (`tools/k64world.py`) puts each triangle in a cell of an XZ grid by its centroid. A
non-empty cell is a sector with a bounding box and one sublist per material.

| Option | Meaning |
|---|---|
| `--cell` | Sector side in scene units (0 = about 12 per side) |
| `--mat-fmt` | Format per material, as in `model --materials`; `+split` tiles big textures ([Models](MODELS.md)) |
| `--eye` | PVS: camera height over the surfaces |
| `--eye-mat` | PVS: materials the camera moves over (default all) |
| `--samples` | PVS: eye and target samples per sector |
| `--no-pvs` | No visibility table: only frustum culling |
| `--draw-pvs` | Also a visibility row per draw (sector x draw bit matrix, `k64_world_lm_t.off_dpvs`); `k64_world_draw` skips the draws the eye sector cannot see. Makes a K6W2 blob (no lightmap pages without `--lightmap`). Slow bake (rays per draw), cached next to the output |
| `--draw-box` | Per draw: a box and, when its triangles all face one way, that facing; `k64_world_draw` skips draws outside the frustum or facing away |
| `--draw-split` | With `--draw-box`: cut the draws of each sector by triangle centroid into an XZ grid of this side (smaller boxes, more draws) |
| `--flip` | Reverse the winding |

Vertices snap to one global power-of-two lattice and are stored relative to their sector, so a
vertex shared by two sectors lands on the same world point and the sectors do not crack apart.
A triangle must be small against the 16-bit range of its sector; the baker stops if one is not.

## Visibility

Sector A sees sector B when a segment from a sample eye over A reaches a sample point of B with
no triangle in between. Pairs of neighbouring sectors always see each other, and the final
table grows by one ring of neighbours to cover what the samples miss.

Sampling is an approximation. Something small seen through a small gap can still be missed, so
raise `--samples` if a scene pops. `--eye-mat` matters a lot on terrain: with eyes on the hill
tops nearly everything sees everything. Keep the camera over those materials at run time, since
elsewhere the table only holds what can see that place.

## Run time

```c
k64_world_t w;
k64_world_load(&w, blob);                        // blob in RAM, 16-byte aligned
k64_world_view(&w, &viewproj, eye);              // once per frame: PVS + frustum
k64_world_draw(&w, &list);                       // reserve K64_WORLD_LIST_WORDS(&w) words
```

The draw table is sorted by material, so each material loads its texture once per frame.
`w.use_pvs = false` turns the table off. `sector`, `npvs`, `nvisible`, `ndrawn` and `nloads`
report the last frame. After `k64_kgfx_wait`, call `k64_ui_begin` (or forget the RDP state yourself)
before drawing 2D.

A world too big for bank 0 goes in `ROM_FILES` and is copied to the heap with `k64_pi_read`,
as demo 82 does.

## Measurements

Demo 82, 18788 triangles, 144 sectors of 50 units, 899 KB, kestrel64:

- The table holds 76 sectors per sector on average (93 along the lap, where the road is).
- On screen along the lap: 29 sectors with the table, 33 with frustum culling only.
- At 24 points of the lap the two images are identical, pixel for pixel.
- 3D time 12 to 25 ms per frame (360 to 450 draws, 50 to 80 texture loads).

The grid is coarse for this scene, so the table saves little here; most of the saving comes
from the frustum test. It pays off more with walls and buildings than with rolling terrain.

Without a draw PVS the draw pass tests the sector of every draw each frame. It reads them from a packed u16 table built on
the first draw (2 bytes per draw of heap), not from the 8-byte records. Engine `city` (about 1750 draws, 8 KB data cache,
kestrel64 with KESTREL_CACHECOST=1): 180 k -> 150 k data misses in `k64_world_draw` over 120 fields, frame CPU 7.66 -> 7.29 ms.
