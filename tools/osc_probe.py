#!/usr/bin/env python3
"""osc_probe.py - a test partner for OSC OUT (docs/osc-out.md), standard library only.

Talks to a Sidecar's OSC port over UDP as a client would: /sc/hello, then checks the state dump (order, content, datagram size), the 1 Hz /sc/hb, the stream rate and
its arrival jitter, /sc/ping round trips, the repeated hello's dump and its one-a-second limit, trig messages, and (with --timeout-check) the stop after the
heartbeat timeout with its /sc/bye. Run it against the Mac host build (core/build/sidecar_emu --osc 9001, loopback is trusted there) or over the USB-C cable.

    tools/osc_probe.py --host 127.0.0.1 --port 9001 [--listen 9000] [--secs 8] [--timeout-check] [--timeout 10] [--code CODE] [--expect-trigs N]

Exit 0 when every check passed. The pairing code is only sent when --code is given and never printed.
"""
import argparse
import select
import socket
import statistics
import struct
import sys
import time


def pad4(n):
    return (n + 3) & ~3


def enc_msg(addr, args=()):
    def s(x):
        b = x.encode() + b"\0"
        return b + b"\0" * (pad4(len(b)) - len(b))
    tags, body = ",", b""
    for a in args:
        if isinstance(a, int):
            tags += "i"; body += struct.pack(">i", a)
        elif isinstance(a, float):
            tags += "f"; body += struct.pack(">f", a)
        else:
            tags += "s"; body += s(a)
    return s(addr) + s(tags) + body


def dec_str(d, o):
    e = d.index(b"\0", o)
    return d[o:e].decode("utf-8", "replace"), o + pad4(e - o + 1)


def dec_msg(d):
    addr, o = dec_str(d, 0)
    if o >= len(d):
        return addr, []
    tags, o = dec_str(d, o)
    out = []
    for t in tags[1:]:
        if t == "i":
            out.append(struct.unpack(">i", d[o:o + 4])[0]); o += 4
        elif t == "f":
            out.append(struct.unpack(">f", d[o:o + 4])[0]); o += 4
        elif t == "s":
            v, o = dec_str(d, o); out.append(v)
        else:
            raise ValueError("tag " + t)
    return addr, out


def dec_packet(d):
    if d[:8] == b"#bundle\0":
        o, out = 16, []
        while o + 4 <= len(d):
            n = struct.unpack(">I", d[o:o + 4])[0]; o += 4
            out += dec_packet(d[o:o + n]); o += n
        return out
    return [dec_msg(d)]


