// kestrel64-sdk — 2D rigid bodies, internal declarations shared by body2d.c and step2d.c.
#pragma once
#include <k64/phys/body2d.h>

// Recomputes the cached rotation, world vertices / normals and the AABB from the pose.
void k64_b2_refresh(k64_b2body_t *b);
