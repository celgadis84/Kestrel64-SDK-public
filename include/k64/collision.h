// kestrel64-sdk — collision kits, all at once. Not one physics engine: several small kits, one
// per gameplay style, each its own module (k64/col/*.h, src/col/*.c); include just the ones a
// game uses, or this header for all of them. Unused kits cost nothing (the linker drops them).
//
//   tile2d   platformer / 2D: box vs tilemap, one-way platforms, slopes, grid ray
//   mesh     FPS / TPS: capsule vs static triangle mesh (grid), step-up, ground snap, rays
//   city     open city: building boxes in a sector grid over a ground plane, rays, push-out
//   hash     moving actors (cars, people): per-frame spatial hash, neighbour queries, pairs
//
// Shared shapes and primitive tests (AABB, segment vs box / triangle / sphere, closest
// points, sphere push-out, slide): k64/col/core.h.
#pragma once
#include "col/core.h"
#include "col/tile2d.h"
#include "col/mesh.h"
#include "col/trigger.h"
#include "col/city.h"
#include "col/hash.h"
