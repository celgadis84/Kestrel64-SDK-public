// kestrel64-sdk — sine / cosine of binary angles (0x10000 = one turn).
//
// Dependency free (no SDK types, no includes): code built against other headers (other
// integer typedefs, its own libc) can take it alone. k64/fmath.h includes it.
//
// Cost (VR4300): fold on the integer bits, one int -> float convert, 4 mul + 3 add. A
// 4096-entry float table is 16 KiB, twice the D-cache: a lookup is often a ~40 cycle miss,
// and it is less exact (the angle truncated to 12 bits, ~1.5e-3 error; here ~1e-4).
#pragma once

// sin of the binary angle a (low 16 bits used; 0x4000 = pi / 2). Absolute error ~1e-4.
static inline __attribute__((always_inline)) float k64_sinb(unsigned int a) {
  int v = (short)a;                          // [-0x8000, 0x7FFF]: (-pi, pi)
  if (v > 0x4000) v = 0x8000 - v;            // sin(pi - r) = sin r
  else if (v < -0x4000) v = -0x8000 - v;
  float r = (float)v * 9.58737992e-5f;       // 2 pi / 0x10000: [-pi / 2, pi / 2]
  float r2 = r * r;
  return r * (1.f + r2 * (-0.16666654f + r2 * (0.0083321608f + r2 * -0.00019515296f)));
}

// cos of the binary angle a (cos x = sin(x + pi / 2)). Absolute error ~1e-4.
static inline __attribute__((always_inline)) float k64_cosb(unsigned int a) {
  return k64_sinb(a + 0x4000);
}

// Out-of-line k64_sinb / k64_cosb (src/rt/fmath.c): for code that calls them from hundreds of
// places, where the inlined polynomial would cost more in I-cache misses than the call.
float k64_sinb_call(unsigned int a);
float k64_cosb_call(unsigned int a);
