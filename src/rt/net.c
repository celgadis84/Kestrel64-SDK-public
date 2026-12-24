// kestrel64-sdk — N64-NetLib wire protocol: header, sequence / ack / resend link, session API.
// See include/k64/net.h and docs/NET.md. Freestanding apart from memcpy / memmove / memset, so
// tools/test/net_host_test.c builds it on a host.
#include <k64/net.h>
#if __STDC_HOSTED__
#include <string.h>
#else
void *memcpy(void *restrict, const void *restrict, size_t);       // src/rt/string.c
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
#endif

#define NONE 0xFFFFFFFFu

// ---- Wire format --------------------------------------------------------------------------
static inline void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v); }
static inline uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static inline uint32_t get32(const uint8_t *p) { return get16(p) << 16 | get16(p + 2); }

uint32_t k64_net_hdr_put(uint8_t *o, const k64_net_hdr_t *h) {
  o[0] = 'N'; o[1] = 'L'; o[2] = 'P';
  o[3] = h->version; o[4] = h->type; o[5] = h->flags;
  put16(o + 6, h->seq); put16(o + 8, h->ack); put16(o + 10, h->ackbits);
  put32(o + 12, h->recipients); put16(o + 16, h->len);
  return K64_NET_HDR_SIZE;
}

bool k64_net_hdr_get(const uint8_t *in, uint32_t n, k64_net_hdr_t *h) {
  if (n < K64_NET_HDR_SIZE || in[0] != 'N' || in[1] != 'L' || in[2] != 'P') return false;
  if (in[3] > K64_NET_VERSION) return false;
  h->version = in[3]; h->type = in[4]; h->flags = in[5];
  h->seq = (uint16_t)get16(in + 6); h->ack = (uint16_t)get16(in + 8); h->ackbits = (uint16_t)get16(in + 10);
  h->recipients = get32(in + 12); h->len = (uint16_t)get16(in + 16);
  return h->len <= K64_NET_MAX_PAYLOAD && (uint32_t)h->len <= n - K64_NET_HDR_SIZE;
}

bool k64_net_seq_gt(uint16_t a, uint16_t b) {
  return (a > b && (uint32_t)(a - b) <= 0x8000u) || (a < b && (uint32_t)(b - a) > 0x8000u);
}
uint16_t k64_net_seq_delta(uint16_t a, uint16_t b) { return (uint16_t)(a - b); }
uint16_t k64_net_seq_next(uint16_t s) { return (uint16_t)(s + 1); }

bool k64_net_acks(uint16_t ack, uint16_t ackbits, uint16_t seq) {
  if (ack == seq) return true;
  uint16_t d = k64_net_seq_delta(ack, seq);          // 1..65535
  return d <= K64_NET_ACK_BITS && ((ackbits >> (d - 1)) & 1);
}

// ---- Reading ------------------------------------------------------------------------------
static bool need(k64_net_msg_t *m, uint32_t n) {
  if (k64_net_left(m) < n) { m->err = true; return false; }
  return true;
}
uint8_t k64_net_read_u8(k64_net_msg_t *m) { return need(m, 1) ? m->data[m->pos++] : 0; }
uint16_t k64_net_read_u16(k64_net_msg_t *m) {
  if (!need(m, 2)) return 0;
  uint16_t v = (uint16_t)get16(m->data + m->pos); m->pos += 2; return v;
}
uint32_t k64_net_read_u32(k64_net_msg_t *m) {
  if (!need(m, 4)) return 0;
  uint32_t v = get32(m->data + m->pos); m->pos += 4; return v;
}
uint64_t k64_net_read_u64(k64_net_msg_t *m) {
  if (!need(m, 8)) return 0;
  uint64_t v = (uint64_t)get32(m->data + m->pos) << 32 | get32(m->data + m->pos + 4); m->pos += 8; return v;
}
float k64_net_read_f32(k64_net_msg_t *m) {
  uint32_t u = k64_net_read_u32(m); float f; memcpy(&f, &u, 4); return f;
}
bool k64_net_read_bytes(k64_net_msg_t *m, void *out, uint32_t n) {
  if (!need(m, n)) return false;
  memcpy(out, m->data + m->pos, n); m->pos += (uint16_t)n; return true;
}
bool k64_net_skip(k64_net_msg_t *m, uint32_t n) {
  if (!need(m, n)) return false;
  m->pos += (uint16_t)n; return true;
}

