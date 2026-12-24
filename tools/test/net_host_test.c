// kestrel64-sdk — host unit test of the NetLib wire protocol (src/rt/net.c). No console, no
// hardware: two links talk through a simulated channel with loss, duplication, reordering and
// a virtual clock; the session API runs against a fake wire.
//   cc -O2 -I include tools/test/net_host_test.c src/rt/net.c -o net_host_test && ./net_host_test
// Prints one line per check and "net_host_test: PASS" (exit 0) or "FAIL" (exit 1).
#include <k64/net.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- Deterministic RNG and virtual clock ---------------------------------------------------
static uint32_t rng_s = 12345;
static uint32_t rnd(void) { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 17; rng_s ^= rng_s << 5; return rng_s; }
static uint32_t vnow;

// ---- Simulated channel: one direction ------------------------------------------------------
typedef struct { uint32_t due; uint16_t len; uint8_t d[K64_NET_MAX_PACKET]; uint8_t used; } pkt_t;
#define QN 512
typedef struct {
  pkt_t q[QN];
  int loss_pct, dup_pct, delay_min, delay_max;
  uint32_t sent, lost, dups;
} chan_t;

static void chan_put(chan_t *c, const uint8_t *p, uint32_t n, uint32_t delay) {
  for (int i = 0; i < QN; i++) if (!c->q[i].used) {
    c->q[i].used = 1; c->q[i].len = (uint16_t)n; c->q[i].due = vnow + delay; memcpy(c->q[i].d, p, n); return;
  }
}
static bool chan_send(void *ctx, const uint8_t *p, uint32_t n) {
  chan_t *c = ctx;
  c->sent++;
  if ((int)(rnd() % 100) < c->loss_pct) { c->lost++; return true; }
  uint32_t span = (uint32_t)(c->delay_max - c->delay_min + 1);
  chan_put(c, p, n, (uint32_t)c->delay_min + rnd() % span);
  if ((int)(rnd() % 100) < c->dup_pct) { c->dups++; chan_put(c, p, n, (uint32_t)c->delay_min + rnd() % span); }
  return true;
}
// Delivers the oldest packet that is due (reordering comes from the random delays).
static uint32_t chan_recv(void *ctx, uint8_t *buf, uint32_t cap) {
  chan_t *c = ctx;
  int best = -1;
  for (int i = 0; i < QN; i++)
    if (c->q[i].used && (int32_t)(vnow - c->q[i].due) >= 0 && (best < 0 || c->q[i].due < c->q[best].due)) best = i;
  if (best < 0) return 0;
  c->q[best].used = 0;
  if (c->q[best].len > cap) return 0;
  memcpy(buf, c->q[best].d, c->q[best].len);
  return c->q[best].len;
}
static uint32_t clock_ms(void *ctx) { (void)ctx; return vnow; }

// ---- 1. Wire format ------------------------------------------------------------------------
static void test_wire(void) {
  k64_net_hdr_t h = { 1, 5, 2, 0x1234, 0xABCD, 0x00FF, 0x80000001u, 3 }, g;
  uint8_t b[32];
  static const uint8_t want[18] = { 'N', 'L', 'P', 1, 5, 2, 0x12, 0x34, 0xAB, 0xCD, 0x00, 0xFF, 0x80, 0, 0, 1, 0, 3 };
  CHECK(k64_net_hdr_put(b, &h) == 18, "header size");
  CHECK(memcmp(b, want, 18) == 0, "header bytes");
  b[18] = 7; b[19] = 8; b[20] = 9;
  CHECK(k64_net_hdr_get(b, 21, &g) && g.type == 5 && g.flags == 2 && g.seq == 0x1234 && g.ack == 0xABCD &&
        g.ackbits == 0xFF && g.recipients == 0x80000001u && g.len == 3, "header roundtrip");
  CHECK(!k64_net_hdr_get(b, 20, &g), "length beyond the datagram is refused");
  CHECK(!k64_net_hdr_get(b, 17, &g), "short datagram is refused");
  b[3] = 2; CHECK(!k64_net_hdr_get(b, 21, &g), "newer version is refused"); b[3] = 1;
  b[0] = 'X'; CHECK(!k64_net_hdr_get(b, 21, &g), "bad magic is refused"); b[0] = 'N';
  b[16] = 0x10; b[17] = 0x00;                                        // length 4096 > max payload
  CHECK(!k64_net_hdr_get(b, 21, &g), "oversize length is refused");
  printf("wire: header bytes and validation ok\n");
}

