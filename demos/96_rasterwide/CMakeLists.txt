# Demo 96 — wide raster layers (k64/raster.h k64_raster_layer_wide): 2048 and 1600 texel CI8 layers
# baked as vertical strips (`k64bake.py tex --strips`), scrolled across the strip boundaries and
# checked pixel by pixel against the strip data. Images from make_assets.py (original, procedural).
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
add_custom_command(OUTPUT ${gen}/wide2048.png ${gen}/wide1600.png
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py VERBATIM)
add_custom_target(96_rasterwide_gen DEPENDS ${gen}/wide2048.png ${gen}/wide1600.png)
k64_add_rom(NAME 96_rasterwide SOURCES main.c TITLE "K64 96 RASTERWIDE"
  TEXTURES t_w2048=${gen}/wide2048.png:ci8+strips512
           t_w1600=${gen}/wide1600.png:ci8+strips1024)
add_dependencies(96_rasterwide.elf 96_rasterwide_gen)