static void msg_fill(k64_net_msg_t *m, const k64_net_hdr_t *h, const uint8_t *pkt) {
  m->type = h->type; m->flags = h->flags; m->recipients = h->recipients;
  m->seq = h->seq; m->ack = h->ack; m->ackbits = h->ackbits;
  m->data = pkt + K64_NET_HDR_SIZE; m->len = h->len; m->pos = 0; m->err = false;
}

// ---- Link ---------------------------------------------------------------------------------
bool k64_net_link_init(k64_net_link_t *l, const k64_net_link_cfg_t *c) {
  if (!c->tp.send || !c->tp.now_ms || !c->tx_mem || !c->slots || !c->nslots) return false;
  if (c->nslots > K64_NET_ACK_BITS + 1) return false;
  if (c->slot_cap < K64_NET_HDR_SIZE || c->slot_cap > K64_NET_MAX_PACKET) return false;
  memset(l, 0, sizeof *l);
  l->cfg = *c;
  if (!l->cfg.resend_ms) l->cfg.resend_ms = K64_NET_RESEND_MS;
  if (!l->cfg.max_attempts) l->cfg.max_attempts = K64_NET_MAX_ATTEMPTS;
  l->local_seq = c->start_seq;
  for (uint32_t i = 0; i < c->nslots; i++) {
    c->slots[i].used = 0;
    c->slots[i].buf = c->tx_mem + (uint32_t)i * c->slot_cap;
  }
  return true;
}

// ack bit map for our outgoing header: which of the 16 numbers before remote_seq we hold.
static uint16_t ack_bits(const k64_net_link_t *l) {
  uint16_t bits = 0;
  for (uint32_t i = 0; i < l->rx_n; i++) {
    uint16_t s = l->rx_hist[i];
    if (!k64_net_seq_gt(l->remote_seq, s)) continue;
    uint16_t d = k64_net_seq_delta(l->remote_seq, s);
    if (d <= K64_NET_ACK_BITS) bits |= (uint16_t)(1u << (d - 1));
  }
  return bits;
}

bool k64_net_link_send(k64_net_link_t *l, uint8_t type, uint8_t flags, uint32_t recipients,
                       const void *payload, uint32_t len) {
  const k64_net_link_cfg_t *c = &l->cfg;
  bool reliable = !(flags & K64_NET_F_UNRELIABLE);
  uint32_t total = K64_NET_HDR_SIZE + len;
  if (l->dead || total > c->slot_cap) { l->st.tx_full++; return false; }
  k64_net_slot_t *s = NULL;
  uint8_t *buf;
  if (reliable) {
    for (uint32_t i = 0; i < c->nslots; i++) if (!c->slots[i].used) { s = &c->slots[i]; break; }
    if (!s) { l->st.tx_full++; return false; }
    // One packet acks at most the 16 numbers before its own: never let the oldest unacked
    // packet fall further behind than that, or its ack could never be sent (and the link
    // would resend it to death).
    for (uint32_t i = 0; i < c->nslots; i++)
      if (c->slots[i].used && k64_net_seq_delta(l->local_seq, c->slots[i].seq) > K64_NET_ACK_BITS) { l->st.tx_full++; return false; }
    buf = s->buf;
  } else {
    buf = c->tx_mem + (uint32_t)c->nslots * c->slot_cap;
  }
  k64_net_hdr_t h = { K64_NET_VERSION, type, flags, l->local_seq, l->remote_seq, ack_bits(l),
                      recipients, (uint16_t)len };
  k64_net_hdr_put(buf, &h);
  if (len) memcpy(buf + K64_NET_HDR_SIZE, payload, len);
  uint32_t now = c->tp.now_ms(c->tp.ctx);
  bool sent = c->tp.send(c->tp.ctx, buf, total);
  if (sent) { l->st.tx++; l->st.tx_bytes += total; }
  if (!reliable) return sent;
  s->used = 1; s->seq = l->local_seq; s->len = (uint16_t)total;
  s->sent_ms = now; s->attempts = sent ? 1 : 0;       // 0 = the wire refused it, tick retries
  l->local_seq = k64_net_seq_next(l->local_seq);
  return true;
}

