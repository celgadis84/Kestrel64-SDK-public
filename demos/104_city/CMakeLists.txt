# The showcase's own car models (demo 101's generator, no assets).
set(own_cars ${CMAKE_CURRENT_BINARY_DIR}/own_cars.bin)
set(cars_dir ${CMAKE_CURRENT_SOURCE_DIR}/../101_drive)
file(GLOB car_json ${cars_dir}/cars/*/car.json ${cars_dir}/cars/*/lowpoly.json)
add_custom_command(OUTPUT ${own_cars}
  COMMAND ${Python3_EXECUTABLE} ${cars_dir}/make_cars.py ${own_cars}
  DEPENDS ${cars_dir}/make_cars.py ${cars_dir}/car_bake.py ${cars_dir}/car_pages.py ${cars_dir}/hero_tex.py ${car_json}
          ${K64_SDK_DIR}/tools/k64model.py ${K64_SDK_DIR}/tools/k64bake.py
  VERBATIM)
k64_add_rom(NAME 104_city SOURCES main.c ../common/showcase.c ../common/showcase_music.c ../common/owncars.c ../common/front.c TITLE "K64 104 CITY"
  FONTS "f_title=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 30 --chars 32,68,69,73,77,79,82,84,86"
        "f_menu=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 14 --chars 32-126"
  TEXTURES t_asphalt=../60_assets/assets/asphalt.png:rgba16+mips
           t_paving=../60_assets/assets/paving.png:rgba16+mips
           t_concrete=../60_assets/assets/concrete.png:rgba16+mips
           t_grass=../60_assets/assets/grass.png:rgba16+mips
           t_facade=../60_assets/assets/facade.png:rgba16+mips
           t_fglass=../60_assets/assets/facade_glass.png:rgba16+mips
           t_brick=../60_assets/assets/brick.png:rgba16+mips
           t_roof=../60_assets/assets/roof_flat.png:rgba16+mips
           t_bark=../60_assets/assets/bark.png:rgba16+mips
           t_leaves=../60_assets/assets/leaves.png:rgba16
  MODELS "soldier=${CMAKE_CURRENT_SOURCE_DIR}/../102_fps/soldier.glb:--materials --lods 900,450,150w"
         "hero_glb=${CMAKE_CURRENT_SOURCE_DIR}/../103_tps/hero.glb:--materials --lods 900,450,150w"
  MUSIC song=../common/music/city.mid
  ROM_FILES own_cars_rom=${own_cars})
