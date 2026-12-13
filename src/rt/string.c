// kestrel64-sdk — freestanding mem* (the compiler emits calls to these).
// 64-bit moves when both pointers share 8-byte alignment: VR4300 does ld/sd in one cycle
// on a D$ hit, so wide copies halve the instruction count versus word loops.
// Large fills / copies into KSEG0 claim each destination line they overwrite whole with
// create-dirty: a store miss would first read the 16-byte line from RDRAM only to overwrite it.
// Never on KSEG1 (uncached) or TLB-mapped addresses, nor when source and destination overlap
// (the claimed line could hold source bytes not read yet).
#include <k64/hw.h>
#include <k64/cpu.h>

enum { CD_MIN = 64 };   // below this the head / tail stores dominate

static inline int cd_ok(u32 a, size_t n) { return a >= 0x80000000u && a + n <= 0xA0000000u && a + n > a; }

static void copy(u8 *d, const u8 *s, size_t n, int cd) {
  // Same offset mod 8: head bytes up to 8-byte alignment, doublewords (4 per loop), then the rest.
  if ((((u32)d ^ (u32)s) & 7) == 0) {
    while (n && ((u32)d & 7)) { *d++ = *s++; n--; }
    u64 *d8 = (u64*)d; const u64 *s8 = (const u64*)s;
    if (cd && n >= CD_MIN) {
      if ((u32)d8 & 8) { *d8++ = *s8++; n -= 8; }
      while (n >= 32) { K64_CACHE_OP(K64_D_CREATE_DIRTY, d8); K64_CACHE_OP(K64_D_CREATE_DIRTY, d8 + 2);
                        u64 a = s8[0], b = s8[1], c = s8[2], e = s8[3];
                        d8[0] = a; d8[1] = b; d8[2] = c; d8[3] = e; d8 += 4; s8 += 4; n -= 32; }
    }
    while (n >= 32) { u64 a = s8[0], b = s8[1], c = s8[2], e = s8[3];
                      d8[0] = a; d8[1] = b; d8[2] = c; d8[3] = e; d8 += 4; s8 += 4; n -= 32; }
    while (n >= 8)  { *d8++ = *s8++; n -= 8; }
    d = (u8*)d8; s = (const u8*)s8;
  } else if ((((u32)d ^ (u32)s) & 3) == 0) {   // only mod 4 matches: word copies
    while (n && ((u32)d & 3)) { *d++ = *s++; n--; }
    u32 *d4 = (u32*)d; const u32 *s4 = (const u32*)s;
    // 4 words per loop: loads grouped before stores, a third of the loop overhead per byte.
    while (n >= 16) { u32 a = s4[0], b = s4[1], c = s4[2], e = s4[3];
                      d4[0] = a; d4[1] = b; d4[2] = c; d4[3] = e; d4 += 4; s4 += 4; n -= 16; }
    while (n >= 4) { *d4++ = *s4++; n -= 4; }
    d = (u8*)d4; s = (const u8*)s4;
  }
  while (n--) *d++ = *s++;
}

void *memcpy(void *restrict dst, const void *restrict src, size_t n) {
  u32 d = (u32)dst, s = (u32)src;
  copy(dst, src, n, n >= CD_MIN && cd_ok(d, n) && (d + n + 16 <= s || s + n + 16 <= d));
  return dst;
}

// Forward copy is safe unless dst lies inside (src, src + n): then copy backwards.
void *memmove(void *dst, const void *src, size_t n) {
  u8 *d = dst; const u8 *s = src;
  if (d <= s || d >= s + n) { copy(d, s, n, 0); return dst; }
  while (n--) d[n] = s[n];
  return dst;
}

// Byte replicated to 64 bits and stored as doublewords; head and tail are bytewise.
void *memset(void *dst, int c, size_t n) {
  u8 *d = dst;
  u64 v = (u8)c; v |= v << 8; v |= v << 16; v |= v << 32;
  while (n && ((u32)d & 7)) { *d++ = (u8)c; n--; }
  u64 *d8 = (u64*)d;
  if (n >= CD_MIN && cd_ok((u32)d8, n)) {
    if ((u32)d8 & 8) { *d8++ = v; n -= 8; }
    while (n >= 32) { K64_CACHE_OP(K64_D_CREATE_DIRTY, d8); K64_CACHE_OP(K64_D_CREATE_DIRTY, d8 + 2);
                      d8[0] = v; d8[1] = v; d8[2] = v; d8[3] = v; d8 += 4; n -= 32; }
  }
  while (n >= 32) { d8[0] = v; d8[1] = v; d8[2] = v; d8[3] = v; d8 += 4; n -= 32; }
  while (n >= 8)  { *d8++ = v; n -= 8; }
  d = (u8*)d8;
  while (n--) *d++ = (u8)c;
  return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
  const u8 *x = a, *y = b;
  for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
  return 0;
}

size_t strlen(const char *s) { const char *p = s; while (*p) p++; return (size_t)(p - s); }

int strcmp(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return (u8)*a - (u8)*b;   // compared as unsigned char
}

int strncmp(const char *a, const char *b, size_t n) {
  for (; n; n--, a++, b++) if (*a != *b || !*a) return (u8)*a - (u8)*b;
  return 0;
}
