# Split-screen (`k64/split.h`)

Layouts for 1-4 local players on one framebuffer. Each view gets its own rectangle, viewport
(NDC -> rectangle, s13.2) and RDP scissor; the kgfx guard band lets triangles spill past the
rectangle and the scissor cuts them. Rectangles are pixels, x1/y1 exclusive, never overlap, and
the views plus the free panel tile the whole screen (checked by demo 102's self-test).

| Mode | Views | Layout | Panel |
|---|---|---|---|
| `K64_SPLIT_1` | 1 | full screen | — |
| `K64_SPLIT_2H` | 2 | top / bottom | — |
| `K64_SPLIT_2V` | 2 | left / right | — |
| `K64_SPLIT_3GRID` | 3 | 2x2 grid, players 1-3 | bottom-right quarter (map, scores...) |
| `K64_SPLIT_3TOP` | 3 | player 1 on the top half, 2 and 3 share the bottom | — |
| `K64_SPLIT_3LEFT` | 3 | player 1 on the left half, 2 and 3 stacked on the right | — |
| `K64_SPLIT_4` | 4 | 2x2 grid | — |

API: `k64_split_views(mode)`, `k64_split_name(mode)`, `k64_split_rect(mode, i, W, H, &r)`
(i == views returns the free panel, false when the layout has none), `k64_split_viewport`,
`k64_split_aspect` (feed the projection, a 2H view is twice as wide as tall),
`k64_split_scissor_cmd` / `k64_split_scissor` (raw RDP), `k64_split_scissor_kgfx` (into a kgfx
list), `k64_split_scissor_full`, `k64_split_borders` (1-2 px seams).

## Drawing several views

kgfx keeps one matrix / light / model state per list, so each view is its own list:
build view i -> run -> wait -> next view. The CPU builds view i+1 while... nothing: the matrix
and pose buffers are shared, so the views run back to back (demo 102: RSP time adds up, CPU
work per view is the culling + list build). Per view: own camera, viewport, projection with
the rect aspect, scissor, depth band clear limited to the rect (gun / HUD layers).

Things that follow one camera must follow the view being drawn: rain / snow
(`k64_weather_follow(w, eye)` re-centres the particle box), lens flare and motion blur are
1P-only in demo 102 (both read the whole-screen depth / previous frame).

## Demo 102 multiplayer

START opens the game setup: mode (SOLO PATROL / DEATHMATCH / HORDE), players 1-4, layout per
player count (2: H/V; 3: GRID/TOP/LEFT), bots (deathmatch), panel (map / scores), autopilot.
A missing pad plays itself. See `demos/102_fps/DESIGN.md`.

Kestrel, quality mode: 1P ~20 fps; 3P grid ~15-19 fps (RSP 22-31 ms); 4P ~11-14 fps (RSP
35-49 ms, ~1900 quads). The RSP is the bound: every view transforms its own share of the world.
