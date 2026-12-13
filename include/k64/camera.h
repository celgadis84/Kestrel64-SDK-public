// kestrel64-sdk — camera kit, all types at once. Each type is its own module (k64/cam/*.h,
// src/cam/*.c); include just the ones a game uses, or this header for all of them. Unused
// types cost nothing (the linker drops them).
//
//   fps      first person              orbit    inspect / turntable
//   tps      third person follow       chase    vehicle, behind the heading
//   cockpit  vehicle first person      topdown  top-down / isometric
//   side     2.5D side scroller        fixed    fixed spots by trigger box
//   rail     camera on a path          lockon   target lock
//   fly      free debug camera         shake    trauma shake modifier
//   spring   spring arm (sphere swept boom)
//
// Shared parts (view, smoothing, stick curve, spline, blend between cameras): k64/cam/core.h.
#pragma once
#include "cam/core.h"
#include "cam/fps.h"
#include "cam/tps.h"
#include "cam/orbit.h"
#include "cam/chase.h"
#include "cam/cockpit.h"
#include "cam/topdown.h"
#include "cam/side.h"
#include "cam/fixed.h"
#include "cam/rail.h"
#include "cam/lockon.h"
#include "cam/fly.h"
#include "cam/shake.h"
#include "cam/spring.h"
