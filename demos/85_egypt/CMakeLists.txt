# Demo 85 — "Tomb of the Sun King": a small first-person game on the raycaster (k64/raycast.h).
# All art comes from make_assets.py (original, procedural): one transposed CI8 atlas + atlas.h.
# make_planes.py draws the floor and ceiling of the map, baked to k64/plane.h blobs (k64plane.py).
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
add_custom_command(OUTPUT ${gen}/atlas.png ${gen}/atlas.h
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_assets.py VERBATIM)
add_custom_command(OUTPUT ${gen}/floor.png ${gen}/ceil.png
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_planes.py ${CMAKE_CURRENT_SOURCE_DIR}/main.c ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_planes.py ${CMAKE_CURRENT_SOURCE_DIR}/main.c VERBATIM)
foreach(p floor ceil)
  add_custom_command(OUTPUT ${gen}/${p}.k64p
    COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64plane.py ${gen}/${p}.png ${gen}/${p}.k64p --lods 3 --over tile
    DEPENDS ${gen}/${p}.png ${K64_SDK_DIR}/tools/k64plane.py VERBATIM)
endforeach()
add_custom_target(85_egypt_gen DEPENDS ${gen}/atlas.png ${gen}/atlas.h ${gen}/floor.k64p ${gen}/ceil.k64p)
k64_add_rom(NAME 85_egypt SOURCES main.c TITLE "K64 85 EGYPT"
  TEXTURES t_atlas=${gen}/atlas.png:ci8
  ROM_FILES floor_plane=${gen}/floor.k64p ceil_plane=${gen}/ceil.k64p)
add_dependencies(85_egypt.elf 85_egypt_gen)
target_include_directories(85_egypt.elf PRIVATE ${gen})
