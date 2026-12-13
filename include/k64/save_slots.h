// kestrel64-sdk — save slots with version + checksum, on the cartridge save memory (k64/save.h) or on a
// Controller Pak note (k64/pak.h). One backend-neutral API for "N slots of a fixed-size payload".
//
// Record layout (big endian, 8-byte aligned so EEPROM blocks line up): { u32 tag, u16 version, u16 size,
// u32 crc32(payload), payload[size] }. A slot that never was written, whose tag / size differ, whose version
// differs or whose checksum fails is reported as such and its payload is NOT delivered: the caller uses its
// defaults. Writes go through k64_save_write (EEPROM compares first, SRAM / Flash as documented there), so
// saving an unchanged slot costs almost nothing.
#pragma once
#include "hw.h"

typedef enum {
  K64_SLOTS_SAVE,         // the ROM's save device (SAVE eeprom4k / eeprom16k / sram256k / flash1m ...), at `base`
  K64_SLOTS_CPAK,         // a note of the Controller Pak in `port`
} k64_slots_backend_t;

typedef enum {
  K64_SLOT_OK,
  K64_SLOT_EMPTY,         // never written (blank memory) or a different game's data
  K64_SLOT_CORRUPT,       // tag / size right, checksum wrong
  K64_SLOT_VERSION,       // written by another layout version
  K64_SLOT_IO,            // no device / pak, transfer failed, slot out of range, note missing
} k64_slot_status_t;

typedef struct {
  k64_slots_backend_t backend;
  u32 tag;                // 4 ASCII characters identifying the layout owner (e.g. 'K','6','S','V' as 0x4B365356)
  u16 version;            // bump when the payload layout changes: old slots then read as K64_SLOT_VERSION
  u16 payload;            // bytes per slot (max 1024)
  u8 nslots;
  u32 base;               // SAVE backend: byte offset of the first slot in the save device
  int port;               // CPAK backend: controller port 0..3
  u32 game;               // CPAK backend: note game code / company code / name (ASCII, up to 16 chars)
  u16 company;
  const char *name;
} k64_slots_t;

// Bytes the slots take (SAVE backend: base .. base + this must fit k64_save_size()).
u32 k64_slots_size(const k64_slots_t *s);
// Detects the device (SAVE: k64_save_init + range; CPAK: pak present, formatted, note found or created).
bool k64_slots_init(k64_slots_t *s);
// Reads slot i into dst (`payload` bytes). dst is written only on K64_SLOT_OK.
k64_slot_status_t k64_slot_read(const k64_slots_t *s, u32 i, void *dst);
// Writes slot i (`payload` bytes from src) with tag / version / checksum.
k64_slot_status_t k64_slot_write(const k64_slots_t *s, u32 i, const void *src);
// Status of slot i without delivering the payload (reads it to verify the checksum).
k64_slot_status_t k64_slot_check(const k64_slots_t *s, u32 i);
// Blanks slot i (reads back as K64_SLOT_EMPTY).
k64_slot_status_t k64_slot_erase(const k64_slots_t *s, u32 i);
// CRC-32 (IEEE, reflected, 0xEDB88320) of len bytes; `crc` = 0 to start, or a previous result to continue.
u32 k64_crc32(u32 crc, const void *data, u32 len);