bool k64_net_link_recv(k64_net_link_t *l, const uint8_t *dgram, uint32_t n, k64_net_msg_t *msg) {
  k64_net_hdr_t h;
  if (!k64_net_hdr_get(dgram, n, &h)) { l->st.rx_bad++; return false; }
  bool reliable = !(h.flags & K64_NET_F_UNRELIABLE);
  if (reliable) {
    for (uint32_t i = 0; i < l->rx_n; i++) {
      if (l->rx_hist[i] != h.seq) continue;
      l->st.rx_dup++;                                   // already delivered: just re-ack on request
      if (h.flags & K64_NET_F_EXPLICIT_ACK) k64_net_link_send(l, K64_NET_TYPE_BEAT, K64_NET_F_UNRELIABLE, 0, NULL, 0);
      return false;
    }
  }
  // Whatever the packet is, its ack fields are valid: free what it acknowledges.
  for (uint32_t i = 0; i < l->cfg.nslots; i++) {
    k64_net_slot_t *s = &l->cfg.slots[i];
    if (s->used && s->attempts && k64_net_acks(h.ack, h.ackbits, s->seq)) { s->used = 0; l->st.acked++; }
  }
  if (reliable) {                       // unreliable packets never touch the sequence state
    if (k64_net_seq_gt(h.seq, l->remote_seq)) l->remote_seq = h.seq;
    if (l->rx_n == K64_NET_RX_HISTORY) {
      l->rx_hist[l->rx_head] = h.seq;
      l->rx_head = (uint8_t)((l->rx_head + 1) % K64_NET_RX_HISTORY);
    } else {
      l->rx_hist[(l->rx_head + l->rx_n) % K64_NET_RX_HISTORY] = h.seq;
      l->rx_n++;
    }
  }
  if (h.flags & K64_NET_F_EXPLICIT_ACK) k64_net_link_send(l, K64_NET_TYPE_BEAT, K64_NET_F_UNRELIABLE, 0, NULL, 0);
  l->st.rx++; l->st.rx_bytes += n;
  msg_fill(msg, &h, dgram);
  return true;
}

bool k64_net_link_tick(k64_net_link_t *l) {
  const k64_net_link_cfg_t *c = &l->cfg;
  if (l->dead) return false;
  uint32_t now = c->tp.now_ms(c->tp.ctx);
  for (uint32_t i = 0; i < c->nslots; i++) {
    k64_net_slot_t *s = &c->slots[i];
    if (!s->used) continue;
    if (s->attempts && (uint32_t)(now - s->sent_ms) <= c->resend_ms) continue;
    if (s->attempts >= c->max_attempts) { l->dead = true; return false; }
    if (!c->tp.send(c->tp.ctx, s->buf, s->len)) continue;
    if (s->attempts) l->st.tx_resent++;
    s->attempts++; s->sent_ms = now;
    l->st.tx++; l->st.tx_bytes += s->len;
  }
  return true;
}

uint32_t k64_net_link_inflight(const k64_net_link_t *l) {
  uint32_t n = 0;
  for (uint32_t i = 0; i < l->cfg.nslots; i++) n += l->cfg.slots[i].used;
  return n;
}

// ---- Session ------------------------------------------------------------------------------
bool k64_net_init(k64_net_t *n, const k64_net_cfg_t *c) {
  if (!c->tp.now_ms || !c->tp.send || !c->tp.recv || !c->rx_buf || !c->out_buf) return false;
  if (c->rx_cap < K64_NET_HDR_SIZE || c->out_cap < 2 + K64_NET_HDR_SIZE) return false;
  memset(n, 0, sizeof *n);
  n->cfg = *c;
  if (!n->cfg.max_rx_per_poll) n->cfg.max_rx_per_poll = 16;
  n->w_start = NONE;
  return true;
}

static uint32_t now_ms(const k64_net_t *n) { return n->cfg.tp.now_ms(n->cfg.tp.ctx); }

void k64_net_connect(k64_net_t *n) {
  if (n->cfg.tp.open) n->cfg.tp.open(n->cfg.tp.ctx);
  n->state = K64_NET_CONNECTING;
  n->heard_ms = now_ms(n);
}