// ---- 2. Sequence arithmetic ----------------------------------------------------------------
static void test_seq(void) {
  CHECK(k64_net_seq_gt(1, 0) && k64_net_seq_gt(0, 65535) && k64_net_seq_gt(100, 65500), "gt across the wrap");
  CHECK(!k64_net_seq_gt(65535, 0) && !k64_net_seq_gt(5, 5) && !k64_net_seq_gt(65500, 100), "not gt");
  CHECK(k64_net_seq_gt(0x8000, 0) && !k64_net_seq_gt(0x8001, 0), "half-range edge (NetLib: <= 32768 is newer)");
  CHECK(k64_net_seq_delta(0, 65535) == 1 && k64_net_seq_delta(10, 5) == 5 && k64_net_seq_delta(5, 10) == 65531, "delta");
  CHECK(k64_net_seq_next(65535) == 0 && k64_net_seq_next(7) == 8, "next");
  CHECK(k64_net_acks(10, 0, 10) && !k64_net_acks(10, 0, 9) && k64_net_acks(10, 1, 9) && k64_net_acks(10, 0x8000, 10 - 16),
        "acks bitfield");
  CHECK(!k64_net_acks(10, 0xFFFF, 10 - 17), "17 behind can not be acked");
  CHECK(k64_net_acks(2, 0x0006, 0) && k64_net_acks(2, 0x0006, 65535) && !k64_net_acks(2, 0x0006, 65534) && !k64_net_acks(2, 0x0006, 1), "acks across the wrap");
  printf("seq: wrap-around arithmetic ok\n");
}

// ---- 3. Link over a hostile channel --------------------------------------------------------
#define SLOTS 16
// Pointer-based endpoints for the real runs.
typedef struct { chan_t *tx, *rx; } route_t;
static bool r_send(void *c, const uint8_t *p, uint32_t n) { return chan_send(((route_t *)c)->tx, p, n); }
static uint32_t r_recv(void *c, uint8_t *b, uint32_t cap) { return chan_recv(((route_t *)c)->rx, b, cap); }

typedef struct {
  k64_net_link_t l;
  k64_net_slot_t slots[SLOTS];
  uint8_t mem[(SLOTS + 1) * 256];
  route_t r;
} lnode_t;

static void lnode_init(lnode_t *n, chan_t *tx, chan_t *rx, uint16_t start, int attempts, uint32_t resend) {
  memset(n, 0, sizeof *n);
  n->r.tx = tx; n->r.rx = rx;
  k64_net_link_cfg_t c = { .tp = { .ctx = &n->r, .send = r_send, .recv = r_recv, .now_ms = clock_ms },
                           .tx_mem = n->mem, .slots = n->slots, .nslots = SLOTS, .slot_cap = 256,
                           .start_seq = start, .resend_ms = resend, .max_attempts = (uint8_t)attempts };
  CHECK(k64_net_link_init(&n->l, &c), "link init");
}

typedef struct { uint32_t delivered, doubles, missing, dead, resent, tx, dups_dropped, lost; uint32_t ms; } res_t;

