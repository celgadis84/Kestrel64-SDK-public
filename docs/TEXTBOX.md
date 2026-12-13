# Dialogue text box

`k64/textbox.h` is a generic RPG-style dialogue box. `k64/dlg.h` + `tools/k64dlg.py` bake a
dialogue graph (nodes, choices, flags) into a blob the box plays. Demo: `demos/106_dialogue`.

Everything is textured: the skin is ONE atlas texture (fits TMEM, e.g. RGBA16 64x32) cut into
widgets (`k64_ui_panel9_r`, `k64_ui_icons_r`). There are no flat rectangles. The box records into
a kgfx list through `k64_font_target`, so the RSP draws it: skin widgets first, then all the text as
one font batch.

## Use

```c
k64_textbox_init(&tb, &cfg);                 // cfg: font, skin, rectangle, colours, speed
k64_textbox_set_speaker(&tb, "Mara");        // optional tab
k64_textbox_set_portrait(&tb, &tex, &rect);  // optional portrait (sub-rect of a texture)
k64_textbox_open(&tb, "Hello\nWorld");       // or k64_textbox_open_node(&tb, &dlg, node)
// every frame:
st = k64_textbox_update(&tb, pad->pressed, pad->held);   // TYPING / WAIT / CHOICE / DONE
// between k64_kgfx_begin and k64_kgfx_end, with k64_font_target(&list, &textbuf) set:
k64_textbox_draw(&tb);
int picked = k64_textbox_choice(&tb);        // when DONE (-1 = no choices)
```

Behaviour: typewriter (`speed` in 1/16 characters per update); A pressed completes the page; A held
fast-forwards (x4) once A has been released since the page began; in WAIT a blinking arrow shows
and A turns the page or ends; on the last page the choices appear (up/down with `k64_ui_repeat`,
A picks). Word wrap and paging are computed once at open (max 48 lines, 24 pages, 6 choices).

Markup in the text: `\n` new line, `\f` new page, bytes `\x01`..`\x08` select font palette entries
0..7 (`k64_font_set_palette`; `\x01` = back to the base colour). The colour carries across wrapped lines.

## Skin atlas

`k64_textbox_skin_t`: `tex`, `panel` + `corner` (box, 9-slice), `tab` + `tab_corner` (speaker tab),
`arrow`, `cursor` (single frames). Edges and centre tile at 1:1, so draw them seam-free (period of
the fill pattern dividing the tile). Demo atlas layout: panel (0,0,40,32) corner 8, tab (40,0,24,16),
arrow (40,16,8,8), cursor (48,16,8,8); `demos/106_dialogue/make_skin.py` generates it.

## Baked dialogue

```json
{ "start": "intro",
  "nodes": [ { "id": "intro", "speaker": "Mara", "portrait": "mara",
               "text": ["page 1", "page 2"], "next": "ask", "flag": "met" },
             { "id": "ask", "speaker": "Tom", "text": "Help me?",
               "choices": [ { "text": "Yes", "next": "yes", "flag": "helped" },
                            { "text": "No",  "next": "no" } ] } ] }
```

`text` is a string or a list of pages. `flag` is set when the node (or choice) is taken (max 64
flags). An optional top-level `"flags": ["a", "b"]` list pre-declares flag names so they get the first indices (a game can number its own state by it). The baker rejects duplicate ids, hash collisions, unknown targets.

Blob `K6D1`, big endian: header, sorted FNV-1a id table, nodes (20 B), choices (8 B), flag names,
string pool. `k64_dlg_load` and `k64_dlg_node` are pure pointer setup (binary search by hash).
Walk: `k64_dlg_node(&d, "id")`, `k64_dlg_node_at`, `k64_dlg_index`, `k64_dlg_follow(d, n, picked)`,
`k64_dlg_apply(d, n, picked, &flags)`, `k64_dlg_flag_get/set/index`.

CMake: `k64_add_rom(... DIALOGUES name=dialogue.json)` bakes to `.k64d`, exposed as `extern u8 name[]`.
CLI: `k64bake.py dlg dialogue.json out.k64d`.

## Page cache and cost

When a page begins (`open`, page turn) the box records the skin, portrait, speaker and the whole
page text into a sublist it owns (`K64_TB_CACHE_BYTES`, pages up to `K64_TB_MAX_PAGE_CHARS`
characters, one-sheet fonts; otherwise it draws the long way). The text goes in two batches, shadows
and glyphs, in typing order, so a frame only sets their record count (`cum[]` maps typed characters
to records) and CALLs the sublist. The arrow and the cursor stay dynamic; the choice list (panel +
all choice texts, `K64_TB_CHOICE_CACHE_BYTES`) is a second cached sublist built when the choices appear,
with the selected row's colour in palette slot 1 of the glyph batch: moving the cursor only rewrites the
palette index of the records of two rows. The list sits above the box, or below it when the box is at
the top of the screen (no room above). Page
begin does the layout work once: call `open`/`update` with the RSP idle and outside a
`k64_font_target` pair. Font palette code n selects slot n-1 (`k64_font_set_palette`).

Demo 106, kestrel64, 3 lines, portrait + tab, 391 frames open: CPU record avg 67 us, max 293 us (the
choice frames, which draw their list directly); record + RSP/RDP run avg 360 us, max 786 us. Before
the cache: 480 / 859 us and 767 / 1343 us. The demo autopilot prints `[106] dialogue PASS`.

## Glyph-index strings (baked text)

Text baked offline (k64dlg / engine i18n) is stored as `u16` glyph indices of the font that draws it
(`K64_TOK_*` in `k64/font.h`: colour n, space, break, page, newline, end): no UTF-8 decoding and no
glyph lookup at run time; layout and page cache work on the indices directly. The page cache is per
font sheet (CJK fonts with several sheets get it too). UTF-8 strings still work (decoded as before).
Frame cpu of the engine rpg template: walking 360 us / talking 357 us, textbox update avg 4 us.
