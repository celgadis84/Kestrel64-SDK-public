# kestrel64-sdk — k64sdl: SDL 1.2 API subset on libk64 (docs/SDL.md).
#
# k64_sdl builds against the SDK's minimal C library (k64_libc). A game with its own C library
# (newlib) compiles K64SDL_SOURCES itself with K64SDL_INCLUDE on its include path instead.
set(K64SDL_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/include CACHE INTERNAL "k64sdl headers")
file(GLOB K64SDL_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c)
set(K64SDL_SOURCES ${K64SDL_SOURCES} CACHE INTERNAL "k64sdl sources")

add_library(k64_sdl STATIC ${K64SDL_SOURCES})
target_include_directories(k64_sdl PUBLIC ${K64SDL_INCLUDE})
target_compile_options(k64_sdl PRIVATE -Wno-missing-field-initializers -Wno-sign-compare)
target_link_libraries(k64_sdl PUBLIC k64_libc k64)

# k64sdl3: SDL 3 API subset (separate headers: the two APIs share names with other signatures).
set(K64SDL3_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/include3 CACHE INTERNAL "k64sdl3 headers")
file(GLOB K64SDL3_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src3/*.c)
set(K64SDL3_SOURCES ${K64SDL3_SOURCES} CACHE INTERNAL "k64sdl3 sources")

add_library(k64_sdl3 STATIC ${K64SDL3_SOURCES})
target_include_directories(k64_sdl3 PUBLIC ${K64SDL3_INCLUDE})
target_compile_options(k64_sdl3 PRIVATE -Wno-missing-field-initializers -Wno-sign-compare)
target_link_libraries(k64_sdl3 PUBLIC k64_libc k64)
