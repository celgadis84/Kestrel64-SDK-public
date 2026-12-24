#!/usr/bin/env python3
"""k64netsim — N kestrel64 instances + tools/k64netserver.py on one PC, with a lossy network.

  python tools/k64netsim.py --exe kestrel64.exe --rom 112_netroom.z64 --players 4 \
         [--latency 80] [--jitter 20] [--loss 5] [--seconds 40]

Starts the server and N emulators (`kestrel64 --run --net`), each with its own UDP proxy that
adds delay / jitter / loss in both directions, and a scripted controller (a .k64m movie: idle
4 s, then 8 s of moving around, then idle again). Demo 112_netroom prints, once a second, a
hash of the positions of every player it knows. When the pads are idle again every console must
print the same hash: the verdict compares the last lines of all instances.

--latency is the ROUND TRIP the proxies add (each direction gets half), --jitter is +-ms on each
packet, --loss is the percentage lost in each direction. All sockets bind 127.0.0.1.
Prints one verdict line (PASS/FAIL ...) and one line with bytes per second per player.
Instances use telemetry ports --port0 .. (default 9240..); only the processes it started are
killed. Needs the demo ROM built by the SDK (ninja demos/112_netroom/112_netroom.z64).
"""
import argparse
import heapq
import json
import os
import random
import re
import select
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
LINE = re.compile(r"\[112_netroom\] f=(\d+) me=(\d+) n=(\d+) hash=([0-9A-F]{8}) ping=(\d+) loss=(\d+)/(\d+) "
                  r"tx=(\d+)/(\d+) rx=(\d+)/(\d+) drop=(\d+) up=(\d+)(?: netus=(\d+)/(\d+))?")


