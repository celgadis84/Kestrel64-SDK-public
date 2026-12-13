#!/usr/bin/env python3
# Bakes level.glb with a coarser vertex lattice than the world baker's default (about 16 mm a step).
# Every sector has its own s15.16 matrix: the rounding of its coefficients times the distance to the
# sector origin, in lattice steps, is what parts two sectors along their shared edge. Fewer steps per
# metre closes those cracks; 16 mm is still below what the geometry of this level can show.
# Same arguments as `k64bake.py world`.
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'tools'))
import k64bake
import k64world

k64world.VREF_EXTENT = 512.0
if __name__ == "__main__":   # spawned PVS workers re-import this file: they must not bake again
    k64bake.main()
