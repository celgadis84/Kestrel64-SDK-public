// kestrel64-sdk — flashcart USB link (console -> PC text/binary packets, PC -> console packets).
//
// Carts: SummerCart64 (v2 firmware command interface at 0x1FFF0000) and 64drive (USB registers
// at 0x18000400). EverDrive-64 X7/V3 are not supported (no register spec in-tree). Detection is
// by the cart's own identifier register, without touching the SD driver (sd.h is optional).
//
// Wire format: every packet the SDK sends carries one *frame* in the payload:
//   'K' '6' '4' type(u8) length(u32 big-endian) data[length]   (zero padded to a multiple of 4)
// The cart's transport adds its own wrapper around it (SC64 "PKT", 64drive "DMA@"/"CMPH");
// tools/k64usb.py scans the byte stream for the magic and ignores whatever surrounds it.
// k64_usb_write splits long data into frames of at most K64_USB_MAX bytes (same type each).
//
// Status: written from the vendors' published register descriptions and checked against the
// kestrel64 build only (it has no USB cart: init reports K64_USB_NONE there). The SC64 write
// path follows the SC64 firmware docs; SC64 read and the whole 64drive path are UNTESTED on
// hardware. Nothing here blocks forever: every wait has a timeout and a failed write returns false.
#pragma once
#include "hw.h"

typedef enum { K64_USB_NONE = 0, K64_USB_SC64 = 1, K64_USB_64DRIVE = 2 } k64_usb_cart_t;

// Frame types used by the SDK; 0x10..0x7F are free for applications.
#define K64_USB_TEXT 0x01        // UTF-8 / ASCII log text (k64_debugf)
#define K64_USB_BINARY 0x02      // opaque application data
#define K64_USB_MAX 4080         // payload bytes per frame
#define K64_USB_RAW_MAX 4096     // largest packet k64_usb_send takes

// Detects the cart and enables the link. Returns the cart found (K64_USB_NONE if none).
// Safe to call again (returns the cached result).
k64_usb_cart_t k64_usb_init(void);
k64_usb_cart_t k64_usb_cart(void);
const char *k64_usb_cart_name(void);

// Sends len bytes as frames of `type`. Handles D$ writeback and PI alignment itself (buf may be
// anywhere in RDRAM, any alignment). False if there is no USB cart or the host did not take the
// data in time (the data is dropped; the next call tries again).
bool k64_usb_write(u8 type, const void *buf, u32 len);

// True when the host has sent a packet that k64_usb_read would return. SC64 only.
bool k64_usb_poll(void);
// Reads one pending host packet: returns its length (0 = nothing pending), the packet type goes
// to *type (may be NULL). Packets longer than max are truncated. SC64 only.
u32  k64_usb_read(u8 *type, void *buf, u32 max);

// Raw packets, as UNFLoader's cart library speaks them (no K64 frame): datatype + exact length,
// what a PC tool that follows UNFLoader's protocol expects. k64/net.h uses datatype 0x27 for
// NetLib. len 1..K64_USB_RAW_MAX; false if there is no cart or the host did not take the data.
bool k64_usb_send(u8 datatype, const void *buf, u32 len);
// Reads one pending host packet of any datatype: returns its length (0 = nothing pending),
// datatype to *datatype (may be NULL). What does not fit in max is discarded. SC64 only.
u32  k64_usb_recv(u8 *datatype, void *buf, u32 max);
