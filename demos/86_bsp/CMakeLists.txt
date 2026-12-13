# Demo 86 — BSP level from a Doom-format map (k64/bsp.h): Freedoom's MAP01, baked offline by
# `k64bake.py bsp`. Freedoom is BSD-licensed but stays out of the repo: tools/get_freedoom.sh
# downloads it, or point K64_FREEDOOM_WAD at a freedoom2.wad. Without it the demo is skipped.
set(K64_FREEDOOM_WAD "${K64_SDK_DIR}/../_ext/freedoom/freedoom-0.13.0/freedoom2.wad" CACHE FILEPATH "freedoom2.wad for demo 86")
if(NOT EXISTS "${K64_FREEDOOM_WAD}")
  message(STATUS "86_bsp: no ${K64_FREEDOOM_WAD} (tools/get_freedoom.sh): skipped")
  return()
endif()
set(level ${CMAKE_CURRENT_BINARY_DIR}/gen/map01.k64b)
add_custom_command(OUTPUT ${level}
  COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64bake.py bsp ${K64_FREEDOOM_WAD} MAP01 ${level}
  DEPENDS ${K64_FREEDOOM_WAD} ${K64_SDK_DIR}/tools/k64bake.py ${K64_SDK_DIR}/tools/k64bsp.py
          ${K64_SDK_DIR}/tools/k64world.py ${K64_SDK_DIR}/tools/k64model.py VERBATIM)
add_custom_target(86_bsp_gen DEPENDS ${level})
k64_add_rom(NAME 86_bsp SOURCES main.c TITLE "K64 86 BSP"
  FONTS "lato12=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 12"
  ROM_FILES level=${level})
add_dependencies(86_bsp.elf 86_bsp_gen)