# ---- pad scripts -----------------------------------------------------------------------------
def pad_script(player, idle_polls=240, move_polls=480):
    """Stick (x, y) per controller poll: idle, then segments of 30 polls, different for every player."""
    dirs = [(60, 0), (0, 60), (-60, 0), (0, -60), (45, 45), (-45, 45), (-45, -45), (45, -45)]
    out = [(0, 0)] * idle_polls
    for seg in range(move_polls // 30):
        d = dirs[(seg * (player + 1) + player * 3) % len(dirs)]
        out += [d] * 30
    return out


def make_movie(path, rom, samples):
    with open(rom, "rb") as f:
        head = f.read(0x40)
    if head[:4] == b"\x40\x12\x37\x80":          # .n64 / .v64 are not supported here: z64 only
        raise SystemExit("use a .z64 (big endian) ROM")
    crc1, crc2 = struct.unpack(">II", head[0x10:0x18])
    h = bytearray(64)
    h[0:8] = b"K64MOVIE"
    struct.pack_into("<II", h, 8, 1, 1)
    struct.pack_into("<II", h, 0x10, crc1, crc2)
    h[0x18] = 1                                   # NTSC
    h[0x19] = 8                                   # RDRAM MB
    h[0x1A] = 1                                   # connector 0 plugged
    struct.pack_into("<Q", h, 0x1C, len(samples))
    h[0x24:0x24 + 20] = head[0x20:0x34]
    body = bytearray()
    for x, y in samples:
        body += struct.pack("<BBBbb", 0, 0, 0, x, y)
    with open(path, "wb") as f:
        f.write(h + body)


# ---- the lossy network -------------------------------------------------------------------------
class Proxy(threading.Thread):
    """UDP proxy between one emulator and the server: delay, jitter, loss, in both directions."""

    def __init__(self, listen_port, server, one_way_ms, jitter_ms, loss_pct, seed):
        super().__init__(daemon=True)
        self.front = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.front.bind(("127.0.0.1", listen_port))
        self.back = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.back.bind(("127.0.0.1", 0))
        self.server, self.client = server, None
        self.delay, self.jitter, self.loss = one_way_ms / 1000.0, jitter_ms / 1000.0, loss_pct / 100.0
        self.rng = random.Random(seed)
        self.q, self.n, self.stop = [], 0, False
        self.sent = [0, 0]
        self.lost = [0, 0]

    def put(self, direction, data):
        self.sent[direction] += 1
        if self.rng.random() < self.loss:
            self.lost[direction] += 1
            return
        due = time.time() + max(0.0, self.delay + self.rng.uniform(-self.jitter, self.jitter))
        self.n += 1
        heapq.heappush(self.q, (due, self.n, direction, data))

    def run(self):
        while not self.stop:
            timeout = 0.002
            r, _, _ = select.select([self.front, self.back], [], [], timeout)
            for s in r:
                try:
                    data, addr = s.recvfrom(8192)
                except (BlockingIOError, ConnectionResetError, OSError):
                    continue
                if s is self.front:
                    self.client = addr
                    self.put(0, data)                 # emulator -> server
                else:
                    self.put(1, data)                 # server -> emulator
            now = time.time()
            while self.q and self.q[0][0] <= now:
                _, _, d, data = heapq.heappop(self.q)
                try:
                    if d == 0:
                        self.back.sendto(data, self.server)
                    elif self.client:
                        self.front.sendto(data, self.client)
                except OSError:
                    pass


# ---- the run ------------------------------------------------------------------------------------
def parse_log(path):
    rows = []
    try:
        with open(path, "rb") as f:
            text = f.read().replace(b"\0", b"").decode("latin-1")
    except OSError:
        return rows
    for m in LINE.finditer(text):
        g = m.groups()
        rows.append(dict(f=int(g[0]), me=int(g[1]), n=int(g[2]), hash=g[3], ping=int(g[4]), lost=int(g[5]), got=int(g[6]),
                         tx=int(g[7]), txb=int(g[8]), rx=int(g[9]), rxb=int(g[10]), drop=int(g[11]), up=int(g[12]),
                         netus=int(g[13] or 0), netmax=int(g[14] or 0)))
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=os.environ.get("KESTREL_EXE", "kestrel64"), help="kestrel64 with --net support")
    ap.add_argument("--rom", required=True, help="112_netroom.z64")
    ap.add_argument("--players", type=int, default=2, help="2..4 instances")
    ap.add_argument("--latency", type=float, default=0, help="round trip added by the network, ms")
    ap.add_argument("--jitter", type=float, default=0, help="+- ms on every packet")
    ap.add_argument("--loss", type=float, default=0, help="percent of packets lost in each direction")
    ap.add_argument("--seconds", type=float, default=40, help="wall time to run before judging")
    ap.add_argument("--port0", type=int, default=9240, help="first telemetry port (one per instance)")
    ap.add_argument("--net-port", type=int, default=7800, help="server UDP port; proxies use the next ones")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--keep", action="store_true", help="keep the temp directory (logs, movies)")
    a = ap.parse_args()
    if not 1 <= a.players <= 4:
        sys.exit("--players 1..4")
    exe = shutil.which(a.exe) or os.path.abspath(a.exe)
    a.rom = os.path.abspath(a.rom)
    tmp = tempfile.mkdtemp(prefix="k64netsim_")
    procs, proxies, logs = [], [], []
    try:
        stats = os.path.join(tmp, "stats.json")
        srv = subprocess.Popen([sys.executable, os.path.join(HERE, "k64netserver.py"), "--port", str(a.net_port), "--max", str(a.players),
                                "--stats-file", stats, "--timeout", "20"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        procs.append(srv)
        time.sleep(0.5)
        t_start = time.time()
        for i in range(a.players):
            px = Proxy(a.net_port + 1 + i, ("127.0.0.1", a.net_port), a.latency / 2, a.jitter, a.loss, a.seed * 100 + i)
            px.start()
            proxies.append(px)
            mv = os.path.join(tmp, "pad%d.k64m" % i)
            make_movie(mv, a.rom, pad_script(i))
            env = dict(os.environ, KESTREL_PADS="1000", KESTREL_MOVIE_PLAY=mv, KESTREL_AUDIO="0", KESTREL_SD="0", KESTREL_NET_LOG="1")
            log = os.path.join(tmp, "emu%d.log" % i)
            logs.append(log)
            wd = os.path.join(tmp, "wd%d" % i)
            os.makedirs(wd)
            procs.append(subprocess.Popen([exe, a.rom, "--run", "--port", str(a.port0 + i), "--net", "127.0.0.1:%d" % (a.net_port + 1 + i)],
                                          cwd=wd, env=env, stdout=open(log, "wb"), stderr=subprocess.STDOUT))
        deadline = t_start + a.seconds
        snap = None
        while time.time() < deadline:
            time.sleep(0.5)
            if snap is None and time.time() - t_start > a.seconds * 0.35:       # first rate sample, everybody is in
                snap = load_stats(stats)
            for p in procs[1:]:
                if p.poll() is not None:
                    break
        elapsed = time.time() - t_start
        time.sleep(0.3)
        for p in procs:
            if p.poll() is None:
                p.kill()
        for p in procs:
            p.wait()
        for px in proxies:
            px.stop = True
        rows = [parse_log(l) for l in logs]
        server_stats = load_stats(stats)
        verdict(a, rows, server_stats, snap, proxies, elapsed)
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
        if a.keep:
            print("kept", tmp)
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def load_stats(path):
    try:
        with open(path) as f:
            return json.load(f)
    except Exception:
        return {}


def verdict(a, rows, srv, snap, proxies, elapsed):
    problems = []
    last = []
    for i, r in enumerate(rows):
        if len(r) < 8:
            problems.append("instance %d printed only %d status lines" % (i, len(r)))
            last.append(None)
        else:
            last.append(r[-1])
    ok_rows = [r for r in last if r]
    if ok_rows:
        for i, r in enumerate(last):
            if r and r["n"] != a.players:
                problems.append("console %d sees %d players, expected %d" % (i, r["n"], a.players))
        # Settled = the same hash in the last 5 lines of every console, and equal across consoles.
        tails = [[x["hash"] for x in rows[i][-5:]] for i, r in enumerate(last) if r]
        finals = {t[-1] for t in tails}
        if len(finals) != 1:
            problems.append("final hashes differ: " + " ".join(sorted(finals)))
        for t in tails:
            if len(set(t)) != 1:
                problems.append("a console was still changing in its last 5 s")
                break
        # The room must really have changed: first full-room hash vs the last one.
        firsts = {next((x["hash"] for x in rows[i] if x["n"] == a.players), None) for i, r in enumerate(last) if r}
        if finals and finals <= firsts:
            problems.append("nobody moved (final hash equals the one at the start)")
    ping = [r["ping"] for r in ok_rows]
    lostpct = [100.0 * r["lost"] / r["got"] if r["got"] else 0.0 for r in ok_rows]
    pl = srv.get("players", {})
    # Bytes per second per player between two snapshots (the server's UDP view) and between the
    # first line with everybody in the room and the last line (the console's USB view).
    sp = (snap or {}).get("players", {})
    dt = (srv.get("uptime", 0) - (snap or {}).get("uptime", 0)) or 1
    udp_in = [(pl[k]["in_bytes"] - sp.get(k, {}).get("in_bytes", 0)) / dt for k in sorted(pl)]
    udp_out = [(pl[k]["out_bytes"] - sp.get(k, {}).get("out_bytes", 0)) / dt for k in sorted(pl)]
    usb_tx, usb_rx = [], []
    for i, r in enumerate(last):
        if not r:
            continue
        first = next((x for x in rows[i] if x["n"] == a.players), rows[i][0])
        secs = max(1, r["f"] - first["f"]) / 60.0
        usb_tx.append((r["txb"] - first["txb"]) / secs)
        usb_rx.append((r["rxb"] - first["rxb"]) / secs)
    netus = [r["netus"] for r in ok_rows]
    netmax = [r["netmax"] for r in ok_rows]
    drops = sum(p.lost[0] + p.lost[1] for p in proxies)
    sent = sum(p.sent[0] + p.sent[1] for p in proxies)
    h = sorted({r["hash"] for r in ok_rows})
    print("%s players=%d latency=%gms jitter=%gms loss=%g%% run=%.0fs hash=%s ping=%s ms seen-loss=%s%% wire-lost=%d/%d%s"
          % ("PASS" if not problems else "FAIL", a.players, a.latency, a.jitter, a.loss, elapsed, ",".join(h) or "-",
             "/".join(map(str, ping)), "/".join("%.1f" % x for x in lostpct), drops, sent,
             "" if not problems else " :: " + "; ".join(problems)))
    fmt = lambda xs: "/".join("%.0f" % x for x in xs) or "-"
    fps = [r["f"] / elapsed for r in ok_rows]
    print("bytes/s per player: console up %s down %s (USB, per console second)   server in %s out %s (UDP, per wall second)   "
          "net CPU/frame avg %s us worst %s us   emulator speed %s fps"
          % (fmt(usb_tx), fmt(usb_rx), fmt(udp_in), fmt(udp_out), "/".join(map(str, netus)), "/".join(map(str, netmax)), fmt(fps)))
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
