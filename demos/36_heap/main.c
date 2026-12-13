// Demo 36 — heap with free + minimal libc (k64/heap.h): boundary-tag heap over a mem.h zone,
// default heap, uncached blocks, k64_qsort / strtol / string helpers and the printf formatter.
// Self-test: randomized malloc/free/realloc/memalign stress with content checks and
// k64_heap_check, fragmentation + coalescing, in-place realloc, exhaustion, snprintf cases.
#include <k64/k64.h>

size_t strlen(const char *);
int strcmp(const char *, const char *);
void *memset(void *, int, size_t);

static u32 fails;
#define CHECK(c, ...)                              \
  do {                                             \
    if (!(c)) {                                    \
      fails++;                                     \
      k64_printf("[36_heap] FAIL " __VA_ARGS__);   \
      k64_printf("\n");                            \
    }                                              \
  } while (0)

#define HEAP_BYTES (256 * 1024)
static k64_heap_t H;
static u32 rng = 0x1234ABCDu;
static u32 rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

// Healthy heap with no live allocation: one free block spanning everything.
static void expect_empty(const char *what) {
  k64_heap_stats_t st;
  k64_heap_stats(&H, &st);
  CHECK(k64_heap_check(&H) == 0, "%s: check=%d", what, k64_heap_check(&H));
  CHECK(st.used_blocks == 0 && st.free_blocks == 1, "%s: used %u free %u blocks", what, st.used_blocks, st.free_blocks);
  CHECK(st.largest_free == st.total - 32, "%s: largest %u of %u", what, st.largest_free, st.total);
}

static void test_basic(void) {
  void *a = k64_heap_malloc(&H, 1), *b = k64_heap_malloc(&H, 16), *c = k64_heap_malloc(&H, 17);
  CHECK(a && b && c, "basic malloc");
  CHECK(!((u32)a & 15) && !((u32)b & 15) && !((u32)c & 15), "16-byte alignment");
  CHECK((u8*)b - (u8*)a == 32 && (u8*)c - (u8*)b == 32, "packing %d %d", (int)((u8*)b - (u8*)a), (int)((u8*)c - (u8*)b));
  CHECK(k64_heap_usable_size(a) >= 1 && k64_heap_usable_size(c) >= 17, "usable size");
  k64_heap_free(&H, b);
  void *d = k64_heap_malloc(&H, 16);
  CHECK(d == b, "freed 32-byte block is reused first");
  k64_heap_free(&H, NULL);
  k64_heap_free(&H, a); k64_heap_free(&H, c); k64_heap_free(&H, d);
  expect_empty("basic");

  u8 *z = k64_heap_calloc(&H, 37, 5);
  bool zero = z != NULL;
  for (int i = 0; z && i < 185; i++) if (z[i]) zero = false;
  CHECK(zero, "calloc zeroes");
  CHECK(k64_heap_calloc(&H, 0x10000, 0x10000) == NULL, "calloc overflow");
  CHECK(k64_heap_malloc(&H, HEAP_BYTES) == NULL, "oversize malloc");
  CHECK(k64_heap_malloc(&H, 0xFFFFFFF0u) == NULL, "huge malloc");
  k64_heap_free(&H, z);
  expect_empty("calloc");
}

