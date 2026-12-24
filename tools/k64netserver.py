#!/usr/bin/env python3
"""k64netserver — a small N64-NetLib game server: UDP relay with player slots.

  python tools/k64netserver.py [--bind 127.0.0.1] [--port 7777] [--max 4] [--stats-file f.json]

Talks the NetLib wire protocol (docs/NET.md) to the PC client of a real console, to
`kestrel64 --net host:port`, or to any other NetLib client. Bound to 127.0.0.1 unless told
otherwise: this is a test and LAN tool, it has no authentication and no master server.

What it does (the game-level protocol of demo 112_netroom, but only the relay part is game
independent):
  - JOIN (type 1, to the server) from a new address takes the lowest free slot 1..--max and is
    answered with WELCOME (2: id, max players); everybody is told with ROSTER (3: id, present)
    and the newcomer gets the list of the others. A repeated JOIN gets the same WELCOME again.
  - Any packet whose recipients mask is not 0 is relayed to those slots (bit n-1 = player n),
    unchanged, with its reliable / unreliable flag. The sender never gets its own packet.
  - PING (5, to the server) is answered with PONG (6) carrying the same bytes.
  - A heartbeat (type 0) goes to a player after 500 ms without anything from the server.
  - A player is dropped after --timeout seconds of silence, or when a reliable packet of
    theirs runs out of resends (NetLib: 1 s apart, 5 sends); the others get ROSTER present=0.
  - S64 DISCOVER (what NetLib's server browser sends) is answered, so the browser can find it.
Per-player UDP byte counts are written to --stats-file every second.
"""
import argparse
import json
import os
import select
import socket
import struct
import sys
import time

VERSION = 1
HDR = 18
MAX_PACKET = 4096
F_UNREL, F_ACK = 1, 2
T_BEAT, T_JOIN, T_WELCOME, T_ROSTER, T_PING, T_PONG = 0, 1, 2, 3, 5, 6
RESEND_MS, MAX_ATTEMPTS, ACK_BITS, HIST = 1000, 5, 16, 18


def seq_gt(a, b):
    return (a > b and a - b <= 0x8000) or (a < b and b - a > 0x8000)


def seq_delta(a, b):
    return (a - b) & 0xFFFF


def acks(ack, bits, seq):
    if ack == seq:
        return True
    d = seq_delta(ack, seq)
    return d <= ACK_BITS and bool((bits >> (d - 1)) & 1)


def pack(ptype, flags, seq, ack, bits, rcpt, payload=b""):
    return b"NLP" + struct.pack(">BBBHHHIH", VERSION, ptype, flags, seq, ack, bits, rcpt, len(payload)) + payload


def parse(data):
    """-> (version, type, flags, seq, ack, bits, rcpt, payload) or None."""
    if len(data) < HDR or data[:3] != b"NLP" or data[3] > VERSION:
        return None
    v, t, f, seq, ack, bits, rcpt, n = struct.unpack(">BBBHHHIH", data[3:HDR])
    if n > MAX_PACKET - HDR or len(data) < HDR + n:
        return None
    return v, t, f, seq, ack, bits, rcpt, data[HDR:HDR + n]


class Player:
    """One client: the NetLib sequence / ack / resend state (the UDPHandler of the original)."""

    def __init__(self, addr, slot, now):
        self.addr, self.slot = addr, slot
        self.local_seq = self.remote_seq = 0
        self.hist = []              # reliable sequence numbers received lately (<= 18)
        self.tx = []                # [seq, bytes, sent_at, attempts] waiting for an ack
        self.last_rx = self.last_tx = now
        self.dead = False
        self.bytes_in = self.bytes_out = self.pkts_in = self.pkts_out = 0
        self.welcome = None

    def ack_bits(self):
        bits = 0
        for s in self.hist:
            if seq_gt(self.remote_seq, s):
                d = seq_delta(self.remote_seq, s)
                if d <= ACK_BITS:
                    bits |= 1 << (d - 1)
        return bits

    def window_ok(self):
        return all(seq_delta(self.local_seq, t[0]) <= ACK_BITS for t in self.tx)


