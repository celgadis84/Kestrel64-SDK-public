# Raycaster (`k64/raycast.h`)

Grid maps drawn as screen columns: the "2.5D" first-person view of the early 90s. Demo 84.

## Split of work

| Who | What |
|-----|------|
| CPU | one ray per screen column (DDA over the grid), wall distance, texture column, shade; billboards projected and clipped per column against the walls' depth; one 16-byte record per column |
| RSP (`krc`) | records → RDP commands: PRIM_COLOR when the shade changes, TEX_IMAGE + SYNC_LOAD + LOAD_BLOCK when the texture column changes (neighbouring columns share loads), one TEXRECT_FLIP per column |
| RDP | draws the columns: point sampled, 1-cycle, texel × PRIM, alpha compare (transparent billboard texels) |

The CPU writes only the frame state once (a few dozen words: modes, palette load, tiles, the
floor / ceiling fill bands). It never writes per-column RDP commands.

`krc` is a standalone microcode (496 bytes of IMEM); the RSP runs it between other tasks
(`k64_rc_end` loads it if another one is resident).

## Art

One CI8 atlas with a shared 256-entry palette. Each atlas row is one texture column (64 texels,
top to bottom): the textures are stored transposed and stacked. A column is then a single
contiguous 64-byte line, loaded with one LOAD_BLOCK into TMEM, and TEXRECT_FLIP walks it down
the screen (S follows y). Wall texture `i` owns rows `i * tex_w ..`; a billboard frame is any
run of rows. Bake it offline: transpose the PNG in the asset script, `k64bake ... :ci8` (demo 84
`make_assets.py`). Palette entries with alpha 0 are transparent.

## Use

```c
static k64_rc_col_t recs[1024] K64_ALIGN(16);
static u64 list[8192] K64_ALIGN(16);
static float depth[320];
k64_rc_init(&rc, &map, &art, recs, 1024, list, 8192, depth, 0, 0, 320, 240);
k64_rc_colors(&rc, ceil_far, ceil_near, floor_far, floor_near, fog_cells);
// per frame, after k64_rdp_attach:
k64_rc_begin(&rc, &cam);          // frame state + floor / ceiling (bands or planes) + walls
k64_rc_sprites(&rc, spr, n);      // billboards (sorted far to near inside)
k64_rc_end(&rc);                  // krc expands the records, the list goes to the RDP
```

Sprite `flags`: `K64_RC_BRIGHT` skips distance shading (fire, magic), `K64_RC_FLIP` mirrors it
(side-view sprites facing their motion). `k64_rc_overlay(rc, x, y, w, h, first, cols, shade)`
adds a screen-space image with no depth test (first-person weapon, HUD; one atlas row over a
wide rectangle is a solid bar), drawn after everything added before it. Demo 85 is a small game
on all of this.

`rc.colw = 2` casts one ray per two pixels (half the CPU work, wider columns). `rc.pal[16]`
holds the shade colours (indices 0-7 by distance, 8-15 the same for y-facing walls); the
default darkens to black at `fog` cells. `k64_rc_trace` casts a single ray (collision, line of
sight, AI).

## Doors

A cell `K64_RC_DOOR | k` is a door (or any thin wall) with texture `k - 1`, standing in the
middle of its cell: on the plane x = cell + 0.5 with `K64_RC_DOOR_X`, else y = cell + 0.5.
`map.open[]` (one byte per cell, NULL = all shut) slides it sideways: 0 shut .. 255 open; the
texture moves with the leaf and the ray goes on through the open part, so what lies behind is
drawn. `map.jamb` (texture + 1, 0 = none) is drawn on the walls beside a door, facing into its
cell. `k64_rc_free(map, x, y)` says whether a body can stand in a cell (empty, or a door open
>= 224) and `k64_rc_trace` stops at the shut part, so collision and line of sight follow the
doors. The game animates `open[]` (demo 85: doors open when the player or an enemy comes
near and do not close on anyone).

## Sky

`map.sky[]` (one byte per cell, 0/1) marks the cells open to the sky; `rc.sky_first` /
`rc.sky_cols` give a panorama in the atlas (`sky_cols` rows from `sky_first`, covering 360°,
angle increasing to the right; any height, it is stretched from the top of the view to the
horizon). Over a run of sky cells along a ray the column shows the panorama instead of the
ceiling band, from the screen row of the run's start down to the row of its end; a run that
reaches a wall goes down to the horizon and the wall covers the rest. Neighbouring columns with
the same panorama row and span share one record; the sky records go before the walls'. The
panorama row is stepped per boundary (one rotation per row, no atan per column). Off with
`sky_cols = 0` or `sky = NULL`; the cast is specialised so a map without sky pays nothing per
step.

## Numbers (320 × 240, kestrel64)

Demo 84: CPU cast of 320 columns ~1.9-2.2 ms with the door row in view; billboards + krc + wait
~0.3 ms; 320 records, 1400-1600 list words. Demo 85: cast 1.8-2.4 ms in the tomb, 3.2-3.8 ms in
the sky arena (long rays + sky runs; ~0.4 ms of it is the sky), 600-750 records. 60 fps.

## Textured floor / ceiling

`rc.floor_plane` / `rc.ceil_plane` (`k64/plane.h`, 32 plane texels per map cell) replace the
gradient bands. Each is a perspective floor view of the plane from the camera (height `eyez`
for the floor, `1 - eyez` for the ceiling; the ceiling is the floor view mirrored about the
horizon), depth-cued with the walls' shade colours (`K64_PLANE_CUE`, `rc.pal`, `fog`).

- **Visibility**: the cast marks every cell a ray crosses (`rc.vis`, w × h bytes, allocated on
  the first textured frame). The plane draws only those cells (`k64_plane_view_t.vis`, an OR
  pyramid per LOD level), so floor hidden behind walls costs nothing; the ceiling also skips
  sky cells (the sky stays on top of them).
- **Order**: cast → planes → preamble (the RDP state and the bands of a missing plane) →
  sprites → `k64_rc_end`. Both planes are drawn `K64_PLANE_ASYNC`: the ceiling's CPU walk runs
  while the RSP draws the floor, and the billboards while it draws the ceiling; `k64_rc_end`
  waits and then queues the preamble and the krc list. So no other RDP / RSP use between
  `k64_rc_begin` and `k64_rc_end` while planes are set.

Demo 85: floor and ceiling built from the level map by `make_planes.py` (sand, mosaics, flags;
starry night-blue ceilings, cedar beams), `k64plane.py --lods 3 --over tile`, 270 + 230 KB in
ROM. Cost: ~25 cells and ~90 quadtree nodes per plane; per draw ~30 µs setup, ~460 µs walk,
~400 µs RSP. Before the visibility mask the planes cost ~9 ms each (330 cells mostly behind
walls). Frame CPU (cast + sprites + krc) 5.0 ms average vs 5.9 ms with synchronous planes.

## Not yet

The `K64_RC_WORLD` backend (the same map baked to `k64/world.h` sectors).