static res_t transfer(uint16_t start, int loss, int dup, int dmin, int dmax, int attempts, uint32_t resend,
                      uint32_t count, uint32_t interval, bool explicit_acks) {
  static lnode_t A, B;
  static chan_t ab, ba;
  static uint8_t seen[100000];
  memset(&ab, 0, sizeof ab); memset(&ba, 0, sizeof ba); memset(seen, 0, sizeof seen);
  ab.loss_pct = ba.loss_pct = loss; ab.dup_pct = ba.dup_pct = dup;
  ab.delay_min = ba.delay_min = dmin; ab.delay_max = ba.delay_max = dmax;
  lnode_init(&A, &ab, &ba, start, attempts, resend);
  lnode_init(&B, &ba, &ab, (uint16_t)(start + 7000), attempts, resend);
  A.l.remote_seq = (uint16_t)(start + 6999); B.l.remote_seq = (uint16_t)(start - 1);   // as if the first packets had crossed
  vnow = 1000; rng_s = 777u + start;
  res_t r; memset(&r, 0, sizeof r);
  uint32_t next_id = 0, t0 = vnow, last_send = 0, got = 0;
  uint8_t buf[K64_NET_MAX_PACKET];
  while (vnow - t0 < count * interval + 120000 && !(got == count && !k64_net_link_inflight(&A.l))) {
    vnow++;
    // A sends one reliable message per `interval` ms while it has a free slot.
    if (next_id < count && vnow - last_send >= interval) {
      uint8_t p[8]; p[0] = (uint8_t)(next_id >> 24); p[1] = (uint8_t)(next_id >> 16); p[2] = (uint8_t)(next_id >> 8);
      p[3] = (uint8_t)next_id; memset(p + 4, 0xA5, 4);
      uint8_t fl = (explicit_acks && next_id % 4 == 0) ? K64_NET_F_EXPLICIT_ACK : 0;
      if (k64_net_link_send(&A.l, 9, fl, 0, p, 8)) { next_id++; last_send = vnow; }
    }
    // B sends an unreliable heartbeat every 7 ms: it carries the acks.
    if (vnow % 7 == 0) k64_net_link_send(&B.l, K64_NET_TYPE_BEAT, K64_NET_F_UNRELIABLE, 0, NULL, 0);
    // Both ends receive whatever is due.
    uint32_t n;
    k64_net_msg_t m;
    while ((n = chan_recv(&ab, buf, sizeof buf))) {
      if (k64_net_link_recv(&B.l, buf, n, &m) && m.type == 9) {
        uint32_t id = (uint32_t)m.data[0] << 24 | (uint32_t)m.data[1] << 16 | (uint32_t)m.data[2] << 8 | m.data[3];
        if (id < sizeof seen) { if (seen[id]) r.doubles++; else { seen[id] = 1; got++; } }
      }
    }
    while ((n = chan_recv(&ba, buf, sizeof buf))) k64_net_link_recv(&A.l, buf, n, &m);
    k64_net_link_tick(&A.l); k64_net_link_tick(&B.l);
    if (A.l.dead) break;
  }
  r.delivered = got; r.missing = count - got; r.dead = A.l.dead;
  r.resent = A.l.st.tx_resent; r.tx = A.l.st.tx; r.dups_dropped = B.l.st.rx_dup; r.lost = ab.lost + ba.lost;
  r.ms = vnow - t0;
  return r;
}

