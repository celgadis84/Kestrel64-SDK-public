set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${gen})
set(level ${gen}/level.k64w)
# level.glb comes from art/make_level.py (Blender): the build only bakes it.
add_custom_command(OUTPUT ${level}
  COMMAND ${K64_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/art/bake_level.py world ${CMAKE_CURRENT_SOURCE_DIR}/level.glb ${level}
          --cell 10 --eye 1.6 --samples 8 --eye-mat asphalt,conc_floor,tile,grate --mat-fmt default=ci4 --draw-facing 8 --draw-pvs
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/level.glb ${CMAKE_CURRENT_SOURCE_DIR}/art/bake_level.py ${K64_SDK_DIR}/tools/k64bake.py ${K64_SDK_DIR}/tools/k64world.py
  VERBATIM)
add_custom_target(102_fps_gen DEPENDS ${level})

k64_add_rom(NAME 102_fps SOURCES main.c ../common/showcase.c ../common/front.c TITLE "K64 102 FPS"
  FONTS "f_title=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 34 --chars 32-90"
        "f_menu=${K64_SDK_DIR}/assets/fonts/Lato.ttf:--size 16 --chars 32-126"
  TEXTURES t_grass=../60_assets/assets/grass.png:rgba16+mips
           t_crate=assets/crate.png:rgba16+mips
           t_metal=assets/metal.png:rgba16+mips
           t_fence=assets/fence.png:rgba16
           t_facade=art/level_tex/facade.png:rgba16+mips
  MODELS "soldier=${CMAKE_CURRENT_SOURCE_DIR}/soldier.glb:--materials --lods 900,450,150w"
         "gun_carbine=${CMAKE_CURRENT_SOURCE_DIR}/gun_carbine.glb:--materials --mat-fmt default=ci4 --tris 350 --painter=0.15,-0.085,-0.4,0.14/0.075,-0.0818,-0.36,0.07/0,-0.0786,-0.32,0"
         "gun_smg=${CMAKE_CURRENT_SOURCE_DIR}/gun_smg.glb:--materials --mat-fmt default=ci4 --tris 350 --painter=0.15,-0.085,-0.4,0.14/0.075,-0.0806,-0.36,0.07/0,-0.0761,-0.32,0"
         "gun_shotgun=${CMAKE_CURRENT_SOURCE_DIR}/gun_shotgun.glb:--materials --mat-fmt default=ci4 --tris 350 --painter=0.15,-0.085,-0.4,0.14/0.075,-0.0781,-0.36,0.07/0,-0.0712,-0.32,0"
         "gun_sniper=${CMAKE_CURRENT_SOURCE_DIR}/gun_sniper.glb:--materials --mat-fmt default=ci4 --tris 350 --painter=0.15,-0.085,-0.4,0.14/0.075,-0.0964,-0.36,0.07/0,-0.1078,-0.32,0"
         "gun_lmg=${CMAKE_CURRENT_SOURCE_DIR}/gun_lmg.glb:--materials --mat-fmt default=ci4 --tris 350 --painter=0.15,-0.085,-0.4,0.14/0.075,-0.0897,-0.36,0.07/0,-0.0944,-0.32,0"
         "gun_pistol=${CMAKE_CURRENT_SOURCE_DIR}/gun_pistol.glb:--materials --mat-fmt default=ci4 --tris 250 --painter=0.1,-0.095,-0.36,0.07/0.05,-0.0764,-0.34,0.035/0,-0.0578,-0.32,0"
  ROM_FILES levelw=${level})
add_dependencies(102_fps.elf 102_fps_gen)
