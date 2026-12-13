# The chapel of the N64 Megatextures Tech Demo (James Lambert, Caitlyn, Jeff; N64brew Game Jam
# 2023, MIT) on the SDK's megatexture surface mode. Its level and images are not in this repo:
# point K64_CHAPEL_SRC at a checkout of https://github.com/lambertjamesd/n64brew2023 (the demo is
# skipped when it is missing). bake_chapel.py packs the 18 images into a 4096^2 atlas, baked as a
# CI8 megatexture (32x32-texel pages, 8 levels), and writes the surface table.
set(K64_CHAPEL_SRC "${CMAKE_SOURCE_DIR}/../ref/n64brew2023" CACHE PATH "lambertjamesd/n64brew2023 checkout (demo 70)")
set(blend ${K64_CHAPEL_SRC}/assets/world/test.blend)
if(NOT EXISTS ${blend})
  message(STATUS "demo 70_chapel skipped: no ${blend} (set K64_CHAPEL_SRC)")
  return()
endif()
set(out ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(gen ${CMAKE_CURRENT_SOURCE_DIR}/bake_chapel.py)
file(GLOB chapel_imgs ${K64_CHAPEL_SRC}/assets/materials/megatextures/*.png)
add_custom_command(OUTPUT ${out}/atlas.png ${out}/chapel_surfs.h
  COMMAND ${CMAKE_COMMAND} -E make_directory ${out}
  COMMAND ${Python3_EXECUTABLE} ${gen} ${K64_CHAPEL_SRC} ${out}/atlas.png ${out}/chapel_surfs.h
  DEPENDS ${gen} ${K64_SDK_DIR}/tools/k64blend.py ${blend} ${chapel_imgs} VERBATIM)
set_source_files_properties(${out}/chapel_surfs.h PROPERTIES GENERATED TRUE)
k64_add_rom(NAME 70_chapel SOURCES main.c ${out}/chapel_surfs.h TITLE "K64 70 CHAPEL"
            MEGATEX "chapel=${out}/atlas.png:--tile 32 --fmt ci8")
target_include_directories(70_chapel.elf PRIVATE ${out})
# Same scene at 640x480 interlaced (the original's Expansion Pak mode), sharing the bake.
k64_add_rom(NAME 70_chapel_hi SOURCES main.c ${out}/chapel_surfs.h TITLE "K64 70 CHAPEL HI"
            MEGATEX "chapel=${out}/atlas.png:--tile 32 --fmt ci8")
target_include_directories(70_chapel_hi.elf PRIVATE ${out})
target_compile_definitions(70_chapel_hi.elf PRIVATE CHAPEL_HI=1)
# 640x480 with RGBA16 pages like the original (no TLUT load per page; 52 MB of pages).
k64_add_rom(NAME 70_chapel_hi16 SOURCES main.c ${out}/chapel_surfs.h TITLE "K64 70 CHAPEL HI16"
            MEGATEX "chapel16=${out}/atlas.png:--tile 32 --fmt rgba16")
target_include_directories(70_chapel_hi16.elf PRIVATE ${out})
target_compile_definitions(70_chapel_hi16.elf PRIVATE CHAPEL_HI=1 CHAPEL_RGBA16=1)
# 640x480 with the pages on the SD card instead of the ROM (ROM ~40 MB smaller): copy
# assets/chapel.k64mt anywhere on the card. kestrel64's emulated SummerCart64 shows the ROM's
# folder as the card, so the bake of 70_chapel above is found in assets/.
k64_add_rom(NAME 70_chapel_sd SOURCES main.c ${out}/chapel_surfs.h TITLE "K64 70 CHAPEL SD")
target_include_directories(70_chapel_sd.elf PRIVATE ${out})
target_compile_definitions(70_chapel_sd.elf PRIVATE CHAPEL_HI=1 CHAPEL_SD=1)
add_dependencies(70_chapel_sd.elf 70_chapel.elf)
# The same SD build at 320x240 and at 480i drawn per field (same chapel.k64mt on the card).
k64_add_rom(NAME 70_chapel_sd320 SOURCES main.c ${out}/chapel_surfs.h TITLE "K64 70 CHAPEL SD320")
target_include_directories(70_chapel_sd320.elf PRIVATE ${out})
target_compile_definitions(70_chapel_sd320.elf PRIVATE CHAPEL_SD=1)
add_dependencies(70_chapel_sd320.elf 70_chapel.elf)
k64_add_rom(NAME 70_chapel_sdfd SOURCES main.c ${out}/chapel_surfs.h TITLE "K64 70 CHAPEL SDFD")
target_include_directories(70_chapel_sdfd.elf PRIVATE ${out})
target_compile_definitions(70_chapel_sdfd.elf PRIVATE CHAPEL_HI=1 CHAPEL_FIELD=1 CHAPEL_SD=1)
add_dependencies(70_chapel_sdfd.elf 70_chapel.elf)
# 640x480 with each page LZ4-packed in ROM (k64bake.py megatex --pack): ~16 MB of pages instead
# of ~40, loaded synchronously (packed read + k64_unpack) within the same per-frame budget.
k64_add_rom(NAME 70_chapel_pk SOURCES main.c ${out}/chapel_surfs.h TITLE "K64 70 CHAPEL PK"
            MEGATEX "chapelz=${out}/atlas.png:--tile 32 --fmt ci8 --pack")
target_include_directories(70_chapel_pk.elf PRIVATE ${out})
target_compile_definitions(70_chapel_pk.elf PRIVATE CHAPEL_HI=1 CHAPEL_PACK=1)
# 640x480 interlaced drawn one field per frame (640x240 buffers, the two fields half a line
# apart through the viewport): the fill cost of 640x240 for a 480-line picture at 60 fps.
k64_add_rom(NAME 70_chapel_fd SOURCES main.c ${out}/chapel_surfs.h TITLE "K64 70 CHAPEL FD"
            MEGATEX "chapel=${out}/atlas.png:--tile 32 --fmt ci8")
target_include_directories(70_chapel_fd.elf PRIVATE ${out})
target_compile_definitions(70_chapel_fd.elf PRIVATE CHAPEL_HI=1 CHAPEL_FIELD=1)