static void test_fragmentation(void) {
  void *p[64];
  for (int i = 0; i < 64; i++) p[i] = k64_heap_malloc(&H, 100);
  for (int i = 1; i < 64; i += 2) k64_heap_free(&H, p[i]);
  k64_heap_stats_t st;
  k64_heap_stats(&H, &st);
  CHECK(st.free_blocks >= 32, "holes: %u free blocks", st.free_blocks);
  CHECK(k64_heap_check(&H) == 0, "holes check");
  // A 100-byte request fits a hole exactly: no new region needed.
  void *q = k64_heap_malloc(&H, 100);
  bool hole = false;
  for (int i = 1; i < 64; i += 2) if (q == p[i]) hole = true;
  CHECK(hole, "reuses a hole");
  k64_heap_free(&H, q);
  // A block bigger than any hole comes from the tail, and neighbours coalesce on free.
  for (int i = 0; i < 64; i += 4) k64_heap_free(&H, p[i]);       // 0,4,8..: merges with holes 1/3 sides
  CHECK(k64_heap_check(&H) == 0, "partial coalesce check");
  for (int i = 2; i < 64; i += 4) k64_heap_free(&H, p[i]);
  expect_empty("fragmentation");
  // Reverse order and middle-first both merge into one block too.
  for (int i = 0; i < 64; i++) p[i] = k64_heap_malloc(&H, 40 + i * 8);
  for (int i = 63; i >= 0; i--) k64_heap_free(&H, p[i]);
  expect_empty("reverse free");
  for (int i = 0; i < 64; i++) p[i] = k64_heap_malloc(&H, 40 + i * 8);
  for (int i = 0; i < 32; i++) { k64_heap_free(&H, p[31 - i]); k64_heap_free(&H, p[32 + i]); }
  expect_empty("middle-out free");
}

static void test_realloc(void) {
  u8 *a = k64_heap_malloc(&H, 200), *b = k64_heap_malloc(&H, 200);
  for (int i = 0; i < 200; i++) a[i] = (u8)(i * 7);
  k64_heap_free(&H, b);
  u8 *a2 = k64_heap_realloc(&H, a, 350);                          // successor is free: grows in place
  CHECK(a2 == a, "grow in place");
  bool ok = true;
  for (int i = 0; i < 200; i++) if (a2[i] != (u8)(i * 7)) ok = false;
  CHECK(ok, "grow keeps data");
  u8 *a3 = k64_heap_realloc(&H, a2, 60);                          // shrink: tail returns to the heap
  CHECK(a3 == a2, "shrink in place");
  CHECK(k64_heap_check(&H) == 0, "shrink check");
  u8 *wall = k64_heap_malloc(&H, 64);                             // blocks growth: must move
  u8 *a4 = k64_heap_realloc(&H, a3, 5000);
  CHECK(a4 != NULL, "grow by move");
  ok = true;
  for (int i = 0; i < 60; i++) if (a4[i] != (u8)(i * 7)) ok = false;
  CHECK(ok, "move keeps data");
  CHECK(k64_heap_realloc(&H, a4, 0) == NULL, "realloc 0 frees");
  void *fresh = k64_heap_realloc(&H, NULL, 48);
  CHECK(fresh != NULL, "realloc NULL mallocs");
  k64_heap_free(&H, fresh);
  CHECK(k64_heap_realloc(&H, wall, HEAP_BYTES) == NULL, "failed realloc returns NULL");
  CHECK(k64_heap_usable_size(wall) >= 64, "failed realloc keeps the block");
  k64_heap_free(&H, wall);
  expect_empty("realloc");
}

static void test_memalign(void) {
  static const u32 al[] = { 32, 64, 128, 256, 1024, 4096 };
  for (u32 k = 0; k < sizeof al / sizeof al[0]; k++) {
    void *keep = k64_heap_malloc(&H, 24 + k * 8);                 // shifts the next block off alignment
    u8 *p = k64_heap_memalign(&H, al[k], 100 + k);
    CHECK(p && !((u32)p & (al[k] - 1)), "memalign %u -> %08x", al[k], (unsigned)(u32)p);
    if (p) { memset(p, 0xA5, 100 + k); CHECK(k64_heap_usable_size(p) >= 100 + k, "memalign usable"); }
    CHECK(k64_heap_check(&H) == 0, "memalign %u check", al[k]);
    k64_heap_free(&H, p);
    k64_heap_free(&H, keep);
    expect_empty("memalign");
  }
  CHECK(k64_heap_memalign(&H, 48, 10) == NULL, "non power of two align");
  u8 *q = k64_heap_memalign(&H, 8, 10);
  CHECK(q && !((u32)q & 15), "small align falls back to 16");
  k64_heap_free(&H, q);
}

