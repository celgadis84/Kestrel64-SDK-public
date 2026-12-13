// kestrel64-sdk — baked gameplay level (.k64l): everything a level needs besides its look,
// cooked offline from the same glTF scene the world baker draws (tools/k64level.py):
//
//   collision mesh   with its x / z grid already built (k64/col/mesh.h, nothing built at load)
//   kinematic bodies local meshes + grids, placement, a motion (ping-pong move, spin)
//   paths            2.5D tracks (k64/ctl/path.h), corner distances baked
//   triggers         boxes with an id, optionally riding a body (k64/col/trigger.h)
//   spawns           named points with a yaw
//
// Loading only points the runtime structs at the blob's arrays (the blob stays in RAM and is
// written to: grid visit stamps). Objects are found by the hash of their glTF node name.
// Blender naming (prefix of the object name): col* = level collision, kin_* = body (custom
// properties move = [x, y, z] metres, period seconds, spin rad/s, phase 0..1), path_* = edge
// chain (a curve converted to mesh), trig_* = box (property id), spawn_* = empty. A trig_*
// parented to a kin_* rides it.
#pragma once
#include "col/mesh.h"
#include "col/trigger.h"
#include "ctl/path.h"

typedef struct {
  k64_vec3_t base;               // placement at t = 0
  float base_yaw;
  k64_vec3_t move;               // ping-pong offset (eased), over `period` seconds
  float period, spin, phase;     // spin: rad / s; phase: 0..1 of the period
} k64_level_motion_t;

typedef struct {
  k64_vec3_t pos;
  float yaw;
  u32 name;                      // k64_level_hash of the node name
} k64_level_spawn_t;

typedef struct {
  k64_colmesh_t mesh;            // level collision (bodies attached)
  k64_colmesh_t *kin_mesh;       // nkin local meshes
  k64_colkin_t *kin;
  k64_level_motion_t *motion;
  const u32 *kin_name;
  u16 nkin, npath, ntrig, nspawn;
  k64_path_t *path;
  const u32 *path_name;
  k64_trigger_t *trig;
  const u32 *trig_name;
  const k64_level_spawn_t *spawn;
} k64_level_t;

// Bytes of runtime structs k64_level_load needs for this blob.
u32 k64_level_mem_size(const void *blob);
// Points *lv at the blob (16-byte aligned, kept in RAM) using mem for the structs. False on a bad
// blob or a small mem.
bool k64_level_load(k64_level_t *lv, void *blob, void *mem, u32 mem_size);
// Places every body for time t (seconds): base + move * (1 - cos(2 pi (t / period + phase))) / 2,
// yaw base + spin * t. Call once per tick before moving anything (keeps the previous placement
// for riding).
void k64_level_update(k64_level_t *lv, float t);
// Name hash of the baker (FNV-1a 32 of the glTF node name).
u32 k64_level_hash(const char *name);
// Lookups by node name; -1 / NULL when missing.
s32 k64_level_kin(const k64_level_t *lv, const char *name);
const k64_path_t *k64_level_path(const k64_level_t *lv, const char *name);
const k64_level_spawn_t *k64_level_spawn(const k64_level_t *lv, const char *name);
