#!/bin/sh
# Builds the Blender cars: bake_all.sh <render|export> [styles...]
# render: review images into $OUT (default .); export: cars/<style>/ next to this folder.
BL=${BLENDER:-"/c/Program Files/Blender Foundation/Blender 5.2/blender.exe"}
HERE=$(cd "$(dirname "$0")" && pwd)
mode=$1; shift
[ $# -eq 0 ] && set -- saloon hatch estate coupe super
for st in "$@"; do
  if [ "$mode" = export ]; then out="$HERE/../cars/$st"; mkdir -p "$out"; else out=${OUT:-.}; fi
  "$BL" -b --python "$HERE/carbl.py" -- "$st" "$out" "$mode" 2>&1 | grep '^carbl' || echo "carbl: $st FAILED"
done
