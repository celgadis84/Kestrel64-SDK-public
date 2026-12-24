// Demo 112 — network room: 2 to 32 consoles move a square in one room over the flashcart USB,
// through a PC that relays NetLib packets (docs/NET.md). Each console is one player; the screen
// shows its own player number, the round trip to the server (ping) and the packets it lost.
//
// Needs a PC side: `python tools/k64netserver.py` plus the NetLib client (real console) or
// `kestrel64 --net 127.0.0.1:7777` (emulator); tools/k64netsim.py runs the whole thing with
// several emulators and checks that every console ends with the same picture of the room.
// Stick moves the square. Everything the game says on the wire:
//   JOIN    (1) console -> server, reliable, empty; repeated until WELCOME arrives
//   WELCOME (2) server -> console, reliable:  id u8, max players u8
//   ROSTER  (3) server -> console, reliable:  id u8, present u8   (a player came / went)
//   STATE   (4) console -> everyone else, unreliable, 30 per second: seq u16, x s16, y s16
//   PING    (5) console -> server, unreliable: ms u32;  PONG (6) server -> console: same bytes
// The console prints a line per second (netus = average / worst CPU microseconds per frame in the net code): "[112_netroom] f=.. me=.. n=.. hash=.. ping=.. loss=.."
// where hash covers the positions of every present player: when all pads are idle every
// console must print the same hash.
#include <k64/k64.h>

enum { T_BEAT = 0, T_JOIN = 1, T_WELCOME = 2, T_ROSTER = 3, T_STATE = 4, T_PING = 5, T_PONG = 6 };
#define MAXP K64_NET_MAX_CLIENTS
#define ROOM_X0 8
#define ROOM_Y0 44
#define ROOM_X1 312
#define ROOM_Y1 228
#define SQ 12

typedef struct {
  bool present;
  s16  x, y;
  u16  last_seq;
  bool seen;               // last_seq is valid
  u32  got, lost;          // STATE packets received / skipped (gaps in seq)
} player_t;

static player_t pl[MAXP + 1];
static u8  me;
static u8  max_players;
static u32 ping_ms, ping_best;
static bool joined;
static u64  net_ticks_max;   // CPU time spent in the net code per frame (this frame / worst)
static u64  net_total;
static u32  net_frames;

static k64_net_t net;
static k64_net_link_t *no_link;
static u8 rx_buf[K64_NET_MAX_PACKET] K64_ALIGN(16);
static u8 out_buf[1024];
static k64_net_handler_t handlers[8];

static u32 now_ms(void) { return (u32)(k64_ticks_to_us(k64_time()) / 1000u); }

static void spawn(u8 id) {
  pl[id].x = (s16)(ROOM_X0 + 20 + ((id - 1) % 5) * 56);
  pl[id].y = (s16)(ROOM_Y0 + 30 + ((id - 1) / 5) * 40);
}

static void on_welcome(k64_net_t *n, k64_net_msg_t *m, void *u) {
  (void)u;
  u8 id = k64_net_read_u8(m), mp = k64_net_read_u8(m);
  if (m->err || id < 1 || id > MAXP) return;
  me = id; max_players = mp; joined = true;
  k64_net_set_client(n, id);
  pl[id].present = true; spawn(id);
}

static void on_roster(k64_net_t *n, k64_net_msg_t *m, void *u) {
  (void)n; (void)u;
  u8 id = k64_net_read_u8(m), present = k64_net_read_u8(m);
  if (m->err || id < 1 || id > MAXP || id == me) return;
  if (present && !pl[id].present) { pl[id].present = true; pl[id].seen = false; pl[id].got = pl[id].lost = 0; spawn(id); }
  else if (!present) pl[id].present = false;
}

