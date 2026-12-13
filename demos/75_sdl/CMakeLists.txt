k64_add_rom(NAME 75_sdl SOURCES main.c LIBS k64_sdl TITLE "K64 75 SDL")
# A/B test builds (tools/test): same frozen frame through the RDP and the CPU presenter
foreach(m RDP CPU)
  string(TOLOWER ${m} l)
  k64_add_rom(NAME 75_sdl_${l} SOURCES main.c LIBS k64_sdl TITLE "K64 75 SDL ${m}")
  target_compile_definitions(75_sdl_${l}.elf PRIVATE DEMO75_TEST=K64SDL_PRESENT_${m})
endforeach()
