// kestrel64-sdk — fixed camera spots switched by trigger boxes (survival horror, adventure,
// classic 3D platformer rooms). Each spot either pans to track the target or holds a framing;
// a spot change cuts or blends.
#pragma once
#include "core.h"

typedef struct {
  k64_vec3_t lo, hi;             // trigger box: active while the target is inside
  k64_vec3_t pos, look;          // camera position; look point when not tracking
  float fov;
  bool track;                    // pan to follow the target instead of the fixed look point
} k64_cam_spot_t;

typedef struct {
  const k64_cam_spot_t *spots;
  u32 count;
  float blend;                   // transition seconds on a spot change (0 = hard cut)
  float track_time;              // pan smoothing when tracking
  u32 cur;                       // active spot
  k64_vec3_t _at, _av;
  k64_cam_blend_t _b;
  k64_view_t _last;
  bool _started;
} k64_cam_fixed_t;

// Zeroes *c; `spots` (not copied, must outlive the camera) holds `count` spots. Defaults: blend
// 0.5 s, track_time 0.2 s, spot 0.
void k64_cam_fixed_init(k64_cam_fixed_t *c, const k64_cam_spot_t *spots, u32 count);
// Keeps the current spot while the target stays in its box (hysteresis where boxes overlap);
// outside every box the last spot stays.
void k64_cam_fixed_update(k64_cam_fixed_t *c, k64_vec3_t target, float dt, k64_view_t *out);
