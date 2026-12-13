// kestrel64-sdk — baked dialogues: see k64/dlg.h and tools/k64dlg.py (layout described there).
#include <k64/k64.h>
#include <k64/dlg.h>

// 'K6D1' header, 32 bytes: u16 nnodes, nchoices, nflags, 0; u32 offsets of the hash table,
// nodes, choices, flag name table and string pool.
typedef struct {
  char fourcc[4];
  u16 nnodes, nchoices, nflags, flags;      // flags bit 0: text is glyph indices
  u32 off_hash, off_nodes, off_choices, off_flags, off_pool;
} blob_hdr_t;

bool k64_dlg_load(k64_dlg_t *d, const void *blob) {
  const blob_hdr_t *h = blob;
  const u8 *b = blob;
  if (__builtin_memcmp(h->fourcc, "K6D1", 4)) return false;
  d->base = b;
  d->hash = (const u32 *)(b + h->off_hash);
  d->nodes = (const k64_dlg_node_t *)(b + h->off_nodes);
  d->choices = (const k64_dlg_choice_t *)(b + h->off_choices);
  d->flags = (const u32 *)(b + h->off_flags);
  d->pool = (const char *)(b + h->off_pool);
  d->indexed = h->flags & 1;
  d->nnodes = h->nnodes; d->nchoices = h->nchoices; d->nflags = h->nflags;
  return true;
}

u32 k64_dlg_hash(const char *id) {
  u32 h = 0x811C9DC5u;
  for (const u8 *p = (const u8 *)id; *p; p++) h = (h ^ *p) * 0x01000193u;
  return h;
}

const k64_dlg_node_t *k64_dlg_node_h(const k64_dlg_t *d, u32 hash) {
  u32 lo = 0, hi = d->nnodes;
  while (lo < hi) {
    u32 mid = (lo + hi) / 2;
    if (d->hash[mid * 2] < hash) lo = mid + 1; else hi = mid;
  }
  return lo < d->nnodes && d->hash[lo * 2] == hash ? &d->nodes[d->hash[lo * 2 + 1]] : NULL;
}

const k64_dlg_node_t *k64_dlg_node(const k64_dlg_t *d, const char *id) {
  return k64_dlg_node_h(d, k64_dlg_hash(id));
}

const k64_dlg_node_t *k64_dlg_node_at(const k64_dlg_t *d, int index) {
  return index >= 0 && index < d->nnodes ? &d->nodes[index] : NULL;
}

const k64_dlg_node_t *k64_dlg_follow(const k64_dlg_t *d, const k64_dlg_node_t *n, int picked) {
  int next = picked >= 0 && picked < n->nchoices ? k64_dlg_choice(d, n, (u32)picked)->next : n->next;
  return k64_dlg_node_at(d, next);
}

int k64_dlg_flag_index(const k64_dlg_t *d, const char *name) {
  for (u32 i = 0; i < d->nflags; i++)
    if (!__builtin_strcmp(d->pool + d->flags[i], name)) return (int)i;
  return -1;
}

void k64_dlg_apply(const k64_dlg_t *d, const k64_dlg_node_t *n, int picked, k64_dlg_flags_t *f) {
  k64_dlg_flag_set(f, n->flag);
  if (picked >= 0 && picked < n->nchoices) k64_dlg_flag_set(f, k64_dlg_choice(d, n, (u32)picked)->flag);
}
