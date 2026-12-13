# The demo's own car models (generated, no assets).
set(own_cars ${CMAKE_CURRENT_BINARY_DIR}/own_cars.bin)
file(GLOB car_json ${CMAKE_CURRENT_SOURCE_DIR}/cars/*/car.json ${CMAKE_CURRENT_SOURCE_DIR}/cars/*/lowpoly.json)
add_custom_command(OUTPUT ${own_cars}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/make_cars.py ${own_cars}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/make_cars.py ${CMAKE_CURRENT_SOURCE_DIR}/car_bake.py ${CMAKE_CURRENT_SOURCE_DIR}/car_pages.py ${CMAKE_CURRENT_SOURCE_DIR}/hero_tex.py ${car_json}
          ${K64_SDK_DIR}/tools/k64model.py ${K64_SDK_DIR}/tools/k64bake.py
  VERBATIM)
k64_add_rom(NAME 101_drive SOURCES main.c ../common/showcase.c ../common/owncars.c ../common/showcase_music.c ../common/front.c TITLE "K64 101 DRIVE"
  FONTS "f_title=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 34 --chars 32-90"
        "f_menu=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 16 --chars 32-126"
  TEXTURES t_track=assets/track.png:i4+mips
           t_dirt=assets/dirt.png:rgba16+mips
           t_kerb=assets/kerb.png:rgba16+mips
           t_armco=assets/armco.png:rgba16+mips
           t_chequer=assets/chequer.png:rgba16+mips
           t_grass=../60_assets/assets/grass.png:rgba16+mips
           t_concrete=../60_assets/assets/concrete.png:rgba16+mips
           t_leaves=../60_assets/assets/leaves.png:rgba16
           t_crowd=assets/crowd.png:rgba16
           t_tyre=../60_assets/assets/tyre.png:rgba16
           t_wheel=../60_assets/assets/wheel.png:rgba16
  MUSIC song=../common/music/drive.mid
  ROM_FILES own_cars_rom=${own_cars})
