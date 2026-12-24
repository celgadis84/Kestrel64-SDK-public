# Fonts

`k64/font.h` draws proportional, antialiased text with the RDP. Fonts are baked at build
time from TrueType/OpenType files into `.k64f` blobs and kept resident.

## Baking

```cmake
k64_add_rom(NAME game SOURCES main.c
  FONTS "body=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 16 --chars 32-126,161-255"
        "pixel=${K64_SDK_DIR}/assets/fonts/m5x7.ttf:--size 16 --mono")
```

`extern const u8 body[];` then `k64_font_from_blob(&font, body)`. By hand:
`tools/k64bake.py font in.ttf out.k64f --size 16 [--chars 32-126,0x100-0x17F] [--mono]
[--line-gap N] [--preview sheets.png]`.

The baker (`tools/k64font.py`, needs only Pillow):

- rasterizes each glyph with Pillow, crops it to its ink, quantizes to 4-bit alpha (I4);
  a font whose pixels are all 0 or 15 is flagged mono automatically (pixel fonts);
- packs glyphs on 128x64 I4 sheets (4 KB = all of TMEM), ASCII first so plain text
  usually needs a single sheet;
- reads kerning itself from the GPOS `kern` feature (PairPos formats 1 and 2, extension
  lookups) or the legacy `kern` table, since Pillow's basic layout ignores it; pairs are
  stored in quarter pixels;
- uses `?` as the fallback glyph for missing codepoints.

## Format (big-endian)

| offset | field |
|--------|-------|
| 0 | `K6F1`, flags (bit 0 mono), sheet count, glyph count |
| 8 | line height, ascent, kern pair count, fallback glyph |
| 16 | offsets: codepoints (u16, ascending), glyphs, kerning, sheet table |

Glyph = 8 bytes: sheet x/y, w/h, x/y offset from the pen and the line top, advance in
quarter pixels, sheet. Kerning = u32 `left << 20 | right << 8 | s8 adjust`, ascending, then
a u16 per glyph (+1) with the first pair of each left glyph. Sheets are I4 rows of 64 bytes.

## Drawing

- `k64_font_draw / draw_n / printf(font, x, y, rgba, ...)`: (x, y) is the top-left of the
  first line; returns the pen x.
- `k64_font_box(font, x, y, w, align, rgba, s, draw)`: word wrap at spaces (a word wider
  than the box is split), `\n`, left/center/right; returns the height. `draw = false`
  measures only.
- `k64_font_width` measures the first line.
- In strings: UTF-8, `\n`, bytes `\x01..\x08` select palette entries 0..7 (0 = the call's
  color, 1..7 set with `k64_font_set_palette`).
- `k64_font_set_shadow(dx, dy, rgba)` adds a drop shadow (alpha 0 = off).

A call lays the whole string out first (pen in quarter pixels, kerning by binary search in
the left glyph's pair range, ASCII glyphs indexed directly), then per sheet it issues one
TMEM load (skipped by `k64_rdp_load_tex` when that sheet is already resident) and one
textured rectangle per glyph, shadow pass first. Glyphs land on whole pixels.

RDP modes, 1-cycle: color = PRIM, alpha = TEX0 × PRIM alpha.

- Antialiased fonts blend `IN·A + MEM·(1−A)` (framebuffer read). Alpha compare with
  threshold 1 drops the empty texels, so they write nothing.
- Mono fonts use alpha compare only. They do no framebuffer read, which makes them the
  cheap choice for HUD counters.

## Cost (demo 20, kestrel64)

The scene has 377 glyphs: two 16 px and 12 px paragraphs, a title with a shadow, a
centered box and a pixel-font line.

| | |
|---|---|
| CPU to lay out + emit | 1.9 ms (~5 µs/glyph) |
| RDP | 186k GCLK ≈ 3.0 ms |

Kerning was a binary search over all pairs. Indexing it per left glyph cut the CPU time
from 3.2 ms to 1.9 ms.

## Through the RSP

`k64_font_target(&list, &buf)` sends every `k64_font_*` and `k64_text_*` draw to a kgfx list until
`k64_font_target(NULL, NULL)`. The CPU packs 16-byte records and the RSP makes the rectangles, a
SPRITES batch per sheet. Strings drawn in a row with the same modes share a batch and its single
texture load. After the list's `k64_kgfx_wait`, call `k64_rdp_forget`, `k64_rmode_forget` and
`k64_tex_tmem_forget`, then `k64_textbuf_reset` before recording again.

Layout is most of the cost of text (kerning, decoding, line breaks), so moving only the rectangles
saves little. The large gain comes from text that does not change: record it once into a sublist
ending in `k64_kgfx_ret`, keep the buffer, and `k64_kgfx_call` it every frame.

| Demo 20 scene, 377 glyphs | CPU per field | Text done in |
|---|---|---|
| Directly on the RDP ring | 2.0 ms | 2.25 ms |
| Recorded every frame | 1.9 ms | 2.39 ms |
| Recorded once, CALL per frame | 0.02 ms | 0.51 ms |

The times in the last column run from the start of the text to the RDP going idle, so the first
two include the CPU's layout. The image is identical in all three.

### Horizontal scale (anamorphic 16:9)

`k64_font_set_xscale(xs, pivot_x)` makes everything recorded from then on (text, digits, icons, ui.h textured pieces) narrower or wider by `xs` about `pivot_x`
(x' = pivot + (x - pivot) * xs, widths * xs, heights unchanged; `xs = 1` = off). The records of the batch become rotated ones (angle 0, 40 bytes, two triangles made by the
RSP, bilinear): the same emission path as `k64_ui_needle`, nothing drawn by the CPU. A game that draws 3D with the aspect x 4/3 for a 16:9 TV uses 0.75 so its HUD and
text keep their shape. Set it before the draw and back to 1 after; flat rectangles / bars should be drawn at 1. Only under `k64_font_target`.

`k64_font_set_scale(xs, ys, pivot_x, pivot_y)` is the two-axis version (text of another size than the baked one: HUD text widgets with a scale; the engine
pivots at the text origin). Same rotated records, `k64_font_set_xscale` = `ys` 1.

## Fonts shipped

`assets/fonts/`: Lato (SIL OFL 1.1) and m5x7 (Daniel Linssen, free with attribution).
See its README.

## Glyph-index strings

`k64_font_*` also take strings of `u16` glyph indices ending in `K64_TOK_END` (see the token list in
`k64/font.h`). The baker (`k64font.py`) can emit them for known texts so no UTF-8 decode happens at run
time. A font holds up to `K64_FONT_MAX_SHEETS` sheets.
