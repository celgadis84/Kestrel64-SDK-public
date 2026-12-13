set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${gen})
set(side_w ${gen}/side_w.k64w)
set(side_l ${gen}/side_l.k64l)
# level.glb (everything) and render.glb (static geometry only) come from art/make_level.py
# (Blender): the build only bakes them. The world baker draws every triangle mesh it finds, so it
# gets render.glb; the gameplay baker reads level.glb (collision, bodies, paths, triggers, spawns).
add_custom_command(OUTPUT ${side_w}
  COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64bake.py world ${CMAKE_CURRENT_SOURCE_DIR}/render.glb ${side_w}
          --cell 10 --eye 1.6 --samples 8
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/render.glb ${K64_SDK_DIR}/tools/k64bake.py ${K64_SDK_DIR}/tools/k64world.py
  VERBATIM)
add_custom_command(OUTPUT ${side_l}
  COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64level.py ${CMAKE_CURRENT_SOURCE_DIR}/level.glb ${side_l}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/level.glb ${K64_SDK_DIR}/tools/k64level.py
  VERBATIM)
add_custom_target(89_side25_gen DEPENDS ${side_w} ${side_l})

k64_add_rom(NAME 89_side25 SOURCES main.c TITLE "K64 89 SIDE25"
  ROM_FILES side_w=${side_w} side_l=${side_l})
add_dependencies(89_side25.elf 89_side25_gen)
