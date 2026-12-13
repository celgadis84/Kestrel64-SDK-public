# Demo 94 — "Ember Run", an original top-down shooter on k2d + the spatial hash. The atlas comes
# from make_assets.py (original, procedural).
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
add_custom_command(OUTPUT ${gen}/atlas.png
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py VERBATIM)
add_custom_target(94_topdown_gen DEPENDS ${gen}/atlas.png)
k64_add_rom(NAME 94_topdown SOURCES main.c TITLE "K64 94 TOPDOWN"
  TEXTURES t_atlas=${gen}/atlas.png:ci4)
add_dependencies(94_topdown.elf 94_topdown_gen)
