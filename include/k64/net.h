// kestrel64-sdk — network play over the flashcart USB: the N64-NetLib wire protocol
// (github.com/buu342/N64-NetLib, WTFPL; this is our own implementation, wire compatible).
//
// How the real thing works (checked against the NetLib sources, see docs/NET.md):
//   console --USB (UNFLoader datatype 0x27)--> PC client --UDP--> game server
// Every datagram, on USB and on UDP alike, is one NetLib packet: an 18-byte big-endian header
//   "NLP" version(1) type flags seq(u16) ack(u16) ackbits(u16) recipients(u32) length(u16)
// plus `length` payload bytes, at most 4096 bytes in all. Type 0 is the heartbeat / ack; types
// 1..255 belong to the game. Flags: 1 = unreliable, 2 = explicit ack. recipients is a bit mask:
// bit n-1 = client n (1..32), 0 = the server.
// The console does NOT run sequence numbers: the PC client (and every server) does. Over USB the
// console writes zeros in seq / ack / ackbits and ignores them on receive. That is the TETHERED
// mode of this library (the default, what a real console needs). In DIRECT mode the library runs
// the same sequence / ack / resend engine itself (k64_net_link_t): used by the host unit test,
// by a console that talks to a peer without a PC client, and as the reference for the PC side.
//
// Nothing here blocks, allocates or touches hardware: the game gives every buffer, and the
// wire goes through a k64_net_transport_t (the USB one is k64_net_usb_transport(), net_usb.c).
// This header only needs <stdint.h>, so the whole library builds on a host for tests.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- Constants ----------------------------------------------------------------------------
#define K64_NET_VERSION        1       // packet version we write and the highest we accept
#define K64_NET_HDR_SIZE       18      // bytes of header
#define K64_NET_MAX_PACKET     4096    // largest packet, header included
#define K64_NET_MAX_PAYLOAD   (K64_NET_MAX_PACKET - K64_NET_HDR_SIZE)
#define K64_NET_MAX_CLIENTS    32      // recipients is 32 bits wide: client numbers 1..32
#define K64_NET_TYPE_BEAT      0       // heartbeat / explicit ack; no payload
#define K64_NET_F_UNRELIABLE   0x01    // no sequence number consumed, never resent, no ack wanted
#define K64_NET_F_EXPLICIT_ACK 0x02    // receiver must answer with a type 0 packet right away
#define K64_NET_USB_DATATYPE   0x27    // UNFLoader datatype that carries NetLib packets
#define K64_NET_ACK_BITS       16      // one packet acks its `ack` number plus the 16 before it
#define K64_NET_RX_HISTORY     18      // reliable sequence numbers remembered for duplicate checks
#define K64_NET_RESEND_MS      1000    // NetLib: resend an unacked packet after this long
#define K64_NET_MAX_ATTEMPTS   5       // NetLib: a packet sent this many times without ack = lost link

// ---- Wire format --------------------------------------------------------------------------
typedef struct {
  uint8_t  version;       // K64_NET_VERSION
  uint8_t  type;          // 0 = heartbeat / ack, else game defined
  uint8_t  flags;         // K64_NET_F_*
  uint16_t seq;           // sender's local sequence number
  uint16_t ack;           // highest sequence number the sender has received
  uint16_t ackbits;       // bit i set: the sender also received (ack - 1 - i)
  uint32_t recipients;    // bit n-1 = client n, 0 = server
  uint16_t len;           // payload bytes that follow the header
} k64_net_hdr_t;

// Writes the 18 header bytes at out; returns K64_NET_HDR_SIZE.
uint32_t k64_net_hdr_put(uint8_t *out, const k64_net_hdr_t *h);
// Parses a header from n bytes. False if it is too short, not "NLP", a newer version, or the
// length field does not fit in n (n must hold the whole packet).
bool k64_net_hdr_get(const uint8_t *in, uint32_t n, k64_net_hdr_t *h);

