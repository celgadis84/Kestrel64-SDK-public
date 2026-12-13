# High-res texture pages: a procedural 64x64 image (gen_hq_src.py) baked by `k64bake.py tex --hq`.
set(hq ${CMAKE_CURRENT_BINARY_DIR}/hq)
set(bake ${K64_SDK_DIR}/tools/k64bake.py)
set(bake_deps ${bake} ${K64_SDK_DIR}/tools/k64hq.py)
add_custom_command(OUTPUT ${hq}/src.png
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gen_hq_src.py ${hq}/src.png
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_hq_src.py VERBATIM)
set(hq_files "")
foreach(spec "hq_sub|sub|" "hq_det|detail|" "hq_ci4|ci4regions|" "hq_lum|lum|" "hq_lump|lum|--lum-bits 4 --chroma prim")
  string(REPLACE "|" ";" parts "${spec}")
  list(GET parts 0 name)
  list(GET parts 1 mode)
  list(GET parts 2 opts)
  separate_arguments(optlist UNIX_COMMAND "${opts}")
  add_custom_command(OUTPUT ${hq}/${name}.k64h
    COMMAND ${Python3_EXECUTABLE} ${bake} tex ${hq}/src.png ${hq}/${name}.k64h --hq ${mode} ${optlist}
    DEPENDS ${hq}/src.png ${bake_deps} VERBATIM)
  list(APPEND hq_files ${name}=${hq}/${name}.k64h)
endforeach()
add_custom_command(OUTPUT ${hq}/hq_src.k64t
  COMMAND ${Python3_EXECUTABLE} ${bake} tex ${hq}/src.png ${hq}/hq_src.k64t --format rgba16
  DEPENDS ${hq}/src.png ${bake_deps} VERBATIM)
add_custom_command(OUTPUT ${hq}/hq_half.k64t
  COMMAND ${Python3_EXECUTABLE} ${bake} tex ${hq}/half.png ${hq}/hq_half.k64t --format rgba16
  DEPENDS ${hq}/half.png ${bake_deps} VERBATIM)
add_custom_command(OUTPUT ${hq}/half.png
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gen_hq_src.py ${hq}/half.png --half
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_hq_src.py ${hq}/src.png VERBATIM)
k64_add_rom(NAME 41_rdpmodes SOURCES main.c TITLE "K64 41 RDP MODES"
            FILES ${hq_files} hq_src=${hq}/hq_src.k64t hq_half=${hq}/hq_half.k64t)
