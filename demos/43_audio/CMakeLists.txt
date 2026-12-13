# Procedural sines (mkwav.py), baked at build time into stream blobs (k64bake.py stream).
set(snd ${CMAKE_CURRENT_BINARY_DIR}/snd)
set(bake ${K64_SDK_DIR}/tools/k64bake.py)
set(bake_deps ${bake} ${K64_SDK_DIR}/tools/k64stream.py ${K64_SDK_DIR}/tools/k64adpcm.py)
add_custom_command(OUTPUT ${snd}/stereo.wav ${snd}/mono.wav ${snd}/once.wav ${snd}/small.wav
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mkwav.py ${snd}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/mkwav.py VERBATIM)
# name  source  options
function(k64_bake_stream name src)
  add_custom_command(OUTPUT ${snd}/${name}.k64s
    COMMAND ${Python3_EXECUTABLE} ${bake} stream ${snd}/${src}.wav ${snd}/${name}.k64s ${ARGN}
    DEPENDS ${snd}/${src}.wav ${bake_deps} VERBATIM)
endfunction()
k64_bake_stream(st_pcm stereo --stereo --format pcm --loop 0)
k64_bake_stream(st_adpcm stereo --stereo --format adpcm --loop 0 --seek-every 4096)
k64_bake_stream(mono_pcm mono --format pcm --loop 0)
k64_bake_stream(mono_adpcm mono --format adpcm --loop 0 --seek-every 4096)
k64_bake_stream(once_adpcm once --format adpcm --seek-every 2048)
k64_bake_stream(once_pcm once --format pcm)
k64_bake_stream(small_adpcm small --format adpcm --loop 0 --seek-every 1024)
k64_bake_stream(small_pcm small --format pcm --loop 0)
k64_add_rom(NAME 43_audio SOURCES main.c TITLE "K64 43 AUDIO"
            ROM_FILES st_pcm=${snd}/st_pcm.k64s st_adpcm=${snd}/st_adpcm.k64s
                      small_adpcm=${snd}/small_adpcm.k64s small_pcm=${snd}/small_pcm.k64s
                      mono_pcm=${snd}/mono_pcm.k64s mono_adpcm=${snd}/mono_adpcm.k64s
                      once_adpcm=${snd}/once_adpcm.k64s once_pcm=${snd}/once_pcm.k64s)
