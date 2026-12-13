#!/bin/sh
# Rebuilds the Blender-made assets: weapons (../gun_*.glb, ../guns.h) and level (../level.glb, ../level.h).
# PREVIEW=<dir> also renders the comparison views of the weapons.
set -e
cd "$(dirname "$0")"
BLENDER="${BLENDER:-/c/Program Files/Blender Foundation/Blender 5.2/blender.exe}"
python paint_tex.py
python paint_level.py
"$BLENDER" -b --python make_guns.py -- ${PREVIEW:+"$(cygpath -m "$PREVIEW")"} 2>&1 | grep -E "^GUN|Error|Traceback" || true
"$BLENDER" -b --python make_level.py 2>&1 | grep -E "^LEVEL|Error|Traceback" || true
