# 2D signed-distance-field fonts and shapes: Lato baked as a 14-texel SDF atlas (spread 2) and
# as a plain bitmap atlas of the same size (the comparison), plus four procedural shapes.
k64_add_rom(NAME 47_sdf SOURCES main.c TITLE "K64 47 SDF"
  SDFS "sdf_lato=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 14 --spread 2 --chars 32-126"
       "sdf_lato_bmp=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 14 --spread 2 --chars 32-126 --coverage"
       "sdf_shapes=@shapes:--cell 32 --spread 4")