static void test_links(void) {
  res_t r;
  // Clean wire, sequence numbers start 100 before the wrap: 3000 messages cross 65535 -> 0.
  r = transfer(65436, 0, 0, 1, 1, 0, 100, 3000, 3, false);
  CHECK(r.delivered == 3000 && !r.doubles && !r.dead && !r.resent, "clean: %u delivered, %u doubles, %u resent", r.delivered, r.doubles, r.resent);
  printf("link clean: 3000/3000 in %u ms, %u resends (wrap crossed)\n", r.ms, r.resent);
  // 70000 reliable messages from seq 0: a whole lap of the 16-bit counter. Fast clean wire.
  r = transfer(0, 0, 0, 1, 1, 0, 100, 70000, 1, false);
  CHECK(r.delivered == 70000 && !r.doubles && !r.dead, "full lap: %u delivered, %u doubles", r.delivered, r.doubles);
  printf("link full lap of the sequence counter: 70000/70000 ok\n");
  // 30 % loss each way, 15 % duplicates, 5..40 ms jitter (reordering), explicit acks on every 4th.
  r = transfer(65000, 30, 15, 5, 40, 200, 100, 3000, 20, true);
  CHECK(r.delivered == 3000 && !r.doubles && !r.dead, "30%% loss: %u delivered, %u doubles, dead %u", r.delivered, r.doubles, r.dead);
  CHECK(r.resent > 0 && r.dups_dropped > 0, "resends and duplicates happened (%u, %u)", r.resent, r.dups_dropped);
  printf("link 30%% loss + 15%% dup + jitter 5..40 ms: 3000/3000 exactly once, %u resends, %u duplicates dropped, %u wire losses\n",
         r.resent, r.dups_dropped, r.lost);
  // Default NetLib limits (100 ms resend here, 5 attempts) with 5 % loss: must not give up.
  r = transfer(1, 5, 5, 2, 30, 5, 100, 3000, 20, false);
  CHECK(r.delivered == 3000 && !r.doubles && !r.dead, "5%% loss, 5 attempts: %u delivered, dead %u", r.delivered, r.dead);
  printf("link 5%% loss, NetLib's 5 attempts: 3000/3000, %u resends\n", r.resent);
  // Heavy reordering alone (no loss): late copies must not be delivered twice.
  r = transfer(65530, 0, 30, 1, 60, 0, 100, 2000, 25, false);
  CHECK(r.delivered == 2000 && !r.doubles, "reorder: %u delivered, %u doubles", r.delivered, r.doubles);
  printf("link reordering 1..60 ms + 30%% dup: 2000/2000 exactly once\n");
  // Black hole: nothing gets through; the link must declare itself dead after 5 sends.
  r = transfer(10, 100, 0, 1, 1, 5, 100, 10, 5, false);
  CHECK(r.dead, "black hole must kill the link");
  printf("link black hole: dead after %u ms (5 sends, 100 ms apart)\n", r.ms);
}

// A duplicate that arrives after 18 newer reliable packets is delivered again: the documented
// limit of the 18-entry history (a property of NetLib's UDPHandler, kept for compatibility).
static void test_history_limit(void) {
  static lnode_t A, B;
  static chan_t ab, ba;
  memset(&ab, 0, sizeof ab); memset(&ba, 0, sizeof ba);
  ab.delay_min = ab.delay_max = ba.delay_min = ba.delay_max = 0;
  lnode_init(&A, &ab, &ba, 0, 0, 0);
  lnode_init(&B, &ba, &ab, 0, 0, 0);
  uint8_t buf[K64_NET_MAX_PACKET], first[K64_NET_MAX_PACKET];
  k64_net_msg_t m;
  vnow = 100;
  k64_net_link_send(&A.l, 3, 0, 0, "x", 1);
  uint32_t fn = chan_recv(&ab, first, sizeof first);
  CHECK(fn == 19 && k64_net_link_recv(&B.l, first, fn, &m), "first delivery");
  CHECK(!k64_net_link_recv(&B.l, first, fn, &m), "immediate duplicate dropped");
  for (int i = 0; i < 18; i++) {                     // 18 newer reliable packets push seq 0 out of the history
    k64_net_link_send(&A.l, 3, 0, 0, "y", 1);
    uint32_t n = chan_recv(&ab, buf, sizeof buf);
    CHECK(k64_net_link_recv(&B.l, buf, n, &m), "newer %d", i);
    n = chan_recv(&ba, buf, sizeof buf);
    k64_net_link_send(&B.l, 0, K64_NET_F_UNRELIABLE, 0, NULL, 0);
    n = chan_recv(&ab, buf, sizeof buf); (void)n;
    n = chan_recv(&ba, buf, sizeof buf);
    if (n) k64_net_link_recv(&A.l, buf, n, &m);
  }
  CHECK(k64_net_link_recv(&B.l, first, fn, &m), "late duplicate after 18 newer packets is delivered again (known limit)");
  printf("link history: duplicate older than 18 reliable packets is re-delivered (documented limit)\n");
}

