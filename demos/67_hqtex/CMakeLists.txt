# Two procedural 64x64 images (gen_hqtex.py), each baked in every HQ mode by `k64bake.py tex --hq`,
# plus the source (RGBA16 64x64) and the plain half-res baseline (RGBA16 32x32).
set(out ${CMAKE_CURRENT_BINARY_DIR}/hq)
set(gen ${CMAKE_CURRENT_SOURCE_DIR}/gen_hqtex.py)
set(bake ${K64_SDK_DIR}/tools/k64bake.py)
set(bake_deps ${bake} ${K64_SDK_DIR}/tools/k64hq.py)
set(hq_files "")
foreach(img sign board)
  add_custom_command(OUTPUT ${out}/${img}.png
    COMMAND ${Python3_EXECUTABLE} ${gen} ${img} ${out}/${img}.png
    DEPENDS ${gen} VERBATIM)
  add_custom_command(OUTPUT ${out}/${img}_h.png
    COMMAND ${Python3_EXECUTABLE} ${gen} ${img} ${out}/${img}_h.png --half
    DEPENDS ${gen} VERBATIM)
  foreach(spec "sub|sub|" "det|detail|" "ci4|ci4regions|" "lum|lum|" "lump|lum|--lum-bits 4 --chroma prim")
    string(REPLACE "|" ";" parts "${spec}")
    list(GET parts 0 name)
    list(GET parts 1 mode)
    list(GET parts 2 opts)
    separate_arguments(optlist UNIX_COMMAND "${opts}")
    add_custom_command(OUTPUT ${out}/${img}_${name}.k64h
      COMMAND ${Python3_EXECUTABLE} ${bake} tex ${out}/${img}.png ${out}/${img}_${name}.k64h --hq ${mode} ${optlist}
      DEPENDS ${out}/${img}.png ${bake_deps} VERBATIM)
    list(APPEND hq_files ${img}_${name}=${out}/${img}_${name}.k64h)
  endforeach()
  add_custom_command(OUTPUT ${out}/${img}_src.k64t
    COMMAND ${Python3_EXECUTABLE} ${bake} tex ${out}/${img}.png ${out}/${img}_src.k64t --format rgba16
    DEPENDS ${out}/${img}.png ${bake_deps} VERBATIM)
  add_custom_command(OUTPUT ${out}/${img}_half.k64t
    COMMAND ${Python3_EXECUTABLE} ${bake} tex ${out}/${img}_h.png ${out}/${img}_half.k64t --format rgba16
    DEPENDS ${out}/${img}_h.png ${bake_deps} VERBATIM)
  list(APPEND hq_files ${img}_src=${out}/${img}_src.k64t ${img}_half=${out}/${img}_half.k64t)
endforeach()
k64_add_rom(NAME 67_hqtex SOURCES main.c TITLE "K64 67 HQ TEXTURES" FILES ${hq_files})
