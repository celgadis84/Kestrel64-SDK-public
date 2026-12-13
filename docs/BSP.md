# BSP levels (`k64/bsp.h`)

Doom-format maps (WAD: VERTEXES, LINEDEFS, SIDEDEFS, SECTORS, SEGS, SSECTORS, NODES, REJECT,
BLOCKMAP, THINGS) baked offline into kgfx sublists and drawn through the RSP, with the map's own
data kept for game code: collision, line of sight, sector heights. Demo 86 walks Freedoom's
MAP01.

Freedoom (BSD licence) is the test data. The WAD is not in the repo: point
`K64_FREEDOOM_WAD` (CMake cache) at a local copy; without it the demo is skipped. Commercial
WADs are the user's own business and never go into a repo or a public video.

## Split of work

| Who | What |
|-----|------|
| baker (`k64bake.py bsp`) | walls per seg (upper / lower / middle pieces, texture pegging, offsets), floors and ceilings per subsector, sector light in the vertex colours; leaves grouped in clusters (node subtrees of about `--cluster-tris` triangles); cluster PVS from REJECT; a second "far" version of every cluster |
| CPU, per frame | eye leaf (node walk) → cluster PVS → frustum → occlusion walk → near / far choice per cluster; one MTX + CALL per visible cluster and material |
| RSP (kgfx) | transforms, clips, lights the baked sublists, makes the RDP commands |
| CPU, game | `k64_bsp_move` (blockmap + segment collision), `k64_bsp_sight`, sector heights |

The CPU never writes per-triangle RDP commands: drawing is the one of `k64/world.h`, where the
clusters are the world's sectors.

## Textures and the far version

Doom walls are mostly 64×128 or 128×128 texels; a CI8 texture must fit 2 KB of TMEM, so the
near version cuts each wall in strips of whole-width rows (`split='rows'` in `k64model`: a
power-of-two tile as wide as the texture with S wrapping, cut only along T). That multiplies
wall triangles by about 9 (MAP01: 4844 → 25 792 triangles).

Far away the strips are wasted, so the blob carries the same clusters a second time with the
textures shrunk until they fit one load (power-of-two, MAT_WRAP), two triangles per wall.
`k64_bsp_view` sends each cluster to one version by the distance from the eye to its box
(`b->lod_dist`, default 640 units).

Flats (64×64) are CI4 with wrap, one load each.

A world holds at most 512 batches (`K64_MODEL_MAT_MAX`) and every strip of a cut texture is one.
When cutting passes that, the baker shrinks the least used cut textures to one load in the near
version too, like the far version (counting every strip of each, so the second try surely fits):
MAP04 22 textures, MAP07 20, MAP09 82; MAP01-03, 05, 06, 08 none.

`--near-budget BYTES` caps the near world for levels whose cut walls would not fit one heap
block: the baker estimates 64 bytes per triangle and shrinks the cut textures that cost the
most triangles (strips per texture × its tiles) to one load until the estimate fits. Demo 87:
MAP10 at 2.2 MB (1 texture, near 1.8 MB), MAP11 and MAP12 at 1.7 MB (53 and 138 textures,
plus the batch limit's own); MAP11 / 12 still lose their far version at load. Cost: those walls
show the far version's downscaled texture up close.

Where the node builder cut a line (or the map runs collinear lines with the same textures and
running U), the segs of one cluster are drawn as one wall: the baker cuts clusters first, then
rebuilds with those chains merged (`--no-merge` keeps every seg; A/B over 24 fixed views: the
same pixels). MAP01: 26 746 → 25 866 triangles. Floors gain nothing from the same treatment:
merging convex leaf polygons keeps the triangle count unless vertices fall on a line, and no
leaf of MAP01 has one.

On the RDP the cost is the triangles' scan lines (rdpframe on a busy view: 16 ms, 13 ms of it
Z-buffered triangles, 58 % per-line cost), so fewer, longer pieces of wall are what pays.

## Sky and masked middles

