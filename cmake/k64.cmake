# kestrel64-sdk — ROM helper.
#
#   k64_add_rom(NAME mygame SOURCES main.c ... [TITLE "MY GAME"] [CODE NMGE]
#               [SAVE eeprom4k|eeprom16k|sram256k|sram768k|sram1m|flash1m]
#               [CONTROLLERS 01,00,ff,ff]  (homebrew header 0x34-0x37: 01 rumble, 02 cpak, ...)
#               [UCODE name=path.S ...] [TEXTURES ...] [FILES ...] [SOUNDS ...] [NO_LOGO | LOGO3D]
#               [K64LIB <libk64 target from k64_library>]
#               [ROM_TAIL name=file]  (file spliced into the finished ROM by k64rom.py --tail, last in the image: a changed
#                file only repacks the ROM, no relink; C reads `name` from ROM and takes the size from the file itself)
#
# Produces build/<...>/<NAME>.z64 (+ .elf, .map, .bin). The ROM carries the n64brew Advanced
# Homebrew ROM Header ("ED" at 0x3C-0x3D replaces the middle two chars of CODE, region free).

function(k64_add_rom)
  cmake_parse_arguments(R "NO_LOGO;LOGO3D" "NAME;TITLE;CODE;SAVE;CONTROLLERS;ROMFS;K64LIB""ROMFS_PACK;SOURCES;LIBS;TEXTURES;ROM_TEXTURES;SHEETS;ROM_SHEETS;FILES;ROM_FILES;ROM_TAIL;MODELS;IMPOSTORS;SOUNDS;FONTS;SDFS;MUSIC;TRACKERS;BANKS;DIALOGUES;FIGHTERS;PACKED;MEGATEX;UCODE" ${ARGN})
  # K64_XBUS_TWINS: ROMs on the standard libk64 that also get a <NAME>_xb twin, the same ROM
  # on a libk64 whose kgfx takes the XBUS piece (docs/XBUS.md), for A/B runs.
  if(NOT _k64_twin AND NOT R_K64LIB AND R_NAME IN_LIST K64_XBUS_TWINS)
    set(_k64_twin 1)
    set(_k64_twin_dir _xb)              # its own baked assets / ucode (same rules, other dir)
    k64_library(xblib KGFX ${K64_KGFX} XBUS)
    set(targs ${ARGN})
    list(FIND targs NAME i)
    math(EXPR i "${i} + 1")
    list(REMOVE_AT targs ${i})
    list(INSERT targs ${i} ${R_NAME}_xb)
    k64_add_rom(${targs} K64LIB ${xblib})
    unset(_k64_twin)
    unset(_k64_twin_dir)
  endif()
  if(NOT R_TITLE)
    string(TOUPPER "${R_NAME}" R_TITLE)
  endif()
  if(NOT R_CODE)
    set(R_CODE NK6E)
  endif()
  set(save_opt "")
  if(R_SAVE)
    set(save_opt --save ${R_SAVE})
  endif()
  if(R_CONTROLLERS)
    list(APPEND save_opt --controllers ${R_CONTROLLERS})
  endif()
  set(elf ${R_NAME}.elf)
  set(logo_obj "")
  if(K64_LOGO AND NOT R_NO_LOGO)
    if(R_LOGO3D OR K64_LOGO_3D)
      set(logo_obj $<TARGET_OBJECTS:k64_logo3d> ${K64_SDK_DIR}/src/logo/boot3d.c)
    else()
      set(logo_obj $<TARGET_OBJECTS:k64_logo2d> ${K64_SDK_DIR}/src/logo/boot2d.c)
    endif()
  endif()
  add_executable(${elf} ${R_SOURCES} $<TARGET_OBJECTS:k64_crt0> ${logo_obj})
  if(NOT R_K64LIB)
    set(R_K64LIB k64)
  endif()
  target_link_libraries(${elf} PRIVATE ${R_LIBS} ${R_K64LIB})
  target_link_options(${elf} PRIVATE
    -T ${K64_SDK_DIR}/src/boot/k64.ld
    -Map ${CMAKE_CURRENT_BINARY_DIR}/${R_NAME}.map)
  set_target_properties(${elf} PROPERTIES LINK_DEPENDS ${K64_SDK_DIR}/src/boot/k64.ld)

  set(bin ${CMAKE_CURRENT_BINARY_DIR}/${R_NAME}.bin)
  set(rom ${CMAKE_CURRENT_BINARY_DIR}/${R_NAME}.z64)
  if(R_ROM_TAIL)
    # ROM_TAIL name=path: the file is NOT linked: the ELF links a 16-byte stub `name` (last in the
    # ROM image, .romtail) and k64rom.py --tail splices the file over it. A changed file only
    # repacks the ROM (objcopy + k64rom, the crash symbol table cached in <name>.sym); no relink.
    # The C side must take the size from the file itself (the stub's `name_end` is wrong).
    set(tail_args "")
    set(tail_deps "")
    set(tail_pairs "")
    foreach(t ${R_ROM_TAIL})
      string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+)$" _m "${t}")
      get_filename_component(_src ${CMAKE_MATCH_2} ABSOLUTE)
      list(APPEND tail_args --tail ${CMAKE_MATCH_1}=${_src})
      list(APPEND tail_deps ${_src})
      list(APPEND tail_pairs ${CMAKE_MATCH_1}=${CMAKE_CURRENT_BINARY_DIR}/${R_NAME}.tailstub)
    endforeach()
    list(LENGTH tail_pairs _ntail)
    if(_ntail GREATER 1)
      message(FATAL_ERROR "k64_add_rom ${R_NAME}: one ROM_TAIL file per ROM (it is the last thing of the image)")
    endif()
    if(NOT EXISTS ${CMAKE_CURRENT_BINARY_DIR}/${R_NAME}.tailstub)      # never rewritten: its mtime would relink
      file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/${R_NAME}.tailstub "K64TAIL0")
    endif()
    set(tail_asm ${CMAKE_CURRENT_BINARY_DIR}/assets${_k64_twin_dir}/${elf}_tail.S)
    add_custom_command(OUTPUT ${tail_asm}
      COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64bake.py embed ${tail_asm} --section romtail ${tail_pairs}
      DEPENDS ${K64_SDK_DIR}/tools/k64bake.py VERBATIM)
    target_sources(${elf} PRIVATE ${tail_asm})
    set_source_files_properties(${tail_asm} PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/${R_NAME}.tailstub")
    add_custom_command(OUTPUT ${rom}
      COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${elf}> ${bin}
      COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64rom.py ${bin} -o ${rom}
              --elf $<TARGET_FILE:${elf}> --symcache ${CMAKE_CURRENT_BINARY_DIR}/${R_NAME}.sym ${tail_args}
              --title "${R_TITLE}" --code ${R_CODE} --homebrew ${save_opt}
      BYPRODUCTS ${bin}
      DEPENDS ${elf} ${tail_deps} ${K64_SDK_DIR}/tools/k64rom.py
      VERBATIM)
    add_custom_target(${R_NAME}_rom ALL DEPENDS ${rom})
  else()
  add_custom_command(TARGET ${elf} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${elf}> ${bin}
    COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64rom.py ${bin} -o ${rom}
            --elf $<TARGET_FILE:${elf}>
            --title "${R_TITLE}" --code ${R_CODE} --homebrew ${save_opt}
    BYPRODUCTS ${bin} ${rom}
    VERBATIM)
  endif()
  k64_add_assets(${elf} TEXTURES ${R_TEXTURES} ROM_TEXTURES ${R_ROM_TEXTURES} SHEETS ${R_SHEETS} ROM_SHEETS ${R_ROM_SHEETS}
                 FILES ${R_FILES} ROM_FILES ${R_ROM_FILES} MODELS ${R_MODELS} IMPOSTORS ${R_IMPOSTORS} SOUNDS ${R_SOUNDS} FONTS ${R_FONTS} SDFS ${R_SDFS} MUSIC ${R_MUSIC} TRACKERS ${R_TRACKERS} BANKS ${R_BANKS} DIALOGUES ${R_DIALOGUES} FIGHTERS ${R_FIGHTERS}
                 PACKED ${R_PACKED} MEGATEX ${R_MEGATEX} ROMFS ${R_ROMFS} ROMFS_PACK ${R_ROMFS_PACK})
  foreach(u ${R_UCODE})
    string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+)$" _m "${u}")
    k64_add_ucode(${elf} ${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
  endforeach()
endfunction()

# k64_add_ucode(<target> NAME src.S [DEF=VAL...])  (DEF=VAL: assembler defines, .ifdef DEF)
# Assembles RSP microcode with tools/k64rsp.py and links it into <target> (resident, .rodata):
#   extern const u8 NAME_text[], NAME_text_end[], NAME_data[], NAME_data_end[];
#   extern const u8 NAME_ovl[];  (overlays, NAME_OVL_<X>_OFF / _SIZE in NAME.h)
#   #include "NAME.h"  (sizes + .global labels as NAME_<LABEL>)
# Also writes ucode/NAME.lst (IMEM address -> source line; used by tools/prof_rsp.py).
function(k64_add_ucode target name src)
  get_filename_component(src ${src} ABSOLUTE)
  get_filename_component(srcdir ${src} DIRECTORY)
  set(outdir ${CMAKE_CURRENT_BINARY_DIR}/ucode${_k64_twin_dir})
  if(target MATCHES "^k64_kgfx_")      # a k64_library variant: its own kgfx.h / .lst
    set(outdir ${outdir}/${target})
  endif()
  set(rsp ${K64_SDK_DIR}/tools/k64rsp.py)
  set(bake ${K64_SDK_DIR}/tools/k64bake.py)
  string(TOUPPER ${name} uname)
  # every .S beside it too: a ucode may .include a sibling (an overlay)
  file(GLOB incs ${srcdir}/*.inc ${srcdir}/*.S ${K64_SDK_DIR}/src/rsp/*.inc ${K64_SDK_DIR}/src/rsp/kgfx/*.S)
  set(defs)                            # extra arguments: assembler defines NAME=VAL
  foreach(d ${ARGN})
    list(APPEND defs -D ${d})
  endforeach()
  add_custom_command(OUTPUT ${outdir}/${name}.text.bin ${outdir}/${name}.data.bin ${outdir}/${name}.h
                            ${outdir}/${name}.ovl.bin
                            ${outdir}/${name}.lst
    COMMAND ${K64_PYTHON} ${rsp} ${src} -o ${outdir}/${name}
            --header ${outdir}/${name}.h --prefix ${uname} -I ${srcdir} -I ${K64_SDK_DIR}/src/rsp
            --listing ${outdir}/${name}.lst ${defs}
    DEPENDS ${src} ${rsp} ${incs} VERBATIM)
  set(asm ${outdir}/${name}_ucode.S)
  add_custom_command(OUTPUT ${asm}
    COMMAND ${K64_PYTHON} ${bake} embed ${asm} --section rodata
            ${name}_text=${outdir}/${name}.text.bin ${name}_data=${outdir}/${name}.data.bin
            ${name}_ovl=${outdir}/${name}.ovl.bin
    DEPENDS ${outdir}/${name}.text.bin ${outdir}/${name}.data.bin ${outdir}/${name}.ovl.bin ${bake} VERBATIM)
  set_source_files_properties(${asm} PROPERTIES OBJECT_DEPENDS "${outdir}/${name}.text.bin;${outdir}/${name}.data.bin;${outdir}/${name}.ovl.bin")
  target_sources(${target} PRIVATE ${asm} ${outdir}/${name}.h)
  target_include_directories(${target} PRIVATE ${outdir})
endfunction()

# _k64_kgfx_top(<pieces-var> <top-var> <dir> ITEM...): kgfx built from pieces. ITEMs are
# pieces and presets of src/rsp/kgfx/PIECES (docs/KGFX.md "Pieces"); tools/kgfx_pieces.py
# checks them (needs / excludes) and writes the microcode top file <dir>/kgfx.S (dir -: none; piece defines,
# section includes, command table). Returns the sorted piece list and the top file. Shared by
# the standard libk64 (K64_KGFX) and k64_library.
function(_k64_kgfx_top pvar tvar dir)
  set(top ${dir}/kgfx.S)
  set(arg --top ${top})
  if(dir STREQUAL "-")                # only resolve and check
    set(top)
    set(arg)
  endif()
  execute_process(COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/kgfx_pieces.py ${arg} ${ARGN}
    OUTPUT_VARIABLE pieces ERROR_VARIABLE err RESULT_VARIABLE rc)
  if(rc)
    message(FATAL_ERROR "${err}")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${K64_SDK_DIR}/src/rsp/kgfx/PIECES ${K64_SDK_DIR}/tools/kgfx_pieces.py)
  set(${pvar} ${pieces} PARENT_SCOPE)
  set(${tvar} ${top} PARENT_SCOPE)
endfunction()

option(K64_KGFX_SCHED "k64_library kgfx variants: reschedule the hot loops for each piece set (tools/kgfx_sched.py, needs node + ../rspl)" ON)
set(K64_KGFX_SCHED_ITERS 60000 CACHE STRING "kgfx_sched.py search steps per region and seed (deterministic)")

# k64_library(<out-var> [KGFX <preset | PIECE>...] [MIXER_VOICES n])
# A libk64 built for one game: the kgfx pieces it takes (presets and pieces of
# src/rsp/kgfx/PIECES, docs/KGFX.md "Pieces"; C code sees K64_KGFX_<PIECE>=1; no KGFX: the
# std preset) and its mixer voice count (k64/audio.h).
# Sets <out-var> to the library target; link it instead of k64 (k64_add_rom: K64LIB <target>).
# Each game picks its own: the standard k64 and every other ROM of the build are untouched.
# One library per setting, made on first use. No KGFX / MIXER_VOICES: the standard k64.
function(k64_library out)
  cmake_parse_arguments(L "" "MIXER_VOICES" "KGFX" ${ARGN})
  if(NOT L_KGFX AND NOT L_MIXER_VOICES)
    set(${out} k64 PARENT_SCOPE)
    return()
  endif()
  if(NOT L_KGFX)
    set(L_KGFX std)
  endif()
  # the target name comes from the resolved pieces: a preset and its pieces share one library
  _k64_kgfx_top(flags top - ${L_KGFX})
  set(t k64_kgfx)
  foreach(f ${flags})
    string(TOLOWER ${f} lf)
    string(APPEND t _${lf})
  endforeach()
  if(L_MIXER_VOICES)
    string(APPEND t _mix${L_MIXER_VOICES})
  endif()
  if(NOT TARGET ${t})
    get_property(srcs GLOBAL PROPERTY K64_LIB_SOURCES)
    get_property(sd GLOBAL PROPERTY K64_SD_SOURCES)
    add_library(${t} STATIC ${srcs} ${sd})
    set_source_files_properties(${sd} TARGET_DIRECTORY ${t} PROPERTIES COMPILE_OPTIONS "-w")
    set_source_files_properties(${K64_SDK_DIR}/third_party/fatfs/ff.c TARGET_DIRECTORY ${t} PROPERTIES
      INCLUDE_DIRECTORIES ${K64_SDK_DIR}/third_party/fatfs/k64)
    target_include_directories(${t} PUBLIC ${K64_SDK_DIR}/include)
    set(mixv ${L_MIXER_VOICES})
    if(NOT mixv)
      get_property(mixv GLOBAL PROPERTY K64_MIXER_VOICES_STD)
    endif()
    target_compile_definitions(${t} PUBLIC K64_MIXER_VOICES=${mixv})
    foreach(f ${flags})
      target_compile_definitions(${t} PUBLIC K64_KGFX_${f}=1)
    endforeach()
    _k64_kgfx_top(flags top ${CMAKE_BINARY_DIR}/kgfx/${t} ${L_KGFX})
    if(K64_KGFX_SCHED)
      # per-variant scheduling (docs/KGFX.md "Per-variant scheduling"): the top file flattened,
      # the piece conditionals resolved for this selection, the hot loops rescheduled by RSPL
      # (tools/kgfx_sched.py, deterministic, cached by hash). Assembles like the top file
      # where nothing is cheaper. The standard libk64 (K64_KGFX) is not touched.
      set(flat ${CMAKE_BINARY_DIR}/kgfx/${t}/kgfx_sched.S)
      file(GLOB kgfx_srcs ${K64_SDK_DIR}/src/rsp/kgfx/*.S ${K64_SDK_DIR}/src/rsp/*.inc)
      add_custom_command(OUTPUT ${flat}
        COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/kgfx_sched.py ${top} -o ${flat}
                --iters ${K64_KGFX_SCHED_ITERS}
        DEPENDS ${top} ${kgfx_srcs} ${K64_SDK_DIR}/tools/kgfx_sched.py ${K64_SDK_DIR}/tools/rsp_sched.mjs
        VERBATIM)
      set(top ${flat})
    endif()
    k64_add_ucode(${t} kgfx ${top})
    foreach(u kvid ksdf ksdfr kpost k2d kulc kulw krc)
      k64_add_ucode(${t} ${u} ${K64_SDK_DIR}/src/rsp/${u}.S)
    endforeach()
  endif()
  set(${out} ${t} PARENT_SCOPE)
endfunction()

# k64_add_assets(<elf-target>
#     [TEXTURES name=path.png:format[+mips] ...] -> baked .k64t, resident (.rodata); +mips = mip chain;
#                                                path.png:ci8+strips1024 -> .k64st (wide raster layer, k64/raster.h)
#     [SHEETS name=sheet.json ...]            -> .k64bs big-sprite sheet (CI8 frames + swap palettes,
#                                                k64/bsprite.h), resident
#     [ROM_TEXTURES name=path.png:format ...] -> baked .k64t, ROM-resident (PI DMA on demand)
#     [SOUNDS name=path.wav[:adpcm options] ...] -> VADPCM .k64a, resident (k64_adpcm_load)
#     [FONTS name=path.ttf[:font options] ...] -> .k64f, resident (k64_font_from_blob),
#                                                options e.g. "--size 16 --chars 32-126"
#     [SDFS name=path.ttf[:sdf options] | name=@shapes[:sdf options] | name=path.png[:options] ...]
#                                            -> .k64s distance-field atlas, resident (k64_sdf_font_from_blob),
#                                               options e.g. "--size 14 --spread 2 --chars 32-126"
#     [IMPOSTORS name=model.glb[:impostor options] ...] -> .k64i, resident (k64_impostor_init),
#                                                options e.g. "--views 8 --cell 64x32"
#     [MUSIC name=song.mid[:music options] ...] -> .k64q, resident (k64_music_play),
#                                                options e.g. "--loop"
#     [TRACKERS name=song.it|.bin[:bake options] ...] -> .k64t tracker module, resident (k64_tracker_play)
#     [BANKS name=bank.json ...]              -> .k64k instrument bank, resident (k64_bank_load)
#     [DIALOGUES name=dialogue.json ...]      -> .k64d baked dialogue graph, resident (k64_dlg_load,
#                                                docs/TEXTBOX.md)
#     [FIGHTERS name=fighter.json ...]        -> .k64ft baked fighting-game character, resident
#                                                (k64_fight_init, docs/FIGHT.md)
#     [FILES name=path ...] [ROM_FILES name=path ...]
#     [PACKED name=path ...]                  -> .k64z (tools/k64pack.py), ROM-resident
#                                                (k64_unpack_rom); path.png:format and
#                                                path.glb:options are baked first)
#     [MEGATEX name=path.png[:megatex options] ...] -> .k64mt page pyramid (k64/megatex.h),
#                                                ROM-resident, options e.g. "--tile 32 --fmt ci4"
#     [ROMFS dir [ROMFS_PACK glob ...]]       -> one .k64fs image (tools/k64fs.py) of the
#                                                tree, ROM-resident, read by path through
#                                                k64/romfs.h; files matching a glob packed
# Each asset is reachable from C as `extern const u8 name[], name_end[];`.
function(k64_add_assets elf)
  cmake_parse_arguments(A "" "ROMFS" "ROMFS_PACK;TEXTURES;ROM_TEXTURES;SHEETS;ROM_SHEETS;FILES;ROM_FILES;MODELS;IMPOSTORS;SOUNDS;FONTS;SDFS;MUSIC;TRACKERS;BANKS;DIALOGUES;FIGHTERS;PACKED;MEGATEX" ${ARGN})
  set(outdir ${CMAKE_CURRENT_BINARY_DIR}/assets${_k64_twin_dir})
  set(bake ${K64_SDK_DIR}/tools/k64bake.py)
  foreach(kind RAM ROM)
    set(pairs "")
    set(deps "")
    if(kind STREQUAL RAM)
      set(texs ${A_TEXTURES})
      set(files ${A_FILES})
    else()
      set(texs ${A_ROM_TEXTURES})
      set(files ${A_ROM_FILES})
    endif()
    foreach(t ${texs})
      string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+):([a-z0-9]+)([+]mips|[+]strips[0-9]+)?$" _m "${t}")
      set(name ${CMAKE_MATCH_1})
      get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
      set(fmt ${CMAKE_MATCH_3})
      set(texopts "")
      set(ext k64t)
      if(CMAKE_MATCH_4 STREQUAL "+mips")
        set(texopts --mips)
      elseif(CMAKE_MATCH_4)
        # name=path.png:ci8+strips1024 -> .k64st, vertical strips (k64_raster_wide_t)
        string(SUBSTRING "${CMAKE_MATCH_4}" 7 -1 _sw)
        set(texopts --strips ${_sw})
        set(ext k64st)
      endif()
      set(out ${outdir}/${name}.${ext})
      add_custom_command(OUTPUT ${out}
        COMMAND ${K64_PYTHON} ${bake} tex ${src} ${out} --format ${fmt} ${texopts}
        DEPENDS ${src} ${bake} VERBATIM)
      list(APPEND pairs "${name}=${out}")
      list(APPEND deps ${out})
    endforeach()
    # ROM_SHEETS name=sheet.json -> .k64bs kept in the ROM (sheets too big for bank 0: read them
    # into the heap with k64_pi_read, then k64_bspr_sheet_init)
    if(kind STREQUAL ROM)
      foreach(sh ${A_ROM_SHEETS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.json)$" _m "${sh}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        get_filename_component(srcdir ${src} DIRECTORY)
        file(GLOB_RECURSE sheet_pngs CONFIGURE_DEPENDS ${srcdir}/*.png)
        set(out ${outdir}/${name}.k64bs)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} sheet ${src} ${out}
          DEPENDS ${src} ${sheet_pngs} ${bake} ${K64_SDK_DIR}/tools/k64sheet.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
    endif()
    # MODELS name=model.glb[:k64bake model options separated by ';' or spaces] (RAM only:
    # the loader patches the blob in place)
    if(kind STREQUAL RAM)
      # SHEETS name=sheet.json -> .k64bs big-sprite sheet (k64_bspr_sheet_blob, tools/k64sheet.py);
      # every PNG next to the manifest is a dependency
      foreach(sh ${A_SHEETS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.json)$" _m "${sh}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        get_filename_component(srcdir ${src} DIRECTORY)
        file(GLOB_RECURSE sheet_pngs CONFIGURE_DEPENDS ${srcdir}/*.png)
        set(out ${outdir}/${name}.k64bs)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} sheet ${src} ${out}
          DEPENDS ${src} ${sheet_pngs} ${bake} ${K64_SDK_DIR}/tools/k64sheet.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      foreach(mdl ${A_MODELS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.glb)(:(.*))?$" _m "${mdl}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        separate_arguments(opts UNIX_COMMAND "${CMAKE_MATCH_4}")
        set(out ${outdir}/${name}.k64m)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} model ${src} ${out} ${opts}
          DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64model.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # IMPOSTORS name=model.glb[:k64bake impostor options] -> .k64i (k64_impostor_init)
      foreach(imp ${A_IMPOSTORS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.glb)(:(.*))?$" _m "${imp}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        separate_arguments(opts UNIX_COMMAND "${CMAKE_MATCH_4}")
        set(out ${outdir}/${name}.k64i)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} impostor ${src} ${out} ${opts}
          DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64impostor.py ${K64_SDK_DIR}/tools/k64model.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # SOUNDS name=sound.wav[:k64bake adpcm options] -> VADPCM .k64a (k64_adpcm_load)
      foreach(snd ${A_SOUNDS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.wav)(:(.*))?$" _m "${snd}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        separate_arguments(opts UNIX_COMMAND "${CMAKE_MATCH_4}")
        set(out ${outdir}/${name}.k64a)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} adpcm ${src} ${out} ${opts}
          DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64adpcm.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # BANKS name=bank.json -> .k64k instrument bank (k64_bank_load)
      foreach(bk ${A_BANKS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.json)$" _m "${bk}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        get_filename_component(srcdir ${src} DIRECTORY)
        file(GLOB_RECURSE bank_wavs CONFIGURE_DEPENDS ${srcdir}/*.wav)
        set(out ${outdir}/${name}.k64k)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} bank ${src} ${out}
          DEPENDS ${src} ${bank_wavs} ${bake} ${K64_SDK_DIR}/tools/k64bank.py ${K64_SDK_DIR}/tools/k64adpcm.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # DIALOGUES name=dialogue.json -> .k64d (k64_dlg_load)
      foreach(dg ${A_DIALOGUES})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.json)$" _m "${dg}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        set(out ${outdir}/${name}.k64d)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} dlg ${src} ${out}
          DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64dlg.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # FIGHTERS name=fighter.json -> .k64ft (k64_fight_init)
      foreach(ft ${A_FIGHTERS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.json)$" _m "${ft}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        set(out ${outdir}/${name}.k64ft)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} fight ${src} ${out}
          DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64fight.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # MUSIC name=song.mid[:k64bake music options] -> .k64q (k64_music_play)
      foreach(mus ${A_MUSIC})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.midi?)(:(.*))?$" _m "${mus}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        separate_arguments(opts UNIX_COMMAND "${CMAKE_MATCH_4}")
        set(out ${outdir}/${name}.k64q)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} music ${src} ${out} ${opts}
          DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64music.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # TRACKERS name=song.it[:k64mod bake options] -> .k64t (k64_tracker_play, docs/TRACKER.md)
      foreach(trk ${A_TRACKERS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.(it|bin))(:(.*))?$" _m "${trk}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        separate_arguments(opts UNIX_COMMAND "${CMAKE_MATCH_5}")
        set(out ${outdir}/${name}.k64t)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64mod.py bake ${src} ${out} ${opts}
          DEPENDS ${src} ${K64_SDK_DIR}/tools/k64mod.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # SDFS name=font.ttf|otf[:opts] (font), name=@shapes[:opts] (procedural shapes), name=img.png[:opts]
      foreach(sdf ${A_SDFS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(@shapes|.+\.[ot]tf|.+\.png)(:(.*))?$" _m "${sdf}")
        set(name ${CMAKE_MATCH_1})
        set(spec ${CMAKE_MATCH_2})
        separate_arguments(opts UNIX_COMMAND "${CMAKE_MATCH_4}")
        set(out ${outdir}/${name}.k64s)
        if(spec STREQUAL "@shapes")
          set(cmd sdf shapes ${out} ${opts})
          set(src "")
        else()
          get_filename_component(src ${spec} ABSOLUTE)
          if(spec MATCHES "\.png$")
            set(cmd sdf png ${out} ${src} ${opts})
          else()
            set(cmd sdf font ${src} ${out} ${opts})
          endif()
        endif()
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} ${cmd}
          DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64sdf.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # FONTS name=font.ttf|otf[:k64bake font options]
      foreach(fnt ${A_FONTS})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.[ot]tf)(:(.*))?$" _m "${fnt}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        separate_arguments(opts UNIX_COMMAND "${CMAKE_MATCH_4}")
        set(out ${outdir}/${name}.k64f)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${bake} font ${src} ${out} ${opts}
          DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64font.py VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
    endif()
    if(kind STREQUAL ROM AND A_ROMFS)
      get_filename_component(fsdir ${A_ROMFS} ABSOLUTE)
      file(GLOB_RECURSE fsfiles CONFIGURE_DEPENDS ${fsdir}/*)
      set(fsopts "")
      foreach(g ${A_ROMFS_PACK})
        list(APPEND fsopts --pack ${g})
      endforeach()
      set(out ${outdir}/romfs.k64fs)
      add_custom_command(OUTPUT ${out}
        COMMAND ${K64_PYTHON} ${K64_SDK_DIR}/tools/k64fs.py ${out} ${fsdir} ${fsopts}
        DEPENDS ${fsfiles} ${K64_SDK_DIR}/tools/k64fs.py ${K64_SDK_DIR}/tools/k64pack.py VERBATIM)
      list(APPEND pairs "k64_romfs=${out}")
      list(APPEND deps ${out})
    endif()
    if(kind STREQUAL ROM)
      set(pack ${K64_SDK_DIR}/tools/k64pack.py)
      foreach(p ${A_PACKED})
        # name=file.png:format, name=file.glb[:options] or name=any_file (drive letters
        # contain ':' too, so the extension anchors the split)
        if(p MATCHES "^([A-Za-z0-9_]+)=(.+\.(png|glb))(:(.*))?$")
          set(opts "${CMAKE_MATCH_5}")
        else()
          string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+)$" _m "${p}")
          set(opts "")
        endif()
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        set(in ${src})
        if(src MATCHES "\.png$")
          set(in ${outdir}/${name}.k64t)
          add_custom_command(OUTPUT ${in}
            COMMAND ${K64_PYTHON} ${bake} tex ${src} ${in} --format ${opts}
            DEPENDS ${src} ${bake} VERBATIM)
        elseif(src MATCHES "\.glb$")
          separate_arguments(mopts UNIX_COMMAND "${opts}")
          set(in ${outdir}/${name}.k64m)
          add_custom_command(OUTPUT ${in}
            COMMAND ${K64_PYTHON} ${bake} model ${src} ${in} ${mopts}
            DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64model.py VERBATIM)
        endif()
        set(out ${outdir}/${name}.k64z)
        add_custom_command(OUTPUT ${out}
          COMMAND ${K64_PYTHON} ${pack} ${in} ${out}
          DEPENDS ${in} ${pack} VERBATIM)
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
      # MEGATEX name=image.png[:k64bake megatex options] -> .k64mt (k64_megatex_init)
      foreach(m ${A_MEGATEX})
        string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+\.png)(:(.*))?$" _m "${m}")
        set(name ${CMAKE_MATCH_1})
        get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
        separate_arguments(opts UNIX_COMMAND "${CMAKE_MATCH_4}")
        set(out ${outdir}/${name}.k64mt)
        # ROMs of one directory sharing a megatexture (same name) bake it once
        get_property(baked DIRECTORY PROPERTY K64_MEGATEX_OUTS)
        if(NOT out IN_LIST baked)
          set_property(DIRECTORY APPEND PROPERTY K64_MEGATEX_OUTS ${out})
          add_custom_command(OUTPUT ${out}
            COMMAND ${K64_PYTHON} ${bake} megatex ${src} ${out} ${opts}
            DEPENDS ${src} ${bake} ${K64_SDK_DIR}/tools/k64megatex.py VERBATIM)
        endif()
        list(APPEND pairs "${name}=${out}")
        list(APPEND deps ${out})
      endforeach()
    endif()
    foreach(f ${files})
      string(REGEX MATCH "^([A-Za-z0-9_]+)=(.+)$" _m "${f}")
      get_filename_component(src ${CMAKE_MATCH_2} ABSOLUTE)
      list(APPEND pairs "${CMAKE_MATCH_1}=${src}")
      list(APPEND deps ${src})
    endforeach()
    if(pairs)
      string(TOLOWER ${kind} k)
      set(asm ${outdir}/${elf}_${k}_assets.S)
      if(kind STREQUAL RAM)
        set(sec rodata)
      else()
        set(sec rom)
      endif()
      add_custom_command(OUTPUT ${asm}
        COMMAND ${K64_PYTHON} ${bake} embed ${asm} --section ${sec} ${pairs}
        DEPENDS ${deps} ${bake} VERBATIM)
      set_source_files_properties(${asm} PROPERTIES OBJECT_DEPENDS "${deps}")
      target_sources(${elf} PRIVATE ${asm})
    endif()
  endforeach()
endfunction()