// 16-bit sequence arithmetic with wrap-around (the NetLib rules).
// True when a is newer than b (65535 is older than 0).
bool k64_net_seq_gt(uint16_t a, uint16_t b);
// (a - b) mod 65536.
uint16_t k64_net_seq_delta(uint16_t a, uint16_t b);
// seq + 1 mod 65536.
uint16_t k64_net_seq_next(uint16_t seq);
// True when a packet whose header says (ack, ackbits) acknowledges sequence number seq.
bool k64_net_acks(uint16_t ack, uint16_t ackbits, uint16_t seq);

// ---- Transport ----------------------------------------------------------------------------
// The wire, as three callbacks. All are called from the game's thread and must not block.
typedef struct {
  void *ctx;                                                 // handed back to every callback
  // Sends one whole packet. False = the wire is busy, nothing was taken, try again later.
  bool (*send)(void *ctx, const uint8_t *pkt, uint32_t len);
  // Receives one whole packet into buf (at most cap bytes). Returns its length, 0 if none.
  // A packet longer than cap must be consumed and reported as 0 (the library counts it).
  uint32_t (*recv)(void *ctx, uint8_t *buf, uint32_t cap);
  // Milliseconds from any monotonic clock (wraps at 2^32, differences only).
  uint32_t (*now_ms)(void *ctx);
  // Optional (may be NULL): called by k64_net_connect; the USB one sends UNFLoader's heartbeat
  // (datatype 5: protocol 2, heartbeat 1) so the PC side knows which protocol we speak.
  void (*open)(void *ctx);
} k64_net_transport_t;

// The flashcart USB transport (net_usb.c): datatype 0x27 over the cart found by k64_usb_init.
// Returns NULL when there is no cart with a USB link.
const k64_net_transport_t *k64_net_usb_transport(void);

// ---- A received message -------------------------------------------------------------------
// Handed to the game's handler for one packet. The read helpers below walk the payload; reading
// past the end returns 0 and sets err (never touches memory outside the packet).
typedef struct {
  uint8_t        type;
  uint8_t        flags;
  uint32_t       recipients;     // as the sender wrote it
  uint16_t       seq, ack, ackbits;
  const uint8_t *data;           // payload, valid until the handler returns
  uint16_t       len;            // payload bytes
  uint16_t       pos;            // read cursor
  bool           err;            // a read went past the end
} k64_net_msg_t;

// Payload bytes not read yet.
static inline uint32_t k64_net_left(const k64_net_msg_t *m) { return (uint32_t)(m->len - m->pos); }
// Reads one byte (0 and err on overrun).
uint8_t  k64_net_read_u8(k64_net_msg_t *m);
// Reads a big-endian 16-bit value.
uint16_t k64_net_read_u16(k64_net_msg_t *m);
// Reads a big-endian 32-bit value.
uint32_t k64_net_read_u32(k64_net_msg_t *m);
// Reads a big-endian 64-bit value.
uint64_t k64_net_read_u64(k64_net_msg_t *m);
// Reads a big-endian IEEE float.
float    k64_net_read_f32(k64_net_msg_t *m);
// Copies n bytes into out; on overrun copies nothing and returns false.
bool     k64_net_read_bytes(k64_net_msg_t *m, void *out, uint32_t n);
// Skips n bytes; on overrun skips nothing and returns false.
bool     k64_net_skip(k64_net_msg_t *m, uint32_t n);

// ---- Link: sequence numbers, acks, resends (DIRECT mode and the reference engine) ---------
// One end of a NetLib connection, the logic of the original UDPHandler: reliable packets get
// consecutive sequence numbers and are kept until acked; every outgoing packet carries our
// highest received number and a 16-bit map of the ones before it; duplicates of reliable
// packets are dropped; an unacked packet is resent after resend_ms and after max_attempts
// sends the link is declared dead. Delivery is exactly-once but NOT ordered (as in NetLib).
// A packet more than 16 sequence numbers behind the newest one could not be acked any more, so
// k64_net_link_send refuses a new reliable packet while the oldest unacked one is that far back.
typedef struct {
  uint8_t  *buf;          // copy of the packet while it waits for its ack (points into tx_mem)
  uint32_t  sent_ms;      // when it was last sent
  uint16_t  seq;
  uint16_t  len;
  uint8_t   attempts;     // times sent so far
  uint8_t   used;
} k64_net_slot_t;

