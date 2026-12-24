# Network play over the flashcart USB (`k64/net.h`)

Online games for a console with a flashcart, through a PC that relays the cart's USB packets,
using the **N64-NetLib** wire protocol (github.com/buu342/N64-NetLib, WTFPL). The SDK code is our
own implementation, wire compatible, and every piece can be tested on one PC with several
kestrel64 instances (`tools/k64netsim.py`).

```
console --USB (UNFLoader datatype 0x27)--> PC client --UDP--> game server
```

| Piece | Where |
|---|---|
| Wire format, sequence / ack / resend link, session API | `include/k64/net.h`, `src/rt/net.c` |
| USB transport (datatype 0x27, heartbeat) | `src/rt/net_usb.c`, raw packets in `k64/usb.h` (`k64_usb_send` / `k64_usb_recv`) |
| Host unit test | `tools/test/net_host_test.c` |
| Relay server with player slots | `tools/k64netserver.py` |
| Demo (2..32 players move in a room) | `demos/112_netroom` |
| N emulators + lossy network + verdict | `tools/k64netsim.py` |
| Emulator side (`--net host:port`) | kestrel64 `src/core/cartnet.cpp`, `docs/FLASHCART-SD.md` |

## Quick start

```sh
ninja -C build-nologo demos/112_netroom/112_netroom.z64
python tools/k64netsim.py --exe kestrel64.exe --rom build-nologo/demos/112_netroom/112_netroom.z64 --players 4 --latency 80 --jitter 20 --loss 5
# PASS players=4 latency=80ms ... hash=E1D52957 ping=94/89/93/87 ms ...
```

By hand: `python tools/k64netserver.py --port 7777 --max 4` and, per console,
`kestrel64 rom.z64 --play --net 127.0.0.1:7777` (`KESTREL_PADS`, `--port` distinct per instance).
On a real console the PC runs NetLib's own client (NetLib Browser) pointed at the server.

## What the protocol really is (verified in the NetLib sources)

This section corrects the first summary in the ROADMAP; everything below was read in the code of
the NetLib repo (commit 6a21185), UNFLoader (3821703) and the NetLib wiki.

**Packet (identical on USB and on UDP), big endian, at most 4096 bytes in all:**

| Bytes | Field |
|---|---|
| 0..2 | `"NLP"` |
| 3 | version (1; a packet with a higher version is refused) |
| 4 | type: 0 = heartbeat / ack (no payload), 1..255 = game defined |
| 5 | flags: `1` unreliable, `2` explicit ack |
| 6..7 | local sequence number |
| 8..9 | ack: highest sequence number received |
| 10..11 | ack bitfield: bit i = also received `ack - 1 - i` (16 bits, so 17 packets per ack) |
| 12..15 | recipients: bit n-1 = client n, 0 = the server |
| 16..17 | payload length |

**Who does what.**

* The **console library does no sequencing at all.** `netlib.c` writes zeros in seq / ack /
  bitfield and skips them on receive. Reliable delivery, acks, duplicate filtering and resends are
  done by the PC client and by the server (the `UDPHandler` class, same logic on both).
  The ROADMAP text that put the sequence engine on the console was wrong.
* **Sequence rules (UDPHandler).** A reliable packet takes `local_seq` and increments it; an
  unreliable one carries the current value without consuming it. Outgoing: `ack = remote_seq`,
  bitfield from the last 18 reliable numbers received. Incoming reliable packet: dropped as a
  duplicate if its number is among the last 18; otherwise it is remembered. Every packet's ack
  fields free the packets of ours they acknowledge. `remote_seq` follows the newest number
  (wrap-around: `a > b` if `0 < a-b <= 32768`). An explicit-ack packet is answered at once with a
  type 0 unreliable packet. Unacked packets are resent every 1000 ms; the 6th attempt is a
  timeout (so 5 sends, about 5 s) and the connection is declared lost.
* **The PC client never resends what the console sends.** `ResendMissingPackets` is only called
  by the server browser and by servers, not by the game session of the client. A reliable packet
  of the console lost on UDP is lost: the game must retry (demo 112 repeats JOIN).
