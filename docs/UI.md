# Menus and HUD

`k64/ui.h` is a small kit on top of the RDP, sprite and font APIs. Everything in it draws with
the RDP, like the rest of the 2D API, so call it after the 3D of the frame has finished.

```c
k64_kgfx_wait();
k64_ui_begin();                                  // the RSP changed the RDP state behind the CPU
k64_ui_bar(8, 8, 96, 6, value, max, 0x60D060FF, 0x20302080);
k64_ui_menu_draw(&menu, &font, 56, 60, 208);
```

## Menus

A menu is an array of `k64_ui_item_t` that the caller owns:

| Kind | Value | Left / right | A |
|---|---|---|---|
| `K64_UI_ACTION` | none | nothing | returns the item's index |
| `K64_UI_TOGGLE` | `*value` 0 or 1 | flips | flips |
| `K64_UI_CHOICE` | `*value` indexes `choices`, `max` = how many | wraps | next |
| `K64_UI_INT` | `*value` in `min..max` by `step` | clamps | adds `step` |

`k64_ui_menu_update` takes the D-pad or the stick, repeats held directions, and returns the
activated action, `K64_UI_BACK` (button B) or `K64_UI_NONE`. `changed` holds the item the last
update edited. With `visible` below the item count the list scrolls and shows marks at the
hidden ends. `k64_ui_repeat` is usable alone for any held-button navigation.

## HUD

- `k64_ui_rect`, `k64_ui_panel`: filled rectangle and panel, RGBA8888 with alpha.
- `k64_ui_panel9`: panel from a texture cut in 9 parts, in the current 2D mode.
- `k64_ui_bar`: horizontal bar with a track.
- `k64_ui_bar_tex`: textured bar (top half of the texture = fill, bottom half = track; caps + tiled
  middle). `k64_ui_icons`: row of textured icons (strip of frames, 0 = full, 1 = empty).
- `k64_ui_panel9_r` / `k64_ui_bar_tex_r` / `k64_ui_icons_r`: the same over a `k64_texrect_t` region of a
  texture, so one skin atlas serves every widget (one texture load while they are consecutive).
- `k64_ui_needle`: sprite rotated around its pivot between two angles, for dials (recorded as a rotated
  sprite record when a `k64_font_target` is open: the RSP turns it).
- `k64_ui_number`: integer aligned at its right edge, so it does not move as digits change.

Demo 82 uses all of them.

### HUD kit: timers, counters, gauges

All of it textured, recorded as SPRITES batches (no CPU-built RDP).

- `k64_ui_time_fmt(buf, size, ms, fmt)`: `K64_UI_TIME_MSS` (`1:05`), `K64_UI_TIME_MSS_CC` (`1:05.43`),
  `K64_UI_TIME_SS_MMM` (`5.430`), no printf. `k64_ui_time_up` / `k64_ui_time_down(total, elapsed)`.
- `k64_ui_digits_t { tex, r, dw, sw }`: a skin strip with frames for `0`-`9`, `:` `.` `-` `/` in that order
  (digit width `dw`, separator width `sw`). `k64_ui_digits(d, x, y, rgba, str)` draws a string (fixed
  width; CI4 grey ramp skins are tinted by `rgba`). `k64_ui_digits_frame` / `_width` give the frame x and
  the string width.
- `k64_ui_counter(d, right_x, y, rgba, value, digits, flags, roll)`: right aligned in `digits` cells,
  `K64_UI_ZEROS` keeps leading zeros, `roll` (0..255) = odometer roll of the last digit with carry to the
  left ones. `k64_ui_timer(d, x, y, rgba, ms, fmt)`.
- `k64_ui_gauge_t { tex, dial, needle, hub, npx, npy, scale, angle0, angle1 }` + `k64_ui_gauge(g, cx, cy,
  value, max)`: dial, needle (rotated sprite record, turned by the RSP; pivot `npx, npy` in needle texels)
  and hub, one batch. `k64_ui_sprite_rot_r` is the generic rotated region sprite.
- `k64_ui_seg_arc_r(tex, r, fw, cx, cy, radius, a0, a1, n, lit, on, off)`: n segments along an arc, the
  first `lit` in colour `on`, the rest `off` (tachometer, boost bar), segments rotated by the RSP.
- Limits: the whole skin of a widget must fit TMEM; rotated batches use bilinear sampling and 1-bit
  alpha edges (bleed the edge colour into the transparent texels of the art).

## Through the RSP

Between `k64_font_target(&list, &buf)` and `k64_font_target(NULL, NULL)` (font.h) the text and
`k64_ui_rect` / `k64_ui_panel` / `k64_ui_bar` / the menu are recorded into the kgfx list instead of
the RDP ring: the CPU packs 16-byte records into `buf`, the RSP makes the rectangles (SPRITES
batches; the rectangles are a flat batch with no texture load, PRIM colour, alpha blended), in
draw order. The textured widgets (`k64_ui_panel9`, `k64_ui_bar_tex`, `k64_ui_icons`) are recorded
the same way as a SPRITES batch of the texture (one load, PRIM tint white, 1-cycle XLU, CLAMP;
the texture must fit TMEM; CI textures set their TLUT mode); the batch scale is uniform, so stretched parts are tiled at 1:1.
Consecutive widgets of the same texture (or `*_r` regions of one atlas) join the open batch: one load.
`k64_ui_needle` and the gauge kit rotate on the RSP too. After the list's wait
call `k64_ui_begin`. A whole HUD then costs one small kgfx list (text + bar + pips: ~0.15-0.19 ms
wall including the RSP run).
