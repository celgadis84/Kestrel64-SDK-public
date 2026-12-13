k64_add_rom(NAME 100_sea SOURCES main.c ../common/showcase.c ../common/showcase_music.c ../common/front.c TITLE "K64 100 SEA RACE"
  FONTS "f_title=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 34 --chars 32-90"
        "f_menu=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 16 --chars 32-126"
  MUSIC song=../common/music/sea.mid race=../common/music/race.mid calm=../common/music/calm.mid
  MODELS "boat_red=${CMAKE_CURRENT_SOURCE_DIR}/boat_red.glb:--materials --mat-fmt default=ci8,hull=ci4"
         "boat_blue=${CMAKE_CURRENT_SOURCE_DIR}/boat_blue.glb:--materials --mat-fmt default=ci8,hull=ci4"
         "boat_yellow=${CMAKE_CURRENT_SOURCE_DIR}/boat_yellow.glb:--materials --mat-fmt default=ci8,hull=ci4")