* **No connect / disconnect in the protocol.** Joining is game defined (the NetLib examples: type 1
  from the console, the server answers). There is no goodbye packet: a client is gone when it is
  silent, or when a reliable packet of the server gets no ack for 5 sends. Liveness is a
  heartbeat: the examples' servers send type 0 after 500 ms of silence and the console answers
  with type 0 (that answer is also what carries the PC client's acks). The console library has
  `netlib_callback_disconnect(timeout_ms, fn)`: it fires when no packet arrived for that long.
* **USB side.** Packets travel as UNFLoader datatype `0x27`. On the SummerCart64 the cart's own
  command protocol carries datatype and exact length (`USB_WRITE` 'M': DATA1 = type<<24 | length;
  read: 'u' status gives the type in DATA0 bits 7..0 and the length in DATA1; 'm' reads it), so
  there is no extra framing and no padding of the payload. On the PC the SC64 wraps it as
  `PKT 'U'` + size + (type<<24|size) + data and the PC answers with `CMD 'U'` + type + size + data.
  64drive and EverDrive use `"DMA@"` + (type<<24|size) + data (padded to 2 bytes) + `"CMPH"`.
  The console sends UNFLoader's heartbeat (datatype 5: protocol version 2, heartbeat version 1)
  once at start; the PC client reads it to choose the protocol. Text is datatype 1.
* **Half duplex.** The library refuses `usb_write` while a received packet is still unread, and
  the PC client only sends to the console when nothing is waiting from it (one packet per 1 ms
  loop). The console has one outgoing buffer: starting a packet before the last one went out
  discards it.
* **Master server / browser** (S64 packets, `"S64"` header with a type string) are not used by a
  console ROM at all; only DISCOVER is relevant to a game server (our relay answers it).

**Deviations of this implementation (all receiver-local, invisible on the wire):**
the wiki says an unreliable packet must not touch the sequence state; the real client's code does
(its `remote_seq` can jump to a number the peer has not sent yet and then "acknowledge" it). Here
unreliable packets never update `remote_seq` or the history, but the acks they carry are honoured
(an explicit ack is an unreliable packet). The sender also never lets its oldest unacked packet
fall more than 16 numbers behind, otherwise its ack could never be sent and the link would resend
it to death (the real engine just times out).

## The API (`k64/net.h`)

Nothing blocks, nothing allocates: the game gives the buffers; the wire is a `k64_net_transport_t`
(`send`, `recv`, `now_ms`, optional `open`). `k64_net_usb_transport()` is the cart.

```c
static uint8_t rx[K64_NET_MAX_PACKET], out[1024];
static k64_net_handler_t handlers[8];                 // handlers[type], NULL = ignore
handlers[T_STATE] = on_state;
k64_net_init(&net, &(k64_net_cfg_t){ .tp = *k64_net_usb_transport(), .rx_buf = rx, .rx_cap = sizeof rx,
    .out_buf = out, .out_cap = sizeof out, .handlers = handlers, .nhandlers = 8,
    .timeout_ms = 5000, .auto_beat = true });
k64_net_connect(&net);                                // USB heartbeat, state CONNECTING
for (;;) {
  k64_net_poll(&net);                                 // receive + dispatch, flush output, state / timeouts
  if (k64_net_start(&net, T_STATE)) {                 // write: big endian helpers
    k64_net_set_flags(&net, K64_NET_F_UNRELIABLE);
    k64_net_write_u16(&net, x); k64_net_write_u16(&net, y);
    k64_net_broadcast(&net);                          // or _send_server / _send_client(n) / _send_mask
  }
}
// handler: u16 x = k64_net_read_u16(m); if (m->err) return;   (reads past the end return 0 + err)
```

* **Client numbers** 1..32 (`recipients` bit n-1). `k64_net_set_client` stores ours (the server
  tells us); `broadcast` addresses everybody else. (The original console lib's `netlib_send`
  uses bit `n`, one off from what its servers expect; here it is bit `n-1`.)
* **Output queue.** Finished packets wait in `out_buf` (u16 length + packet) until the wire takes
  them; `poll` flushes in order. A full queue drops the new packet (`tx_dropped`), never an
  old one.
* **State.** `IDLE -> CONNECTING -> UP` on the first packet; `UP -> LOST` after `timeout_ms` of
  silence (`on_lost`), `LOST -> UP` when anything arrives (`on_back`). `k64_net_disconnect` drops
  the queue and drains the wire (call it a few frames before leaving: a cart with unread USB data
  can hang until replugged, per the NetLib wiki).
* **`auto_beat`** answers every reliable type 0 with a type 0, as the NetLib examples do.
* **Tethered vs direct.** With `.link = NULL` (default, the real console) the PC does the
  sequencing. With a `k64_net_link_t` (`k64_net_link_init`) the library runs the whole
  sequence / ack / resend engine itself: used by the host test, and the reference for the
  PC-side implementations (`cartnet.cpp`, `k64netserver.py`).

## Host unit test

```sh
cc -O2 -I include tools/test/net_host_test.c src/rt/net.c -o net_host_test && ./net_host_test
```

Wire bytes and validation; wrap-around arithmetic; two links over a simulated channel with
loss, duplication and reordering (3000 messages from sequence 65000 across the wrap, a full lap of
the 16-bit counter with 70000 messages, 30 % loss + 15 % duplicates + 5..40 ms jitter, 5 % loss
with NetLib's 5 attempts, a black hole that must kill the link); the 18-entry history limit; the
session API against a fake wire (busy wire, full queue, handlers, lost / back, garbage).
Result: `net_host_test: PASS`.

## Simulation (`tools/k64netsim.py`)

Starts `k64netserver.py` and N kestrel64 instances (`--run --net`, each with its own telemetry
port and UDP proxy), gives each a scripted controller (a `.k64m` movie: idle 4 s, 8 s of
moving, then idle) and lets the proxies add latency (`--latency` = round trip, half per
direction), jitter and loss. Demo 112 prints a hash of the positions of every player once a
second; the verdict is PASS when every console sees all players, the last 5 hashes of each
console are equal, and all consoles agree, after the room really changed.

Measured here (kestrel64 `build-net`, SoftRDP, 40 s each, 4 emulators + server on one PC):

| Run (40 s) | Verdict | Console ping | Loss seen by consoles | USB bytes/s per player up / down | UDP bytes/s at the server in / out (per wall s) | Net CPU per frame avg / worst |
|---|---|---|---|---|---|---|
| 2 players, clean | PASS | 33 ms | 0 % | 794 / 795 | 750 / 749 (55 fps) | 41 / 88 us |
| 4 players, clean | PASS | 33 ms | 0 % | 794 / 2294 | 571 / 1650 (42 fps) | 75 / 132 us |
| 2 players, 80 ms RTT + 20 ms jitter + 5 % loss | PASS | 103..107 ms | 9.3..10.6 % | 794 / 715 | 706 / 706 (55 fps) | 40 / 98 us |
| 4 players, 80 ms RTT + 20 ms jitter + 5 % loss | PASS | 85..101 ms | 9.4..10.0 % | 794 / 2070 | 545 / 1574 (42 fps) | 71 / 166 us |

* Bytes per second are per player: the console column is USB traffic (one 24-byte state
  packet at 30 Hz = 794 B/s up with the 18-byte header; down = 794 x other players), the server
  columns are the UDP datagrams the server saw (per wall second: with 4 instances the emulators ran
  slower than real time, hence the lower numbers).
* "net CPU" is the emulated time spent in `k64_net_poll` plus building the packets, per frame:
  about 40 us with 2 players and 70 us with 4 (0.2 to 0.4 % of a 60 Hz frame), worst frame 150 us.
  It includes the USB transfers of the emulated cart, not the real PI / USB latency.
* ping is measured by the console in its own time, in whole frames (a PING sent on frame k
  is answered by the poll of frame k+2: 33 ms with no network at all).
* "seen-loss" in the verdict is what the demo counts as packets that never arrived (a late
  packet is not a loss); with 5 % each way and two hops it is about 10 %.

## Limits (from the code, and measured)

* **32 players** at most: recipients is 32 bits, client numbers 1..32 (the NetLib example
  server has `MAXPLAYERS = 32`). The relay server takes `--max 1..32`. The simulation runs 2 to 4.
* **4096 bytes per packet**, 4078 of payload; the console library's buffer is the same size.
  NetLib recommends staying under 512: UDP loses big datagrams more often.
* **17 reliable packets in flight per direction**: the ack covers 16 numbers behind the newest,
  and the history that catches duplicates has 18 entries. A duplicate that arrives after 18 newer
  reliable packets is delivered again (the host test shows it). Delivery is exactly once in
  practice but **not ordered**.
* **Reliability lives on the PC.** The console's own reliable packets are as good as the PC client
  (not resent in the real one). `k64netserver.py` and `kestrel64` resend what the server sends
  after 1 s, 5 times; 5 s of silence ends a link.
* **One packet per USB transfer, half duplex**, one outgoing buffer: a burst larger than the
  output queue is dropped (counted). Real throughput of the FTDI link and the PC client's 1 ms
  loop is untested here.
* **Latency floor**: the PC client polls the USB at 1 ms and the console polls once per frame, so
  16.7 ms of frame granularity plus the network RTT is what the game sees.

## Real hardware and EverDrive

SummerCart64 and 64drive transports exist in `usb.c` (written from the vendors' descriptions and
UNFLoader's cart library; **untested on hardware**; the SC64 read status decode was fixed to match
UNFLoader's). UNFLoader supports only the EverDrive 3.0 and X7 (it rejects the 2.5), so an older one is
probably out. If it has one, support needs from Krikzz's documentation: the identification
register (`0x1F800014` returns `0xED640008` on the V3, `0xED640013` on the X7), the key register
(`0x1F808004` = `0xAA55`), the USB config register (`0x1F800004`: modes read / write, TXE / RXF /
power / busy flags) and the 512-byte window at `0x1F800400`, plus the `"DMA@"` / `"CMPH"` framing
above. None of it is written; do not write it before the register description of the v1 is at hand.

## Not tested

The official NetLib server, master server and NetLib Browser (nothing leaves this PC); a ROM
built with NetLib's own `netlib.c` + `usb.c` against `kestrel64 --net` (the bridge follows the
UNFLoader SC64 command sequence, but only SDK ROMs were run); any real cart.
