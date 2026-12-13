// kestrel64-sdk — minimal libc pieces the freestanding runtime lacked (string.c has mem*/str*cmp,
// debug.c the printf family). k64_ prefix: the standard names live in compat/libc.
#include <k64/heap.h>

extern void *memcpy(void *restrict, const void *restrict, size_t);

char *k64_strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) {} return r; }

char *k64_strncpy(char *d, const char *s, u32 n) {
  char *r = d;
  for (; n && *s; n--) *d++ = *s++;
  while (n--) *d++ = 0;
  return r;
}

char *k64_strcat(char *d, const char *s) {
  char *r = d;
  while (*d) d++;
  while ((*d++ = *s++)) {}
  return r;
}

u32 k64_strnlen(const char *s, u32 max) { u32 n = 0; while (n < max && s[n]) n++; return n; }

char *k64_strchr(const char *s, int c) {
  for (;; s++) {
    if (*s == (char)c) return (char*)s;      // finds the terminator when c == 0
    if (!*s) return 0;
  }
}

char *k64_strrchr(const char *s, int c) {
  const char *r = 0;
  for (;; s++) {
    if (*s == (char)c) r = s;
    if (!*s) return (char*)r;
  }
}

char *k64_strstr(const char *h, const char *n) {
  if (!*n) return (char*)h;
  for (; *h; h++) {
    const char *a = h, *b = n;
    while (*a && *b && *a == *b) a++, b++;
    if (!*b) return (char*)h;
  }
  return 0;
}

void *k64_memchr(const void *s, int c, u32 n) {
  const u8 *p = s;
  for (; n; n--, p++) if (*p == (u8)c) return (void*)p;
  return 0;
}

char *k64_strdup(const char *s) {
  u32 n = 0; while (s[n]) n++;
  char *p = k64_malloc(n + 1);
  if (p) memcpy(p, s, n + 1);
  return p;
}

// ---- strtol / strtoul / atoi -------------------------------------------------------------
static int digit_of(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'z') return c - 'a' + 10;
  if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
  return 99;
}

// Shared parser: magnitude saturates at 2^32 - 1, sign is returned through *neg.
static unsigned long parse(const char *s, char **end, int base, bool *neg, bool *ovf) {
  const char *p = s;
  while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++;
  *neg = false; *ovf = false;
  if (*p == '+' || *p == '-') { *neg = *p == '-'; p++; }
  if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && digit_of(p[2]) < 16) {
    p += 2; base = 16;
  } else if (base == 0) base = p[0] == '0' ? 8 : 10;
  unsigned long v = 0; bool any = false;
  if (base >= 2 && base <= 36) {
    for (int d; (d = digit_of(*p)) < base; p++) {
      any = true;
      if (v > (0xFFFFFFFFul - d) / base) *ovf = true; else v = v * base + d;
    }
  }
  if (end) *end = (char*)(any ? p : s);      // nothing converted: end points at the start
  return *ovf ? 0xFFFFFFFFul : v;
}

unsigned long k64_strtoul(const char *s, char **end, int base) {
  bool neg, ovf;
  unsigned long v = parse(s, end, base, &neg, &ovf);
  return neg && !ovf ? -v : v;
}

long k64_strtol(const char *s, char **end, int base) {
  bool neg, ovf;
  unsigned long v = parse(s, end, base, &neg, &ovf);
  if (neg) return v > 0x80000000ul ? (long)0x80000000ul : (long)(0ul - v);
  return v > 0x7FFFFFFFul ? 0x7FFFFFFF : (long)v;
}

int k64_atoi(const char *s) { return (int)k64_strtol(s, 0, 10); }

// ---- qsort ---------------------------------------------------------------------------------
typedef int (*cmp_t)(const void *, const void *);

static void swap(u8 *a, u8 *b, u32 size) {
  if (!(((u32)a | (u32)b | size) & 3)) {
    u32 *x = (u32*)a, *y = (u32*)b;
    for (u32 n = size >> 2; n; n--) { u32 t = *x; *x++ = *y; *y++ = t; }
  } else {
    for (; size; size--) { u8 t = *a; *a++ = *b; *b++ = t; }
  }
}

static void sift_down(u8 *base, u32 size, u32 i, u32 n, cmp_t cmp) {
  for (;;) {
    u32 c = 2 * i + 1;
    if (c >= n) return;
    if (c + 1 < n && cmp(base + c * size, base + (c + 1) * size) < 0) c++;
    if (cmp(base + i * size, base + c * size) >= 0) return;
    swap(base + i * size, base + c * size, size);
    i = c;
  }
}

static void heapsort(u8 *base, u32 n, u32 size, cmp_t cmp) {
  for (u32 i = n / 2; i--;) sift_down(base, size, i, n, cmp);
  for (u32 e = n; e-- > 1;) { swap(base, base + e * size, size); sift_down(base, size, 0, e, cmp); }
}

static void insertion(u8 *base, u32 n, u32 size, cmp_t cmp) {
  for (u32 i = 1; i < n; i++)
    for (u32 j = i; j && cmp(base + (j - 1) * size, base + j * size) > 0; j--)
      swap(base + (j - 1) * size, base + j * size, size);
}

static void qs(u8 *base, u32 n, u32 size, cmp_t cmp, int depth) {
  while (n > 12) {
    if (!depth--) { heapsort(base, n, size, cmp); return; }
    // Median of three moved to the front as the pivot.
    u8 *a = base, *m = base + (n / 2) * size, *z = base + (n - 1) * size;
    u8 *med = cmp(a, m) < 0 ? (cmp(m, z) < 0 ? m : (cmp(a, z) < 0 ? z : a))
                            : (cmp(a, z) < 0 ? a : (cmp(m, z) < 0 ? z : m));
    swap(base, med, size);
    // Hoare partition around base[0].
    u32 i = 1, j = n - 1;
    for (;;) {
      while (i <= j && cmp(base + i * size, base) < 0) i++;
      while (i <= j && cmp(base + j * size, base) > 0) j--;
      if (i >= j) break;
      swap(base + i * size, base + j * size, size);
      i++; j--;
    }
    swap(base, base + j * size, size);       // pivot lands at j
    // Recurse into the smaller part, loop on the larger: stack depth stays O(log n).
    u32 ln = j, rn = n - j - 1;
    if (ln < rn) { qs(base, ln, size, cmp, depth); base += (j + 1) * size; n = rn; }
    else         { qs(base + (j + 1) * size, rn, size, cmp, depth); n = ln; }
  }
  insertion(base, n, size, cmp);
}

void k64_qsort(void *base, u32 n, u32 size, cmp_t cmp) {
  if (n < 2 || !size) return;
  int depth = 0;
  for (u32 k = n; k; k >>= 1) depth += 2;    // 2 * log2(n) levels before heapsort takes over
  qs(base, n, size, cmp, depth);
}
