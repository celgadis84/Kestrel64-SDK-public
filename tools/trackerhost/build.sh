#!/bin/sh
# Builds the host tracker renderer (needs gcc; run from the SDK root, e.g. inside WSL).
set -e
OUT=${1:-build-trackerhost}
mkdir -p "$OUT"
gcc -std=gnu11 -O2 -DK64_HOST -Iinclude -Wall -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast \
  tools/trackerhost/trackerhost.c src/audio/tracker.c src/audio/mixer.c -lm -o "$OUT/trackerhost"
