cmake_minimum_required(VERSION 3.20)
# ---- local defaults (private checkout only): <sdk>/*/local_paths.env, KEY=VALUE; env var wins ----
file(GLOB _k64_local "${CMAKE_CURRENT_SOURCE_DIR}/local_paths.env" "${CMAKE_CURRENT_SOURCE_DIR}/*/local_paths.env")
foreach(_f IN LISTS _k64_local)
  file(STRINGS "${_f}" _lines)
  foreach(_l IN LISTS _lines)
    if(_l MATCHES "^([A-Za-z0-9_]+)=(.*)$")      # two ifs: CMAKE_MATCH_1 is expanded before the MATCHES of its own if
      if(NOT DEFINED ENV{${CMAKE_MATCH_1}})
        set(ENV{${CMAKE_MATCH_1}} "${CMAKE_MATCH_2}")
      endif()
    endif()
  endforeach()
endforeach()
if(NOT CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/k64-toolchain.cmake")
endif()
project(kestrel64_sdk C ASM)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
# Cache (not plain) variables: k64_add_rom / k64_add_assets also run from a game project that
# pulls the SDK in with add_subdirectory, where the SDK scope is not visible.
set(K64_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "kestrel64-sdk root")
set(K64_PYTHON "${Python3_EXECUTABLE}" CACHE INTERNAL "Python used by the asset tools")

add_compile_options(-Wall -Wextra -Wno-unused-parameter -std=gnu11)
# Sin rutas del equipo en la ROM (asserts / panic, debug info): __FILE__ sale relativo a src/ en el
# SDK ("gfx/kgfx.c") y a la raiz del repo en los ports (la ultima regla que casa gana). gccwrap.py
# los pasa a la ruta de WSL.
add_compile_options(
  "-fmacro-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/="
  "-fmacro-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/src/="
  "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/=")

# Compiler for all C/C++ (SDK library, compat layer, games): GCC for mips64-elf by default,
# through tools/gccwrap.py. On a Windows host: a native mips64-elf-gcc.exe (K64_GCC_BIN or PATH), else the one inside WSL. clang stays the CMake compiler
# (it assembles the .S files and is what the command lines are written for); ld.lld links.
option(K64_GCC "Compile all C/C++ with GCC (mips64-elf); OFF = clang" ON)
# Early VR4300s get some multiplies wrong when another one follows too closely; ON = GCC separates them with nops.
# gccwrap.py passes -mno-fix4300 otherwise: the default depends on how each GCC was configured.
option(K64_FIX4300 "GCC -mfix4300: work around the multiply bug of early VR4300 CPUs" OFF)
if(K64_GCC)
  set(_native ON)
  if(CMAKE_HOST_WIN32)
    set(_gcc "")
    if(K64_GCC_BIN)
      set(_gcc "${K64_GCC_BIN}")
    elseif(DEFINED ENV{K64_GCC_BIN})
      set(_gcc "$ENV{K64_GCC_BIN}")
    else()
      find_program(K64_GCC_NATIVE mips64-elf-gcc)
      if(K64_GCC_NATIVE)
        set(_gcc "${K64_GCC_NATIVE}")
      endif()
    endif()
    file(TO_CMAKE_PATH "${_gcc}" _gcc)
    if(NOT _gcc MATCHES "^[A-Za-z]:/")      # a Linux path or a bare name: the GCC inside WSL
      set(_native OFF)
    elseif(NOT EXISTS "${_gcc}" AND NOT EXISTS "${_gcc}.exe")
      message(FATAL_ERROR "K64_GCC: K64_GCC_BIN '${_gcc}' does not exist")
    else()
      set(K64_GCC_BIN "${_gcc}" CACHE STRING "GCC driver")
    endif()
  endif()
  if(NOT _native)
    find_program(K64_WSL wsl.exe REQUIRED)
    # Env K64_WSL_DISTRO / K64_GCC_BIN set the defaults (a distro name, and the gcc path inside it).
    set(_distro "Ubuntu_LTS")
    if(DEFINED ENV{K64_WSL_DISTRO})
      set(_distro "$ENV{K64_WSL_DISTRO}")
    endif()
    set(_gcc "mips64-elf-gcc")
    if(DEFINED ENV{K64_GCC_BIN})
      set(_gcc "$ENV{K64_GCC_BIN}")
    endif()
    set(K64_WSL_DISTRO "${_distro}" CACHE STRING "WSL distro holding the GCC toolchain and asset tools")
    set(K64_GCC_BIN "${_gcc}" CACHE STRING "GCC driver (path inside WSL; a bare name is looked up on the WSL PATH)")
    # Configure-time check: a wrong distro used to show up only as dozens of "No such file or directory" compile errors.
    execute_process(COMMAND "${K64_WSL}" -d "${K64_WSL_DISTRO}" -- sh -c "command -v '${K64_GCC_BIN}'"
                    RESULT_VARIABLE _gcc_rc OUTPUT_QUIET ERROR_QUIET)
    if(NOT _gcc_rc EQUAL 0)
      message(FATAL_ERROR "K64_GCC: '${K64_GCC_BIN}' not found in the WSL distro '${K64_WSL_DISTRO}'. "
                          "Pass -DK64_WSL_DISTRO=<distro with the toolchain> (see `wsl -l -v`) or set the env K64_WSL_DISTRO / K64_GCC_BIN; "
                          "-DK64_GCC=OFF builds with clang instead.")
    endif()
    set(_launch "${K64_PYTHON};${K64_SDK_DIR}/tools/gccwrap.py;${K64_GCC_BIN};${K64_WSL};${K64_WSL_DISTRO}")
  else()
    if(NOT CMAKE_HOST_WIN32)
      if(DEFINED ENV{K64_GCC_BIN})
        set(K64_GCC_BIN "$ENV{K64_GCC_BIN}" CACHE FILEPATH "GCC driver")
      endif()
      find_program(K64_GCC_BIN mips64-elf-gcc REQUIRED)
    endif()
    set(_launch "${K64_PYTHON};${K64_SDK_DIR}/tools/gccwrap.py;${K64_GCC_BIN};-;${K64_OBJCOPY}")
  endif()
  if(K64_FIX4300)
    list(APPEND _launch --fix4300)
  endif()
  set(K64_GCC_LAUNCH "${_launch}" CACHE INTERNAL "GCC launcher, for targets outside this directory scope")
  set(CMAKE_C_COMPILER_LAUNCHER "${_launch}")
  set(CMAKE_CXX_COMPILER_LAUNCHER "${_launch}")
endif()

# ---- libk64 ------------------------------------------------------------------
file(GLOB K64_LIB_SOURCES CONFIGURE_DEPENDS
  src/hal/*.c src/rt/*.c src/rt/*.S src/gfx/*.c src/audio/*.c src/video/*.c src/cam/*.c src/col/*.c src/veh/*.c src/fx/*.c
  src/ctl/*.c src/phys/*.c src/game/*.c)
# Flashcart SD (k64/sd.h): libcart cart drivers + FatFs, vendored as is (third_party/*/LICENSE*)
set(K64_SD_SOURCES third_party/libcart/cart.c third_party/fatfs/ff.c third_party/fatfs/ffunicode.c)
set_source_files_properties(${K64_SD_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
set_source_files_properties(third_party/fatfs/ff.c PROPERTIES
  INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fatfs/k64)
add_library(k64 STATIC ${K64_LIB_SOURCES} ${K64_SD_SOURCES})
target_include_directories(k64 PUBLIC include)
set(K64_MIXER_VOICES "" CACHE STRING "Mixer voices (k64/audio.h); empty: 16")
set(mixv ${K64_MIXER_VOICES})
if(NOT mixv)
  set(mixv 16)
endif()
target_compile_definitions(k64 PUBLIC K64_MIXER_VOICES=${mixv})
# what k64_library (cmake/k64.cmake) builds a game's own libk64 from
list(TRANSFORM K64_SD_SOURCES PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/ OUTPUT_VARIABLE _sd_abs)
set_property(GLOBAL PROPERTY K64_LIB_SOURCES ${K64_LIB_SOURCES})
set_property(GLOBAL PROPERTY K64_SD_SOURCES ${_sd_abs})
set_property(GLOBAL PROPERTY K64_MIXER_VOICES_STD ${mixv})

# crt0 is linked as an object (not from the archive) so _start is always present.
add_library(k64_crt0 OBJECT src/boot/crt0.S)

# Boot logo, linked into every ROM by k64_add_rom (per ROM: NO_LOGO), docs/LOGO.md.
# 2D (default): k2d showcase, data from tools/k64logo.py c2d (src/logo/logo2d_data.h, committed).
# 3D (per ROM LOGO3D, or K64_LOGO_3D): a scene authored in Blender (src/logo/blender/*.py ->
# src/logo/assets/*.glb + track.json, committed); the models are baked here and kept in ROM
# (.rom), DMA'd to RAM only while the logo plays.
option(K64_LOGO "Play the Kestrel64 boot logo before main() in every ROM" ON)
option(K64_LOGO_3D "Boot logo: the 3D scene instead of the 2D one in every ROM" OFF)
add_library(k64_logo2d OBJECT src/logo/logo2d.c)
target_link_libraries(k64_logo2d PRIVATE k64)
set(_lg ${CMAKE_CURRENT_SOURCE_DIR}/src/logo)
set(_lo ${CMAKE_CURRENT_BINARY_DIR}/logo)
set(_lpairs "")
set(_ldeps "")
foreach(_m bird=kestrel set=set title=title)
  string(REPLACE "=" ";" _mp ${_m})
  list(GET _mp 0 _n)
  list(GET _mp 1 _g)
  add_custom_command(OUTPUT ${_lo}/${_n}.k64m
    COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64bake.py model ${_lg}/assets/${_g}.glb ${_lo}/${_n}.k64m
            --materials --mat-fmt default=ci4
    DEPENDS ${_lg}/assets/${_g}.glb ${K64_SDK_DIR}/tools/k64bake.py ${K64_SDK_DIR}/tools/k64model.py VERBATIM)
  list(APPEND _lpairs logo_${_n}=${_lo}/${_n}.k64m)
  list(APPEND _ldeps ${_lo}/${_n}.k64m)
endforeach()
add_custom_command(OUTPUT ${_lo}/track.bin
  COMMAND ${K64_PYTHON} ${_lg}/blender/track2bin.py ${_lg}/assets/track.json ${_lo}/track.bin
  DEPENDS ${_lg}/assets/track.json ${_lg}/blender/track2bin.py VERBATIM)
list(APPEND _lpairs logo_track=${_lo}/track.bin)
list(APPEND _ldeps ${_lo}/track.bin)
add_custom_command(OUTPUT ${_lo}/logo_assets.S
  COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64bake.py embed ${_lo}/logo_assets.S --section rom ${_lpairs}
  DEPENDS ${_ldeps} ${K64_SDK_DIR}/tools/k64bake.py VERBATIM)
set_source_files_properties(${_lo}/logo_assets.S PROPERTIES OBJECT_DEPENDS "${_ldeps}")
add_library(k64_logo3d OBJECT src/logo/logo3d.c ${_lo}/logo_assets.S)
target_link_libraries(k64_logo3d PRIVATE k64)

include(cmake/k64.cmake)

# Standard microcode, resident in libk64: kgfx built from pieces (src/rsp/kgfx/PIECES,
# docs/KGFX.md "Pieces"; `python tools/kgfx_pieces.py --list` shows them). K64_KGFX names the
# pieces / preset of the standard libk64 (every ROM of the build). A game that needs other
# pieces asks for its own library instead, leaving the rest alone:
#   k64_library(MYLIB KGFX libultra)   then   k64_add_rom(... K64LIB ${MYLIB})
set(K64_KGFX "std" CACHE STRING "kgfx pieces / preset of the standard libk64 (src/rsp/kgfx/PIECES)")
_k64_kgfx_top(kgfx_pieces kgfx_top ${CMAKE_CURRENT_BINARY_DIR}/kgfx/k64 ${K64_KGFX})
foreach(f ${kgfx_pieces})
  target_compile_definitions(k64 PUBLIC K64_KGFX_${f}=1)
endforeach()
k64_add_ucode(k64 kgfx ${kgfx_top})
foreach(u kvid ksdf ksdfr kpost k2d kulc kulw krc)
  k64_add_ucode(k64 ${u} ${CMAKE_CURRENT_SOURCE_DIR}/src/rsp/${u}.S)
endforeach()

# ---- minimal C library (compat/libc) and the SDL layer (sdl/, docs/SDL.md) ----------------
# Both need compat/libc, which is not in every release: without it they are skipped.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/compat/libc/src/libc.c)
  add_library(k64_libc STATIC ${CMAKE_CURRENT_SOURCE_DIR}/compat/libc/src/libc.c
    ${CMAKE_CURRENT_SOURCE_DIR}/compat/libc/src/math_inline.c)
  target_include_directories(k64_libc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/compat/libc/include)
  target_compile_options(k64_libc PRIVATE -std=gnu23 -Wno-unused-function -Wno-missing-field-initializers
    -Wno-sign-compare -Wno-format)
  target_link_libraries(k64_libc PUBLIC k64)
  add_subdirectory(sdl)
endif()

# ---- demos ---------------------------------------------------------------------
option(K64_BUILD_DEMOS "Build the demo ROMs" ON)
if(K64_BUILD_DEMOS)
  file(GLOB _demo_dirs LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/demos/*)
  foreach(d ${_demo_dirs})
    # A demo in progress may have its CMakeLists before its sources: skip it until main.c exists
    if(EXISTS ${d}/CMakeLists.txt AND EXISTS ${d}/main.c)
      add_subdirectory(${d})
    endif()
  endforeach()
endif()