class Probe:
    def __init__(self, host, port, listen):
        self.dst = (host, port)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("0.0.0.0", listen))
        self.listen = listen
        self.beat = True   # the client's /vis/heartbeat once a second (off for the timeout check)
        self.last_beat = 0.0
        self.log = []      # (t, addr, args)
        self.sizes = []
        self.dg = []       # (size, addresses) of each datagram
        self.fails = []

    def send(self, addr, args=()):
        self.sock.sendto(enc_msg(addr, args), self.dst)

    def pump(self, secs):
        end = time.time() + secs
        while True:
            left = end - time.time()
            if left <= 0:
                return
            if self.beat and time.time() - self.last_beat >= 1.0:
                self.last_beat = time.time()
                self.send("/vis/heartbeat")
            r, _, _ = select.select([self.sock], [], [], min(left, 0.2))
            if r:
                d, _ = self.sock.recvfrom(4096)
                t = time.time()
                self.sizes.append(len(d))
                msgs = dec_packet(d)
                self.dg.append((len(d), [m[0] for m in msgs]))
                for a, args in msgs:
                    self.log.append((t, a, args))

    def since(self, i):
        return self.log[i:]

    def check(self, name, ok, detail=""):
        print(("  PASS  " if ok else "  FAIL  ") + name + (("   [" + str(detail) + "]") if detail != "" else ""), flush=True)
        if not ok:
            self.fails.append(name)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=9001)
    ap.add_argument("--listen", type=int, default=9000)
    ap.add_argument("--secs", type=float, default=6.0, help="how long the stream and heartbeat are watched")
    ap.add_argument("--timeout-check", action="store_true", help="go silent and expect /sc/bye (takes --timeout + 3 s)")
    ap.add_argument("--timeout", type=float, default=10.0)
    ap.add_argument("--code", default=None, help="the pairing code, for a Wi-Fi / Ethernet path (never printed)")
    ap.add_argument("--expect-trigs", type=int, default=None, help="exactly this many trig messages while watching")
    ap.add_argument("--expect-dump-bytes", type=int, default=None, help="the state dump's exact size in bytes (all its datagrams)")
    a = ap.parse_args()
    p = Probe(a.host, a.port, a.listen)
    hello_args = [a.listen] + ([a.code] if a.code else [])

    print("hello and the state dump")
    p.send("/sc/hello", hello_args)
    p.pump(1.5)
    adr = [x[1] for x in p.log]
    p.check("got an answer", len(adr) > 0)
    if not adr:
        return 1
    ack = [x for x in p.log if x[1] == "/sc/hello/ack"]
    p.check("the first message is /sc/hello/ack", adr[0] == "/sc/hello/ack")
    if ack:
        v = ack[0][2]
        p.check("ack: version, proto 1, ntracks, nstems, nlanes, ndev", len(v) == 6 and v[1] == 1, v)
        ndev = v[5]
        rows = [x for x in p.log if x[1] == "/sc/state/dev"]
        p.check("a /sc/state/dev row per device", len(rows) == ndev and ndev >= 1, "%d rows, ndev %d" % (len(rows), ndev))
        ids = [r[2][0] for r in rows]
        p.check("device ids are [a-z0-9_-], at most 32", all(i and len(i) <= 32 and all(c in "abcdefghijklmnopqrstuvwxyz0123456789_-" for c in i) for i in ids), ids)
    order = ["/sc/hello/ack", "/sc/state/dev", "/sc/transport", "/sc/pos", "/sc/voice/levels"]
    pos = [adr.index(x) for x in order if x in adr]
    first = adr.index("/sc/voice/levels") if "/sc/voice/levels" in adr else len(adr)
    pos = [adr.index(x) for x in order if x in adr[:first + 1]]
    p.check("dump order: ack, device rows, transport, pos ... voice levels", pos == sorted(pos) and "/sc/transport" in adr[:first + 1] and "/sc/voice/levels" in adr)
    p.check("every datagram is at most 1400 bytes", max(p.sizes) <= 1400, max(p.sizes))
    dump_bytes = 0
    for size, addrs in p.dg:           # the dump: the datagrams up to the one that carries /sc/voice/levels, its last message
        dump_bytes += size
        if "/sc/voice/levels" in addrs:
            break
    print("        the state dump: %d bytes" % dump_bytes)
    if a.expect_dump_bytes is not None:
        p.check("the dump's size", dump_bytes == a.expect_dump_bytes, "%d, wanted %d" % (dump_bytes, a.expect_dump_bytes))

    print("watching %.0f s: heartbeat, streams, events" % a.secs)
    mark = len(p.log)
    t0 = time.time()
    p.pump(a.secs)
    seg = p.since(mark)
    hb = [x for x in seg if x[1] == "/sc/hb"]
    p.check("/sc/hb once a second", abs(len(hb) - a.secs) <= 1, "%d in %.0f s" % (len(hb), a.secs))
    if len(hb) >= 2:
        p.check("uptime in /sc/hb grows", hb[-1][2][0] >= hb[0][2][0])
    lv = [x for x in seg if x[1] == "/sc/voice/levels"]
    rate = len(lv) / a.secs
    print("        /sc/voice/levels: %.1f /s" % rate)
    p.check("a stream is sent at least once a second and never above its limit (120 Hz)", 0.7 <= rate <= 125, "%.1f /s" % rate)
    if len(lv) > 10:
        gaps = [(lv[i + 1][0] - lv[i][0]) * 1000 for i in range(len(lv) - 1)]
        print("        arrival gaps ms: median %.1f, p95 %.1f, max %.1f, stdev %.1f" % (statistics.median(gaps), sorted(gaps)[int(len(gaps) * .95)], max(gaps), statistics.pstdev(gaps)))
    trig = [x for x in seg if "/trig" in x[1]]
    end = [x for x in seg if x[1].endswith("/end")]
    print("        trigs %d, ends %d, other events: %s" % (len(trig), len(end), sorted(set(x[1] for x in seg if x[1] not in ("/sc/hb",) and "/levels" not in x[1] and "/master" not in x[1] and "/trig" not in x[1]))[:12]))
    per = {}
    for x in trig:
        per[x[1]] = per.get(x[1], 0) + 1
    print("        trigs by address: %s" % (", ".join("%s %d" % (k, per[k]) for k in sorted(per)) or "none"))
    for x in trig:
        v = x[2]
        if not (len(v) == 4 and isinstance(v[0], int) and 0.0 <= v[1] <= 1.0 and v[3] >= 0):
            p.check("trig arguments (i note, f vel, f len, f lead)", False, v); break
    else:
        p.check("trig arguments (i note, f vel, f len, f lead)", True)
    p.check("every trig has its end (MIDI notes: within one in flight at each edge)", abs(len(trig) - len(end)) <= 1 or not trig, "%d trigs, %d ends" % (len(trig), len(end)))
    if a.expect_trigs is not None:
        p.check("trigs seen", len(trig) == a.expect_trigs, "%d, wanted %d" % (len(trig), a.expect_trigs))

    print("ping round trips")
    rtts = []
    for tok in range(1000, 1030):
        mark = len(p.log)
        ts = time.time()
        p.send("/sc/ping", [tok])
        p.pump(0.05)
        got = [x for x in p.since(mark) if x[1] == "/sc/pong" and x[2] == [tok]]
        if got:
            rtts.append((got[0][0] - ts) * 1000)
        time.sleep(0.02)
    p.check("every ping is answered with its token", len(rtts) == 30, "%d of 30" % len(rtts))
    if rtts:
        print("        RTT ms: min %.2f, median %.2f, max %.2f" % (min(rtts), statistics.median(rtts), max(rtts)))

    print("repeated hello")
    mark = len(p.log)
    time.sleep(1.1)
    p.send("/sc/hello", hello_args)
    p.pump(0.6)
    again = [x[1] for x in p.since(mark)]
    p.check("the same hello again re-sends the dump", "/sc/hello/ack" in again)
    mark = len(p.log)
    p.send("/sc/hello", hello_args)
    p.pump(0.4)
    p.check("a hello within a second of the last is not acted on", "/sc/hello/ack" not in [x[1] for x in p.since(mark)])

    print("scene name")
    p.send("/vis/scene", ["probe"])

    if a.timeout_check:
        print("silence for %.0f s: expect /sc/bye, then nothing" % (a.timeout + 3))
        p.beat = False
        mark = len(p.log)
        p.pump(a.timeout + 3)
        seg = p.since(mark)
        byes = [x for x in seg if x[1] == "/sc/bye"]
        p.check("/sc/bye once after the timeout", len(byes) == 1, len(byes))
        if byes:
            after = [x for x in seg if x[0] > byes[0][0]]
            p.check("nothing after the bye", len(after) == 0, len(after))
    else:
        p.send("/sc/bye")
    print("%d checks failed" % len(p.fails) if p.fails else "all checks passed")
    return 1 if p.fails else 0


if __name__ == "__main__":
    sys.exit(main())
