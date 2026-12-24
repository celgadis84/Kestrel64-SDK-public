// kestrel64-sdk — flashcart USB link: SummerCart64 and 64drive. See include/k64/usb.h.
#include <k64/usb.h>
#include <k64/cpu.h>
#include <k64/pi.h>

#define PI_TIMEOUT 200000u        // polls of a cart register before giving up (host not listening)

// ---- SummerCart64 (firmware v2 command interface) ----------------------------------------
// PI register accesses wait for the bus to be idle first (as the vendor drivers do).
K64_INLINE u32 pi_rd(u32 a) { k64_pi_wait(); return K64_REG(a); }
K64_INLINE void pi_wr(u32 a, u32 v) { k64_pi_wait(); K64_REG(a) = v; }

#define SC_BASE        0xBFFF0000u
#define SC_STATUS      (SC_BASE + 0x00)       // read: status, write: command
#define SC_DATA0       (SC_BASE + 0x04)
#define SC_DATA1       (SC_BASE + 0x08)
#define SC_IDENT       (SC_BASE + 0x0C)
#define SC_KEY         (SC_BASE + 0x10)
#define SC_BUFFER_PHYS 0x1FFE0000u                   // 8 KiB buffer on the cart
#define SC_BUSY        0x80000000u
#define SC_ERROR       0x40000000u
#define SC_IDENTIFIER  0x53437632u                   // "SCv2"
#define SC_KEY_RESET   0x00000000u
#define SC_KEY_UNL     0x5F554E4Cu                   // "_UNL"
#define SC_KEY_OCK     0x4F434B5Fu                   // "OCK_"
#define SC_CMD_USB_WRITE_STATUS 'U'
#define SC_CMD_USB_WRITE        'M'
#define SC_CMD_USB_READ_STATUS  'u'
#define SC_CMD_USB_READ         'm'
#define SC_USB_BUSY    0x80000000u                   // DATA0 of the status commands

// ---- 64drive ------------------------------------------------------------------------------
#define CI_BASE        0xB8000000u
#define CI_COMMAND     (CI_BASE + 0x0208)
#define CI_MAGIC       (CI_BASE + 0x02EC)
#define CI_USBCOMSTAT  (CI_BASE + 0x0400)
#define CI_USBP0R0     (CI_BASE + 0x0404)
#define CI_USBP1R1     (CI_BASE + 0x0408)
#define CI_MAGIC_UDEV  0x55444556u                   // "UDEV"
#define CI_CMD_ROM_WRITE_ON  0xF0u
#define CI_CMD_ROM_WRITE_OFF 0xF1u
#define CI_USB_WRITE   0x08u
#define CI_USB_BUSY    0x0Fu                         // low nibble of USBCOMSTAT while a write runs
// Staging area for outgoing data: the last 8 KiB of the first 64 MiB of cart SDRAM. The ROM
// must end below it (same rule as the SD scratch area in sd.h: stay under 63 MiB).
#define CI_STAGE_PHYS  0x03FFE000u

static k64_usb_cart_t cart;
static bool inited;
// 16-byte aligned (cache line) so writeback/invalidate never touches neighbouring data.
static u8 frame[K64_USB_RAW_MAX + 16] K64_ALIGN(16);

// PI DMA RDRAM -> cart (len multiple of 8, dram 8-byte aligned).
static bool pi_write(const void *dram, u32 cart_phys, u32 len) {
  u32 n = PI_TIMEOUT;
  while (k64_pi_busy()) if (!n--) return false;
  k64_dcache_writeback(dram, len);
  PI_DRAM_ADDR = K64_PHYS(dram);
  PI_CART_ADDR = cart_phys;
  PI_RD_LEN = len - 1;
  n = PI_TIMEOUT * 4;
  while (k64_pi_busy()) if (!n--) return false;
  PI_STATUS = PI_WR_CLR_INTR;
  return true;
}

// ---- SC64 ---------------------------------------------------------------------------------
static bool sc_cmd2(u8 c, u32 d0, u32 d1, u32 *r0, u32 *r1) {
  pi_wr(SC_DATA0, d0); pi_wr(SC_DATA1, d1); pi_wr(SC_STATUS, c);
  u32 n = PI_TIMEOUT, st;
  while ((st = pi_rd(SC_STATUS)) & SC_BUSY) if (!n--) return false;
  if (st & SC_ERROR) return false;
  if (r0) *r0 = pi_rd(SC_DATA0);
  if (r1) *r1 = pi_rd(SC_DATA1);
  return true;
}
static bool sc_cmd(u8 c, u32 d0, u32 d1, u32 *r0) { return sc_cmd2(c, d0, d1, r0, NULL); }

static bool sc_detect(void) {
  pi_wr(SC_KEY, SC_KEY_RESET);
  pi_wr(SC_KEY, SC_KEY_UNL);
  pi_wr(SC_KEY, SC_KEY_OCK);
  return pi_rd(SC_IDENT) == SC_IDENTIFIER;
}

// size = length in the packet header, padded = bytes moved by the PI DMA (a multiple of 8).
static bool sc_send(u8 type, u32 size, u32 padded) {
  u32 r = 0, n = PI_TIMEOUT;
  if (!pi_write(frame, SC_BUFFER_PHYS, padded)) return false;
  if (!sc_cmd(SC_CMD_USB_WRITE, SC_BUFFER_PHYS, ((u32)type << 24) | size, NULL)) return false;
  // Wait until the firmware has pushed the packet to the host.
  do {
    if (!sc_cmd(SC_CMD_USB_WRITE_STATUS, 0, 0, &r)) return false;
    if (!(r & SC_USB_BUSY)) return true;
  } while (n--);
  return false;
}