Sky ceilings are left out of the world; the map's sky texture (Doom's rule: SKY1 / SKY2 / SKY3 by
map number, `--sky` to override) goes into the blob as one CI8 image, and `k64_bsp_sky` draws it
first as a `k64/raster.h` layer: no perspective, scrolled by the yaw so a full turn shows a whole
number of copies at about the scene's speed (k2d on the RSP). The sky is baked 240 rows high (Doom's 128-row texture with its last row replicated), so the layer merges rows into a few long records instead of one load per row below the texture.

Masked middle textures of two-sided lines (grates, fences) are one texture high, hung from the
lower ceiling or (lower unpegged) standing on the higher floor. Their transparent texels are
kept and the material draws with alpha compare; every other wall is made opaque at bake time.

## Doors and lifts

The baker finds the sectors line specials move (Doom's numbers: manual doors move the line's
back sector, the switch and walk-over ones every sector with the tag): a door's ceiling travels
from its floor to 4 under the lowest neighbouring ceiling, a lift's floor down to the lowest
neighbouring floor. Each mover is one more world cluster holding what rides on it: its moving
plane and the neighbours' faces that hang from it (a door's upper walls, a lift's lower walls),
made longer by the travel on the side the neighbour's own floor / ceiling hides. The mover's
own walls are baked over the whole travel and its plane hides what is past it. So a moving
sector costs one matrix per frame: `k64_bsp_view` shifts the cluster by the sector's height
minus the baked one; nothing is rebuilt. A mover cluster is drawn when one of the clusters of
its triangles' leaves is (PVS and occlusion walk).

Heights live in the blob's sectors, so collision and the occlusion walk follow them. The game
side: `k64_bsp_use` (the use key: nearest line ahead, front side), `k64_bsp_cross` (walk-over
lines crossed by a move), `k64_bsp_trigger` (by hand), `k64_bsp_tick` once per tick (open,
wait, close; a door closing on the player opens again). Locked doors (Doom specials 26-28, 32-34, 99, 133-137): the game ORs `K64_BSP_KEY_*` into `b->keys`; without the key `k64_bsp_use` returns false and leaves the key it wanted in `b->locked`. MAP01: 6 doors, 1 lift.

## Navigation

The baker lays a grid of 32-unit cells over the map (`k64_bsp_nav_t` + one byte per cell, before
the world so it stays in the head part): `K64_BSP_NAV_STAND` when a body fits at the cell centre
(opening ≥ 56), `K64_BSP_NAV_E/N/W/S` when it can walk to that neighbour. Walls and impassable
lines cut a step; two-sided lines cut the side that climbs more than 24 or squeezes under 56.
Doors are baked open and lifts join their neighbours; each cell next to a door keeps its kind in
`K64_BSP_NAV_DOOR` (by hand, blue / yellow / red key, remote). MAP01 89x87 cells (7.7 KB),
MAP03 191x158.

Run time: `k64_bsp_flood(b, x, y)` is a breadth-first flood from the cell under (x, y) (ring
queue, no allocation; a step next to a door samples the sectors between the two centres and
refuses a shut door the body cannot open: remote ones, or keyed without the key in `b->keys`).
`k64_bsp_route(b, tx, ty, pts, max)` then gives the way length in cells to any target and its
first `max` waypoints (0: not reached; a thing against a wall takes a reached neighbour, unless
it sits more than a step above it). One flood serves any number of routes: demo 87's bot floods
every 8 tics and scores every key, item and hostile by route length.

## Things

The baker keeps the map's things of one skill (`--skill`, default 4) that it knows a sprite for
(a table of Doom's thing numbers: monsters, items, decorations, hanging gore, corpses) and cuts
each sprite image into bands of rows that fit TMEM as CI8 (index 0 transparent); MAP01: 126
things, 21 kinds, 78 images, 130 bands, 240 KB. Monsters keep their 8 rotations (mirrored lumps
are baked as their own mirrored images), animated things their frames.

`k64_bsp_things` (after `k64_bsp_draw`, same list) draws the things whose leaf's cluster is drawn
this frame, Doom's way: a quad parallel to the view plane per band, `left` / `top` offsets from
the picture, standing on the sector's floor (hanging ones from its ceiling, so both follow
movers) in the sector's light. The CPU writes 4 vertices per band; the RSP transforms them with
one matrix (view-projection around the eye) and alpha compare cuts the shapes, the Z buffer puts
them behind or in front of the walls. List words: K64_BSP_THINGS_WORDS (in K64_BSP_LIST_WORDS).