// ---- 4. Session API ------------------------------------------------------------------------
typedef struct {
  uint8_t sent[64][256]; uint32_t sent_len[64]; int nsent; bool busy;
  uint8_t in[4][256]; uint32_t in_len[4]; int nin, rin;
  uint32_t now;
} fake_t;
static bool f_send(void *c, const uint8_t *p, uint32_t n) {
  fake_t *f = c;
  if (f->busy || f->nsent == 64) return false;
  memcpy(f->sent[f->nsent], p, n); f->sent_len[f->nsent++] = n; return true;
}
static uint32_t f_recv(void *c, uint8_t *b, uint32_t cap) {
  fake_t *f = c;
  if (f->rin == f->nin) return 0;
  uint32_t n = f->in_len[f->rin];
  if (n > cap) { f->rin++; return 0; }
  memcpy(b, f->in[f->rin++], n); return n;
}
static uint32_t f_now(void *c) { return ((fake_t *)c)->now; }
static int hits[4]; static float got_f; static uint32_t got_u; static uint64_t got_q; static bool got_err;
static int lost_cb, back_cb;
static void h_one(k64_net_t *n, k64_net_msg_t *m, void *u) {
  (void)n; (void)u; hits[1]++;
  k64_net_read_u8(m); k64_net_read_u16(m); got_u = k64_net_read_u32(m); got_q = k64_net_read_u64(m); got_f = k64_net_read_f32(m);
  k64_net_read_u32(m);                                           // past the end
  got_err = m->err;
}
static void h_beat(k64_net_t *n, k64_net_msg_t *m, void *u) { (void)n; (void)m; (void)u; hits[0]++; }
static void on_lost(k64_net_t *n, void *u) { (void)n; (void)u; lost_cb++; }
static void on_back(k64_net_t *n, void *u) { (void)n; (void)u; back_cb++; }

static void feed(fake_t *f, uint8_t type, uint8_t flags, const uint8_t *pay, uint32_t len) {
  k64_net_hdr_t h = { 1, type, flags, 9, 0, 0, 0, (uint16_t)len };
  k64_net_hdr_put(f->in[f->nin], &h);
  if (len) memcpy(f->in[f->nin] + 18, pay, len);
  f->in_len[f->nin++] = 18 + len;
}

