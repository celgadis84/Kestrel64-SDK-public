# Demo 110 — lightmaps: a baked room drawn in two RDP cycles (base CI4 x lightmap CI4) next to the
# same room in one cycle without lightmap. Assets are procedural (make_room.py), see docs/LIGHTMAPS.md.
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(gen_out ${gen}/room.glb)
add_custom_command(OUTPUT ${gen_out}
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_room.py ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_room.py VERBATIM)
set(world_lm ${gen}/room_lm.k64w)
set(world_flat ${gen}/room_flat.k64w)
set(bake_deps ${gen}/room.glb ${K64_SDK_DIR}/tools/k64bake.py ${K64_SDK_DIR}/tools/k64world.py ${K64_SDK_DIR}/tools/k64model.py)
add_custom_command(OUTPUT ${world_lm}
  COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64bake.py world ${gen}/room.glb ${world_lm} --cell 6 --samples 1
          --mat-fmt default=ci4 --lm-glb
  DEPENDS ${bake_deps} ${K64_SDK_DIR}/tools/k64lightmap.py VERBATIM)
add_custom_command(OUTPUT ${world_flat}
  COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64bake.py world ${gen}/room.glb ${world_flat} --cell 6 --samples 1
          --mat-fmt default=ci4
  DEPENDS ${bake_deps} VERBATIM)
add_custom_target(110_lightmap_gen DEPENDS ${gen_out} ${world_lm} ${world_flat})
k64_add_rom(NAME 110_lightmap SOURCES main.c TITLE "K64 110 LIGHTMAP"
  ROM_FILES room_lm=${world_lm} room_flat=${world_flat})
add_dependencies(110_lightmap.elf 110_lightmap_gen)
