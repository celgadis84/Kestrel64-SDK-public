# Demo 84 — raycaster (k64/raycast.h + krc microcode): grid map as screen columns, billboards.
# The atlas comes from make_assets.py (original, procedural): textures transposed and stacked.
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
add_custom_command(OUTPUT ${gen}/atlas.png
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py VERBATIM)
add_custom_target(84_raycast_gen DEPENDS ${gen}/atlas.png)
k64_add_rom(NAME 84_raycast SOURCES main.c TITLE "K64 84 RAYCAST"
  TEXTURES t_atlas=${gen}/atlas.png:ci8)
add_dependencies(84_raycast.elf 84_raycast_gen)
