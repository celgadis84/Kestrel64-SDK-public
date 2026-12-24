// kestrel64-sdk — NetLib transport over the flashcart USB (UNFLoader datatype 0x27).
// See include/k64/net.h. One NetLib packet = one USB packet of datatype 0x27, exact length, no
// extra framing (the cart's own wrapper is the cart's business).
#include <k64/net.h>
#include <k64/timer.h>
#include <k64/usb.h>

static bool usb_tx(void *ctx, const uint8_t *pkt, uint32_t len) {
  (void)ctx;
  return k64_usb_send(K64_NET_USB_DATATYPE, pkt, len);
}

// Receives the next NetLib packet; anything else the host sent (text, other datatypes) is read
// and dropped so it can not block the cart's FIFO. A packet longer than cap is dropped too.
static uint32_t usb_rx(void *ctx, uint8_t *buf, uint32_t cap) {
  (void)ctx;
  for (u32 tries = 0; tries < 4; tries++) {
    u8 type;
    u32 n = k64_usb_recv(&type, buf, cap);
    if (!n) return 0;
    if (type == K64_NET_USB_DATATYPE && n <= cap) return n;
  }
  return 0;
}

static uint32_t usb_now(void *ctx) { (void)ctx; return (uint32_t)(k64_time() / (K64_COUNT_HZ / 1000u)); }

// UNFLoader's heartbeat (datatype 5): USB protocol version 2, heartbeat version 1, big endian.
// The PC client reads it to know which protocol the console speaks.
static void usb_open(void *ctx) {
  static const u8 hb[4] = { 0, 2, 0, 1 };
  (void)ctx;
  k64_usb_send(5, hb, sizeof hb);
}

const k64_net_transport_t *k64_net_usb_transport(void) {
  static const k64_net_transport_t tp = { 0, usb_tx, usb_rx, usb_now, usb_open };
  return k64_usb_init() == K64_USB_NONE ? NULL : &tp;
}