static void on_state(k64_net_t *n, k64_net_msg_t *m, void *u) {
  (void)n; (void)u;
  // The relay keeps the recipients mask but not the sender; the payload carries it.
  u8 id = k64_net_read_u8(m);
  u16 seq = k64_net_read_u16(m);
  s16 x = (s16)k64_net_read_u16(m), y = (s16)k64_net_read_u16(m);
  if (m->err || id < 1 || id > MAXP || id == me) return;
  player_t *p = &pl[id];
  if (!p->present) { p->present = true; spawn(id); }
  u16 gap = (u16)(seq - p->last_seq);
  if (p->seen) {
    if (gap == 0) return;                           // duplicate
    if (gap > 0x8000) {                             // older than the newest one: it was late, not lost
      if (p->lost) { p->lost--; p->got++; }
      return;                                       // (its position is stale: keep the newer one)
    }
    p->lost += gap - 1;
  }
  p->seen = true; p->last_seq = seq; p->got++;
  p->x = x; p->y = y;
}

static void on_pong(k64_net_t *n, k64_net_msg_t *m, void *u) {
  (void)n; (void)u;
  u32 sent = k64_net_read_u32(m);
  if (m->err) return;
  u32 rtt = now_ms() - sent;
  ping_ms = ping_ms ? (ping_ms * 3 + rtt) / 4 : rtt;
  if (!ping_best || rtt < ping_best) ping_best = rtt;
}

static u32 view_hash(u32 *count) {
  u32 h = 2166136261u, n = 0;
  for (u32 id = 1; id <= MAXP; id++) {
    if (!pl[id].present) continue;
    n++;
    u8 b[5] = { (u8)id, (u8)(pl[id].x >> 8), (u8)pl[id].x, (u8)(pl[id].y >> 8), (u8)pl[id].y };
    for (int i = 0; i < 5; i++) h = (h ^ b[i]) * 16777619u;
  }
  *count = n;
  return h;
}

static void loss_totals(u32 *got, u32 *lost) {
  u32 g = 0, l = 0;
  for (u32 id = 1; id <= MAXP; id++) { g += pl[id].got; l += pl[id].lost; }
  *got = g; *lost = l;
}

#define C16(r, g, b) ((u32)((((r) >> 3) << 11) | (((g) >> 3) << 6) | (((b) >> 3) << 1) | 1))
static const u16 colors[8] = {
  C16(255, 80, 80), C16(80, 220, 80), C16(90, 140, 255), C16(255, 220, 60),
  C16(220, 90, 230), C16(70, 220, 220), C16(255, 150, 60), C16(200, 200, 200),
};