// Result of the read-status command, as UNFLoader's own cart library reads it (that code runs
// on hardware): DATA0 bit 31 = busy, bits 7..0 = datatype; DATA1 bits 23..0 = length.
static bool sc_pending(u8 *type, u32 *len) {
  u32 r0, r1;
  if (!sc_cmd2(SC_CMD_USB_READ_STATUS, 0, 0, &r0, &r1)) return false;
  if ((r0 & SC_USB_BUSY) || !(r1 & 0xFFFFFF)) return false;
  if (type) *type = (u8)(r0 & 0xFF);
  if (len) *len = r1 & 0xFFFFFF;
  return true;
}

// ---- 64drive ------------------------------------------------------------------------------
static bool ci_detect(void) { return pi_rd(CI_MAGIC) == CI_MAGIC_UDEV; }

static bool ci_send(u8 type, u32 size, u32 padded) {
  pi_wr(CI_COMMAND, CI_CMD_ROM_WRITE_ON);
  bool ok = pi_write(frame, CI_STAGE_PHYS, padded);
  pi_wr(CI_COMMAND, CI_CMD_ROM_WRITE_OFF);
  if (!ok) return false;
  pi_wr(CI_USBP0R0, CI_STAGE_PHYS >> 1);
  pi_wr(CI_USBP1R1, ((u32)type << 24) | size);
  pi_wr(CI_USBCOMSTAT, CI_USB_WRITE);
  u32 n = PI_TIMEOUT;
  while ((pi_rd(CI_USBCOMSTAT) & 0x0F) == CI_USB_BUSY) if (!n--) return false;
  return true;
}

// ---- common -------------------------------------------------------------------------------
k64_usb_cart_t k64_usb_init(void) {
  if (inited) return cart;
  inited = true;
  if (sc_detect()) cart = K64_USB_SC64;
  else if (ci_detect()) cart = K64_USB_64DRIVE;
  return cart;
}

k64_usb_cart_t k64_usb_cart(void) { return cart; }

const char *k64_usb_cart_name(void) {
  return cart == K64_USB_SC64 ? "SummerCart64" : cart == K64_USB_64DRIVE ? "64drive" : "none";
}

bool k64_usb_write(u8 type, const void *buf, u32 len) {
  if (!cart) return false;
  const u8 *s = buf;
  do {
    u32 n = len < K64_USB_MAX ? len : K64_USB_MAX;
    u32 padded = (8 + n + 7) & ~7u;                 // PI DMA moves 8-byte multiples
    frame[0] = 'K'; frame[1] = '6'; frame[2] = '4'; frame[3] = type;
    frame[4] = (u8)(n >> 24); frame[5] = (u8)(n >> 16); frame[6] = (u8)(n >> 8); frame[7] = (u8)n;
    for (u32 i = 0; i < n; i++) frame[8 + i] = s[i];
    for (u32 i = 8 + n; i < padded; i++) frame[i] = 0;
    if (!(cart == K64_USB_SC64 ? sc_send(type, padded, padded) : ci_send(type, padded, padded))) return false;
    s += n; len -= n;
  } while (len);
  return true;
}

bool k64_usb_send(u8 datatype, const void *buf, u32 len) {
  if (!cart || len > K64_USB_RAW_MAX || !len) return false;
  const u8 *s = buf;
  u32 padded = (len + 7) & ~7u;
  for (u32 i = 0; i < len; i++) frame[i] = s[i];
  for (u32 i = len; i < padded; i++) frame[i] = 0;
  return cart == K64_USB_SC64 ? sc_send(datatype, len, padded) : ci_send(datatype, len, padded);
}

bool k64_usb_poll(void) { return cart == K64_USB_SC64 && sc_pending(NULL, NULL); }

static u32 usb_read_any(u8 *type, void *buf, u32 max) {
  u8 t; u32 len;
  if (cart != K64_USB_SC64 || !sc_pending(&t, &len)) return 0;
  if (len > 8192) len = 8192;                       // size of the cart buffer
  u32 padded = (len + 7) & ~7u;
  if (!sc_cmd(SC_CMD_USB_READ, SC_BUFFER_PHYS, len, NULL)) return 0;
  u32 n = PI_TIMEOUT, r;
  do {
    if (!sc_cmd(SC_CMD_USB_READ_STATUS, 0, 0, &r)) return 0;
  } while ((r & SC_USB_BUSY) && n--);
  // Cart buffer -> frame area (invalidated first), then copy out what fits.
  static u8 rx[8192] K64_ALIGN(16);
  k64_pi_read(rx, SC_BUFFER_PHYS, padded);
  u32 c = len < max ? len : max;
  for (u32 i = 0; i < c; i++) ((u8 *)buf)[i] = rx[i];
  if (type) *type = t;
  return c;
}

u32 k64_usb_read(u8 *type, void *buf, u32 max) { return usb_read_any(type, buf, max); }

u32 k64_usb_recv(u8 *datatype, void *buf, u32 max) { return usb_read_any(datatype, buf, max); }