**Z rectangles.** Under a yaw-only camera with square pixels each band is a screen rectangle at
one depth, so `k64_bsp_things_rects(b, &vp)` (once, after loading; `vp` = the list's viewport)
draws every band as one `PARTICLES` block instead of two Z triangles: centre through the same
matrix, radius from 1/w, one `TEXTURE_RECTANGLE` with `PRIM_DEPTH` (`K64_OM_Z_SOURCE_PRIM`),
the sector light as `PRIM_COLOR` (`K64_CC_TEX_PRIM`), the band's `K64_PART_K` width (any texel
width) and its height through the block's y scale. No triangle setup, and each line is paid once
instead of twice. Same pixels up to sub-texel sampling at the edges. It needs blobs without
mirrored views (rectangles cannot flip; the baker bakes mirrored images); otherwise, and for
`k64_bsp_overlay`, triangles. Demo 87 MAP05, worst view: RDP estimate 27.2 -> 24.1 ms (things
186 Z triangles -> 93 rectangles).

### Actors and screen overlays

A game that moves its own things bakes them as **actor kinds**: `k64bake.py bsp ... --actors
FILE [--actors-h gen/actors.h]`, one line per kind `NAME SPRITE FRAMES ROT [TYPES,...]` (e.g.
`imp TROO ABCDEFGHIJKLM 8 3001`). These kinds come first in the kind table, in the file's
order; the header gets `K64_ACT_<NAME>` for each. Map things whose type is listed are left
out of the static things: they stay in `b->things` for the game to spawn. Frames a sprite has
only as rotation 0 (death frames) are drawn the same from every side.

`k64_bsp_things(b, l, yaw, tic, actors, n)` then also draws `n` `k64_bsp_actor_t` (x, y, z
of the feet, angle in degrees, kind, frame, `K64_BSP_BRIGHT` for full light, or a hidden
static thing via `K64_BSP_HIDDEN` in its flags): the leaf under each actor is looked up and
skipped unless its cluster is drawn. Actors share the quad buffers with the static things:
`k64_bsp_reserve(b, n)` sizes them for `n` actors of the largest image (after load; draws
past the end are dropped, never overrun).

`k64_bsp_overlay(b, l, kind, frame, x, y, w, h, shade)` draws one image of a kind in screen
space (after `k64_bsp_things`): the picture's `left` / `top` offsets put on (x, y) in a w x h
space stretched to the viewport, no Z test. Doom's weapon placement is `x = 1, y = 32 (+ bob),
w = 320, h = 200` (the 320x200 picture space stretched to 240 lines, as Doom's own aspect).

### Sounds from the WAD

`tools/k64wadsnd.py WAD OUT [--h HEADER] NAME=LUMP...` turns DMX sound lumps (`DS*`: u8 at
their own rate) into one ROM blob for the RSP mixer (`k64/audio.h`): `'K64S'`, u32 count, then
per sound {u32 offset, u32 samples, u32 rate, u32 0}, then each sound as big-endian s16 with a
guard sample, 16-byte aligned. The header gets `K64_SND_<NAME>` and `K64_SND_COUNT`. Read it
into RDRAM once (`k64_pi_read` + `k64_dcache_writeback`) and play with `k64_voice_play(v,
blob + off, samples, K64_NO_LOOP, k64_mixer_step(rate, k64_audio_rate()), l, r)`. Demo 87
bakes 22 Freedoom sounds (787 KB) and pans them by the player's right vector.

## Light changes and animated textures

Sectors with Doom's light specials (1 random flicker, 2 / 3 / 4 / 12 / 13 strobes, 8 glow,
17 fire) that do not move get a cluster of their own each, like a mover: their floors, ceilings
and walls sit in one group of sublists per version. The baker stores the light curve and per
sector its levels (lowest = darkest neighbour, as Doom does). At load the runtime finds that
cluster's vertices (the VTX commands of its sublists) and, by colour, which light offset each
wall vertex was lit with (-16 / 0 / +16 by direction). `k64_bsp_tick` runs Doom's light thinkers
and, when a level changes, rewrites the colours of those vertices (and writes them back): no
work for the RSP or the RDP, and the sector's things follow its new light. MAP01: 17 sectors.

Animated flats and walls (Doom's ANIMS table: water, nukage, lava, slime, falls, fire walls...)
are baked frame by frame for every material that shows one, laid out as that material holds its
texture (same tile of a cut texture, same downscale in the far version). At load each frame
becomes a material RDP block (`k64_world_mat_build`); `k64_bsp_tick` swaps blocks every 8 tics
(`k64_world_mat_use`), so the sublists stay as they are. MAP01: 8 materials (FWATER, WFALL).

## Occlusion

REJECT is a sector-to-sector table and the clusters are coarse: on MAP01 it lets 56 of 120
clusters through on average, most of them behind walls. `k64_bsp_view` therefore also does
Doom's own walk: front to back through the node tree, closing screen columns (256 of them) behind
every solid seg it meets (one-sided line, or an opening that is shut: door down, lift up), and
skipping a subtree when every column its node box covers is closed. A cluster draws only if the
walk reached one of its leaves. It assumes a level camera (no pitch / roll); set
`b->occlude = false` for anything else.

Checked in ROM: rendering every frame with and without occlusion gives 0 differing pixels over
1856 frames of the demo's walk.

## Use

```c
k64_heap_init_default(k64_mem_largest_free(K64_ZONE_HEAP));  // the blob is ~2 MB
void *blob = k64_memalign(16, size);
k64_pi_read(blob, rom_addr, size);
k64_bsp_t b;
if (!k64_bsp_load(&b, blob)) k64_panic("bad level");