static void draw(const k64_surface_t *fb, u32 frame) {
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
  k64_rdp_clear(k64_rgba16(12, 14, 30, 255) * 0x10001u, false);
  k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(k64_rgba16(30, 34, 60, 255) * 0x10001u);
  k64_rdp_fill_rect(ROOM_X0, ROOM_Y0, ROOM_X1, ROOM_Y1);
  for (u32 id = 1; id <= MAXP; id++) {
    if (!pl[id].present) continue;
    k64_rdp_set_fill_color((u32)colors[(id - 1) & 7] * 0x10001u);
    int x = pl[id].x, y = pl[id].y;
    k64_rdp_fill_rect(x, y, x + SQ, y + SQ);
    if (id == me) {                                  // white frame around our own square
      k64_rdp_set_fill_color(0xFFFFFFFFu);
      k64_rdp_fill_rect(x - 2, y - 2, x + SQ + 2, y - 1); k64_rdp_fill_rect(x - 2, y + SQ + 1, x + SQ + 2, y + SQ + 2);
      k64_rdp_fill_rect(x - 2, y - 2, x - 1, y + SQ + 2); k64_rdp_fill_rect(x + SQ + 1, y - 2, x + SQ + 2, y + SQ + 2);
    }
  }
  u32 n, got, lost;
  u32 h = view_hash(&n);
  loss_totals(&got, &lost);
  k64_net_state_t st = k64_net_state(&net);
  k64_text_printf(8, 6, 0xFFFFFFFF, "112 netroom   %s", st == K64_NET_UP ? "online" : st == K64_NET_LOST ? "LOST" : "connecting");
  if (joined) k64_text_printf(8, 18, 0xFFFF80FF, "you are player %u of %u   players %u", me, max_players, n);
  else k64_text_printf(8, 18, 0xC0C0C0FF, "waiting for the server...");
  u32 pct10 = got + lost ? lost * 1000u / (got + lost) : 0;
  k64_text_printf(8, 30, 0x80FF80FF, "ping %u ms (best %u)  loss %u.%u%%  #%u", ping_ms, ping_best, pct10 / 10, pct10 % 10, frame);
  (void)h;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_usb_cart_t cart = k64_usb_init();
  const k64_net_transport_t *tp = k64_net_usb_transport();
  k64_printf("[112_netroom] usb cart: %s\n", k64_usb_cart_name());
  handlers[T_WELCOME] = on_welcome; handlers[T_ROSTER] = on_roster; handlers[T_STATE] = on_state; handlers[T_PONG] = on_pong;
  bool ok = tp && k64_net_init(&net, &(k64_net_cfg_t){
    .tp = *tp, .link = no_link, .rx_buf = rx_buf, .rx_cap = sizeof rx_buf, .out_buf = out_buf, .out_cap = sizeof out_buf,
    .handlers = handlers, .nhandlers = 8, .timeout_ms = 5000, .auto_beat = true });
  if (ok) k64_net_connect(&net);
  k64_printf("[112_netroom] net %s (cart %d)\n", ok ? "ready" : "unavailable: no USB cart", (int)cart);

  u32 join_at = 0, ping_at = 0, last_pad_hold = 0;
  u16 seq = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll();
    u64 c0 = k64_time();
    if (ok) k64_net_poll(&net);
    u32 t = now_ms();
    if (ok && !joined && (int32_t)(t - join_at) >= 0) {                 // ask for a slot until we get one
      if (k64_net_start(&net, T_JOIN)) k64_net_send_server(&net);
      join_at = t + 500;
    }
    if (joined) {
      const k64_pad_t *p = &k64_pads[0];
      player_t *m = &pl[me];
      int x = m->x + p->x / 16, y = m->y + p->y / -16;                  // stick up = y negative (screen)
      if (x < ROOM_X0 + 2) x = ROOM_X0 + 2;
      if (x > ROOM_X1 - SQ - 2) x = ROOM_X1 - SQ - 2;
      if (y < ROOM_Y0 + 2) y = ROOM_Y0 + 2;
      if (y > ROOM_Y1 - SQ - 2) y = ROOM_Y1 - SQ - 2;
      m->x = (s16)x; m->y = (s16)y; last_pad_hold = p->held;
      if (!(frame & 1) && k64_net_start(&net, T_STATE)) {               // 30 per second, unreliable
        k64_net_set_flags(&net, K64_NET_F_UNRELIABLE);
        k64_net_write_u8(&net, me); k64_net_write_u16(&net, seq++);
        k64_net_write_u16(&net, (u16)m->x); k64_net_write_u16(&net, (u16)m->y);
        k64_net_broadcast(&net);
      }
      if ((int32_t)(t - ping_at) >= 0 && k64_net_start(&net, T_PING)) {  // twice a second
        k64_net_set_flags(&net, K64_NET_F_UNRELIABLE);
        k64_net_write_u32(&net, t);
        k64_net_send_server(&net);
        ping_at = t + 500;
      }
    }
    {
      u64 spent = k64_time() - c0;                                         // poll + building / queueing the packets
      net_total += spent; net_frames++;
      if (spent > net_ticks_max) net_ticks_max = spent;
    }
    if (frame % 60 == 59) {
      u32 n, got, lost;
      u32 h = view_hash(&n);
      loss_totals(&got, &lost);
      const k64_net_stats_t *st = k64_net_stats(&net);
      k64_printf("[112_netroom] f=%u me=%u n=%u hash=%08X ping=%u loss=%u/%u tx=%u/%u rx=%u/%u drop=%u up=%d netus=%u/%u\n", frame + 1, me, n, h,
                 ping_ms, lost, got + lost, st->tx, st->tx_bytes, st->rx, st->rx_bytes, net.tx_dropped, (int)k64_net_state(&net),
                 (u32)(k64_ticks_to_us(net_total) / (net_frames ? net_frames : 1)), (u32)k64_ticks_to_us(net_ticks_max));
      net_total = 0; net_frames = 0; net_ticks_max = 0;
    }
    const k64_surface_t *fb = k64_display_acquire();
    draw(fb, frame);
    k64_rdp_wait_idle();
    k64_display_show(fb);
  }
  (void)last_pad_hold;
}