static void test_session(void) {
  static fake_t f; static k64_net_t n; static uint8_t rx[K64_NET_MAX_PACKET], out[600];
  static k64_net_handler_t hd[4];
  memset(&f, 0, sizeof f); memset(hits, 0, sizeof hits);
  hd[0] = h_beat; hd[1] = h_one;
  k64_net_cfg_t c = { .tp = { .ctx = &f, .send = f_send, .recv = f_recv, .now_ms = f_now }, .rx_buf = rx, .rx_cap = sizeof rx,
                      .out_buf = out, .out_cap = sizeof out, .handlers = hd, .nhandlers = 4, .timeout_ms = 1000,
                      .on_lost = on_lost, .on_back = on_back, .auto_beat = true };
  CHECK(k64_net_init(&n, &c), "session init");
  k64_net_connect(&n);
  CHECK(k64_net_state(&n) == K64_NET_CONNECTING, "connecting");
  // Writing: every width, big endian, to the server.
  CHECK(k64_net_start(&n, 8), "start");
  k64_net_write_u8(&n, 0x11); k64_net_write_u16(&n, 0x2233); k64_net_write_u32(&n, 0x44556677u);
  k64_net_write_u64(&n, 0x8899AABBCCDDEEFFull); k64_net_write_f32(&n, 1.5f);
  CHECK(k64_net_send_server(&n), "send");
  k64_net_poll(&n);
  static const uint8_t want[] = { 'N', 'L', 'P', 1, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 19,
                                  0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
                                  0x3F, 0xC0, 0, 0 };
  CHECK(f.nsent == 1 && f.sent_len[0] == sizeof want && !memcmp(f.sent[0], want, sizeof want), "tethered packet bytes (seq fields stay 0)");
  // Recipients: client 3 and broadcast as client 2.
  f.nsent = 0;
  k64_net_start(&n, 5); k64_net_send_client(&n, 3);
  k64_net_set_client(&n, 2);
  k64_net_start(&n, 5); k64_net_set_flags(&n, K64_NET_F_UNRELIABLE); k64_net_broadcast(&n);
  k64_net_start(&n, 5); CHECK(!k64_net_send_client(&n, 0) && !k64_net_send_client(&n, 33), "client 0 and 33 refused");
  k64_net_poll(&n);
  CHECK(f.nsent == 2, "two packets out");
  CHECK(f.sent[0][15] == 4 && !f.sent[0][12] && !f.sent[0][13] && !f.sent[0][14], "client 3 = bit 2");
  CHECK(f.sent[1][12] == 0xFF && f.sent[1][13] == 0xFF && f.sent[1][14] == 0xFF && f.sent[1][15] == 0xFD && f.sent[1][5] == 1,
        "broadcast = everyone but client 2, unreliable flag kept");
  // Busy wire: packets queue, nothing is lost, order kept.
  f.nsent = 0; f.busy = true;
  for (int i = 0; i < 3; i++) { k64_net_start(&n, 1); k64_net_write_u8(&n, (uint8_t)i); k64_net_send_server(&n); }
  k64_net_poll(&n);
  CHECK(f.nsent == 0 && k64_net_pending(&n) == 3, "wire busy: 3 queued");
  f.busy = false; k64_net_poll(&n);
  CHECK(f.nsent == 3 && f.sent[0][18] == 0 && f.sent[2][18] == 2 && k64_net_pending(&n) == 0, "queue drains in order");
  // Queue full: the packet is dropped and counted, never overwrites.
  f.busy = true;
  uint32_t ok = 0;
  for (int i = 0; i < 40; i++) { if (k64_net_start(&n, 1)) { k64_net_write_u32(&n, i); ok += k64_net_send_server(&n); } }
  CHECK(ok < 40 && n.tx_dropped > 0, "full queue drops: %u queued, %u dropped", ok, n.tx_dropped);
  f.busy = false; k64_net_poll(&n); k64_net_poll(&n);
  // Oversize payload: marked bad, dropped.
  uint8_t big[700] = {0};
  k64_net_start(&n, 1); k64_net_write_bytes(&n, big, sizeof big);
  CHECK(!k64_net_send_server(&n), "payload larger than the queue is dropped");
  // Receive: dispatch by type, bounds-checked reads, unhandled counter, heartbeat answer.
  f.nsent = 0; f.nin = f.rin = 0; f.now = 100;
  uint8_t body[19] = { 0xAB, 0x12, 0x34, 0xDE, 0xAD, 0xBE, 0xEF, 1, 2, 3, 4, 5, 6, 7, 8, 0x40, 0x49, 0x0F, 0xDB };
  feed(&f, 1, 0, body, sizeof body);
  feed(&f, 77, 0, NULL, 0);
  feed(&f, 0, 0, NULL, 0);
  k64_net_poll(&n);
  CHECK(hits[1] == 1 && got_u == 0xDEADBEEFu && got_q == 0x0102030405060708ull && got_f > 3.14f && got_f < 3.15f && got_err,
        "typed read helpers + overrun flag (u %08x q %llx f %f)", got_u, (unsigned long long)got_q, got_f);
  CHECK(n.rx_unhandled == 1 && hits[0] == 1, "unhandled type counted, heartbeat dispatched");
  CHECK(f.nsent == 1 && f.sent[0][4] == 0, "heartbeat answered with a heartbeat");
  CHECK(k64_net_state(&n) == K64_NET_UP, "up after a packet");
  // Silence: UP -> LOST (callback), then any packet -> UP again (callback).
  f.now = 100 + 1001; k64_net_poll(&n);
  CHECK(k64_net_state(&n) == K64_NET_LOST && lost_cb == 1, "silence = lost");
  feed(&f, 0, 0, NULL, 0); k64_net_poll(&n);
  CHECK(k64_net_state(&n) == K64_NET_UP && back_cb == 1, "heard again = back");
  // Garbage and truncated input is counted and ignored.
  f.nin = f.rin = 0;
  memset(f.in[0], 0x5A, 40); f.in_len[0] = 40; f.nin = 1;
  k64_net_poll(&n);
  CHECK(n.st.rx_bad == 1, "garbage datagram counted");
  k64_net_disconnect(&n);
  CHECK(k64_net_state(&n) == K64_NET_IDLE && !k64_net_pending(&n), "disconnect");
  printf("session: write/read helpers, recipients, busy wire, queue limit, dispatch, lost/back ok\n");
}

