// kestrel64-sdk — save slots with version + checksum (include/k64/save_slots.h).
#include <k64/save_slots.h>
#include <k64/save.h>
#include <k64/pak.h>

#define HDR 12u
#define MAXP 1024u

u32 k64_crc32(u32 crc, const void *data, u32 len) {
  const u8 *p = data;
  crc = ~crc;
  for (u32 i = 0; i < len; i++) {
    crc ^= p[i];
    for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (u32)-(int)(crc & 1u));
  }
  return ~crc;
}

static u32 rec_size(const k64_slots_t *s) { return (HDR + s->payload + 7u) & ~7u; }
u32 k64_slots_size(const k64_slots_t *s) { return rec_size(s) * s->nslots; }

static void be32(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void be16(u8 *p, u32 v) { p[0] = v >> 8; p[1] = v; }
static u32 rd32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 rd16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }

// Raw byte access to the backend at slots-relative offset.
static bool raw(const k64_slots_t *s, bool wr, u32 off, void *buf, u32 len) {
  if (s->backend == K64_SLOTS_SAVE) {
    u32 o = s->base + off;
    return wr ? k64_save_write(o, buf, len) : k64_save_read(o, buf, len);
  }
  k64_cpak_fs_t fs;
  if (k64_cpak_mount(&fs, s->port) != K64_CPAK_OK) return false;
  int n = k64_cpak_find(&fs, s->game, s->company, s->name, "");
  if (n < 0) return false;
  k64_cpak_err_t e = wr ? k64_cpak_note_write(&fs, n, off, buf, len) : k64_cpak_note_read(&fs, n, off, buf, len);
  return e == K64_CPAK_OK;
}

bool k64_slots_init(k64_slots_t *s) {
  if (!s->nslots || !s->payload || s->payload > MAXP) return false;
  if (s->backend == K64_SLOTS_SAVE) {
    if (k64_save_init() == K64_SAVE_NONE) return false;
    return s->base + k64_slots_size(s) <= k64_save_size();
  }
  k64_cpak_fs_t fs;
  k64_cpak_err_t e = k64_cpak_mount(&fs, s->port);
  if (e == K64_CPAK_ERR_NOFS) {
    if (k64_cpak_format(s->port) != K64_CPAK_OK) return false;
    e = k64_cpak_mount(&fs, s->port);
  }
  if (e != K64_CPAK_OK) return false;
  if (k64_cpak_find(&fs, s->game, s->company, s->name, "") >= 0) return true;
  int idx;
  return k64_cpak_create(&fs, s->game, s->company, s->name, "", k64_slots_size(s), &idx) == K64_CPAK_OK;
}

static k64_slot_status_t load(const k64_slots_t *s, u32 i, void *dst) {
  if (i >= s->nslots) return K64_SLOT_IO;
  u8 buf[HDR + MAXP];
  u32 rs = rec_size(s);
  if (!raw(s, false, i * rs, buf, rs)) return K64_SLOT_IO;
  if (rd32(buf) != s->tag || rd16(buf + 6) != s->payload) return K64_SLOT_EMPTY;
  if (rd16(buf + 4) != s->version) return K64_SLOT_VERSION;
  if (rd32(buf + 8) != k64_crc32(0, buf + HDR, s->payload)) return K64_SLOT_CORRUPT;
  if (dst) for (u32 b = 0; b < s->payload; b++) ((u8 *)dst)[b] = buf[HDR + b];
  return K64_SLOT_OK;
}

k64_slot_status_t k64_slot_read(const k64_slots_t *s, u32 i, void *dst) { return load(s, i, dst); }
k64_slot_status_t k64_slot_check(const k64_slots_t *s, u32 i) { return load(s, i, 0); }

k64_slot_status_t k64_slot_write(const k64_slots_t *s, u32 i, const void *src) {
  if (i >= s->nslots) return K64_SLOT_IO;
  u8 buf[HDR + MAXP + 8];
  u32 rs = rec_size(s);
  for (u32 b = 0; b < rs; b++) buf[b] = 0;
  be32(buf, s->tag);
  be16(buf + 4, s->version);
  be16(buf + 6, s->payload);
  for (u32 b = 0; b < s->payload; b++) buf[HDR + b] = ((const u8 *)src)[b];
  be32(buf + 8, k64_crc32(0, buf + HDR, s->payload));
  return raw(s, true, i * rs, buf, rs) ? K64_SLOT_OK : K64_SLOT_IO;
}

k64_slot_status_t k64_slot_erase(const k64_slots_t *s, u32 i) {
  if (i >= s->nslots) return K64_SLOT_IO;
  u8 z[HDR] = { 0 };
  return raw(s, true, i * rec_size(s), z, HDR) ? K64_SLOT_OK : K64_SLOT_IO;
}
