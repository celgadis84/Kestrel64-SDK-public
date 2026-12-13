# Demo 106 — dialogue text box (k64/textbox.h) over a baked dialogue graph (k64/dlg.h,
# `k64bake.py dlg`). The skin and portraits are procedural (make_skin.py, PNGs committed).
k64_add_rom(NAME 106_dialogue SOURCES main.c TITLE "K64 106 DIALOGUE"
  TEXTURES t_skin=assets/skin.png:rgba16
           t_portraits=assets/portraits.png:rgba16
  FONTS "lato14=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 14"
  DIALOGUES dlg_demo=dialogue.json)
