// kestrel64-sdk — trigger volumes: boxes that report when a character's capsule enters, stays in
// and leaves them (checkpoints, doors, damage zones, camera switches, level exits). A volume can
// ride a kinematic body (k64/col/mesh.h): its box is then in the body's local space and follows
// its placement. The test is the capsule's upright cylinder (feet .. feet + height, radius)
// against the box: exact for boxes in world space and on bodies turned by any yaw.
#pragma once
#include "mesh.h"

typedef struct {
  k64_aabb_t box;                // world space, or the body's local space when kin is set
  const k64_colkin_t *kin;       // body it rides, or NULL
  u16 id;                        // the game's
  bool inside;                   // state for k64_trigger_update (one tracked mover per volume)
} k64_trigger_t;

enum {
  K64_TRIG_OUT = 0,
  K64_TRIG_ENTER,
  K64_TRIG_STAY,
  K64_TRIG_EXIT,
};

// Does the capsule (feet, radius, height) overlap the volume now? Stateless.
bool k64_trigger_overlap(const k64_trigger_t *t, k64_vec3_t feet, float radius, float height);
// Updates t->inside for this mover and returns K64_TRIG_ENTER / STAY / EXIT / OUT.
u8 k64_trigger_update(k64_trigger_t *t, const k64_colmesh_mover_t *mv);
// The same over n volumes: calls fn(user, volume, event) for every ENTER / EXIT (not STAY);
// returns how many volumes the mover is in.
u32 k64_trigger_update_all(k64_trigger_t *t, u32 n, const k64_colmesh_mover_t *mv,
                           void (*fn)(void *user, k64_trigger_t *t, u8 event), void *user);