// Session in DIRECT mode through the hostile channel: handler gets every message exactly once.
static int direct_got;
static void h_direct(k64_net_t *n, k64_net_msg_t *m, void *u) { (void)n; (void)u; if (k64_net_read_u16(m) == 0xBEEF) direct_got++; }

static void test_direct_session(void) {
  static lnode_t L; static chan_t ab, ba; static k64_net_t n; static uint8_t rx[K64_NET_MAX_PACKET], out[1500];
  static k64_net_handler_t hd[2];
  memset(&ab, 0, sizeof ab); memset(&ba, 0, sizeof ba);
  ab.loss_pct = ba.loss_pct = 10; ab.delay_min = ba.delay_min = 3; ab.delay_max = ba.delay_max = 25;
  lnode_init(&L, &ab, &ba, 500, 0, 100);    // session: sends on ab, reads ba
  hd[1] = h_direct;
  k64_net_cfg_t c = { .tp = { .ctx = &L.r, .send = r_send, .recv = r_recv, .now_ms = clock_ms }, .link = &L.l,
                      .rx_buf = rx, .rx_cap = sizeof rx, .out_buf = out, .out_cap = sizeof out, .handlers = hd, .nhandlers = 2 };
  CHECK(k64_net_init(&n, &c), "direct init");
  // The "peer" is a bare link on the other channel ends.
  static lnode_t P;
  lnode_init(&P, &ba, &ab, 900, 0, 100);    // peer: sends on ba, reads ab
  k64_net_connect(&n);
  vnow = 5000; direct_got = 0; rng_s = 4242;
  uint32_t sent = 0, got_peer = 0;
  uint8_t buf[K64_NET_MAX_PACKET];
  for (uint32_t t = 0; t < 32000; t++) {
    vnow++;
    if (t % 15 == 0 && sent < 400) {       // the peer sends reliable messages to the session
      uint8_t p[2] = { 0xBE, 0xEF };
      if (k64_net_link_send(&P.l, 1, 0, 0, p, 2)) sent++;
    }
    if (t % 20 == 0 && t < 30000) { k64_net_start(&n, 2); k64_net_write_u16(&n, 0x1234); k64_net_send_server(&n); }
    uint32_t len;
    k64_net_msg_t m;
    k64_net_poll(&n);
    k64_net_link_tick(&P.l);
    if (t % 5 == 0) k64_net_link_send(&P.l, 0, K64_NET_F_UNRELIABLE, 0, NULL, 0);
    // The peer's receive side is channel ab (what the session sent).
    while ((len = chan_recv(&ab, buf, sizeof buf))) { if (k64_net_link_recv(&P.l, buf, len, &m) && m.type == 2) got_peer++; }
  }
  CHECK(sent == 400 && direct_got == 400 && got_peer == 1500, "direct session: %u of %u from the peer, %u of 1500 from the session", (unsigned)direct_got, (unsigned)sent, (unsigned)got_peer);
  printf("direct session over 10%% loss: %u/%u peer messages delivered once, %u/1500 session messages\n", (unsigned)direct_got, (unsigned)sent, (unsigned)got_peer);
}

int main(void) {
  test_wire();
  test_seq();
  test_links();
  test_history_limit();
  test_session();
  test_direct_session();
  printf("net_host_test: %s\n", fails ? "FAIL" : "PASS");
  return fails ? 1 : 0;
}