typedef struct {
  k64_net_transport_t tp;
  uint8_t   *tx_mem;      // nslots * slot_cap bytes for the slots plus slot_cap bytes of scratch
  k64_net_slot_t *slots;  // nslots entries (at most K64_NET_ACK_BITS + 1 can be in flight)
  uint8_t    nslots;
  uint16_t   slot_cap;    // largest packet (header included) the link can send; <= 4096
  uint16_t   start_seq;   // first local sequence number (0 for NetLib; other values test wrap-around)
  uint32_t   resend_ms;   // 0 = K64_NET_RESEND_MS
  uint8_t    max_attempts;// 0 = K64_NET_MAX_ATTEMPTS
} k64_net_link_cfg_t;

typedef struct {
  uint32_t tx, tx_resent, tx_bytes;       // packets sent (resends included), resends, bytes
  uint32_t rx, rx_bytes;                  // packets delivered to the caller, bytes of them
  uint32_t rx_dup, rx_bad;                // duplicates dropped, malformed / too new / too big
  uint32_t tx_full;                       // sends refused: no free slot or too large
  uint32_t acked;                         // reliable packets that got their ack
} k64_net_stats_t;

typedef struct {
  k64_net_link_cfg_t cfg;
  uint16_t  local_seq;                    // number the next reliable packet gets
  uint16_t  remote_seq;                   // newest sequence number received
  uint16_t  rx_hist[K64_NET_RX_HISTORY];  // reliable numbers received lately (ring)
  uint8_t   rx_n, rx_head;
  bool      dead;                         // a packet ran out of attempts
  k64_net_stats_t st;
} k64_net_link_t;

// Prepares a link; false if the config is unusable (no buffers, slot_cap < 18 or > 4096...).
bool k64_net_link_init(k64_net_link_t *l, const k64_net_link_cfg_t *cfg);
// Sends a packet. Reliable ones take a slot and are resent until acked; false if there is no
// free slot, the packet does not fit slot_cap, the link is dead, or (unreliable only) the
// transport is busy. A reliable packet the transport refused is kept and goes out on a tick.
bool k64_net_link_send(k64_net_link_t *l, uint8_t type, uint8_t flags, uint32_t recipients,
                       const void *payload, uint32_t len);
// Processes one received datagram: updates sequence state and answers explicit acks. Returns
// true if it is new and msg was filled (msg->data points into dgram), false for a duplicate,
// a malformed packet or one dropped by the checks above. Heartbeats are delivered too.
bool k64_net_link_recv(k64_net_link_t *l, const uint8_t *dgram, uint32_t n, k64_net_msg_t *msg);
// Resends what is overdue and retries packets the transport had refused. Returns false once
// the link is dead (a packet used up its attempts); stays false until k64_net_link_init.
bool k64_net_link_tick(k64_net_link_t *l);
// Reliable packets still waiting for their ack.
uint32_t k64_net_link_inflight(const k64_net_link_t *l);

// ---- Session: the game-facing API (the NetLib calls, minus the globals) -------------------
typedef struct k64_net k64_net_t;
// Handler for one packet type. Read the payload with k64_net_read_*; do not keep m.
typedef void (*k64_net_handler_t)(k64_net_t *net, k64_net_msg_t *m, void *user);

typedef enum {
  K64_NET_IDLE = 0,       // not connected (k64_net_init / k64_net_disconnect)
  K64_NET_CONNECTING,     // k64_net_connect called, nothing heard yet
  K64_NET_UP,             // a packet arrived within timeout_ms
  K64_NET_LOST            // was up and fell silent for timeout_ms
} k64_net_state_t;

