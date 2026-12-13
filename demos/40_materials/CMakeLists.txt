k64_add_rom(NAME 40_materials SOURCES main.c TITLE "K64 40 MATERIALS"
  MODELS "mats=${CMAKE_CURRENT_SOURCE_DIR}/materials.glb:--materials --mat-fmt Quadrants=rgba16,Big=ci8")
