# 36 — Heap with free + minimal libc

heap with free + minimal libc (k64/heap.h): boundary-tag heap over a mem.h zone, default heap, uncached blocks, k64_qsort / strtol / string helpers and the printf formatter. Self-test: randomized malloc/free/realloc/memalign stress with content checks and k64_heap_check, fragmentation + coalescing, in-place realloc, exhaustion, snprintf cases.

## Build and run

`ninja -C build` builds `build/demos/36_heap/36_heap.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