// memalign_top: from the end of the highest free block, aligned, low part left whole.
static void test_memalign_top(void) {
  static const u32 al[] = { 16, 32, 64, 1024, 4096 };
  for (u32 k = 0; k < sizeof al / sizeof al[0]; k++) {
    u8 *lo = k64_heap_malloc(&H, 1000);
    u8 *p = k64_heap_memalign_top(&H, al[k], 5000 + k * 3);
    CHECK(p && !((u32)p & (al[k] - 1)), "top %u -> %08x", al[k], (unsigned)(u32)p);
    CHECK(p && p + 5000 + k * 3 <= H.end && H.end - (p + 5000 + k * 3) < al[k] + 64, "top %u not at the end", al[k]);
    u8 *mid = k64_heap_malloc(&H, 2000);                         // low allocations stay below
    CHECK(mid && mid < p && mid > lo, "low alloc under the top block");
    if (p) memset(p, 0x5A, 5000 + k * 3);
    CHECK(k64_heap_check(&H) == 0, "top %u check=%d", al[k], k64_heap_check(&H));
    k64_heap_free(&H, mid);
    k64_heap_free(&H, p);
    k64_heap_free(&H, lo);
    expect_empty("memalign_top");
  }
  // hole below a used block: the higher free block is the one used
  u8 *a = k64_heap_malloc(&H, 8000), *b = k64_heap_malloc(&H, 100);
  k64_heap_free(&H, a);
  u8 *t = k64_heap_memalign_top(&H, 64, 4000);
  CHECK(t && t > b, "top takes the highest block");
  k64_heap_free(&H, t);
  k64_heap_free(&H, b);
  expect_empty("memalign_top hole");
  CHECK(k64_heap_memalign_top(&H, 16, 0x7FFFFFF0u) == NULL, "top too big");
}

#define SLOTS 96
static void *slot[SLOTS];
static u32 slot_n[SLOTS];
static u8 slot_tag[SLOTS];

static bool verify(int i) {
  u8 *p = slot[i];
  for (u32 k = 0; k < slot_n[i]; k++) if (p[k] != (u8)(slot_tag[i] + k)) return false;
  return true;
}
static void fill(int i) { u8 *p = slot[i]; for (u32 k = 0; k < slot_n[i]; k++) p[k] = (u8)(slot_tag[i] + k); }

static void test_stress(void) {
  u32 nulls = 0, bad = 0;
  for (u32 op = 0; op < 6000; op++) {
    int i = rnd() % SLOTS;
    u32 r = rnd() % 100;
    u32 sz = r % 8 == 0 ? 1 + rnd() % 6000 : 1 + rnd() % 400;
    if (!slot[i]) {
      u32 al = (rnd() % 10 == 0) ? 32u << (rnd() % 4) : 0;
      slot[i] = al ? k64_heap_memalign(&H, al, sz) : k64_heap_malloc(&H, sz);
      if (!slot[i]) { nulls++; continue; }
      if (al && ((u32)slot[i] & (al - 1))) bad++;
      slot_n[i] = sz; slot_tag[i] = (u8)rnd(); fill(i);
    } else if (r < 45) {
      if (!verify(i)) bad++;
      k64_heap_free(&H, slot[i]); slot[i] = NULL;
    } else {
      if (!verify(i)) bad++;
      void *q = k64_heap_realloc(&H, slot[i], sz);
      if (!q) { nulls++; continue; }                              // old block must still be intact
      slot[i] = q;
      u32 keep = slot_n[i] < sz ? slot_n[i] : sz;
      u32 old = slot_n[i]; slot_n[i] = keep;
      if (!verify(i)) bad++;
      slot_n[i] = sz; (void)old; fill(i);
    }
    if ((op & 63) == 0 && k64_heap_check(&H) != 0) { bad++; break; }
  }
  CHECK(bad == 0, "stress corruption count %u", bad);
  CHECK(k64_heap_check(&H) == 0, "stress check=%d", k64_heap_check(&H));
  for (int i = 0; i < SLOTS; i++) if (slot[i]) { if (!verify(i)) bad++; k64_heap_free(&H, slot[i]); slot[i] = NULL; }
  CHECK(bad == 0, "stress final corruption %u", bad);
  expect_empty("stress");
  k64_printf("[36_heap] stress done, %u refused allocations\n", nulls);
}

