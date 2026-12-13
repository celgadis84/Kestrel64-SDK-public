# Demo 92 — "Dune Dash", an original pseudo-3D road racer on k64/road.h. Every image comes from
# make_assets.py (original, procedural).
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(gen_out ${gen}/scene.png ${gen}/cars.png ${gen}/player.png ${gen}/far.png ${gen}/hills.png)
add_custom_command(OUTPUT ${gen_out}
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py VERBATIM)
add_custom_target(92_scaler_gen DEPENDS ${gen_out})
k64_add_rom(NAME 92_scaler SOURCES main.c TITLE "K64 92 SCALER"
  TEXTURES t_scene=${gen}/scene.png:ci4
           t_cars=${gen}/cars.png:ci4
           t_player=${gen}/player.png:ci8
           t_far=${gen}/far.png:ci8
           t_hills=${gen}/hills.png:ci8)
add_dependencies(92_scaler.elf 92_scaler_gen)
