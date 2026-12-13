// kestrel64-sdk — cockpit / hood camera: rigid on the vehicle (yaw, pitch, roll), the look input
// glances left/right and springs back.
#pragma once
#include "core.h"

typedef struct {
  k64_vec3_t offset;             // eye in vehicle space: x right, y up, z forward
  float fov;
  float glance_max, glance_time;
  float _glance, _gv;
} k64_cam_cockpit_t;

// Zeroes *c and sets the defaults (offset 0,1.1,0.3; fov 75 deg; glance 80 deg in 0.15 s).
void k64_cam_cockpit_init(k64_cam_cockpit_t *c);
// pos/yaw/pitch/roll: vehicle pose (rad; roll + raises the right side). `in` may be NULL; in->look_x
// glances the head left/right up to glance_max and springs back.
void k64_cam_cockpit_update(k64_cam_cockpit_t *c, k64_vec3_t pos, float yaw, float pitch, float roll,
                            const k64_cam_input_t *in, float dt, k64_view_t *out);
