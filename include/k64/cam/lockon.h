// kestrel64-sdk — target lock camera: behind the player on the enemy line, raised and shifted to
// the side, framing both.
#pragma once
#include "core.h"

typedef struct {
  float dist, height, side;      // behind the player, above, to the right
  float frame;                   // look point along player -> enemy (0 player, 1 enemy)
  float follow, fov;
  k64_vec3_t _eye, _ev, _at, _av;
  bool _started;
} k64_cam_lockon_t;

// Zeroes *c and sets the defaults (dist 4, height 2, side 1, frame 0.4, follow 0.15 s, fov 60 deg).
void k64_cam_lockon_init(k64_cam_lockon_t *c);
// player/enemy: world positions. The eye sits behind the player on the enemy line (horizontal),
// the look point is lerp(player, enemy, frame). First call snaps, later ones are smoothed.
void k64_cam_lockon_update(k64_cam_lockon_t *c, k64_vec3_t player, k64_vec3_t enemy, float dt, k64_view_t *out);