static void test_exhaustion(void) {
  u32 n = 0;
  void *head = NULL;
  for (;;) {                                                      // chain of 1000-byte blocks until full
    void **p = k64_heap_malloc(&H, 1000);
    if (!p) break;
    *p = head; head = p; n++;
  }
  CHECK(n > 200, "filled %u blocks", n);
  CHECK(k64_heap_check(&H) == 0, "full heap check");
  k64_heap_stats_t st;
  k64_heap_stats(&H, &st);
  CHECK(st.largest_free < 1016, "nothing left (%u)", st.largest_free);
  while (head) { void *nx = *(void**)head; k64_heap_free(&H, head); head = nx; }
  expect_empty("exhaustion");
  CHECK(k64_heap_malloc(&H, 200 * 1024) != NULL, "big block after recovery");
  k64_heap_free(&H, H.base + 16);                                 // frees the 200 KB block (first payload)
  expect_empty("big block");
}

static void test_default(void) {
  k64_heap_stats_t st0, st1;
  k64_heap_default_stats(&st0);
  CHECK(st0.total > 0 && st0.used == 0, "default heap total %u", st0.total);
  u8 *p = k64_malloc(1000);
  CHECK(p != NULL, "default malloc");
  u32 *u = k64_malloc_uncached(64);
  CHECK(u && ((u32)u >> 29) == 5, "uncached alias %08x", (unsigned)(u32)u);
  if (u) {
    volatile u32 *c = (volatile u32*)(((u32)u & 0x1FFFFFFFu) | 0x80000000u);
    for (int i = 0; i < 16; i++) u[i] = 0x01010101u * i;
    k64_dcache_invalidate((void*)c, 64);
    bool ok = true;
    for (int i = 0; i < 16; i++) if (c[i] != 0x01010101u * i) ok = false;
    CHECK(ok, "uncached writes reach RDRAM");
  }
  u8 *q = k64_realloc(p, 5000);
  CHECK(q != NULL, "default realloc");
  u8 *cz = k64_calloc(10, 10);
  CHECK(cz && cz[99] == 0, "default calloc");
  u8 *ma = k64_memalign(64, 10);
  CHECK(ma && !((u32)ma & 63), "default memalign");
  char *sd = k64_strdup("heap");
  CHECK(sd && sd[0] == 'h' && sd[4] == 0, "strdup");
  k64_free(q); k64_free(u); k64_free(cz); k64_free(ma); k64_free(sd);
  k64_heap_default_stats(&st1);
  CHECK(st1.used == 0 && st1.free_blocks == 1 && k64_heap_check(k64_heap_default()) == 0, "default heap back to empty");
}

// ---- libc ---------------------------------------------------------------------------------
static int cmp_int(const void *a, const void *b) { int x = *(const int*)a, y = *(const int*)b; return (x > y) - (x < y); }
typedef struct { s32 key; u8 pad[8]; } rec_t;                    // 12 bytes: odd element size
static int cmp_rec(const void *a, const void *b) { return cmp_int(a, b); }
static int cmp_u8(const void *a, const void *b) { return *(const u8*)a - *(const u8*)b; }