// per frame (world coordinates: world (x, y, z) = map (x, height, -y))
k64_raster_begin(&rs);
if (k64_bsp_sky(&b, &rs, yaw, hfov, 320, 0, 240)) k64_raster_flush(&rs);
k64_bsp_view(&b, &viewproj, eye);
k64_bsp_draw(&b, &list);                  // needs K64_BSP_LIST_WORDS(&b) free words
k64_bsp_things(&b, &list, yaw, tic, actors, n);      // sprites; k64_tex_tmem_forget() after the wait

// walking, map coordinates (feet at pos.z)
k64_bsp_contact_t hit;
k64_bsp_move(&b, &pos, dx, dy, &(k64_bsp_body_t){ 16, 56, 24 }, &hit);
// gravity: fall to hit.floor
k64_bsp_cross(&b, old_x, old_y, pos.x, pos.y);   // walk-over specials
if (use_pressed) k64_bsp_use(&b, pos.x, pos.y, yaw, 64.f);
k64_bsp_tick(&b, pos.x, pos.y);           // doors, lifts, lights, animated textures
```

Bake: `k64bake.py bsp WAD MAP01 out.k64b [--no-lod] [--cluster-tris N] [--no-merge] [--near-budget BYTES]`.

Big levels: `k64_bsp_load_rom(&b, rom_addr, size)` reads the blob straight from ROM into
several heap blocks instead of one (game data, near world, far world, and the sky / lights /
animations / things in chunks of up to 512 KB, cut only at a section or a sprite band), so a
level loads when its parts fit even if no single free block holds it; the far world is left
out when there is no room for it (the near one then draws every cluster). `k64_bsp_free`
gives the blocks back. Demo 87's MAP03 (5.9 MB: near world 3.4 MB, things 1.4 MB, far
0.78 MB) loads in parts next to a 4.1 MB main heap region and the FB / Z / TEX spare zones.

## Numbers (MAP01, kestrel64)

1274 lines, 211 sectors, 698 leaves → 120 clusters, 278 materials near / 77 far, blob 2.0 MB.

| Long corridor view | 3d time (worst over the walk) | RDP estimate |
|---|---|---|
| strips only | ~50 ms | — |
| + far version | 27 ms | 22.2 ms (2277 tris, 63 % line cost) |
| + occlusion | 14 ms | 15.5 ms (1192 tris) |

## Left

- Other movers (raising floors, crushers, stairs); keys for locked doors; switch textures.
