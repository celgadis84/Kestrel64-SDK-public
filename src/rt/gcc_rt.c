// K64_GCC: libgcc helpers gcc calls for __builtin_clz/ctz/popcount on mips3 (no such instructions);
// clang expands those inline and never references these.
typedef unsigned long long u64;
int __clzdi2(u64 x) {
  int n = 0;
  if (!(x >> 32)) { n += 32; x <<= 32; }
  if (!(x >> 48)) { n += 16; x <<= 16; }
  if (!(x >> 56)) { n += 8; x <<= 8; }
  if (!(x >> 60)) { n += 4; x <<= 4; }
  if (!(x >> 62)) { n += 2; x <<= 2; }
  if (!(x >> 63)) n += 1;
  return n;
}
int __ctzdi2(u64 x) {
  int n = 0;
  if (!(x & 0xFFFFFFFFull)) { n += 32; x >>= 32; }
  if (!(x & 0xFFFF)) { n += 16; x >>= 16; }
  if (!(x & 0xFF)) { n += 8; x >>= 8; }
  if (!(x & 0xF)) { n += 4; x >>= 4; }
  if (!(x & 0x3)) { n += 2; x >>= 2; }
  if (!(x & 0x1)) n += 1;
  return n;
}
int __popcountsi2(unsigned x) {
  x = x - ((x >> 1) & 0x55555555u);
  x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
  return (int)((((x + (x >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
}
int __popcountdi2(u64 x) { return __popcountsi2((unsigned)x) + __popcountsi2((unsigned)(x >> 32)); }
