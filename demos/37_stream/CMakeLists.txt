# Procedural sines (mkwav.py), baked at build time into stream blobs (k64bake.py stream).
set(snd ${CMAKE_CURRENT_BINARY_DIR}/snd)
set(bake ${K64_SDK_DIR}/tools/k64bake.py)
set(bake_deps ${bake} ${K64_SDK_DIR}/tools/k64stream.py ${K64_SDK_DIR}/tools/k64adpcm.py)
add_custom_command(OUTPUT ${snd}/tone.wav ${snd}/short.wav
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mkwav.py ${snd}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/mkwav.py VERBATIM)
add_custom_command(OUTPUT ${snd}/tone_pcm.k64s
  COMMAND ${Python3_EXECUTABLE} ${bake} stream ${snd}/tone.wav ${snd}/tone_pcm.k64s --format pcm --loop 0
  DEPENDS ${snd}/tone.wav ${bake_deps} VERBATIM)
add_custom_command(OUTPUT ${snd}/tone_adpcm.k64s
  COMMAND ${Python3_EXECUTABLE} ${bake} stream ${snd}/tone.wav ${snd}/tone_adpcm.k64s --format adpcm --loop 0
  DEPENDS ${snd}/tone.wav ${bake_deps} VERBATIM)
add_custom_command(OUTPUT ${snd}/tone_adpcm_raw.k64s
  COMMAND ${Python3_EXECUTABLE} ${bake} stream ${snd}/tone.wav ${snd}/tone_adpcm_raw.k64s --format adpcm --loop 0 --no-compress
  DEPENDS ${snd}/tone.wav ${bake_deps} VERBATIM)
add_custom_command(OUTPUT ${snd}/short_pcm.k64s
  COMMAND ${Python3_EXECUTABLE} ${bake} stream ${snd}/short.wav ${snd}/short_pcm.k64s --format pcm
  DEPENDS ${snd}/short.wav ${bake_deps} VERBATIM)
k64_add_rom(NAME 37_stream SOURCES main.c TITLE "K64 37 STREAM" ROMFS data
            ROM_FILES tone_pcm=${snd}/tone_pcm.k64s tone_adpcm=${snd}/tone_adpcm.k64s
                      tone_adpcm_raw=${snd}/tone_adpcm_raw.k64s
                      short_pcm=${snd}/short_pcm.k64s)
