# Model viewer: the showcase's own models (cars from demo 101's generator, no assets).
set(own_cars ${CMAKE_CURRENT_BINARY_DIR}/own_cars.bin)
set(cars_dir ${CMAKE_CURRENT_SOURCE_DIR}/../101_drive)
file(GLOB car_json ${cars_dir}/cars/*/car.json ${cars_dir}/cars/*/lowpoly.json)
add_custom_command(OUTPUT ${own_cars}
  COMMAND ${Python3_EXECUTABLE} ${cars_dir}/make_cars.py ${own_cars}
  DEPENDS ${cars_dir}/make_cars.py ${cars_dir}/car_bake.py ${cars_dir}/car_pages.py ${cars_dir}/hero_tex.py ${car_json}
          ${K64_SDK_DIR}/tools/k64model.py ${K64_SDK_DIR}/tools/k64bake.py
  VERBATIM)
k64_add_rom(NAME 105_models SOURCES main.c ../common/owncars.c ../common/showcase.c ../common/front.c TITLE "K64 105 MODELS"
  FONTS "f_title=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 34 --chars 32-90"
        "f_menu=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 16 --chars 32-126"
  TEXTURES t_metal=../102_fps/assets/metal.png:rgba16+mips
  MODELS "soldier=${CMAKE_CURRENT_SOURCE_DIR}/../102_fps/soldier.glb:--materials --lods 900,450"
         "hero_glb=${CMAKE_CURRENT_SOURCE_DIR}/../103_tps/hero.glb:--materials --lods 900,450"
         "gun=${CMAKE_CURRENT_SOURCE_DIR}/../102_fps/gun_carbine.glb:--materials"
         "boat_red=${CMAKE_CURRENT_SOURCE_DIR}/../100_sea/boat_red.glb:--materials --mat-fmt default=ci8,hull=ci4"
  ROM_FILES own_cars_rom=${own_cars})
