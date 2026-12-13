# Demo 109 — fighting-game kit (k64/fight.h, docs/FIGHT.md): two CPU fighters, a headless match that
# prints PASS and the microseconds per tick, then matches on screen. Art and move data: art/gen.py
# (demos/common/sprfight.py: procedural, original characters; the files next to it are committed).
set(art ${CMAKE_CURRENT_SOURCE_DIR}/art)
k64_add_rom(NAME 109_fight SOURCES main.c TITLE "K64 109 FIGHT"
  ROM_SHEETS kiro=${art}/kiro.json bront=${art}/bront.json
  SHEETS fx=${art}/fx.json
  FIGHTERS kiro_ft=${art}/kiro_ft.json bront_ft=${art}/bront_ft.json
  TEXTURES l_far=${art}/stage/far.png:ci8
           l_mid=${art}/stage/mid.png:ci8
           l_near=${art}/stage/near.png:ci8
           l_floor=${art}/stage/floor.png:ci8)
