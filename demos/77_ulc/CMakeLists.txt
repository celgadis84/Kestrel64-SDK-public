# ULC music: data/music.k64u is committed (baked from mkmusic.py with tools/k64ulc.py, which
# needs the reference encoder), so the build has no encoder dependency.
k64_add_rom(NAME 77_ulc SOURCES main.c TITLE "K64 77 ULC"
            ROM_FILES music=${CMAKE_CURRENT_SOURCE_DIR}/data/music.k64u)
