# Demo 81 — raster effects (k64/raster.h): line / column scroll, line select, palette split,
# windows, gradients, palette fades, flash sprites. Every image comes from make_assets.py
# (original, procedural).
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(gen_out ${gen}/far.png ${gen}/hills.png ${gen}/floor.png ${gen}/city.png ${gen}/banner.png
            ${gen}/title.png ${gen}/hero.png)
add_custom_command(OUTPUT ${gen_out}
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py VERBATIM)
add_custom_target(81_raster_gen DEPENDS ${gen_out})
k64_add_rom(NAME 81_raster SOURCES main.c TITLE "K64 81 RASTER"
  TEXTURES t_far=${gen}/far.png:ci8
           t_hills=${gen}/hills.png:ci8
           t_floor=${gen}/floor.png:ci8
           t_city=${gen}/city.png:ci8
           t_banner=${gen}/banner.png:ci8
           t_title=${gen}/title.png:ci8
           t_hero=${gen}/hero.png:ci4)
add_dependencies(81_raster.elf 81_raster_gen)
