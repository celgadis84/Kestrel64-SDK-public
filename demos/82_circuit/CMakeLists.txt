# Demo 82 — sectorised world with baked visibility (k64/world.h), big textures cut in tiles
# (+split) and menus / HUD (k64/ui.h). Every asset comes from make_world.py (original, procedural).
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(gen_out ${gen}/circuit.glb ${gen}/panel.png ${gen}/needle.png)
add_custom_command(OUTPUT ${gen_out}
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/make_world.py ${gen}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_world.py VERBATIM)
set(world ${gen}/circuit.k64w)
add_custom_command(OUTPUT ${world}
  COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64bake.py world ${gen}/circuit.glb ${world} --cell 50 --eye 2 --samples 10 --eye-mat Road
          --mat-fmt default=ci8,Ground=ci8+split,Road=ci8+split
  DEPENDS ${gen}/circuit.glb ${K64_SDK_DIR}/tools/k64bake.py ${K64_SDK_DIR}/tools/k64world.py ${K64_SDK_DIR}/tools/k64model.py VERBATIM)
add_custom_target(82_circuit_gen DEPENDS ${gen_out} ${world})
k64_add_rom(NAME 82_circuit SOURCES main.c TITLE "K64 82 CIRCUIT"
  TEXTURES t_panel=${gen}/panel.png:rgba16
           t_needle=${gen}/needle.png:rgba16
  FONTS "lato12=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 12"
  ROM_FILES circuit=${world})
add_dependencies(82_circuit.elf 82_circuit_gen)