void k64_net_disconnect(k64_net_t *n) {
  n->out_head = n->out_tail = 0; n->w_start = NONE;
  for (uint32_t i = 0; i < 64; i++) if (!n->cfg.tp.recv(n->cfg.tp.ctx, n->cfg.rx_buf, n->cfg.rx_cap)) break;
  n->state = K64_NET_IDLE;
}

k64_net_state_t k64_net_state(const k64_net_t *n) { return n->state; }
uint8_t k64_net_client(const k64_net_t *n) { return n->client; }
void k64_net_set_client(k64_net_t *n, uint8_t c) { n->client = c; }
const k64_net_stats_t *k64_net_stats(const k64_net_t *n) { return n->cfg.link ? &n->cfg.link->st : &n->st; }
uint32_t k64_net_pending(const k64_net_t *n) {
  uint32_t c = 0, p = n->out_head;
  while (p < n->out_tail) { c++; p += 2 + get16(n->cfg.out_buf + p); }
  return c;
}

static void heard(k64_net_t *n, uint32_t now) {
  n->heard_ms = now;
  if (n->state == K64_NET_LOST) {
    n->state = K64_NET_UP;
    if (n->cfg.on_back) n->cfg.on_back(n, n->cfg.user);
  } else if (n->state == K64_NET_CONNECTING) {
    n->state = K64_NET_UP;
  }
}

// Writes the queued packet at the head of the queue to the wire; false if the wire is busy.
static bool flush_one(k64_net_t *n) {
  uint8_t *p = n->cfg.out_buf + n->out_head;
  uint32_t len = get16(p);
  const uint8_t *pkt = p + 2;
  bool ok;
  if (n->cfg.link) {
    k64_net_hdr_t h;
    if (!k64_net_hdr_get(pkt, len, &h)) ok = true;                  // can not happen: we built it
    else ok = k64_net_link_send(n->cfg.link, h.type, h.flags, h.recipients, pkt + K64_NET_HDR_SIZE, h.len);
    if (!ok && n->cfg.link->dead) ok = true;                        // drop, the link is gone
  } else {
    ok = n->cfg.tp.send(n->cfg.tp.ctx, pkt, len);
    if (ok) { n->st.tx++; n->st.tx_bytes += len; }
  }
  if (!ok) return false;
  n->out_head += 2 + len;
  if (n->out_head == n->out_tail) n->out_head = n->out_tail = 0;
  return true;
}

void k64_net_poll(k64_net_t *n) {
  const k64_net_cfg_t *c = &n->cfg;
  uint32_t now = now_ms(n);
  for (uint32_t i = 0; i < c->max_rx_per_poll; i++) {
    uint32_t len = c->tp.recv(c->tp.ctx, c->rx_buf, c->rx_cap);
    if (!len) break;
    k64_net_msg_t m;
    if (c->link) {
      if (!k64_net_link_recv(c->link, c->rx_buf, len, &m)) continue;
    } else {
      k64_net_hdr_t h;
      if (!k64_net_hdr_get(c->rx_buf, len, &h)) { n->st.rx_bad++; continue; }
      msg_fill(&m, &h, c->rx_buf);
      n->st.rx++; n->st.rx_bytes += len;
    }
    if (n->state == K64_NET_IDLE) continue;
    heard(n, now);
    if (m.type == K64_NET_TYPE_BEAT && c->auto_beat && !(m.flags & K64_NET_F_UNRELIABLE)) {
      // A heartbeat from the server: answer with ours, which is what carries the PC client's ack.
      if (k64_net_start(n, K64_NET_TYPE_BEAT)) k64_net_send_server(n);
    }
    if (m.type < c->nhandlers && c->handlers[m.type]) c->handlers[m.type](n, &m, c->user);
    else n->rx_unhandled++;
  }
  if (c->link && !k64_net_link_tick(c->link) && n->state == K64_NET_UP) {
    n->state = K64_NET_LOST;
    if (c->on_lost) c->on_lost(n, c->user);
  }
  while (n->out_head != n->out_tail && flush_one(n)) {}
  if (n->state == K64_NET_UP && c->timeout_ms && (uint32_t)(now - n->heard_ms) > c->timeout_ms) {
    n->state = K64_NET_LOST;
    if (c->on_lost) c->on_lost(n, c->user);
  }
}

