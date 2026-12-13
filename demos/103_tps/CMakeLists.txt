k64_add_rom(NAME 103_tps SOURCES main.c ../common/showcase.c ../common/front.c TITLE "K64 103 TPS"
  FONTS "f_title=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 34 --chars 32-90"
        "f_menu=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 16 --chars 32-126"
  TEXTURES t_paving=../60_assets/assets/paving.png:rgba16+mips
           t_plaster=../60_assets/assets/concrete.png:rgba16+mips
           t_brick=../60_assets/assets/brick.png:rgba16+mips
           t_roof=../60_assets/assets/roof_tiles.png:rgba16+mips
           t_grass=../60_assets/assets/grass.png:rgba16+mips
           t_crate=../102_fps/assets/crate.png:rgba16+mips
           t_metal=../102_fps/assets/metal.png:rgba16+mips
           t_bark=../60_assets/assets/bark.png:rgba16+mips
           t_leaves=../60_assets/assets/leaves.png:rgba16
  MODELS "soldier=${CMAKE_CURRENT_SOURCE_DIR}/../102_fps/soldier.glb:--materials --lods 900,450,150w"
         "hero_glb=${CMAKE_CURRENT_SOURCE_DIR}/hero.glb:--materials --lods 900,450,150w")
