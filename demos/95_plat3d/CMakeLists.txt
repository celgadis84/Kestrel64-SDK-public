set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${gen})
set(plat_w ${gen}/plat_w.k64w)
set(plat_l ${gen}/plat_l.k64l)
# level.glb (everything) and render.glb (static geometry with baked vertex light) come from
# art/make_level.py (plain python, no Blender): the build only bakes them. The world baker draws
# render.glb; the gameplay baker reads level.glb (collision, bodies, triggers, spawn).
set(plat_python ${K64_PYTHON})
add_custom_command(OUTPUT ${plat_w}
  COMMAND ${plat_python} ${K64_SDK_DIR}/tools/k64bake.py world ${CMAKE_CURRENT_SOURCE_DIR}/render.glb ${plat_w}
          --cell 10 --eye 1.6 --samples 8
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/render.glb ${K64_SDK_DIR}/tools/k64bake.py ${K64_SDK_DIR}/tools/k64world.py
  VERBATIM)
add_custom_command(OUTPUT ${plat_l}
  COMMAND ${plat_python} ${K64_SDK_DIR}/tools/k64level.py ${CMAKE_CURRENT_SOURCE_DIR}/level.glb ${plat_l}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/level.glb ${K64_SDK_DIR}/tools/k64level.py
  VERBATIM)
add_custom_target(95_plat3d_gen DEPENDS ${plat_w} ${plat_l})

k64_add_rom(NAME 95_plat3d SOURCES main.c TITLE "K64 95 PLAT3D"
  ROM_FILES plat_w=${plat_w} plat_l=${plat_l})
add_dependencies(95_plat3d.elf 95_plat3d_gen)
