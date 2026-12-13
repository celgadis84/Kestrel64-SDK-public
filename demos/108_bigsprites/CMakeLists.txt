# Demo 108 — big sprites (k64/bsprite.h): 64..112 px shaded animated characters, each frame its own
# CI8 texels drawn by the k2d blit list, over a four layer parallax. Art: art/gen.py (procedural,
# original; the PNGs and manifests next to it are committed).
set(art ${CMAKE_CURRENT_SOURCE_DIR}/art)
k64_add_rom(NAME 108_bigsprites SOURCES main.c TITLE "K64 108 BIGSPRITES"
  SHEETS hero=${art}/hero.json golem=${art}/golem.json mobs=${art}/mobs.json
  TEXTURES l_clouds=${art}/back/clouds.png:ci8
           l_mount=${art}/back/mount.png:ci8
           l_hills=${art}/back/hills.png:ci8
           l_bush=${art}/back/bush.png:ci8)