class Server:
    def __init__(self, args):
        self.a = args
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((args.bind, args.port))
        self.sock.setblocking(False)
        self.players = {}           # addr -> Player
        self.slots = {}             # slot -> Player
        self.t0 = time.time()
        self.stats_at = 0
        self.dropped_full = 0
        self.log_on = args.log

    def log(self, *x):
        if self.log_on:
            print("[server %7.2f]" % (time.time() - self.t0), *x, file=sys.stderr, flush=True)

    # ---- sending ------------------------------------------------------------------------
    def send(self, p, ptype, flags, rcpt, payload=b"", now=None):
        """Sends a packet to player p; reliable ones are kept for resending. False = window full."""
        now = now if now is not None else time.time()
        reliable = not (flags & F_UNREL)
        if reliable and (len(p.tx) >= ACK_BITS or not p.window_ok()):
            self.dropped_full += 1
            return False
        pkt = pack(ptype, flags, p.local_seq, p.remote_seq, p.ack_bits(), rcpt, payload)
        self.sock.sendto(pkt, p.addr)
        p.bytes_out += len(pkt)
        p.pkts_out += 1
        p.last_tx = now
        if reliable:
            p.tx.append([p.local_seq, pkt, now, 1])
            p.local_seq = (p.local_seq + 1) & 0xFFFF
        return True

    def tick(self, now):
        for p in list(self.players.values()):
            for t in p.tx:
                if now - t[2] > RESEND_MS / 1000.0:
                    if t[3] >= MAX_ATTEMPTS:
                        self.log("player", p.slot, "lost: packet", t[0], "unacked after", t[3], "sends")
                        p.dead = True
                        break
                    t[3] += 1
                    t[2] = now
                    self.sock.sendto(t[1], p.addr)
                    p.bytes_out += len(t[1])
                    p.pkts_out += 1
            if now - p.last_rx > self.a.timeout:
                self.log("player", p.slot, "silent for", self.a.timeout, "s")
                p.dead = True
            if p.dead:
                self.drop(p, now)
            elif now - p.last_tx > 0.5:
                self.send(p, T_BEAT, 0, 0, b"", now)

    def drop(self, p, now):
        self.players.pop(p.addr, None)
        self.slots.pop(p.slot, None)
        self.log("player", p.slot, "left")
        for q in self.players.values():
            self.send(q, T_ROSTER, 0, 1 << (q.slot - 1), bytes([p.slot, 0]), now)

    # ---- receiving ----------------------------------------------------------------------
    def on_datagram(self, data, addr, now):
        if data[:3] == b"S64":
            return self.on_s64(data, addr)
        pk = parse(data)
        if pk is None:
            return
        _, ptype, flags, seq, ack, bits, rcpt, payload = pk
        p = self.players.get(addr)
        if p is None:
            if ptype != T_JOIN:
                return                                # only a JOIN opens a session
            slot = next((s for s in range(1, self.a.max + 1) if s not in self.slots), None)
            if slot is None:
                self.log("full, refusing", addr)
                return
            p = Player(addr, slot, now)
            self.players[addr] = p
            self.slots[slot] = p
            self.log("player", slot, "joined from", addr)
        p.bytes_in += len(data)
        p.pkts_in += 1
        p.last_rx = now
        reliable = not (flags & F_UNREL)
        if reliable and seq in p.hist:                # duplicate of a reliable packet
            if flags & F_ACK:
                self.send(p, T_BEAT, F_UNREL, 0, b"", now)
            return
        p.tx = [t for t in p.tx if not acks(ack, bits, t[0])]      # whatever it acknowledges
        if reliable:                                  # unreliable packets never touch sequence state
            if seq_gt(seq, p.remote_seq):
                p.remote_seq = seq
            p.hist.append(seq)
            del p.hist[:-HIST]
        if flags & F_ACK:
            self.send(p, T_BEAT, F_UNREL, 0, b"", now)
        self.route(p, ptype, flags, rcpt, payload, data, now)

    def route(self, p, ptype, flags, rcpt, payload, raw, now):
        if rcpt:                                      # relay to the players in the mask
            for slot, q in list(self.slots.items()):
                if slot != p.slot and rcpt & (1 << (slot - 1)):
                    self.send(q, ptype, flags, rcpt, payload, now)
            return
        if ptype == T_JOIN:
            if p.welcome is None:
                p.welcome = bytes([p.slot, self.a.max])
                self.send(p, T_WELCOME, 0, 1 << (p.slot - 1), p.welcome, now)
                for q in self.players.values():
                    if q is not p:
                        self.send(p, T_ROSTER, 0, 1 << (p.slot - 1), bytes([q.slot, 1]), now)
                        self.send(q, T_ROSTER, 0, 1 << (q.slot - 1), bytes([p.slot, 1]), now)
            else:
                self.send(p, T_WELCOME, 0, 1 << (p.slot - 1), p.welcome, now)     # the first one got lost
        elif ptype == T_PING:
            self.send(p, T_PONG, F_UNREL, 1 << (p.slot - 1), payload, now)

    def on_s64(self, data, addr):
        # S64 packet: "S64" ver flags seq ack bits typelen type... len data (NetLib browser discovery)
        try:
            n = data[12]
            ptype = data[13:13 + n].decode("ascii")
            dlen = struct.unpack(">H", data[13 + n:15 + n])[0]
            body = data[15 + n:15 + n + dlen]
        except Exception:
            return
        if ptype != "DISCOVER" or len(body) < 4:
            return
        ident = body[4:4 + struct.unpack(">I", body[:4])[0]]
        name = b"k64netserver"
        reply = struct.pack(">I", len(ident)) + ident + struct.pack(">I", len(name)) + name
        reply += struct.pack(">II", len(self.players), self.a.max)
        t = b"DISCOVER"
        out = b"S64" + struct.pack(">BBHHHB", 1, F_UNREL, 0, 0, 0, len(t)) + t + struct.pack(">H", len(reply)) + reply
        self.sock.sendto(out, addr)

    # ---- main loop ----------------------------------------------------------------------
    def write_stats(self, now):
        st = {"uptime": round(now - self.t0, 2), "max": self.a.max, "dropped_full": self.dropped_full, "players": {}}
        for p in self.slots.values():
            st["players"][str(p.slot)] = {"in_bytes": p.bytes_in, "out_bytes": p.bytes_out, "in_pkts": p.pkts_in,
                                          "out_pkts": p.pkts_out, "addr": "%s:%d" % p.addr}
        if self.a.stats_file:
            tmp = self.a.stats_file + ".tmp"
            with open(tmp, "w") as f:
                json.dump(st, f)
            os.replace(tmp, self.a.stats_file)

    def run(self):
        print("k64netserver: %s:%d, up to %d players" % (self.a.bind, self.a.port, self.a.max), file=sys.stderr, flush=True)
        while True:
            r, _, _ = select.select([self.sock], [], [], 0.005)
            now = time.time()
            if r:
                for _ in range(512):
                    try:
                        data, addr = self.sock.recvfrom(8192)
                    except (BlockingIOError, ConnectionResetError):
                        break
                    self.on_datagram(data, addr, now)
            self.tick(now)
            if now - self.stats_at >= 1.0:
                self.stats_at = now
                self.write_stats(now)
            if self.a.duration and now - self.t0 > self.a.duration:
                self.write_stats(now)
                return


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bind", default="127.0.0.1", help="address to listen on (default 127.0.0.1: this PC only)")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--max", type=int, default=4, help="player slots, 1..32 (NetLib's recipients mask is 32 bits)")
    ap.add_argument("--timeout", type=float, default=10.0, help="seconds of silence before a player is dropped")
    ap.add_argument("--stats-file", help="write per-player byte counts here every second (JSON)")
    ap.add_argument("--duration", type=float, default=0, help="exit after this many seconds (0 = run until killed)")
    ap.add_argument("--log", action="store_true")
    a = ap.parse_args()
    if not 1 <= a.max <= 32:
        ap.error("--max must be 1..32")
    try:
        Server(a).run()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
