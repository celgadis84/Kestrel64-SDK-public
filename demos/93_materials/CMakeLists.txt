# Demo 93 — engine material layer (k64/material.h): materials.json is baked by tools/k64mat.py into
# a record blob (embedded as `mats`) and a header with the material / texture ids.
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
add_custom_command(OUTPUT ${gen}/mats.k64mat ${gen}/mats.h
  COMMAND ${CMAKE_COMMAND} -E make_directory ${gen}
  COMMAND ${K64_PYTHON} ${CMAKE_SOURCE_DIR}/tools/k64mat.py ${CMAKE_CURRENT_SOURCE_DIR}/materials.json
          ${gen}/mats.k64mat --header ${gen}/mats.h
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/materials.json ${CMAKE_SOURCE_DIR}/tools/k64mat.py VERBATIM)
add_custom_target(93_materials_gen DEPENDS ${gen}/mats.k64mat ${gen}/mats.h)
k64_add_rom(NAME 93_materials SOURCES main.c TITLE "K64 93 MATERIALS"
  FILES mats=${gen}/mats.k64mat)
add_dependencies(93_materials.elf 93_materials_gen)
target_include_directories(93_materials.elf PRIVATE ${gen})
