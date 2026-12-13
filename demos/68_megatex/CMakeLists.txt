# Procedural 2048x2048 ground texture + height map (gen_terrain.py), baked as a CI4 megatexture
# (32x32-texel pages, 7 levels) streamed from ROM, the height map resident.
set(out ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(gen ${CMAKE_CURRENT_SOURCE_DIR}/gen_terrain.py)
add_custom_command(OUTPUT ${out}/terrain.png ${out}/height.bin
  COMMAND ${CMAKE_COMMAND} -E make_directory ${out}
  COMMAND ${Python3_EXECUTABLE} ${gen} ${out}/terrain.png ${out}/height.bin
  DEPENDS ${gen} VERBATIM)
k64_add_rom(NAME 68_megatex SOURCES main.c TITLE "K64 68 MEGATEX"
            MEGATEX "ground=${out}/terrain.png:--tile 32 --fmt ci4"
            FILES hmap=${out}/height.bin)