static void test_qsort(void) {
  static int v[700];
  static const u32 sizes[] = { 0, 1, 2, 3, 12, 13, 50, 700 };
  for (u32 s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
    u32 n = sizes[s];
    for (int mode = 0; mode < 5; mode++) {
      for (u32 i = 0; i < n; i++)
        v[i] = mode == 0 ? (int)(rnd() % 1000) - 500 : mode == 1 ? (int)i : mode == 2 ? (int)(n - i) : mode == 3 ? 7 : (int)(i % 5);
      k64_qsort(v, n, sizeof v[0], cmp_int);
      bool ok = true;
      for (u32 i = 1; i < n; i++) if (v[i - 1] > v[i]) ok = false;
      CHECK(ok, "qsort n=%u mode=%d", n, mode);
    }
  }
  static rec_t r[100];
  for (int i = 0; i < 100; i++) { r[i].key = (int)(rnd() % 200); r[i].pad[0] = (u8)r[i].key; r[i].pad[7] = (u8)~r[i].key; }
  k64_qsort(r, 100, sizeof r[0], cmp_rec);
  bool ok = true;
  for (int i = 0; i < 100; i++) {
    if (i && r[i - 1].key > r[i].key) ok = false;
    if (r[i].pad[0] != (u8)r[i].key || r[i].pad[7] != (u8)~r[i].key) ok = false;   // elements moved whole
  }
  CHECK(ok, "qsort 12-byte records");
  u8 b[40];
  for (int i = 0; i < 40; i++) b[i] = (u8)(rnd());
  k64_qsort(b, 40, 1, cmp_u8);
  ok = true;
  for (int i = 1; i < 40; i++) if (b[i - 1] > b[i]) ok = false;
  CHECK(ok, "qsort bytes");
}

static void test_strings(void) {
  char buf[32], *e;
  CHECK(k64_abs(-5) == 5 && k64_abs(5) == 5 && k64_labs(-70000) == 70000, "abs");
  CHECK(k64_atoi("  -123abc") == -123 && k64_atoi("42") == 42 && k64_atoi("x") == 0, "atoi");
  CHECK(k64_strtol("0x1F", &e, 0) == 31 && *e == 0, "strtol 0x");
  CHECK(k64_strtol("017", NULL, 0) == 15, "strtol octal");
  CHECK(k64_strtol("-ff", NULL, 16) == -255, "strtol -ff");
  CHECK(k64_strtol("zz", NULL, 36) == 1295, "strtol base 36");
  CHECK(k64_strtol("101", &e, 2) == 5, "strtol base 2");
  CHECK(k64_strtol("12 34", &e, 10) == 12 && *e == ' ', "strtol end");
  const char *nn = "abc";
  k64_strtol(nn, &e, 10);
  CHECK(e == nn, "strtol no digits: end = start");
  CHECK(k64_strtol("99999999999", NULL, 10) == 0x7FFFFFFF, "strtol saturates +");
  CHECK(k64_strtol("-99999999999", NULL, 10) == (long)0x80000000u, "strtol saturates -");
  CHECK(k64_strtol("-2147483648", NULL, 10) == (long)0x80000000u, "strtol INT_MIN");
  CHECK(k64_strtoul("4294967295", NULL, 10) == 0xFFFFFFFFul, "strtoul max");
  CHECK(k64_strtoul("0xFFFFFFFF", NULL, 0) == 0xFFFFFFFFul, "strtoul hex");
  CHECK(k64_strtoul("-1", NULL, 10) == 0xFFFFFFFFul, "strtoul negative wraps");

  k64_strcpy(buf, "hello"); k64_strcat(buf, " world");
  CHECK(strlen(buf) == 11 && strcmp(buf, "hello world") == 0, "strcpy/strcat");
  k64_strncpy(buf, "ab", 6);
  CHECK(buf[1] == 'b' && buf[2] == 0 && buf[5] == 0, "strncpy pads");
  k64_strncpy(buf, "abcdefgh", 4);
  CHECK(buf[3] == 'd' && buf[4] == 0 && buf[5] == 0, "strncpy truncates (no NUL)");
  CHECK(k64_strnlen("abcdef", 3) == 3 && k64_strnlen("ab", 9) == 2, "strnlen");
  const char *s = "a/b/c";
  CHECK(k64_strchr(s, '/') == s + 1 && k64_strrchr(s, '/') == s + 3, "strchr/strrchr");
  CHECK(k64_strchr(s, 'q') == NULL && k64_strchr(s, 0) == s + 5, "strchr miss / NUL");
  CHECK(k64_strstr("find the needle here", "needle") != NULL && k64_strstr("abc", "abd") == NULL && k64_strstr("abc", "") != NULL, "strstr");
  CHECK(k64_memchr(s, 'c', 5) == s + 4 && k64_memchr(s, 'c', 4) == NULL, "memchr");
}

