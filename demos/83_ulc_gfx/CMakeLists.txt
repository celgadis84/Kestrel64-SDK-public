# RSP arbiter test: kgfx cubes every frame + ULC music with the DCT-IV on the RSP (k64/rsp.h).
k64_add_rom(NAME 83_ulc_gfx SOURCES main.c TITLE "K64 83 ULC GFX"
            ROM_FILES music=${CMAKE_CURRENT_SOURCE_DIR}/../77_ulc/data/music.k64u)