// ---- Writing ------------------------------------------------------------------------------
// The packet being written sits at out_buf[w_start]: u16 total length, then the 18 header
// bytes, then the payload. It joins the queue (out_tail moves past it) when it is sent.
bool k64_net_start(k64_net_t *n, uint8_t type) {
  uint32_t cap = n->cfg.out_cap;
  n->w_start = NONE;
  if (n->out_head == n->out_tail) n->out_head = n->out_tail = 0;
  if (cap - n->out_tail < 2 + K64_NET_HDR_SIZE && n->out_head) {   // compact the queue
    memmove(n->cfg.out_buf, n->cfg.out_buf + n->out_head, n->out_tail - n->out_head);
    n->out_tail -= n->out_head; n->out_head = 0;
  }
  if (cap - n->out_tail < 2 + K64_NET_HDR_SIZE) { n->tx_dropped++; return false; }
  k64_net_hdr_t h = { K64_NET_VERSION, type, 0, 0, 0, 0, 0, 0 };
  k64_net_hdr_put(n->cfg.out_buf + n->out_tail + 2, &h);
  n->w_start = n->out_tail;
  n->w_pos = n->out_tail + 2 + K64_NET_HDR_SIZE;
  n->w_err = false;
  return true;
}

static uint8_t *wspace(k64_net_t *n, uint32_t len) {
  if (n->w_start == NONE || n->w_err) return NULL;
  if (n->w_pos + len > n->cfg.out_cap || n->w_pos + len - (n->w_start + 2) > K64_NET_MAX_PACKET) {
    n->w_err = true; return NULL;
  }
  uint8_t *p = n->cfg.out_buf + n->w_pos;
  n->w_pos += len;
  return p;
}
void k64_net_write_u8(k64_net_t *n, uint8_t v) { uint8_t *p = wspace(n, 1); if (p) p[0] = v; }
void k64_net_write_u16(k64_net_t *n, uint16_t v) { uint8_t *p = wspace(n, 2); if (p) put16(p, v); }
void k64_net_write_u32(k64_net_t *n, uint32_t v) { uint8_t *p = wspace(n, 4); if (p) put32(p, v); }
void k64_net_write_u64(k64_net_t *n, uint64_t v) {
  uint8_t *p = wspace(n, 8);
  if (p) { put32(p, (uint32_t)(v >> 32)); put32(p + 4, (uint32_t)v); }
}
void k64_net_write_f32(k64_net_t *n, float v) { uint32_t u; memcpy(&u, &v, 4); k64_net_write_u32(n, u); }
void k64_net_write_bytes(k64_net_t *n, const void *src, uint32_t len) {
  uint8_t *p = wspace(n, len);
  if (p && len) memcpy(p, src, len);
}
void k64_net_set_flags(k64_net_t *n, uint8_t flags) {
  if (n->w_start != NONE) n->cfg.out_buf[n->w_start + 2 + 5] = flags;
}

bool k64_net_send_mask(k64_net_t *n, uint32_t mask) {
  if (n->w_start == NONE) return false;
  if (n->w_err) { n->w_start = NONE; n->tx_dropped++; return false; }
  uint8_t *p = n->cfg.out_buf + n->w_start;
  uint32_t total = n->w_pos - (n->w_start + 2);
  put16(p, total);
  put32(p + 2 + 12, mask);
  put16(p + 2 + 16, total - K64_NET_HDR_SIZE);
  n->out_tail = n->w_pos;
  n->w_start = NONE;
  return true;
}
bool k64_net_send_server(k64_net_t *n) { return k64_net_send_mask(n, 0); }
bool k64_net_send_client(k64_net_t *n, uint8_t client) {
  if (client < 1 || client > K64_NET_MAX_CLIENTS) { n->w_start = NONE; return false; }
  return k64_net_send_mask(n, 1u << (client - 1));
}
bool k64_net_broadcast(k64_net_t *n) {
  uint32_t m = 0xFFFFFFFFu;
  if (n->client >= 1 && n->client <= K64_NET_MAX_CLIENTS) m &= ~(1u << (n->client - 1));
  return k64_net_send_mask(n, m);
}