typedef struct {
  k64_net_transport_t tp;
  k64_net_link_t *link;           // NULL = tethered (the PC does sequencing); else DIRECT mode
  uint8_t  *rx_buf;               // receive buffer; K64_NET_MAX_PACKET bytes receive everything
  uint32_t  rx_cap;
  uint8_t  *out_buf;              // outgoing queue memory; fits packets waiting for a busy wire
  uint32_t  out_cap;
  k64_net_handler_t *handlers;    // handlers[type]; NULL entries ignore that type
  uint32_t  nhandlers;
  void     *user;                 // handed to every handler
  uint32_t  timeout_ms;           // silence before UP -> LOST; 0 = never
  void    (*on_lost)(k64_net_t *net, void *user);       // may be NULL
  void    (*on_back)(k64_net_t *net, void *user);       // heard again after LOST; may be NULL
  bool      auto_beat;            // answer every type 0 with a type 0 (NetLib's example does; it is
                                  // what makes the PC client ack the server's reliable packets)
  uint32_t  max_rx_per_poll;      // 0 = 16
} k64_net_cfg_t;

struct k64_net {
  k64_net_cfg_t cfg;
  k64_net_state_t state;
  uint32_t  heard_ms;             // when the last packet arrived
  uint32_t  out_head, out_tail;   // queue of finished packets in out_buf: u16 length + bytes
  uint32_t  w_start;              // where the packet being written starts, 0xFFFFFFFF = none
  uint32_t  w_pos;
  bool      w_err;
  uint8_t   client;               // our client number (1..32), 0 = not assigned
  k64_net_stats_t st;
  uint32_t  tx_dropped;           // finished packets thrown away: queue full
  uint32_t  rx_unhandled;         // packets of a type nobody listens to
};

// Sets the session up. false on a bad config (no transport, buffers too small).
bool k64_net_init(k64_net_t *n, const k64_net_cfg_t *cfg);
// Starts the connection: sends the USB heartbeat that tells the PC client our protocol version
// and begins the silence timer. The game then sends its own hello (types >= 1) to the server.
void k64_net_connect(k64_net_t *n);
// Ends the session: drops queued output and drains what the wire still holds (call it a few
// frames before leaving so the cart's USB buffer is empty), then goes IDLE.
void k64_net_disconnect(k64_net_t *n);
// Run once per frame: receives and dispatches packets, resends (DIRECT), flushes the output
// queue, updates the state (calls on_lost / on_back).
void k64_net_poll(k64_net_t *n);
// Current state.
k64_net_state_t k64_net_state(const k64_net_t *n);
// Our client number as the server told us (0 = none yet) and the setter for it.
uint8_t k64_net_client(const k64_net_t *n);
void    k64_net_set_client(k64_net_t *n, uint8_t client);
// Counters (see k64_net_stats_t); in DIRECT mode they come from the link.
const k64_net_stats_t *k64_net_stats(const k64_net_t *n);

// Starts writing a packet of this type. A packet being written and not sent is discarded.
// False if the queue has no room.
bool k64_net_start(k64_net_t *n, uint8_t type);
// Appends a byte; the write_* family appends big-endian values. Overflow (queue memory or the
// 4096-byte limit) marks the packet bad: the send then drops it and returns false.
void k64_net_write_u8(k64_net_t *n, uint8_t v);
void k64_net_write_u16(k64_net_t *n, uint16_t v);
void k64_net_write_u32(k64_net_t *n, uint32_t v);
void k64_net_write_u64(k64_net_t *n, uint64_t v);
void k64_net_write_f32(k64_net_t *n, float v);
void k64_net_write_bytes(k64_net_t *n, const void *p, uint32_t len);
// Flags of the packet being written (K64_NET_F_*); default 0 = reliable.
void k64_net_set_flags(k64_net_t *n, uint8_t flags);
// Finishes the packet and queues it for the server (recipients 0).
bool k64_net_send_server(k64_net_t *n);
// ... for client number 1..32 (recipients bit client-1).
bool k64_net_send_client(k64_net_t *n, uint8_t client);
// ... for every client but ourselves.
bool k64_net_broadcast(k64_net_t *n);
// ... for an explicit recipients mask.
bool k64_net_send_mask(k64_net_t *n, uint32_t mask);
// Packets waiting in the output queue.
uint32_t k64_net_pending(const k64_net_t *n);

#ifdef __cplusplus
}
#endif