static u32 snp_fails;
#define SNP(expect, ...)                                                    \
  do {                                                                      \
    char o_[64];                                                            \
    k64_snprintf(o_, sizeof o_, __VA_ARGS__);                               \
    if (strcmp(o_, expect) != 0) {                                          \
      snp_fails++;                                                          \
      k64_printf("[36_heap] FAIL snprintf(%s) = '%s' want '%s'\n", #__VA_ARGS__, o_, expect); \
    }                                                                       \
  } while (0)

static void test_snprintf(void) {
  SNP("   42|", "%5d|", 42);
  SNP("42   |", "%-5d|", 42);
  SNP("-0042", "%05d", -42);
  SNP("-7", "%i", -7);
  SNP("4000000000", "%u", 4000000000u);
  SNP("beef", "%x", 0xBEEF);
  SNP("BEEF", "%X", 0xBEEF);
  SNP("0000beef", "%08x", 0xBEEF);
  SNP("-5000000000", "%lld", -5000000000LL);
  SNP("18446744073709551615", "%llu", 18446744073709551615ull);
  SNP("DEADBEEF00000001", "%llX", 0xDEADBEEF00000001ull);
  SNP("-100000", "%ld", -100000L);
  SNP("12", "%zu", (size_t)12);
  SNP("80001000", "%p", (void*)0x80001000);
  SNP("x%y", "x%%%c", 'y');
  SNP("abc", "%s", "abc");
  SNP("abc|", "%.3s|", "abcdef");
  SNP("     ab", "%7.2s", "abcdef");
  SNP("ab     |", "%-7s|", "ab");
  SNP("(null)", "%s", (char*)0);
  SNP("3.141590", "%f", 3.14159);
  SNP("3.14", "%.2f", 3.14159);
  SNP("3", "%.0f", 2.5);
  SNP("1.5", "%.1f", 1.5);
  SNP("  -1.250", "%8.3f", -1.25);
  SNP("-001.250", "%08.3f", -1.25);
  SNP("0.000", "%.3f", 0.0);
  SNP("a=1 b=-2 c=x", "a=%d b=%d c=%c", 1, -2, 'x');
  char t[8];
  int n = k64_snprintf(t, sizeof t, "%s", "0123456789");
  CHECK(n == 10 && strcmp(t, "0123456") == 0, "truncation n=%d '%s'", n, t);
  CHECK(k64_snprintf(NULL, 0, "%d", 12345) == 5, "size 0 returns length");
  CHECK(snp_fails == 0, "%u snprintf cases failed", snp_fails);
}

int main(void) {
  k64_heap_init(&H, k64_mem_alloc(K64_ZONE_HEAP, HEAP_BYTES, 16), HEAP_BYTES);
  expect_empty("fresh heap");
  test_basic();
  test_fragmentation();
  test_realloc();
  expect_empty("after realloc test");
  test_memalign();
  test_memalign_top();
  test_stress();
  test_exhaustion();
  test_default();
  test_qsort();
  test_strings();
  test_snprintf();
  k64_printf("[36_heap] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) {}
}
