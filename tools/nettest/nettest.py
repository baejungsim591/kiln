#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fake Kiln clients for kiln.net's lab transport (docs/kiln/network.md, "Lab tests").

A lab server with "labPort" in kiln/config/network.json (or KILN_NET_LAB_PORT) accepts Kiln frames as UDP datagrams on
127.0.0.1:<port>; each source address is one peer. This script speaks Kiln's protocol (HELLO/WELCOME/REJECT, DATA,
FRAGMENT, PING/PONG, CHANNELS) like a Kiln client would over the game connection, and drives the net-test mod
(mods/tests/net-test) on the server.

    tools/nettest/nettest.py [--port 25881] [--lab ~/srv/enshrouded/labs/<lab>] [--only NAME[,NAME...]] [--verbose]

Prints PASS/FAIL lines and exits non-zero on any FAIL.
"""
import argparse
import json
import os
import random
import re
import socket
import struct
import sys
import time
import zlib
import subprocess
import tempfile
import unittest
from pathlib import Path

MAGIC = b"KN"
VERSION = 1
PROTOCOL = 1
T_HELLO, T_WELCOME, T_REJECT, T_DATA, T_FRAG, T_PING, T_PONG, T_BYE, T_CHANNELS = range(1, 10)
KNOCK = MAGIC + bytes([VERSION, 10])  # kiln.net's proof frame (kiln_net.h)
LAB_VANILLA = b"KLABv"  # lab transport only: a peer that sends nothing on Kiln's channel
LAB_READY = b"KLABr"    # ... and its Gameplay Ready
MAX_FRAME = 8000
DATA_HDR = 4 + 4
FRAG_HDR = 4 + 2 + 4 + 2 + 2

# net-test:echo v1 message ids (registration order in NetTestMod.cs)
M_ECHO, M_BLOB, M_BLOBACK, M_SHOUT, M_COUNTER, M_CONTROL = range(6)


# ---------------------------------------------------------------------------------------------------------- codec
class W:
    def __init__(self):
        self.b = bytearray()

    def u8(self, v): self.b += struct.pack("<B", v); return self
    def u16(self, v): self.b += struct.pack("<H", v); return self
    def u32(self, v): self.b += struct.pack("<I", v); return self
    def i32(self, v): self.b += struct.pack("<i", v); return self
    def u64(self, v): self.b += struct.pack("<Q", v); return self
    def boolean(self, v): return self.u8(1 if v else 0)

    def varu(self, v):
        while v >= 0x80:
            self.b.append((v & 0x7F) | 0x80)
            v >>= 7
        self.b.append(v)
        return self

    def string(self, s):
        e = s.encode()
        self.varu(len(e))
        self.b += e
        return self

    def blob(self, data):
        self.varu(len(data))
        self.b += data
        return self

    def raw(self, data): self.b += data; return self


class R:
    def __init__(self, b, pos=0):
        self.b, self.p = b, pos

    def take(self, n):
        if self.p + n > len(self.b):
            raise ValueError("truncated")
        s = self.b[self.p:self.p + n]
        self.p += n
        return s

    def u8(self): return self.take(1)[0]
    def u16(self): return struct.unpack("<H", self.take(2))[0]
    def u32(self): return struct.unpack("<I", self.take(4))[0]
    def i32(self): return struct.unpack("<i", self.take(4))[0]
    def u64(self): return struct.unpack("<Q", self.take(8))[0]
    def boolean(self): return self.u8() != 0

    def varu(self):
        v = shift = 0
        while True:
            c = self.u8()
            v |= (c & 0x7F) << shift
            if not c & 0x80:
                return v
            shift += 7

    def string(self): return self.take(self.varu()).decode()
    def blob(self): return bytes(self.take(self.varu()))
    def rest(self): return bytes(self.take(len(self.b) - self.p))


def frame(t):
    return W().raw(MAGIC).u8(VERSION).u8(t)


# ---------------------------------------------------------------------------------------------------------- client
class Client:
    def __init__(self, port, name, verbose=False):
        self.addr = ("127.0.0.1", port)
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.bind(("127.0.0.1", 0))
        self.s.settimeout(0.05)
        self.name, self.verbose = name, verbose
        self.channels = {}   # name -> id (server table, versions matching ours)
        self.table = []
        self.welcome = None
        self.reject = None
        self.reject_props = None   # properties after REJECT's details (Kiln 0.2+); the 0.1 decoder stops before them
        self.frame_len = {}        # last frame size per type
        self.messages = []   # (channel_id, msg_id, body)
        self.partial = {}
        self.seq = 0
        self.pings = 0

    def send(self, data):
        self.s.sendto(bytes(data), self.addr)

    def hello(self, mods, channels, props=None, protocol=PROTOCOL):
        w = frame(T_HELLO).u16(protocol).string("0.1.0-nettest").u32(random.getrandbits(32))
        w.varu(len(mods))
        for mid, ver, side in mods:
            w.string(mid).string(ver).u8(side)
        w.varu(len(channels))
        for cname, cver, req in channels:
            w.u16(0).string(cname).string(cver).boolean(req)
        props = props or {"nettest.client": self.name}
        w.varu(len(props))
        for k, v in props.items():
            w.string(k).string(v)
        self.send(w.b)

    def data(self, chan, msg, body):
        cid = self.channels[chan] if isinstance(chan, str) else chan
        if DATA_HDR + len(body) <= MAX_FRAME:
            self.send(frame(T_DATA).u16(cid).u16(msg).raw(body).b)
            return 1
        self.seq += 1
        chunk0 = MAX_FRAME - FRAG_HDR - 6
        chunk = MAX_FRAME - FRAG_HDR
        count = 1 + (len(body) - chunk0 + chunk - 1) // chunk
        off = 0
        for i in range(count):
            n = min(chunk0 if i == 0 else chunk, len(body) - off)
            w = frame(T_FRAG).u16(cid).u32(self.seq).u16(i).u16(count)
            if i == 0:
                w.u16(msg).u32(len(body))
            w.raw(body[off:off + n])
            off += n
            self.send(w.b)
        return count

    def pump(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            try:
                b, _ = self.s.recvfrom(70000)
            except socket.timeout:
                continue
            self.on_frame(b)

    def wait(self, pred, seconds=5.0):
        end = time.time() + seconds
        while time.time() < end:
            if pred():
                return True
            self.pump(0.05)
        return pred()

    def on_frame(self, b):
        if len(b) < 4 or b[:2] != MAGIC or b[2] != VERSION:
            return
        t = b[3]
        self.frame_len[t] = len(b)
        r = R(b, 4)
        if t == T_WELCOME:
            proto, kv, nonce, policy, maxmsg = r.u16(), r.string(), r.u32(), r.string(), r.u32()
            mods = [(r.string(), r.string(), r.u8()) for _ in range(r.varu())]
            table = [(r.u16(), r.string(), r.string(), r.boolean()) for _ in range(r.varu())]
            warns = [r.string() for _ in range(r.varu())]
            props = {r.string(): r.string() for _ in range(r.varu())} if r.p < len(b) else {}
            self.welcome = dict(protocol=proto, kiln=kv, policy=policy, max=maxmsg, mods=mods, table=table, warnings=warns, props=props)
            self.set_table(table)
        elif t == T_CHANNELS:
            self.set_table([(r.u16(), r.string(), r.string(), r.boolean()) for _ in range(r.varu())])
        elif t == T_REJECT:
            # the 0.1 decoder: reason + details, anything after is ignored
            self.reject = (r.string(), [r.string() for _ in range(r.varu())])
            self.reject_props = {r.string(): r.string() for _ in range(r.varu())} if r.p < len(b) else {}
        elif t == T_DATA:
            self.messages.append((r.u16(), r.u16(), r.rest()))
        elif t == T_FRAG:
            cid, seq, idx, cnt = r.u16(), r.u32(), r.u16(), r.u16()
            if idx == 0:
                msg, total = r.u16(), r.u32()
                self.partial[seq] = [cid, msg, total, bytearray(), 0, cnt]
            p = self.partial.get(seq)
            if p is None:
                return
            p[3] += r.rest()
            p[4] += 1
            if p[4] == p[5]:
                del self.partial[seq]
                if len(p[3]) == p[2]:
                    self.messages.append((p[0], p[1], bytes(p[3])))
        elif t == T_PING:
            self.pings += 1
            self.send(frame(T_PONG).raw(b[4:16]).b)

    def set_table(self, table):
        self.table = table
        ours = {"net-test:echo": "1", "net-test:extra": "2", "netsample:main": "1"}
        self.channels = {n: i for i, n, v, _ in table if ours.get(n) == v}

    def take(self, chan, msg, seconds=5.0):
        cid = self.channels.get(chan)
        for _ in range(int(seconds / 0.05) + 1):
            for k, m in enumerate(self.messages):
                if m[0] == cid and m[1] == msg:
                    del self.messages[k]
                    return m[2]
            self.pump(0.05)
        return None


class ContentClient(Client):
    """A client that also keeps the content states the server sends on kiln:content (docs/kiln/sync.md "Wire format")
    and acks them when told to, as a Kiln client does once it has applied one."""

    def __init__(self, port, name, verbose=False):
        super().__init__(port, name, verbose)
        self.parts = {}
        self.states = []  # complete states: dict(id, doc, at) in arrival order

    def content_id(self):
        return next((t[0] for t in (self.welcome or {}).get("table", []) if t[1] == "kiln:content"), None)

    def pump(self, seconds):
        super().pump(seconds)
        cid, keep = self.content_id(), []
        for m in self.messages:
            if cid is not None and m[0] == cid and m[1] == 0:
                self._part(m[2])
            else:
                keep.append(m)
        self.messages = keep

    def _part(self, body):
        r = R(body)
        _fmt, sid, _gen, _raw_len, _fields, part, parts, _codec = r.u16(), r.u32(), r.u64(), r.u32(), r.u32(), r.u16(), r.u16(), r.u8()
        data = r.blob()
        if parts == 0:
            self.states.append(dict(id=sid, doc=None, reason=data.decode(), at=time.time()))
            return
        got = self.parts.setdefault(sid, {})
        got[part] = data
        if len(got) == parts:
            del self.parts[sid]
            raw = zlib.decompress(b"".join(got[i] for i in range(parts)), -15)
            self.states.append(dict(id=sid, doc=json.loads(raw), raw=raw, at=time.time()))

    def ack(self, sid, result=0, errors=0, detail="nettest"):
        self.data(self.content_id(), 1, W().u32(sid).u8(result).varu(0).varu(0).varu(errors).varu(0).string(detail).b)

    def missing(self, state_id, ids, flags=1):
        """null-item: kiln:content message 3, a client's report of the items its game lacks and shows as "Missing mod item"
        (docs/kiln/sync.md): flags 1 = answering, 2 = overflow; the ids are u32, sorted, distinct, at most 2048."""
        ids = sorted(set(ids))
        w = W().u8(flags).u32(state_id).varu(len(ids))
        for i in ids:
            w.u32(i)
        self.data(self.content_id(), 3, w.b)


def log_time(line):
    """Seconds of the day of a kiln.log line ("[I 04:43:52.877] ...")."""
    m = re.match(r"\[\w (\d+):(\d+):(\d+\.\d+)\]", line)
    return int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]) if m else None


def advert(props):
    """The kiln.* server properties of a REJECT/WELCOME (docs/kiln/network.md "Server modpacks")."""
    req = []
    i = 0
    while True:
        key = "kiln.required" if i == 0 else f"kiln.required.{i}"
        if key not in props:
            break
        req += json.loads(props[key])
        i += 1
    return {"id": props.get("kiln.server.id"), "name": props.get("kiln.server.name"), "kiln": props.get("kiln.server.kiln"),
            "modpack": props.get("kiln.modpack.url"), "sha256": props.get("kiln.modpack.sha256"), "required": req,
            "count": int(props.get("kiln.required.count", len(req))), "more": int(props.get("kiln.required.more", 0)),
            "chunks": i}


MOD_DETAIL = re.compile(r"([a-z0-9][a-z0-9._-]{0,63}) (v?[0-9][0-9A-Za-z.+-]*) \((missing|client has [^)]*)\)")


def named_mods(details):
    """The mods a REJECT's details name, in order: what a Kiln client puts in last-server.json missing[] for a refusal
    (Kiln.Network NetRefusal.NamedMods). Channel, protocol and other details name none."""
    out = []
    for d in details:
        m = MOD_DETAIL.fullmatch(d)
        if m and m.group(1) not in out:
            out.append(m.group(1))
    return out


def lab_required(lab):
    """What the server should advertise: kiln/mods/* with clients "mod" (default from side), each by its identity (kdh1 without
    what a cook left in assets/cooked) by the reference."""
    sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "schema", "fixtures", "dirhash"))
    import dirhash
    out = []
    mods = os.path.join(lab, "kiln", "mods")
    for name in sorted(os.listdir(mods)):
        d = os.path.join(mods, name)
        mf = os.path.join(d, "kiln.mod.json")
        if name.startswith(".") or not os.path.isfile(mf) or os.path.exists(os.path.join(d, ".disabled")):
            continue
        m = json.load(open(mf))
        clients = m.get("clients") or ("none" if m.get("side", "server") == "server" else "mod")
        if clients == "mod":
            out.append({"id": m["id"], "version": m["version"], "hash": dirhash.mod_identity(d)})
    return sorted(out, key=lambda x: x["id"])


NET_TEST_MOD = ("net-test", "0.1.0", 2)
CHANNELS = [("net-test:echo", "1", True), ("net-test:extra", "2", False)]


FULL_MODS = [NET_TEST_MOD]  # replaced by the server's own list (probe_server)


def probe_server(port):
    mods = [NET_TEST_MOD]
    for _ in range(3):
        c = Client(port, "probe")
        c.hello(mods, CHANNELS)
        c.wait(lambda: c.welcome is not None or c.reject is not None, 8)
        if c.welcome is not None:
            FULL_MODS[:] = [(m, v, s) for m, v, s in c.welcome["mods"]]
            known = {n for n, _, _ in CHANNELS}
            CHANNELS.extend((n, v, r) for _, n, v, r in c.welcome["table"] if n not in known)
            return
        if c.reject is None:
            return
        # The default policy refuses a client without a mod that states clients: "mod": ask again as one that has them.
        mods += [(d.split()[0], d.split()[1], NET_TEST_MOD[2]) for d in c.reject[1]]


def with_required(port, mods, channels):
    """`mods`, and what the server's default policy refuses a client without (mods that state clients: "mod")."""
    mods = list(mods)
    for _ in range(3):
        c = Client(port, "probe")
        c.hello(mods, channels)
        c.wait(lambda: c.welcome is not None or c.reject is not None, 8)
        if c.reject is None:
            break
        mods += [(d.split()[0], d.split()[1], NET_TEST_MOD[2]) for d in c.reject[1]]
    return mods


def ready_client(port, name, verbose):
    c = Client(port, name, verbose)
    c.hello(FULL_MODS, CHANNELS)
    c.wait(lambda: c.welcome is not None, 8)
    return c


# ---------------------------------------------------------------------------------------------------------- tests
class Suite:
    def __init__(self, port, verbose, lab=None, game_templates=0, missing_ids="", hold=30, no_report=False):
        self.port, self.verbose, self.lab, self.game_templates = port, verbose, lab, game_templates
        self.missing_ids, self.hold, self.no_report = missing_ids, hold, no_report
        self.passed = self.failed = 0

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        print(f"{'PASS' if ok else 'FAIL'} {name}{': ' + detail if detail else ''}", flush=True)

    def control(self, c, cmd):
        c.data("net-test:echo", M_CONTROL, W().string(cmd).b)
        body = c.take("net-test:echo", M_ECHO, 5)
        return R(body).string() if body else None

    def t_handshake(self):
        c = Client(self.port, "hs", self.verbose)
        c.hello(FULL_MODS, CHANNELS)
        ok = c.wait(lambda: c.welcome is not None, 8)
        self.check("handshake.welcome", ok, json.dumps(c.welcome)[:300] if ok else "no WELCOME in 8 s (is the lab up with labPort set?)")
        if not ok:
            raise SystemExit(2)
        w = c.welcome
        self.check("handshake.channels", "net-test:echo" in c.channels and "net-test:extra" in c.channels, str(w["table"]))
        self.check("handshake.server-mods", any(m[0] == "net-test" for m in w["mods"]), str(w["mods"]))
        self.check("handshake.no-warnings", not w["warnings"], str(w["warnings"]))
        self.check("handshake.property", w["props"].get("net-test.hello", "").startswith("server-"), str(w["props"]))
        # a second HELLO from a ready client is answered again (channel update path)
        c.welcome = None
        c.hello(FULL_MODS, CHANNELS)
        self.check("handshake.rehello", c.wait(lambda: c.welcome is not None, 5))

    def t_echo(self):
        c = ready_client(self.port, "echo", self.verbose)
        c.data("net-test:echo", M_ECHO, W().string("hello ✓").b)
        body = c.take("net-test:echo", M_ECHO)
        got = R(body).string() if body else None
        self.check("echo.roundtrip", got == "echo:hello ✓", repr(got))
        t0 = time.time()
        n = 200
        for i in range(n):
            c.data("net-test:echo", M_ECHO, W().string(f"n{i}").b)
        got = []
        while len(got) < n and time.time() - t0 < 10:
            b = c.take("net-test:echo", M_ECHO, 1)
            if b is None:
                break
            got.append(R(b).string())
        self.check("echo.burst-200-ordered", got == [f"echo:n{i}" for i in range(n)],
                   f"{len(got)} replies in {time.time() - t0:.2f} s" + ("" if got == [f"echo:n{i}" for i in range(len(got))] else " (out of order)"))

    def t_json(self):
        c = ready_client(self.port, "json", self.verbose)
        c.data("net-test:echo", M_COUNTER, json.dumps({"Name": "x", "Count": 41}).encode())
        b = c.take("net-test:echo", M_COUNTER)
        got = json.loads(b) if b else None
        self.check("json.roundtrip", got == {"Name": "x", "Count": 42}, repr(got))

    def t_fragments(self):
        c = ready_client(self.port, "frag", self.verbose)
        for size in (7990, 8000, 20000, 100_000, 250_000):
            data = os.urandom(size)
            frames = c.data("net-test:echo", M_BLOB, W().boolean(True).blob(data).b)
            ack = c.take("net-test:echo", M_BLOBACK, 8)
            got = struct.unpack("<iI", ack) if ack else None
            self.check(f"fragments.to-server-{size}", got == (len(data), zlib.crc32(data)), f"{frames} frame(s), ack {got}")
            back = c.take("net-test:echo", M_BLOB, 8)
            if back:
                rr = R(back)
                rr.boolean()
                echoed = rr.blob()
            else:
                echoed = None
            self.check(f"fragments.to-client-{size}", echoed == data, f"{len(echoed) if echoed else None} bytes back")

    def t_oversize(self):
        c = ready_client(self.port, "big", self.verbose)
        # claims 64 MiB: the server drops it and stays usable
        c.send(frame(T_FRAG).u16(c.channels["net-test:echo"]).u32(999).u16(0).u16(9000).u16(M_BLOB).u32(64 << 20).raw(b"x" * 100).b)
        c.data("net-test:echo", M_ECHO, W().string("after").b)
        b = c.take("net-test:echo", M_ECHO)
        self.check("limits.oversize-dropped", b is not None and R(b).string() == "echo:after")
        data = os.urandom(300_000)  # over the 256 KiB default
        c.data("net-test:echo", M_BLOB, W().boolean(False).blob(data).b)
        self.check("limits.over-max-message-dropped", c.take("net-test:echo", M_BLOBACK, 3) is None)

    def t_garbage(self):
        c = ready_client(self.port, "junk", self.verbose)
        cid = c.channels["net-test:echo"]
        junk = [b"", b"K", b"KN\x01", b"KN\x02\x04", b"XXXX" * 10, frame(T_DATA).b, frame(T_DATA).u16(cid).b,
                frame(T_DATA).u16(cid).u16(M_ECHO).raw(b"\xff\xff\xff").b, frame(T_HELLO).u16(1).b,
                frame(T_DATA).u16(0xFFFF).u16(0).raw(b"\x00").b, frame(T_FRAG).u16(cid).u32(5).u16(3).u16(2).b,
                frame(77).raw(os.urandom(64)).b] + [os.urandom(random.randint(1, 1500)) for _ in range(50)]
        for j in junk:
            c.send(j)
        c.data("net-test:echo", M_ECHO, W().string("still").b)
        b = c.take("net-test:echo", M_ECHO)
        self.check("robust.garbage", b is not None and R(b).string() == "echo:still", f"{len(junk)} bad frames sent")

    def t_broadcast(self):
        a = ready_client(self.port, "bc-a", self.verbose)
        b = ready_client(self.port, "bc-b", self.verbose)
        a.data("net-test:echo", M_SHOUT, W().string("hi").b)
        ga = a.take("net-test:echo", M_SHOUT)
        gb = b.take("net-test:echo", M_SHOUT)
        self.check("broadcast.both", ga is not None and gb is not None and R(gb).string() == "all:hi",
                   f"a {R(ga).string() if ga else None}, b {R(gb).string() if gb else None}")

    def t_channel_mismatch(self):
        c = Client(self.port, "mismatch", self.verbose)
        c.hello(FULL_MODS, [("net-test:echo", "2", True)] + [x for x in CHANNELS if x[0] != "net-test:echo"])
        c.wait(lambda: c.welcome is not None, 8)
        self.check("sync.channel-version-warned", c.welcome is not None and any("net-test:echo" in w for w in c.welcome["warnings"]),
                   str(c.welcome["warnings"] if c.welcome else None))
        # the client thinks it has v2: the server's table offers v1, so nothing is shared
        c.channels = {n: i for i, n, v, _ in c.table if v == "2" and n == "net-test:echo"}
        self.check("sync.channel-not-shared", "net-test:echo" not in c.channels)

    def t_rate_limit(self):
        c = ready_client(self.port, "flood", self.verbose)
        cid = c.channels["net-test:echo"]
        body = W().string("x").b
        for _ in range(1500):  # stays under floodKickDrops (2000 drops in 10 s)
            c.send(frame(T_DATA).u16(cid).u16(M_ECHO).raw(body).b)
        got = 0
        end = time.time() + 6
        while time.time() < end:
            if c.take("net-test:echo", M_ECHO, 0.2) is None and got > 0:
                break
            got += 1
        self.check("limits.rate", 300 <= got < 1500, f"{got} of 1500 answered (limit 200/s, burst 400)")
        time.sleep(2.5)
        c.data("net-test:echo", M_ECHO, W().string("recovered").b)
        b = c.take("net-test:echo", M_ECHO)
        self.check("limits.rate-recovers", b is not None and R(b).string() == "echo:recovered")

    def t_ping(self):
        c = ready_client(self.port, "ping", self.verbose)
        c.send(frame(T_PING).u32(1234).u64(int(time.time() * 1000)).b)
        ok = False
        end = time.time() + 3
        while time.time() < end and not ok:
            try:
                b, _ = c.s.recvfrom(70000)
            except socket.timeout:
                continue
            ok = b[3] == T_PONG and struct.unpack("<I", b[4:8])[0] == 1234
            if not ok:
                c.on_frame(b)
        self.check("ping.pong", ok)
        c.pump(11)
        self.check("ping.server-pings", c.pings >= 1, f"{c.pings} server ping(s) in 11 s")

    def t_policy(self):
        ctl = ready_client(self.port, "ctl", self.verbose)
        try:
            r = self.control(ctl, "policy refuse")
            self.check("policy.set-refuse", r is not None and "Refuse" in r, repr(r))
            c = Client(self.port, "nomods", self.verbose)
            c.hello([], CHANNELS)
            c.wait(lambda: c.reject is not None or c.welcome is not None, 8)
            self.check("policy.refuse-missing-mod", c.reject is not None and c.welcome is None,
                       f"reject {c.reject}" if c.reject else f"welcome {c.welcome and c.welcome['warnings']}")
            # after the reject the server forgets the lab peer (kick): a fresh hello from the same socket starts over
            time.sleep(3.5)
            c.reject = None
            c.hello(FULL_MODS, CHANNELS)
            c.wait(lambda: c.welcome is not None or c.reject is not None, 8)
            self.check("policy.refuse-then-fixed", c.welcome is not None, f"reject {c.reject}")
            v = Client(self.port, "oldver", self.verbose)
            v.hello([("net-test", "0.0.9", 2)] + [m for m in FULL_MODS if m[0] != "net-test"], CHANNELS)
            v.wait(lambda: v.reject is not None or v.welcome is not None, 8)
            self.check("policy.refuse-version", v.reject is not None, str(v.reject))
            r = self.control(ctl, "match any")
            v2 = Client(self.port, "oldver2", self.verbose)
            v2.hello([("net-test", "0.0.9", 2)] + [m for m in FULL_MODS if m[0] != "net-test"], CHANNELS)
            v2.wait(lambda: v2.reject is not None or v2.welcome is not None, 8)
            self.check("policy.match-any-accepts", v2.welcome is not None, f"{r}; reject {v2.reject}")
            self.control(ctl, "match exact")
            r = self.control(ctl, "policy warn")
            w = Client(self.port, "warned", self.verbose)
            w.hello([("extra-mod", "1.0.0", 2)], CHANNELS)
            w.wait(lambda: w.welcome is not None or w.reject is not None, 8)
            self.check("policy.warn-accepts-with-warnings",
                       w.welcome is not None and any("net-test" in x for x in w.welcome["warnings"]) and any("extra-mod" in x for x in w.welcome["warnings"]),
                       str(w.welcome["warnings"] if w.welcome else w.reject))
            proto = Client(self.port, "proto9", self.verbose)
            self.control(ctl, "policy refuse")
            proto.hello(FULL_MODS, CHANNELS, protocol=9)
            proto.wait(lambda: proto.reject is not None or proto.welcome is not None, 8)
            self.check("policy.protocol-mismatch-refused", proto.reject is not None, str(proto.reject))
        finally:
            self.control(ctl, "policy warn")

    def t_reload(self):
        """Hot reload of net-test while a client is connected: its channels close and reopen with new ids, the client
        gets CHANNELS updates and keeps working; then Kiln's reload-test checks the mod's load context is collected."""
        if not self.lab:
            self.check("reload", True, "skipped (no --lab dir)")
            return
        c = ready_client(self.port, "reload", self.verbose)
        before = dict(c.channels)
        ctl = os.path.join(self.lab, "kiln", "control")
        res = os.path.join(ctl, "nettest-reload.result.json")
        if os.path.exists(res):
            os.remove(res)
        with open(os.path.join(ctl, "nettest-reload.cmd"), "w") as f:
            f.write("reload net-test")
        ok = c.wait(lambda: os.path.exists(res) and c.channels and c.channels != before, 15)
        self.check("reload.channels-updated", ok, f"before {before}, after {c.channels}")
        c.data("net-test:echo", M_ECHO, W().string("reloaded").b)
        b = c.take("net-test:echo", M_ECHO)
        self.check("reload.echo-after", b is not None and R(b).string() == "echo:reloaded")
        res = os.path.join(ctl, "nettest-leak.result.json")
        if os.path.exists(res):
            os.remove(res)
        with open(os.path.join(ctl, "nettest-leak.cmd"), "w") as f:
            f.write("reload-test net-test 3")
        end = time.time() + 40
        while time.time() < end and not os.path.exists(res):
            c.pump(0.5)
        r = json.load(open(res)) if os.path.exists(res) else None
        self.check("reload.no-leak", r is not None and r.get("ok") is True, json.dumps(r)[:300] if r else "no result in 40 s")

    def t_netsample(self):
        """mods/samples/NetSample on the server: Ping -> Pong, and Announce to other Kiln clients on join."""
        a = Client(self.port, "ns-a", self.verbose)
        a.hello(FULL_MODS, CHANNELS)
        a.wait(lambda: a.welcome is not None, 8)
        if "netsample:main" not in a.channels:
            self.check("netsample", True, "skipped (netsample not on the server)")
            return
        a.data("netsample:main", 0, W().u64(12345).string("ping #1").b)
        b = a.take("netsample:main", 1)
        got = None
        if b:
            r = R(b)
            got = (r.u64(), r.string(), r.string(), r.u64())
        self.check("netsample.pong", got is not None and got[0] == 12345 and got[1] == "ping #1" and got[2].startswith("lab-"), str(got))
        c = Client(self.port, "ns-b", self.verbose)
        c.hello(FULL_MODS, CHANNELS)
        c.wait(lambda: c.welcome is not None, 8)
        ann = a.take("netsample:main", 2, 5)
        self.check("netsample.announce", ann is not None and "joined with Kiln" in R(ann).string(), R(ann).string() if ann else "none")

    def t_advert(self):
        """Server modpack properties in WELCOME and REJECT; the kdh1 the server computed (C# under Wine) against the
        Python reference over the same folders; 0.1-style decoding of the new frames; modpack/advertise switches."""
        ctl = ready_client(self.port, "adv-ctl", self.verbose)
        try:
            c = ready_client(self.port, "adv", self.verbose)
            w = c.welcome
            a = advert(w["props"]) if w else {}
            sid = open(os.path.join(self.lab, "kiln", "data", "kiln-network", "server-id")).read().strip() if self.lab else a.get("id")
            self.check("advert.welcome-props", w is not None and a["id"] == sid and a["kiln"] and a["count"] == len(a["required"]) and
                       a["more"] == 0 and c.frame_len[T_WELCOME] <= 7 * 1024,
                       f"{c.frame_len.get(T_WELCOME)} bytes, id {a.get('id')}, name {a.get('name')}, required {a.get('required')}")
            if self.lab:
                want = lab_required(self.lab)
                got = sorted(({k: r[k] for k in ("id", "version", "hash")} for r in a["required"] if r.get("kind", "kiln") == "kiln"),
                             key=lambda x: x["id"])
                self.check("advert.kdh1-matches-reference", got == want, f"server {got} / reference {want}")
                # schema/fixtures/dirhash cases hashed by the server's C# port (under Wine)
                fx = os.path.join(os.path.dirname(__file__), "..", "..", "schema", "fixtures", "dirhash")
                dst = os.path.join(self.lab, "kiln", "data", "net-test", "dirhash")
                import shutil
                shutil.rmtree(dst, ignore_errors=True)
                shutil.copytree(os.path.join(fx, "cases"), dst, symlinks=True)
                for name in os.listdir(os.path.join(fx, "cases")):  # git drops empty folders; the fixture needs them
                    os.makedirs(os.path.join(dst, name), exist_ok=True)
                fixtures = json.load(open(os.path.join(fx, "expected.json")))
                expected = fixtures["cases"]
                bad = []
                for name, h in sorted(expected.items()):
                    r = self.control(ctl, f"dirhash dirhash/{name}")
                    if r != f"control:{h}":
                        bad.append(f"{name}: {r}")
                self.check("advert.dirhash-fixtures-csharp", not bad, f"{len(expected)} cases" + ("; " + "; ".join(bad) if bad else ""))
                # a mod's identity (a Kiln mod's cook outputs left out) over the same folders
                bad = []
                for name, h in sorted(fixtures["identity"].items()):
                    r = self.control(ctl, f"modhash dirhash/{name}")
                    if r != f"control:{h}":
                        bad.append(f"{name}: {r}")
                self.check("advert.identity-fixtures-csharp", not bad, f"{len(fixtures['identity'])} cases" + ("; " + "; ".join(bad) if bad else ""))
            # REJECT with properties; the 0.1 decoder (reason + details) still reads it
            self.control(ctl, "policy refuse")
            j = Client(self.port, "adv-rej", self.verbose)
            j.hello([], CHANNELS)
            j.wait(lambda: j.reject is not None or j.welcome is not None, 8)
            ra = advert(j.reject_props or {})
            self.check("advert.reject-old-decoder", j.reject is not None and j.reject[0].startswith("This server requires mods") and
                       any("net-test" in d for d in j.reject[1]), str(j.reject)[:200])
            self.check("advert.reject-props", j.reject_props is not None and ra["id"] == a.get("id") and ra["required"] == a.get("required") and
                       j.frame_len[T_REJECT] <= 7 * 1024, f"{j.frame_len.get(T_REJECT)} bytes: {json.dumps(j.reject_props)[:300]}")
            self.control(ctl, "policy warn")
            # modpack in network.json -> advertised; advertise off -> no kiln.* properties at all
            sha = "ab" * 32
            r = self.control(ctl, f"modpack https://example.org/nettest-7.zip {sha}")
            m = ready_client(self.port, "adv-mp", self.verbose)
            ma = advert(m.welcome["props"]) if m.welcome else {}
            self.check("advert.modpack", ma.get("modpack") == "https://example.org/nettest-7.zip" and ma.get("sha256") == sha and
                       m.welcome["props"].get("kiln.modpack.version") == "7", f"{r}; {json.dumps({k: v for k, v in (m.welcome or {}).get('props', {}).items() if 'modpack' in k})}")
            self.control(ctl, "advertise off")
            o = ready_client(self.port, "adv-off", self.verbose)
            # advertise covers the server and modpack keys; kiln.worldtables is the world-tables check, always sent
            self.check("advert.off", o.welcome is not None and not any(k.startswith(("kiln.server.", "kiln.modpack.", "kiln.required")) for k in o.welcome["props"]),
                       str(o.welcome["props"] if o.welcome else None))
        finally:
            self.control(ctl, "advertise on")
            self.control(ctl, "modpack off")
            self.control(ctl, "policy warn")

    # ---- clients without Kiln: the gate with simulated vanilla peers (lab transport); docs/kiln/network.md
    def log_mark(self):
        return os.path.getsize(self.kiln_log()) if os.path.exists(self.kiln_log()) else 0

    def kiln_log(self):
        return os.path.join(self.lab, "kiln", "logs", "kiln.log")

    def log_since(self, mark):
        with open(self.kiln_log(), "rb") as f:
            f.seek(mark)
            return f.read().decode("utf-8", "replace")

    def wait_log(self, mark, text, seconds):
        end = time.time() + seconds
        while time.time() < end:
            if text in self.log_since(mark):
                return True
            time.sleep(0.1)
        return text in self.log_since(mark)

    def gate_status(self, ctl):
        r = (self.control(ctl, "gate") or "").removeprefix("control:")
        return dict(kv.split("=") for kv in r.split()) if "=" in r else {}

    def vanilla_peer(self, name):
        """A fake client that sends nothing on Kiln's channel: only the lab's own datagrams."""
        c = Client(self.port, name, self.verbose)
        c.send(LAB_VANILLA)
        time.sleep(0.3)  # the server's next tick has the peer
        return c

    def peer_of(self, mark, count=1):
        ids = re.findall(r"net: lab peer (0x[0-9a-f]+) up", self.log_since(mark))
        return ids[count - 1] if len(ids) >= count else None

    def t_vanilla(self):
        if not self.lab:
            print("SKIP vanilla: needs --lab (reads kiln.log)", flush=True)
            return
        ctl = ready_client(self.port, "van-ctl", self.verbose)
        try:
            base = self.gate_status(ctl)
            self.check("vanilla.gate-available", int(base.get("caps", "0")) & 1 == 1, str(base))
            templates = int(base.get("templates", "0"))

            # ---- nothing at stake: no wait, under the default policy too
            if templates == 0:
                for policy in ("off", "warn"):
                    self.control(ctl, f"policy {policy}")
                    time.sleep(1.5)
                    g = self.gate_status(ctl)
                    self.check(f"vanilla.no-stake.{policy}.gate-off", g.get("mode") == "0", str(g))
                    m = self.log_mark()
                    v = self.vanilla_peer(f"van-free-{policy}")
                    t0 = time.time()
                    v.send(LAB_READY)
                    ok = self.wait_log(m, "passed the gate", 1.0)
                    self.check(f"vanilla.no-stake.{policy}.no-wait", ok and "held" not in self.log_since(m), f"{time.time() - t0:.2f} s")
                    time.sleep(6)
                    self.check(f"vanilla.no-stake.{policy}.not-judged-at-the-hold", "has no Kiln" not in self.log_since(m), self.log_since(m)[-200:])
            else:
                print(f"note: {templates} Kiln-only template(s) here: the no-wait case needs a lab without them", flush=True)

            # ---- refusing: hold, REJECT, kick at the deadline
            self.control(ctl, "policy refuse")
            time.sleep(1.5)
            g = self.gate_status(ctl)
            self.check("vanilla.refuse.gate-on", g.get("mode") == "1", str(g))
            m = self.log_mark()
            v = self.vanilla_peer("van-refuse")
            t0 = time.time()
            v.send(LAB_READY)
            self.check("vanilla.refuse.held", self.wait_log(m, "held, it gets no world data", 2), self.log_since(m)[-300:])
            self.check("vanilla.refuse.status-held", self.gate_status(ctl).get("held") == "1", str(self.gate_status(ctl)))
            ok = self.wait_log(m, "has no Kiln (vanilla client): refusing", 10)
            dt = time.time() - t0
            self.check("vanilla.refuse.at-deadline", ok and 3.5 <= dt <= 8, f"{dt:.1f} s (hold 5 s, decided on the 1 s tick)")
            self.check("vanilla.refuse.not-before", "passed the gate" not in self.log_since(m), "")
            v.wait(lambda: v.reject is not None, 3)
            self.check("vanilla.refuse.reject-text", v.reject is not None and "Kiln" in v.reject[0], str(v.reject))
            self.check("vanilla.refuse.kick", self.wait_log(m, "): rc 0", 4) and re.search(r"kick lab-\d+ \(0x[0-9a-f]+\): rc 0", self.log_since(m)) is not None, "")
            self.check("vanilla.refuse.hold-ended", self.gate_status(ctl).get("held") == "0", str(self.gate_status(ctl)))

            # ---- a Kiln client proves itself before Gameplay Ready: no wait, nothing held
            m = self.log_mark()
            k = self.vanilla_peer("van-kiln")
            k.send(KNOCK)
            time.sleep(0.3)
            t0 = time.time()
            k.send(LAB_READY)
            ok = self.wait_log(m, "passed the gate", 1.0)
            self.check("vanilla.proof-first.no-wait", ok and "held" not in self.log_since(m), f"{time.time() - t0:.2f} s")
            k.hello(FULL_MODS, CHANNELS)
            self.check("vanilla.proof-first.handshake", k.wait(lambda: k.welcome is not None, 5), "")
            self.check("vanilla.proof-first.knock-not-delivered", "dropped frame" not in self.log_since(m), "")

            # ---- the proof comes late, inside the hold: released, never judged
            m = self.log_mark()
            k = self.vanilla_peer("van-late")
            k.send(LAB_READY)
            self.wait_log(m, "held, it gets no world data", 2)
            time.sleep(1.5)
            k.send(KNOCK)
            self.check("vanilla.late-proof.released", self.wait_log(m, "in the gate: it has Kiln", 2), self.log_since(m)[-300:])
            time.sleep(6)
            self.check("vanilla.late-proof.never-judged", "has no Kiln" not in self.log_since(m), "")

            # ---- an older Kiln build: HELLO but no knock
            m = self.log_mark()
            o = self.vanilla_peer("van-old-hello")
            o.send(LAB_READY)
            self.wait_log(m, "held, it gets no world data", 2)
            o.hello(FULL_MODS, CHANNELS)
            self.check("vanilla.old-build-hello.released", self.wait_log(m, "in the gate: it has Kiln", 2), self.log_since(m)[-300:])
            self.check("vanilla.old-build-hello.welcome", o.wait(lambda: o.welcome is not None, 5), "")
            time.sleep(6)
            self.check("vanilla.old-build-hello.not-refused", "has no Kiln" not in self.log_since(m) and o.reject is None, str(o.reject))

            # ---- it never decides (Kiln.Network dead): kiln.net's own limit ends the hold
            self.control(ctl, "gate-freeze on")
            m = self.log_mark()
            f = self.vanilla_peer("van-frozen")
            t0 = time.time()
            f.send(LAB_READY)
            for _ in range(8):  # the fake clients keep the lab peers alive; the limit is 30 s
                time.sleep(4)
                f.send(LAB_VANILLA)
                if "time limit" in self.log_since(m):
                    break
            ok = self.wait_log(m, "refused by the gate's time limit", 5)
            self.check("vanilla.limit.ends-hold", ok and 25 <= time.time() - t0 <= 40, f"{time.time() - t0:.1f} s")
            self.check("vanilla.limit.nothing-held", self.gate_status(ctl).get("held") == "0", str(self.gate_status(ctl)))
            self.control(ctl, "gate-freeze off")

            # ---- let in: a lab where something can be withheld, without a mod that makes it refuse
            self.control(ctl, "policy off")
            time.sleep(1.5)
            g = self.gate_status(ctl)
            if int(g.get("templates", "0")) > 0 and int(g.get("caps", "0")) & 2 == 2:
                self.check("vanilla.admit.gate-on", g.get("mode") == "1", str(g))
                m = self.log_mark()
                a = self.vanilla_peer("van-admit")
                t0 = time.time()
                a.send(LAB_READY)
                ok = self.wait_log(m, "has no Kiln (vanilla client): letting it in", 10)
                self.check("vanilla.admit.at-deadline", ok and 3.5 <= time.time() - t0 <= 8, f"{time.time() - t0:.1f} s")
                self.check("vanilla.admit.released", self.wait_log(m, "passed the gate", 3), self.log_since(m)[-300:])
                self.check("vanilla.admit.no-reject", a.reject is None and "kick lab" not in self.log_since(m), str(a.reject))
            elif int(g.get("templates", "0")) > 0:
                # This build can't withhold them (net.withhold off): letting it in would crash it, whatever modSync says.
                m = self.log_mark()
                a = self.vanilla_peer("van-cant-withhold")
                a.send(LAB_READY)
                self.check("vanilla.cant-withhold.refused", self.wait_log(m, "has no Kiln (vanilla client): refusing", 10), self.log_since(m)[-300:])
            else:
                print(f"note: nothing to withhold here ({g}): the let-in case needs a lab with Kiln-only templates", flush=True)
        finally:
            self.control(ctl, "gate-freeze off")
            self.control(ctl, "policy warn")

    # ---- the admission controller (docs/kiln/network.md "Admission"): holds on Kiln clients, through net-test's controls
    def admit_status(self, ctl):
        r = (self.control(ctl, "gate-admit") or "").removeprefix("control:")
        return dict(kv.split("=", 1) for kv in r.split()) if "=" in r else {}

    def kiln_peer(self, name, mark, ready=False):
        """A Kiln client (knock + hello, Welcome) and its peer id; with ready=True it sends its Gameplay Ready too."""
        c = Client(self.port, name, self.verbose)
        c.send(KNOCK)
        c.hello(FULL_MODS, CHANNELS)
        c.wait(lambda: c.welcome is not None or c.reject is not None, 8)
        pid = None
        for _ in range(20):
            pid = self.peer_of(mark)
            if pid:
                break
            time.sleep(0.1)
        if ready:
            c.send(LAB_READY)
        return c, pid

    def line_time(self, mark, text):
        for line in self.log_since(mark).splitlines():
            if text in line:
                return log_time(line)
        return None

    def t_admission(self):
        if not self.lab:
            print("SKIP admission: needs --lab (reads kiln.log)", flush=True)
            return
        ctl = ready_client(self.port, "adm-ctl", self.verbose)
        try:
            st = self.admit_status(ctl)
            self.check("admission.can-hold-kiln", st.get("kilnholds") == "True" and int(st.get("caps", "0")) & 8 == 8, str(st))

            # ---- a join hold puts the gate in "hold all": a proved peer is held, by that holder
            self.check("admission.joins-hold", self.control(ctl, "gate-admit-joins 20") == "control:ok", "")
            self.check("admission.hold-all-mode", self.admit_status(ctl).get("mode") == "2", str(self.admit_status(ctl)))
            m = self.log_mark()
            k, pid = self.kiln_peer("adm-kiln", m, ready=True)
            self.check("admission.welcome", k.welcome is not None and pid is not None, f"{pid} {k.reject}")
            ok = self.wait_log(m, f"admission: proved peer lab-{int(pid, 16) & 0xFFFF} ({pid}) held by net-test", 3) if pid else False
            self.check("admission.proved-peer-held", ok, self.log_since(m)[-400:])
            self.check("admission.native-held", int(self.admit_status(ctl).get("held", "0")) >= 1, str(self.admit_status(ctl)))

            # ---- 7.1: channel-12 frames both ways while held (a mod message and its answer; a Welcome again)
            k.messages.clear()
            k.data("net-test:echo", M_ECHO, W().string("while held").b)
            body = k.take("net-test:echo", M_ECHO, 5)
            got = R(body).string() if body else None
            self.check("admission.frames-both-ways-while-held", got == "echo:while held", repr(got))
            k.welcome = None
            k.hello(FULL_MODS, CHANNELS)
            self.check("admission.welcome-while-held", k.wait(lambda: k.welcome is not None, 5), "")
            self.check("admission.no-world-while-held", f"lab peer {pid} passed the gate" not in self.log_since(m), "")

            # ---- a second holder keeps it held when the first ends
            self.check("admission.second-holder", self.control(ctl, f"gate-admit-hold {pid} second 20") == "control:ok", "")
            self.control(ctl, "gate-admit-joins end")
            ok = self.wait_log(m, f"({pid}) held by second", 3)
            time.sleep(1.0)
            self.check("admission.second-holder-keeps-it", ok and f"lab peer {pid} passed the gate" not in self.log_since(m), self.log_since(m)[-300:])

            # ---- its end lets it in within one step
            m2 = self.log_mark()
            self.control(ctl, f"gate-admit-hold {pid} second end")
            ok = self.wait_log(m2, f"lab peer {pid} passed the gate", 3)
            t_end = self.line_time(m2, f"admission: second no longer holds")
            t_in = self.line_time(m2, f"lab peer {pid} passed the gate")
            dt = (t_in - t_end) * 1000 if t_end is not None and t_in is not None else None
            self.check("admission.released-within-a-step", ok and dt is not None and dt <= 150, f"{dt} ms from the end to the release")
            # its last hold ended: Kiln.Network lets it in, or (nothing left to hold for) the gate's mode falls back and
            # kiln.net lets the proved peer go itself
            self.check("admission.released-when-nothing-holds", "in the gate: Kiln.Network let it in" in self.log_since(m2) or
                       "in the gate: it has Kiln" in self.log_since(m2) or "in the gate: the gate is off" in self.log_since(m2), "")

            # ---- a deadline refuses the peer with the holder's reason
            m3 = self.log_mark()
            d, pid2 = self.kiln_peer("adm-deadline", m3)
            self.control(ctl, f"gate-admit-hold {pid2} deadline 3")
            d.send(LAB_READY)
            t0 = time.time()
            ok = d.wait(lambda: d.reject is not None, 8)
            self.check("admission.deadline-refuses", ok and d.reject[0] == "deadline waits for its acknowledgement" and 2.5 <= time.time() - t0 <= 6,
                       f"{d.reject} after {time.time() - t0:.1f} s")
            self.check("admission.deadline-kick", self.wait_log(m3, f"lab peer {pid2} kicked", 4), self.log_since(m3)[-300:])
            time.sleep(1.0)
            self.check("admission.deadline-never-let-in", f"lab peer {pid2} passed the gate" not in self.log_since(m3) and
                       f"peer {pid2} goes on" not in self.log_since(m3), self.log_since(m3)[-300:])

            # ---- an OnJoin decider holds each joining peer until its own hold ends
            self.control(ctl, "gate-admit-onjoin 20")
            m4 = self.log_mark()
            j, pid3 = self.kiln_peer("adm-join", m4, ready=True)
            ok = self.wait_log(m4, f"({pid3}) held by net-test-join", 3)
            self.check("admission.onjoin-holds", ok, self.log_since(m4)[-300:])
            self.control(ctl, f"gate-admit-hold {pid3} net-test-join end")
            self.check("admission.onjoin-released", self.wait_log(m4, f"lab peer {pid3} passed the gate", 3), self.log_since(m4)[-300:])
            self.check("admission.onjoin-released-by-kiln-network", f"admission: lab-{int(pid3, 16) & 0xFFFF} ({pid3}) let in after" in self.log_since(m4) and
                       "in the gate: Kiln.Network let it in" in self.log_since(m4), self.log_since(m4)[-300:])
            self.control(ctl, "gate-admit-onjoin off")

            # ---- a mandatory protocol: a Kiln client without the channel is refused in its hello, with the reason; a client
            # without Kiln is held, then refused, never let in. net-test:extra v2 is a channel every other nettest client has;
            # enabling waits until no connected peer lacks it (idle vanilla peers of the earlier cases leave by themselves)
            r = None
            for _ in range(75):  # a lab peer that went quiet is forgotten after 60 s
                r = self.control(ctl, "gate-admit-protocol net-test:extra 2 on")
                if r == "control:ok":
                    break
                time.sleep(1)
            self.check("admission.protocol-on", r == "control:ok", str(r))
            m6 = self.log_mark()
            x = Client(self.port, "adm-lacks", self.verbose)
            x.send(KNOCK)
            x.hello(FULL_MODS, [("net-test:echo", "1", True)])
            ok = x.wait(lambda: x.reject is not None or x.welcome is not None, 8)
            self.check("admission.protocol-reject", ok and x.reject is not None and "net-test:extra protocol 2 required" in x.reject[0] and x.welcome is None,
                       f"{x.reject} welcome={x.welcome is not None}")
            pid5 = self.peer_of(m6)
            self.check("admission.protocol-kick", pid5 is not None and self.wait_log(m6, f"lab peer {pid5} kicked", 4), self.log_since(m6)[-300:])
            m7 = self.log_mark()
            v = self.vanilla_peer("adm-vanilla")
            pid6 = self.peer_of(m7)
            t0 = time.time()
            v.send(LAB_READY)
            self.check("admission.protocol-vanilla-held", self.wait_log(m7, "held, it gets no world data", 2), self.log_since(m7)[-300:])
            ok = self.wait_log(m7, "has no Kiln (vanilla client): refusing", 12)
            self.check("admission.protocol-vanilla-refused", ok and pid6 is not None and self.wait_log(m7, f"lab peer {pid6} kicked", 4),
                       f"{time.time() - t0:.1f} s " + self.log_since(m7)[-300:])
            self.check("admission.protocol-vanilla-never-let-in", pid6 is not None and f"lab peer {pid6} passed the gate" not in self.log_since(m7) and
                       f"peer {pid6} goes on" not in self.log_since(m7), "")
            self.check("admission.protocol-off", self.control(ctl, "gate-admit-protocol net-test:extra 2 off") == "control:ok", "")

            # ---- per-peer counters: a client without Kiln let in under modSync off got no channel-12 frame
            self.control(ctl, "gate-admit-clear")
            self.control(ctl, "policy off")
            time.sleep(1.5)
            m8 = self.log_mark()
            w = self.vanilla_peer("adm-counters")
            pid7 = self.peer_of(m8)
            w.send(LAB_READY)
            let_in = self.wait_log(m8, f"lab peer {pid7} passed the gate", 12)
            c = (self.control(ctl, f"gate-admit-peer {pid7}") or "").removeprefix("control:")
            kv = dict(x.split("=", 1) for x in c.split()) if "=" in c else {}
            self.check("admission.vanilla-frames-out-0", let_in and kv.get("out") == "0" and kv.get("in") == "0", f"{c} let in={let_in}")
            self.control(ctl, "policy warn")

            # ---- nothing registered: the gate is back to today's rule, a proved peer passes at once
            self.control(ctl, "gate-admit-clear")
            time.sleep(1.5)
            mode = self.admit_status(ctl).get("mode")
            self.check("admission.mode-back", mode in ("0", "1"), str(self.admit_status(ctl)))
            m5 = self.log_mark()
            f, pid4 = self.kiln_peer("adm-free", m5, ready=True)
            self.check("admission.free-peer-passes", self.wait_log(m5, f"lab peer {pid4} passed the gate", 2) and "held" not in self.log_since(m5), "")
        finally:
            self.control(ctl, "gate-admit-clear")

    # ---- a refused peer the login failure cannot reach (docs/kiln/network.md "Admission"): kiln.net's lab switch fails the
    # login failure; the game's own session kick (net.disconnect) ends the peer, or with the switch at 2 nothing does and it
    # stays blocked. Lab peers have no game machine: their "session kick" is being forgotten. The game's session kick itself
    # runs on the server's own machine index, which the session refuses and logs in the game's log.
    def game_log(self):
        return os.path.join(self.lab, "logs", "enshrouded_server.log")

    def game_log_mark(self):
        return os.path.getsize(self.game_log()) if os.path.exists(self.game_log()) else 0

    def game_log_wait(self, mark, text, seconds):
        end = time.time() + seconds
        while True:
            with open(self.game_log(), "rb") as f:
                f.seek(mark)
                if text in f.read().decode("utf-8", "replace"):
                    return True
            if time.time() >= end:
                return False
            time.sleep(0.2)

    def t_admission_fallback(self):
        if not self.lab:
            print("SKIP admission_fallback: needs --lab (reads kiln.log and the game's log)", flush=True)
            return
        ctl = ready_client(self.port, "kf-ctl", self.verbose)
        def peer(pid):
            r = (self.control(ctl, f"gate-admit-peer {pid}") or "").removeprefix("control:")
            return dict(x.split("=", 1) for x in r.split()) if "=" in r else {}
        def flags(pid):
            f = peer(pid).get("flags", "none")
            return int(f, 16) if f.startswith("0x") else None
        try:
            st = self.admit_status(ctl)
            self.check("admission.kick-fallback-available", int(st.get("caps", "0")) & 16 == 16, str(st))

            # ---- the game's own session kick, on this server (no client): the session thread runs it and refuses a handle
            # no machine has (0) and the server's own machine (0x80: index 0, generation 1), each with its log line
            gm = self.game_log_mark()
            r = self.control(ctl, "gate-admit-sessionkick 0")
            self.check("admission.session-kick-queued", r == "control:rc=0 queued=1", str(r))
            self.check("admission.session-kick-reaches-the-session", self.game_log_wait(gm, "[session] Tried to kick out not registered machine with handle 0.", 5), "")
            gm = self.game_log_mark()
            r = self.control(ctl, "gate-admit-sessionkick 80")
            self.check("admission.session-kick-host-refused", r == "control:rc=0 queued=1" and
                       self.game_log_wait(gm, "[session] Host machine can't be kicked from the session.", 5), str(r))
            self.check("admission.session-kick-remote-refused", self.control(ctl, "gate-admit-sessionkick 81") == "control:rc=1 queued=0", "")
            self.check("admission.session-kick-server-alive", self.admit_status(ctl).get("mode") is not None, "")

            # ---- the login failure fails: a refused Kiln client is ended by the fallback, never let in
            r = self.control(ctl, "gate-admit-kickfail 1")
            self.check("admission.kick-fail-switch", r == "control:rc=0 disconnect=1", str(r))
            m = self.log_mark()
            k, pid = self.kiln_peer("kf-kiln", m)
            self.control(ctl, f"gate-admit-hold {pid} fallback 2")
            k.send(LAB_READY)
            ok = k.wait(lambda: k.reject is not None, 8)
            self.check("admission.kick-fallback-refused", ok and k.reject[0] == "fallback waits for its acknowledgement", str(k.reject))
            ended = self.wait_log(m, f"net: lab peer {pid}: the login failure failed (lab switch); ended through the game's own session kick instead", 5)
            self.check("admission.kick-fallback-disconnects", ended and f"lab peer {pid} kicked" not in self.log_since(m), self.log_since(m)[-400:])
            time.sleep(0.5)
            self.check("admission.kick-fallback-gone", peer(pid) == {} and f"kick lab-{int(pid, 16) & 0xFFFF} ({pid}): rc 0" in self.log_since(m),
                       str(peer(pid)) + " " + self.log_since(m)[-300:])
            self.check("admission.kick-fallback-never-let-in", f"lab peer {pid} passed the gate" not in self.log_since(m) and
                       f"peer {pid} goes on" not in self.log_since(m), "")

            # ---- the same for a client without Kiln that a vanilla condition refuses
            self.control(ctl, "gate-admit-require deny")
            m2 = self.log_mark()
            v = self.vanilla_peer("kf-vanilla")
            vid = self.peer_of(m2)
            v.send(LAB_READY)
            refused = self.wait_log(m2, "has no Kiln (vanilla client): refusing", 12)
            ended = vid is not None and self.wait_log(m2, f"net: lab peer {vid}: the login failure failed (lab switch); ended through the game's own session kick instead", 5)
            self.check("admission.kick-fallback-vanilla-disconnects", refused and ended, self.log_since(m2)[-400:])
            self.check("admission.kick-fallback-vanilla-never-let-in", vid is not None and f"lab peer {vid} passed the gate" not in self.log_since(m2) and
                       f"peer {vid} goes on" not in self.log_since(m2), "")

            # ---- the fallback off too (switch 2): both stay blocked, named, logged once; never let in, also once
            # Kiln.Network stops holding the gate for them (30 s after kiln.net reported them blocked)
            r = self.control(ctl, "gate-admit-kickfail 2")
            self.check("admission.kick-fallback-off-switch", r is not None and r.startswith("control:rc=0"), str(r))
            m3 = self.log_mark()
            b, bid = self.kiln_peer("kf-blocked", m3)
            self.control(ctl, f"gate-admit-hold {bid} blocker 2")
            b.send(LAB_READY)
            w = self.vanilla_peer("kf-blocked-vanilla")
            wid = self.peer_of(m3, 2)
            w.send(LAB_READY)
            ok = self.wait_log(m3, f"net: lab peer {bid}: the login failure failed (lab switch), and the session kick fails too (lab switch): it stays connected but blocked", 8)
            okv = wid is not None and self.wait_log(m3, f"net: lab peer {wid}: the login failure failed (lab switch), and the session kick fails too (lab switch): it stays connected but blocked", 15)
            self.check("admission.kick-fallback-off-blocked", ok and okv, self.log_since(m3)[-500:])
            fb, fw = flags(bid), flags(wid) if wid else None
            self.check("admission.kick-fallback-off-flags", fb is not None and fb & 0xA0 == 0xA0 and fw is not None and fw & 0xA0 == 0xA0,
                       f"{bid} {fb} {wid} {fw}")
            status = (self.control(ctl, "gate-admit-status") or "")
            self.check("admission.kick-fallback-off-named", f"blocked: lab-{int(bid, 16) & 0xFFFF} ({bid}) is refused" in status, status)
            time.sleep(2)
            once = self.log_since(m3).count(f"admission: lab-{int(bid, 16) & 0xFFFF} ({bid}) is refused, but this server cannot end its connection")
            self.check("admission.kick-fallback-off-logged-once", once == 1, f"{once} times")
            self.check("admission.kick-fallback-off-holds-the-gate", self.admit_status(ctl).get("mode") == "2", str(self.admit_status(ctl)))
            b.send(LAB_READY)
            w.send(LAB_READY)
            for _ in range(34):  # kiln.net reported them blocked at most ~2 s ago; Kiln.Network looks every ~1 s
                time.sleep(1)
                b.send(LAB_READY)  # its Gameplay Ready again, and keeps the lab peer alive
                w.send(LAB_READY)
                if self.admit_status(ctl).get("mode") != "2":
                    break
            mode = self.admit_status(ctl).get("mode")
            self.check("admission.kick-fallback-off-gate-released", mode in ("0", "1"), str(self.admit_status(ctl)))
            time.sleep(1.5)
            b.send(LAB_READY)
            w.send(LAB_READY)
            time.sleep(1.5)
            self.check("admission.kick-fallback-off-never-let-in", f"lab peer {bid} passed the gate" not in self.log_since(m3) and
                       f"lab peer {wid} passed the gate" not in self.log_since(m3) and f"peer {bid} goes on" not in self.log_since(m3) and
                       f"peer {wid} goes on" not in self.log_since(m3), self.log_since(m3)[-300:])
        finally:
            self.control(ctl, "gate-admit-kickfail 0")
            self.control(ctl, "gate-admit-require off")
            self.control(ctl, "gate-admit-clear")

    def t_withheld(self):
        """Every way Kiln adds a template shows up, and the check reads real entities (needs a lab with such mods)."""
        ctl = ready_client(self.port, "van-audit", self.verbose)
        for _ in range(4):
            # kiln.spawn reads the game's list again at most every 5 s: clones of data packs may not be in its catalog yet
            r = (self.control(ctl, "gate-audit") or "").removeprefix("control:")
            a = json.loads(r) if r.startswith("{") else None
            if a is None or a["reported"] == len(a["kiln"]):
                break
            time.sleep(6)
        self.check("withheld.audit", a is not None, str(r))
        if a is None:
            return
        print(f"audit: {a['total']} templates, {a['reported']} only Kiln has: {', '.join(a['kiln'])}", flush=True)
        self.check("withheld.audit.count-agrees", a["reported"] == len(a["kiln"]), f"kiln.assets {a['reported']}, in the world {len(a['kiln'])}")
        if self.game_templates:
            self.check("withheld.audit.against-the-game", a["total"] - self.game_templates == a["reported"],
                       f"{a['total']} in the world, {self.game_templates} in the game (--game-templates), {a['reported']} from kiln.assets")
        self.check("withheld.audit.no-kiln-name-missed", not a["missed"], str(a["missed"]))
        # a real entity of every template only Kiln has, whatever added it; a game template as the control
        cases = [("Enemy_Vukah_Melee", 0)] + [(n, 1) for n in a["kiln"][:40]]
        for name, want in cases:
            self.control(ctl, f"gate-spawn {name}")
            res = None
            for _ in range(40):
                res = (self.control(ctl, f"gate-entity {name}") or "").removeprefix("control:")
                if res != "pending":
                    break
                time.sleep(0.25)
            e = json.loads(res) if res and res.startswith("{") else None
            if e and e["withheld"] == -1 and want == 1:
                # The game can remove an NPC clone it doesn't want (kiln.spawn: "removed by the game"). Nothing to read, then;
                # the audit above has its template.
                print(f"note: {name}: the entity was gone before it could be read", flush=True)
                self.check(f"withheld.entity.{name}", name in a["kiln"], str(res))
                continue
            self.check(f"withheld.entity.{name}", e is not None and e["withheld"] == want, str(res))
            if e and want == 1:
                self.check(f"withheld.children.{name}", all(w == 1 for w in e["children"]), str(e))
            print(f"entity {name}: {res}", flush=True)
        self.gate_guard_checks(ctl, a["kiln"])
        self.control(ctl, "gate-cleanup")
        r = (self.control(ctl, "gate-hotreload") or "").removeprefix("control:")
        h = dict(kv.split("=") for kv in r.split()) if "=" in r else {}
        n = int(h.get("before", "-1"))
        self.check("withheld.hot-reload.added", h.get("unknown") == "0" and h.get("added") == "1" and h.get("addedCount") == str(n + 1), r)
        self.check("withheld.hot-reload.removed-stays", h.get("removed") == "1" and h.get("removedCount") == str(n + 1), r)
        self.check("withheld.no-entity", (self.control(ctl, "gate-noentity 4000000000") or "").removeprefix("control:") == "-1", "")

    def gate_guard_checks(self, ctl, kiln_templates):
        """The client guard and the kept-back resend, on the game's own functions in the server exe (same code as the client)."""
        slots = (self.control(ctl, "gate-slots") or "").removeprefix("control:").split(",")
        self.check("guard.free-slot-byte", slots[15] == "255", str(slots))  # the game sets it when a player takes the slot; 255 never matches
        mark = self.log_mark() if self.lab else 0
        r = (self.control(ctl, "gate-guard") or "").removeprefix("control:")
        g = dict(kv.split("=") for kv in r.split()) if "=" in r else {}
        # nothing dropped; the reader went past the moved call (a server world has no client message store, so it stops at the game's assert there)
        known = g.get("known", "").split(",")
        store = "the create reader faulted at rva" in self.log_since(mark) if self.lab else True
        self.check("guard.known-template-untouched", known[-1] == "0" and (known[0] == "0" or store), f"{g.get('known')}, assert in the message store: {store}")
        self.check("guard.drops-and-returns", g.get("rc") == "0,0,0,0" and g.get("results") == "0,0,0,0", r)
        self.check("guard.counts", g.get("missing") == "1" and g.get("dropped") == "4", r)
        if self.lab and g.get("guid"):
            time.sleep(0.3)
            lines = [l for l in self.log_since(mark).splitlines() if "this game has no template" in l]
            self.check("guard.one-line-per-template", len(lines) == 1 and g["guid"] in lines[0], str(lines))
        kiln = "Kiln_Elite_Vukah"
        if kiln not in kiln_templates:
            print("note: no Kiln_Elite_Vukah here: the kept-back test needs CreatureTweaks", flush=True)
            return
        r = (self.control(ctl, f"gate-queue {kiln}") or "").removeprefix("control:")
        q = dict(kv.split("=") for kv in r.split()) if "=" in r else {}
        ok = q and int(q["kept"]) == int(q["start"]) and int(q["withheld"]) >= 1 and int(q["sent"]) == int(q["start"]) + 2
        self.check("guard.kept-back-then-sent", bool(ok), r)

    def t_missing_mod(self):
        """A Kiln client without a mod that states clients: "mod" is refused unless modSync says otherwise."""
        if not self.lab:
            print("SKIP missing_mod: needs --lab (reads the mods' manifests)", flush=True)
            return

        def manifest(mod):
            try:
                with open(os.path.join(self.lab, "kiln", "mods", mod, "kiln.mod.json")) as f:
                    return json.load(f)
            except (OSError, ValueError):
                return {}

        clients = {m[0]: manifest(m[0]).get("clients") for m in FULL_MODS}
        stated = [i for i, c in clients.items() if c == "mod"]
        unstated = [i for i, c in clients.items() if c is None]
        kiln = [i for i, c in clients.items() if c == "kiln"]
        ctl = ready_client(self.port, "mm-ctl", self.verbose)

        def join(name, lacking):
            c = Client(self.port, name, self.verbose)
            c.hello([m for m in FULL_MODS if m[0] not in lacking], CHANNELS)
            c.wait(lambda: c.reject is not None or c.welcome is not None, 8)
            return c

        try:
            self.control(ctl, "policy default")
            time.sleep(0.2)
            for mod in unstated[:1]:  # a default from side doesn't count
                c = join("mm-unstated", [mod])
                self.check("missing.default.unstated-joins", c.welcome is not None and c.reject is None, f"lacks {mod}: {c.reject}")
                self.check("missing.default.unstated-warned", c.welcome is not None and any(mod in w for w in c.welcome["warnings"]), str(c.welcome and c.welcome["warnings"]))
            for mod in kiln[:1]:  # the server sends what it needs
                c = join("mm-kiln", [mod])
                self.check("missing.default.clients-kiln-joins", c.welcome is not None, f"lacks {mod}: {c.reject}")
            if not stated:
                print("note: no mod states clients: mod here: the refusal needs a lab with one", flush=True)
                return
            lacking = stated[:2]
            c = join("mm-stated", lacking)
            self.check("missing.default.refused", c.reject is not None and c.welcome is None, f"{c.reject}")
            self.check("missing.default.names-the-mods", c.reject is not None and all(m in c.reject[0] for m in lacking), str(c.reject))
            self.check("missing.default.only-those", c.reject is not None and all(any(m in d for m in lacking) for d in c.reject[1]), str(c.reject))
            a = advert(c.reject_props or {})
            self.check("missing.default.offer-data", any(r.get("id") in lacking for r in a.get("required", [])) and bool((c.reject_props or {}).get("kiln.server.id")),
                       json.dumps(a)[:300])
            self.check("missing.default.client-missing", c.reject is not None and sorted(named_mods(c.reject[1])) == sorted(lacking), str(c.reject and c.reject[1]))
            # A client that also lacks a side-both mod without `clients` (its clients only defaults to "mod"): the refusal
            # still names only the stated mods, while required[] (what a modpack holds) has that mod too. So the client's
            # last-server.json missing[] has to follow the refusal's details, not required[].
            for extra in [u for u in unstated if any(r.get("id") == u for r in a.get("required", []))][:1]:
                c = join("mm-unstated-too", lacking + [extra])
                details = c.reject[1] if c.reject else []
                req = [r.get("id") for r in advert(c.reject_props or {}).get("required", [])]
                self.check("missing.default.unstated-not-named", c.reject is not None and not any(d.startswith(extra + " ") for d in details), str(details))
                self.check("missing.default.unstated-required", extra in req and all(m in req for m in lacking), str(req))
                self.check("missing.default.client-missing-unstated", sorted(named_mods(details)) == sorted(lacking), f"{named_mods(details)} from {details}")
                self.control(ctl, "policy refuse")
                time.sleep(0.2)
                c = join("mm-refuse-all", lacking + [extra])
                named = named_mods(c.reject[1]) if c.reject else []
                self.check("missing.refuse.client-missing", c.reject is not None and sorted(named) == sorted(lacking + [extra]), f"{named} from {c.reject}")
                self.control(ctl, "policy default")
                time.sleep(0.2)
            # the launcher's offer: outcome "rejected" and a modpack in last-server.json, which the client takes from these properties
            sha = "ab" * 32
            self.control(ctl, f"modpack https://example.org/nettest-7.zip {sha}")
            time.sleep(0.2)
            c = join("mm-offer", lacking)
            o = advert(c.reject_props or {})
            self.check("missing.default.modpack-offer", c.reject is not None and o.get("modpack") == "https://example.org/nettest-7.zip" and o.get("sha256") == sha, json.dumps(o)[:200])
            self.control(ctl, "modpack off")
            for policy in ("warn", "off"):
                self.control(ctl, f"policy {policy}")
                time.sleep(0.2)
                c = join(f"mm-{policy}", lacking)
                self.check(f"missing.{policy}.joins", c.welcome is not None and c.reject is None, f"{c.reject}")
            self.control(ctl, "policy default")
            time.sleep(0.2)
            c = join("mm-all", [])
            self.check("missing.default.has-them-joins", c.welcome is not None and c.reject is None, f"{c.reject}")
        finally:
            self.control(ctl, "modpack off")
            self.control(ctl, "policy warn")

    def t_definitions(self):
        """A Kiln client's Kiln-only entities wait for its content ack (needs a lab with Kiln-only templates)."""
        if not self.lab:
            print("SKIP definitions: needs --lab", flush=True)
            return
        ctl = ready_client(self.port, "def-ctl", self.verbose)
        if int(self.gate_status(ctl).get("templates", "0")) == 0:
            print("note: no Kiln-only template here: nothing waits", flush=True)
            return
        with_content = [c for c in CHANNELS if c[0] != "kiln:content"] + [("kiln:content", "1", False)]
        without = [c for c in CHANNELS if c[0] != "kiln:content"]

        def join(name, channels):
            m = self.log_mark()
            c = ContentClient(self.port, name, self.verbose)
            c.hello(FULL_MODS, channels)
            c.wait(lambda: c.welcome is not None, 8)
            peer = self.peer_of(m)
            return c, m, f"({peer})"

        # acks: an ack of the state it was sent releases it at once, whatever the result; any other state id doesn't
        c, m, me = join("def-ack", with_content)
        cid = c.content_id()
        self.check("definitions.channel-shared", cid is not None, str(c.welcome and c.welcome["table"]))
        if cid is None:
            return
        time.sleep(0.5)
        mine = lambda: [l for l in self.log_since(m).splitlines() if me in l]
        self.check("definitions.ack.waits", not any("has the server's definitions" in l for l in mine()), str(mine())[-300:])
        c.ack(0x1234, 3)
        time.sleep(1.0)
        self.check("definitions.ack.other-state-waits", not any("has the server's definitions" in l for l in mine()) and
                   any("is not the one served now" in l for l in mine()), str(mine())[-300:])
        c.wait(lambda: c.states, 5)
        self.check("definitions.state-sent", bool(c.states), f"{len(c.states)} state(s) in 5 s")
        if not c.states:
            return
        c.ack(c.states[-1]["id"], 3)
        end = time.time() + 3
        while time.time() < end and not any("has the server's definitions after" in l for l in mine()):
            time.sleep(0.1)
        self.check("definitions.ack.released", any("has the server's definitions after" in l for l in mine()), str(mine())[-300:])
        self.check("definitions.ack.no-timer", not any("no content ack" in l for l in mine()), "")
        # no ack: the wait has a deadline
        c, m, me = join("def-silent", with_content)
        t0 = time.time()
        end = t0 + 10
        while time.time() < end and not any("no content ack in 5 s" in l for l in mine()):
            time.sleep(0.1)
        self.check("definitions.silent.deadline", any("no content ack in 5 s" in l for l in mine()) and 3 <= time.time() - t0 <= 8, f"{time.time() - t0:.1f} s")
        # no content channel: an ack can't come, so it doesn't wait
        c, m, me = join("def-old", without)
        time.sleep(6.5)
        self.check("definitions.no-channel.no-wait", c.welcome is not None and not any("no content ack" in l for l in mine()), str(mine())[-200:])

    def t_missing(self):
        """null-item: joins as a Kiln client that has the server's content (acks its first state), reports the item ids of --missing
        (kiln:content message 3, flags 1) and stays connected --hold seconds so that a lab test (mods/tests/repl-test, part
        missing-items) can look at what the server does for it. The server's WELCOME must carry kiln.content.missing-items. With
        --no-report it joins as a Kiln build without the report (no handshake property, no message 3): the part's other peer."""
        ids = [int(x, 0) for x in self.missing_ids.split(",") if x.strip()]
        content = ("kiln:content", "1", False)
        channels = [c for c in CHANNELS if c[0] != "kiln:content"] + [content]
        name = "missing-silent" if self.no_report else "missing-items"
        c = ContentClient(self.port, name, self.verbose)
        c.send(KNOCK)
        c.hello(FULL_MODS, channels, {"nettest.client": name} if self.no_report else {"nettest.client": name, "kiln.content.missing-items": "1"})
        c.wait(lambda: c.welcome is not None or c.reject is not None, 8)
        self.check("missing.welcome-says-it-takes-the-report", c.welcome is not None and c.welcome["props"].get("kiln.content.missing-items") == "1",
                   str(c.welcome and c.welcome["props"]) + f" reject={c.reject}")
        c.send(LAB_READY)
        c.wait(lambda: c.states, 6)
        sid = c.states[-1]["id"] if c.states else 0
        if c.states:
            c.ack(sid, 0, 0, "nettest: applied")
        time.sleep(0.5)
        if self.no_report:
            print(f"note: no report (a Kiln build without it) for state {sid:08x}; holding {self.hold} s", flush=True)
        else:
            c.missing(sid, ids)
            print(f"note: reported {len(ids)} missing id(s) {', '.join(f'0x{i:08x}' for i in ids[:6])} for state {sid:08x}; holding {self.hold} s", flush=True)
        c.pump(self.hold)
        self.check("missing.still-connected", c.reject is None, f"reject={c.reject}")

    def t_content_join(self):
        """kiln.content's added-buff check at the join (docs/kiln/sync.md), on a lab whose buff room holds records: a server
        mod's added buffs (mods/tests/statusblock-join-test) or, the mod removed, its placeholders. A client that answers
        while held (handshake property kiln.content.held-answer) is held until its answer: a deferral (ack 4) lets it in, a
        refusal refuses it with its reason, silence refuses it at the deadline; an older client is not held, and its
        program_refresh error (0.2.0-dev.29 to .23) is not a refusal."""
        if not self.lab:
            print("SKIP content_join: needs --lab (reads kiln.log)", flush=True)
            return
        content = ("kiln:content", "1", False)
        channels = [c for c in CHANNELS if c[0] != "kiln:content"] + [content]
        held = "kiln.content.held-answer"
        name_of = lambda pid: f"lab-{int(pid, 16) & 0xFFFF}" if pid else None
        line = lambda m, pid: [l for l in self.log_since(m).splitlines() if pid and f"{name_of(pid)}:" in l]

        def join(name, answers):
            m = self.log_mark()
            c = ContentClient(self.port, name, self.verbose)
            c.send(KNOCK)
            props = {"nettest.client": name}
            if answers:
                props[held] = "1"
            c.hello(FULL_MODS, channels, props)
            c.wait(lambda: c.welcome is not None or c.reject is not None, 8)
            pid = None
            for _ in range(20):
                pid = self.peer_of(m)
                if pid:
                    break
                time.sleep(0.1)
            c.send(LAB_READY)  # its Gameplay Ready: from here the gate holds it
            return c, m, pid

        # ---- a client that answers while held: held by kiln.content, its state arrives while held, a deferral lets it in
        c, m, pid = join("cj-new", True)
        self.check("content_join.welcome-says-it-takes-the-answer", c.welcome is not None and c.welcome["props"].get(held) == "1",
                   str(c.welcome and c.welcome["props"]) + f" reject={c.reject}")
        ok = self.wait_log(m, f"admission: kiln.content holds lab-{int(pid, 16) & 0xFFFF} ({pid})", 4) if pid else False
        self.check("content_join.held-by-kiln-content", ok, self.log_since(m)[-400:])
        got = c.wait(lambda: c.states, 6)
        st = c.states[-1] if c.states else {}
        doc = st.get("doc") or {}
        adds = ((doc.get("buffs") or {}).get("add")) or []
        print(f"note: content state {st.get('id', 0):08x}: {len(adds)} added buff(s) "
              f"({', '.join(str(a.get('name')) for a in adds[:4])}), {len(doc.get('@programs') or [])} program(s)", flush=True)
        self.check("content_join.state-while-held", got and bool(adds) and f"lab peer {pid} passed the gate" not in self.log_since(m),
                   f"{len(c.states)} state(s); {self.log_since(m)[-300:]}")
        if c.states:
            c.ack(st["id"], 4, 0, "client: this game applies the server's content once its world runs")
            ok = self.wait_log(m, f"lab peer {pid} passed the gate", 4)
            self.check("content_join.deferred-lets-it-in", ok and c.reject is None and
                       any("received while joining" in l for l in line(m, pid)) and
                       f"admission: kiln.content no longer holds lab-{int(pid, 16) & 0xFFFF} ({pid})" in self.log_since(m),
                       self.log_since(m)[-500:])

        # ---- an older client (no property): not held for the check; its WRONG_THREAD program error is not a refusal
        c, m, pid = join("cj-old", False)
        ok = self.wait_log(m, f"lab peer {pid} passed the gate", 4) if pid else False
        self.check("content_join.older-client-not-held", ok and "not held for it" in self.log_since(m) and
                   f"kiln.content holds lab-{int(pid, 16) & 0xFFFF}" not in self.log_since(m), self.log_since(m)[-400:])
        if c.wait(lambda: c.states, 6):
            c.ack(c.states[-1]["id"], 1, 1, "kiln.abilities did not register the programs (4)")
            time.sleep(2.0)
            self.check("content_join.older-client-program-error-taken-as-applied", c.reject is None and
                       any("taken as applied" in l for l in line(m, pid)) and f"refusing lab-{int(pid, 16) & 0xFFFF}" not in self.log_since(m),
                       f"reject={c.reject} " + self.log_since(m)[-300:])
        else:
            self.check("content_join.older-client-state", False, "no content state in 6 s")

        # ---- a refusal while held (its buff room known and too small) refuses it at the join, with its reason
        c, m, pid = join("cj-small", True)
        if c.wait(lambda: c.states, 6):
            why = "This server uses 2 added buffs; this game has room for 3 (1 slots free). Restart the game to retry its larger reservation, or use fewer buff mods on the server."
            c.ack(c.states[-1]["id"], 3, 1, why)
            ok = c.wait(lambda: c.reject is not None, 4)
            self.check("content_join.refusal-refuses-at-the-join", ok and c.reject[0] == why and
                       f"lab peer {pid} passed the gate" not in self.log_since(m), f"{c.reject} " + self.log_since(m)[-300:])
        else:
            self.check("content_join.refusal-state", False, "no content state in 6 s")

        # ---- silence: refused at the hold's deadline (25 s) with what did not happen
        c, m, pid = join("cj-silent", True)
        t0 = time.time()
        ok = c.wait(lambda: c.reject is not None, 32)
        self.check("content_join.silent-refused-at-the-deadline", ok and "did not answer this server's content and added-buff check in time" in c.reject[0]
                   and 22 <= time.time() - t0 <= 31 and f"lab peer {pid} passed the gate" not in self.log_since(m),
                   f"{c.reject} after {time.time() - t0:.1f} s")

    def t_hotload(self):
        """A mod loaded while Kiln clients are in adds a template, and an entity of it is spawned at once. A client gets that
        entity only after the content state that defines the template: kiln.net keeps it back until the client acks a state
        built after the template came. Needs --lab, kiln/staged/creaturetweaks (not in kiln/mods) and no other mod adding
        templates. Each fake client stands for the player of a free slot, where the game's own relevance step shows what
        would go out to it."""
        mod, guid = "creaturetweaks", "6b1e0c52-93a4-4f7e-b2d8-1c5a7e9f3d40"
        if not self.lab:
            print("SKIP hotload: needs --lab", flush=True)
            return
        staged = os.path.join(self.lab, "kiln", "staged", mod)
        live = os.path.join(self.lab, "kiln", "mods", mod)
        if not os.path.isdir(staged) or os.path.isdir(live):
            print(f"SKIP hotload: needs {mod} in kiln/staged and not in kiln/mods", flush=True)
            return
        ctl = ready_client(self.port, "hl-ctl", self.verbose)
        g = self.gate_status(ctl)
        if int(g.get("caps", "0")) & 2 == 0 or "newer" not in g:
            print(f"SKIP hotload: no withholding on this build ({g})", flush=True)
            return
        with_content = [c for c in CHANNELS if c[0] != "kiln:content"] + [("kiln:content", "1", False)]
        without = [c for c in CHANNELS if c[0] != "kiln:content"]

        def ctl_kv(c, cmd):
            r = (self.control(c, cmd) or "").removeprefix("control:")
            return dict(kv.split("=", 1) for kv in r.split()) if "=" in r else {}

        def join(name, channels, slot):
            m = self.log_mark()
            c = ContentClient(self.port, name, self.verbose)
            c.hello(FULL_MODS, channels)
            c.wait(lambda: c.welcome is not None, 8)
            b = ctl_kv(c, f"gate-bind {slot}")
            return c, b.get("peer", "?"), m

        def heap(slot, *es):
            """The slot's heap size, then after the relevance step with each entity new in turn (one server step)."""
            r = ctl_kv(ctl, f"gate-q {slot} " + " ".join(str(e) for e in es))
            return [int(x) for x in r.get("heap", "-1").split(",")] if r.get("rc") == "0" else [-1] * (len(es) + 1)

        def lines(mark, *texts):
            return [l for l in self.log_since(mark).splitlines() if all(t in l for t in texts)]

        # A acks every state, as a Kiln client does; B has no content sync (an older Kiln); C stops acking after the first.
        a, pa, _ = join("hl-a", with_content, 15)
        b, pb, _ = join("hl-b", without, 14)
        c, pc, _ = join("hl-c", with_content, 13)
        for x in (a, c):
            x.wait(lambda: x.states, 8)
            if x.states:
                x.ack(x.states[-1]["id"])
        b.pump(1.5)
        g = self.gate_status(ctl)
        self.check("hotload.before.clients-cleared", a.states and c.states and (int(g.get("slots", "0")) >> 13) & 7 == 0, str(g))
        first = {x.name: x.states[-1]["id"] for x in (a, c) if x.states}
        # an entity of a Kiln-only template the clients already have, when the lab has one: it keeps going out meanwhile
        known = 0
        audit = (self.control(ctl, "gate-audit") or "").removeprefix("control:")
        for name in (json.loads(audit)["kiln"] if audit.startswith("{") else [])[:6]:
            self.control(ctl, f"gate-spawn {name}")
            for _ in range(40):
                e = (self.control(ctl, f"gate-entity {name}") or "").removeprefix("control:")
                if e != "pending":
                    break
                time.sleep(0.25)
            if e.startswith("{") and json.loads(e)["withheld"] == 1:
                known = json.loads(e)["id"]
                break
        if not known:
            print("note: no Kiln-only entity here before the hot load: the known-template case needs a lab with one", flush=True)
        if audit.startswith("{"):
            time.sleep(5.5)  # the audit made kiln.spawn read the game's templates; it reads them again at most every 5 s
        os.rename(staged, live)
        mark = self.log_mark()
        try:
            r = (self.control(ctl, f"gate-hotload {mod} {guid}") or "").removeprefix("control:")
            st = {}
            end = time.time() + 20
            while time.time() < end:
                rs = (self.control(ctl, "gate-hotload-state") or "").removeprefix("control:")
                st = json.loads(rs) if rs.startswith("{") else {}
                if st.get("elite") and all(st.get("game", [0])):
                    break
                time.sleep(0.1)
            elite = st.get("elite", 0)
            self.check("hotload.spawned-at-once", elite != 0 and st["spawnStep"] - st["seenStep"] <= 2, f"{r}; {json.dumps(st)}")
            if not elite:
                return
            v1, v2, v3 = st["game"]
            # A, right away: a game entity goes in, the elite stays out
            ha = heap(15, v1, elite)
            self.check("hotload.a.kept-back", ha[0] >= 0 and ha[1] == ha[0] + 1 and ha[2] == ha[1], f"heap {ha}: the game entity goes in, the elite doesn't")
            if known:
                hk = heap(15, known)
                self.check("hotload.a.known-template-goes-out", hk[0] >= 0 and hk[1] == hk[0] + 1, f"heap {hk}: entity {known} of a template it had")
            hc = heap(13, v1, elite)
            self.check("hotload.c.kept-back", hc[0] >= 0 and hc[1] == hc[0] + 1 and hc[2] == hc[1], f"heap {hc}")
            time.sleep(0.3)
            note = lines(mark, pa, "slot 15", guid, "waits for its next one")
            self.check("hotload.a.logged", bool(note), str(lines(mark, "waits for its next one"))[-300:])
            g = self.gate_status(ctl)
            self.check("hotload.newer-slots", (int(g.get("newer", "0")) >> 13) & 5 == 5, str(g))
            # A gets the state that defines the template
            a.wait(lambda: any(x["id"] != first["hl-a"] for x in a.states), 6)
            new = next((x for x in reversed(a.states) if x["id"] != first["hl-a"]), None)
            has_def = new is not None and new.get("raw") is not None and (guid.encode() in new["raw"] or b"Kiln_Elite_Vukah" in new["raw"])
            self.check("hotload.a.state-defines-it", has_def, f"{len(a.states)} state(s); new {new and hex(new['id'])}")
            if new is None:
                return
            # an ack of its old state, which lacks the template, keeps the elite back
            a.ack(first["hl-a"])
            a.pump(0.8)
            h2 = heap(15, v2)
            self.check("hotload.a.old-ack-keeps-it", h2[0] >= 0 and h2[1] == h2[0] + 1 and not lines(mark, pa, "cleared again") and
                       bool(lines(mark, pa, "is not the one served now")), f"heap {h2}: the game entity only")
            # its ack of the new state: the elite goes out with the next entity, after the definition
            t_ack = time.time()
            a.ack(new["id"])
            a.wait(lambda: bool(lines(mark, pa, "cleared again")), 3)
            cleared = lines(mark, pa, "cleared again")
            self.check("hotload.a.cleared-by-ack", bool(cleared) and "1 kept-back entity" in cleared[0] and not lines(mark, pa, "no content ack"),
                       str(cleared)[-300:])
            h3 = heap(15, v3)
            self.check("hotload.a.sent-after-ack", h3[0] >= 0 and h3[1] == h3[0] + 2, f"heap {h3}: the game entity and the elite")
            # order in the server's log: registered, spawned, kept back, state sent to A, A's ack, cleared, and A had the
            # definition before it acked
            log = self.log_since(mark).splitlines()
            def at(*texts):
                hit = next((l for l in log if all(t in l for t in texts)), None)
                return log_time(hit) if hit else None
            order = [("template registered", at("Kiln_Elite_Vukah", "registered in the server world")),
                     ("elite spawned", at("hot load: template", "entity")),
                     ("kept from A", at("slot 15", "waits for its next one")),
                     ("state sent to A", at(f"content state {new['id']:08x}", "sent to")),
                     ("A acked it", at(f"content state {new['id']:08x} applied")),
                     ("A cleared", at(pa, "cleared again"))]
            t = dict(order)
            before = [("template registered", "elite spawned"), ("elite spawned", "kept from A"), ("kept from A", "A cleared"),
                      ("state sent to A", "A acked it"), ("A acked it", "A cleared")]
            ok = all(v is not None for v in t.values()) and all(t[x] <= t[y] for x, y in before) and new["at"] <= t_ack
            print("hotload order: " + ", ".join(f"{n} {t:.3f}" if t is not None else f"{n} -" for n, t in order), flush=True)
            self.check("hotload.order", ok, str(order))
            # B can't ack: it gets the elite at once again, at kiln.net's next clear (Kiln.Network's 1 s tick)
            end = time.time() + 3
            while time.time() < end and not lines(mark, pb, "cleared again"):
                time.sleep(0.2)
            self.check("hotload.b.no-sync-cleared", bool(lines(mark, pb, "cleared again")), str(lines(mark, pb))[-300:])
            hb = heap(14, v2, elite)
            self.check("hotload.b.sent", hb[0] >= 0 and hb[2] == hb[0] + 2, f"heap {hb}")
            # C never acks the new state: definitionsWaitSeconds sends it anyway
            end = time.time() + 8
            while time.time() < end and not lines(mark, pc, "no content ack"):
                c.pump(0.2)
            self.check("hotload.c.deadline", bool(lines(mark, pc, "no content ack")) and bool(lines(mark, pc, "cleared again")), str(lines(mark, pc))[-300:])
            hc2 = heap(13, v2)
            self.check("hotload.c.sent-at-deadline", hc2[0] >= 0 and hc2[1] == hc2[0] + 2, f"heap {hc2}: the game entity and the elite")
        finally:
            self.control(ctl, "gate-hotload-end")
            self.control(ctl, "gate-cleanup")
            for x in (a, b, c):
                self.control(x, "gate-bind none")
            end = time.time() + 5
            while time.time() < end and f"{mod} unloaded" not in self.log_since(mark):
                time.sleep(0.2)
            if os.path.isdir(live) and not os.path.exists(staged):
                os.rename(live, staged)

    def t_status(self):
        c = ready_client(self.port, "status", self.verbose)
        r = self.control(c, "status")
        self.check("server.status", r is not None and "fail=0" in r, repr(r))


class NativeAdmissionTests(unittest.TestCase):
    """Host tests of the production gate bodies; no game, Windows runtime or socket.

    Run with python3 -m unittest tools.nettest.nettest.NativeAdmissionTests.
    """

    SOURCE = Path(__file__).resolve().parents[2] / "native/services/net/net.cpp"

    @classmethod
    def harness(cls):
        """The production gate, kick and ending bodies of net.cpp on stubs of the game and of the rest of kiln.net."""
        source = cls.SOURCE.read_text()

        def function(signature):
            start = source.index(signature)
            return source[start:source.index("\n}", start) + 2]

        def struct(signature):
            start = source.index(signature)
            return source[start:source.index("\n};", start) + 3]

        def constant(name):
            return re.search(r"constexpr \w+ %s = (\d+);" % name, source).group(0)

        harness = r"""
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <vector>
#include <cstdio>
using KilnPeer = uint32_t;
using KilnResult = int;
constexpr int KILN_OK=0, KILN_ERR_INVALID_ARGUMENT=1, KILN_ERR_NOT_FOUND=2, KILN_ERR_UNAVAILABLE=3, KILN_ERR_WRONG_THREAD=4, KILN_ERR_INTERNAL=7;
constexpr uint32_t KILN_NET_GATE_OFF=0, KILN_NET_GATE_HOLD=1, KILN_NET_GATE_HOLD_ALL=2;
constexpr uint32_t KILN_NET_PEER_LAB=0x80000000u;
constexpr int KILN_LOG_INFO=3, KILN_LOG_WARN=2, KILN_LOG_ERROR=1;
constexpr uint8_t kLoginGameplayReady=2;
constexpr uint64_t kHoldCapMs=30000;
std::mutex g_mu;
std::atomic<uint32_t> g_gate_mode{2};
std::set<KilnPeer> g_proved, g_let_in, g_refused;
std::map<KilnPeer, uint64_t> g_held;
uint64_t clock_ms=0;
uint64_t now_ms() { return clock_ms; }
template<class... Args> void logf(int, const char*, Args...) {}
int admissions=0, refusals=0, session_kicks=0;
bool login_failure_works=false, session_kick_works=true;
bool g_can_kick=true, g_can_disconnect=true, g_server_role=true;
std::atomic<uint32_t> g_lab_kick_fail{0};
bool on_server_thread() { return true; }
namespace knet {
using MachineLoginFn = void(*)();
struct MachineSlot { KilnPeer peer=0; uint8_t flags=0; };
struct Record { uint32_t connection=0, peer=0, entity=0, slot=0, state=0; char name[64]{}; };
int read_machine_slots(uintptr_t, MachineSlot*, int) { return 0; }
int read_records(uintptr_t, Record*, int) { return 0; }
bool machine_login(MachineLoginFn, uintptr_t, KilnPeer, uint8_t) { ++admissions; return true; }
bool login_failure(uintptr_t, KilnPeer, uint8_t) { ++refusals; return login_failure_works; }
bool session_kick(uintptr_t, uint32_t) { ++session_kicks; return session_kick_works; }
}
struct Hook {
    explicit operator bool() const { return true; }
    template<class T> T original() { return nullptr; }
} g_machine_login;
constexpr int KILN_WORLD_STOPPING=2, KILN_WORLD_CLIENT=1, KILN_WORLD_SERVER=0, KILN_NET_PEER_DOWN=2;
#define KILN_CALL
struct KilnWorldEvent { int event, kind; };
struct Event { KilnPeer peer; uint32_t kind; };
struct Frame {};
constexpr uint32_t KILN_NET_TRANSPORT_GAME=1, KILN_NET_PEER_UP=1;
bool g_have_players=false;
struct Peer {
    KilnPeer id=0;
    uint32_t transport=KILN_NET_TRANSPORT_GAME;
    uint64_t lab_key=0;
    bool bound=false;
    uint64_t up_ms=0;
    uint8_t slot_flags=0;
    bool has_player=false;
    knet::Record rec{};
};
std::map<KilnPeer, Peer> g_peers;
std::map<uint64_t, KilnPeer> g_lab_by_key;
std::vector<Frame> g_inbox;
std::vector<std::pair<KilnPeer, uint32_t>> g_pending_events;
std::set<KilnPeer> g_cleared;
size_t g_inbox_bytes=0, downs=0;
std::atomic<uintptr_t> g_gs{1};
std::atomic<bool> g_server_seen{true};
void forget_slot(uint32_t) {}
void recompute_withheld_locked() {}
void deliver(const std::vector<Event>& events, std::vector<Frame>&, bool) { downs+=events.size(); }
void client_set_up(bool, uintptr_t) {}
void client_deliver() {}
constexpr int KILN_WORLD_STARTED=1;
// kiln.net's outbound gate (outbound.h): open unless a test closes it
struct OutboundStub {
    bool shutdown=false, down=false;
    size_t queued=0;  // frames in the retry queue
    bool server_open() const { return !shutdown && !down; }
    bool server_world_down() const { return down; }
    size_t server_world_stopped() { down=true; size_t n=queued; queued=0; return n; }
    void server_world_started() { down=false; }
} g_out;
void log_traffic(const Peer&, const char*) {}
constexpr bool is_local_machine(KilnPeer peer) { return (peer & KILN_NET_PEER_LAB) == 0 && (peer & 0x7F) == 0; }
"""
        harness += constant("kEndWaitMs") + "\n" + constant("kEndTries") + "\n" + struct("struct Ending {") + "\n"
        harness += "std::map<KilnPeer, Ending> g_ending;\n"
        for signature in ("bool gate_admit_locked(", "void forget_lab_locked(", "bool send_login_failure(", "KilnResult end_refused(",
                          "void gate_pump(", "void refresh_game_peers(", "void server_stopped(", "void KILN_CALL on_world_event(",
                          "void watch_ending(", "KilnResult KILN_CALL t_kick("):
            harness += function(signature) + "\n"
        harness += '#define CHECK(test, message) do { if (!(test)) { std::fprintf(stderr, "%s\\n", message); return 1; } } while(0)\n'
        return harness

    def run_harness(self, main):
        with tempfile.TemporaryDirectory() as directory:
            cpp = Path(directory) / "gate.cpp"
            binary = Path(directory) / "gate-test"
            cpp.write_text(self.harness() + main)
            build = subprocess.run(["c++", "-std=c++17", str(cpp), "-o", str(binary)], capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)

    def test_gate_holds_and_timeout_never_admits_after_a_failed_refusal(self):
        self.run_harness(r"""
int main() {
    g_can_disconnect=false;  // nothing ends a refused peer on this build
    g_proved.insert(0x81);
    CHECK(!gate_admit_locked(0x81), "proved peer bypassed hold-all");
    clock_ms=100;
    CHECK(!gate_admit_locked(0x81) && g_held.at(0x81)==0, "repeated Ready extended hold");
    CHECK(!gate_admit_locked(0x82), "second peer bypassed hold-all");
    for (KilnPeer peer=0x83; peer<=0x90; ++peer)
        CHECK(!gate_admit_locked(peer), "concurrent peer bypassed hold-all");
    gate_pump(1);
    CHECK(admissions==0, "world entered while held");
    g_let_in.insert(0x82);
    gate_pump(1);
    CHECK(admissions==1 && g_held.size()==15 && g_held.count(0x81), "releasing one peer released another");
    clock_ms=kHoldCapMs+1;
    gate_pump(1);
    CHECK(refusals==1, "deadline did not attempt refusal");
    CHECK(admissions==1, "failed refusal admitted the held peer");
    g_gate_mode=KILN_NET_GATE_OFF;
    CHECK(!gate_admit_locked(0x81), "refused peer retried Ready and entered");
    std::vector<Event> events;
    refresh_game_peers(events);
    CHECK(g_refused.empty(), "peer that vanished before UP retained its refusal");
    g_peers[0x81]=Peer{};
    g_refused.insert(0x81);
    g_out.queued=1;
    g_held[0x81]=clock_ms;
    KilnWorldEvent stop{KILN_WORLD_STOPPING, KILN_WORLD_SERVER};
    on_world_event(&stop, nullptr);
    CHECK(g_gs==0 && !g_server_seen, "stopped server retained its game pointer");
    CHECK(g_peers.empty() && g_held.empty() && g_refused.empty() && g_out.queued==0, "stopped server retained admission state");
    CHECK(!g_out.server_open(), "the server role sends after the world's stop");
    g_held[0x83]=clock_ms; g_let_in.insert(0x83);
    gate_pump(1);
    CHECK(admissions==1, "a held Gameplay Ready went on after the world's stop");
    g_held.clear(); g_let_in.clear();
    KilnWorldEvent start{KILN_WORLD_STARTED, KILN_WORLD_SERVER};
    on_world_event(&start, nullptr);
    CHECK(g_out.server_open(), "the next server world did not reopen the server role");
    CHECK(downs==1, "stopped server did not notify managed admission of DOWN");
    g_gate_mode=KILN_NET_GATE_HOLD_ALL;
    CHECK(!gate_admit_locked(0x81), "new server session inherited an admission exemption");
}
""")

    def test_a_refused_peer_the_login_failure_cannot_reach_is_ended_by_the_session_kick_or_stays_blocked(self):
        self.run_harness(r"""
int main() {
    // kick without the login failure on this build: the session kick ends it; refused for good meanwhile
    g_can_kick=false;
    g_peers[0x81]=Peer{0x81};
    CHECK(!gate_admit_locked(0x81) && g_held.count(0x81), "not held");
    CHECK(t_kick(0x81, 1)==KILN_OK, "session kick did not answer ok");
    CHECK(refusals==0 && session_kicks==1, "login failure called without net.kick, or no session kick");
    CHECK(g_refused.count(0x81) && g_ending.count(0x81) && !g_ending[0x81].blocked && !g_held.count(0x81), "ending state wrong");
    g_gate_mode=KILN_NET_GATE_OFF;
    CHECK(!gate_admit_locked(0x81), "a peer being ended entered the world");
    gate_pump(1);
    CHECK(admissions==0, "a peer being ended was let in");
    // another kick while its session kick is under way: no second one
    clock_ms=1000;
    CHECK(t_kick(0x81, 1)==KILN_OK && session_kicks==1, "a second session kick inside the wait");
    // still here after the wait: one more, then blocked, never a third
    clock_ms=kEndWaitMs+1;
    watch_ending(1);
    CHECK(session_kicks==2 && !g_ending[0x81].blocked, "no second try after the wait");
    clock_ms=2*kEndWaitMs+2;
    watch_ending(1);
    CHECK(session_kicks==2 && g_ending[0x81].blocked, "not blocked after the last try");
    CHECK(t_kick(0x81, 1)==KILN_ERR_INTERNAL && session_kicks==2, "a blocked peer was kicked again");
    CHECK(!gate_admit_locked(0x81), "a blocked peer entered the world");
    // gone: everything about it goes
    std::vector<Event> events;
    refresh_game_peers(events);
    CHECK(!g_ending.count(0x81) && !g_refused.count(0x81) && !g_peers.count(0x81), "a peer that left kept its ending state");

    // no session kick on this build either: blocked at once, logged once, never let in
    g_can_disconnect=false;
    g_peers[0x82]=Peer{0x82};
    CHECK(t_kick(0x82, 1)==KILN_ERR_UNAVAILABLE && session_kicks==2, "no net.disconnect but a session kick, or a wrong answer");
    CHECK(g_refused.count(0x82) && g_ending[0x82].blocked, "not refused and blocked");
    CHECK(!gate_admit_locked(0x82), "blocked peer entered with the gate off");
    CHECK(t_kick(0x82, 1)==KILN_ERR_UNAVAILABLE, "second kick of a blocked peer");

    // the login failure faults and so does the session kick
    g_can_kick=true; g_can_disconnect=true; session_kick_works=false;
    g_peers[0x83]=Peer{0x83};
    CHECK(t_kick(0x83, 1)==KILN_ERR_INTERNAL && refusals==1 && session_kicks==3, "fault path wrong");
    CHECK(g_refused.count(0x83) && g_ending[0x83].blocked, "faulted session kick not blocked");

    // the login failure works: nothing else runs
    login_failure_works=true; session_kick_works=true;
    g_peers[0x84]=Peer{0x84};
    CHECK(t_kick(0x84, 1)==KILN_OK && refusals==2 && session_kicks==3 && !g_ending.count(0x84) && g_refused.count(0x84), "a working kick ran the fallback");

    // the gate's own time limit with no login failure: the session kick ends it too
    login_failure_works=false;
    g_gate_mode=KILN_NET_GATE_HOLD_ALL;
    g_peers[0x85]=Peer{0x85};
    clock_ms=100*kEndWaitMs;
    CHECK(!gate_admit_locked(0x85), "not held");
    clock_ms+=kHoldCapMs+1;
    gate_pump(1);
    CHECK(refusals==3 && session_kicks==4 && g_ending.count(0x85) && !g_ending[0x85].blocked && admissions==0, "time limit did not use the session kick");

    // lab peers: the switch fails the login failure; the fallback forgets the peer (DOWN), switch 2 blocks it
    const KilnPeer lab1=KILN_NET_PEER_LAB|1, lab2=KILN_NET_PEER_LAB|2;
    g_peers[lab1]=Peer{lab1}; g_peers[lab2]=Peer{lab2};
    g_lab_kick_fail=1;
    CHECK(t_kick(lab1, 1)==KILN_OK && !g_peers.count(lab1) && !g_ending.count(lab1) && session_kicks==4, "lab fallback did not forget the peer");
    CHECK(!g_pending_events.empty() && g_pending_events.back().first==lab1, "lab fallback sent no DOWN");
    g_lab_kick_fail=2;
    CHECK(t_kick(lab2, 1)==KILN_ERR_UNAVAILABLE && g_peers.count(lab2) && g_refused.count(lab2) && g_ending[lab2].blocked, "lab switch 2 did not block");
    CHECK(!gate_admit_locked(lab2), "blocked lab peer entered");
    g_lab_kick_fail=0;
    CHECK(t_kick(lab2, 1)==KILN_OK && !g_peers.count(lab2), "lab kick with the switch off");
    // a game peer under switch 1 takes the fallback even with a working login failure
    g_lab_kick_fail=1; login_failure_works=true;
    g_peers[0x86]=Peer{0x86};
    CHECK(t_kick(0x86, 1)==KILN_OK && refusals==3 && session_kicks==5 && g_ending.count(0x86), "switch 1 did not fail the login failure");
    // a server stop forgets every ending
    KilnWorldEvent stop{KILN_WORLD_STOPPING, KILN_WORLD_SERVER};
    on_world_event(&stop, nullptr);
    CHECK(g_ending.empty(), "server stop kept ending state");
}
""")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=25881)
    ap.add_argument("--only", default="")
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--lab", help="lab server dir (enables the hot-reload test through kiln/control)")
    ap.add_argument("--game-templates", type=int, default=0, help="templates of a lab without mods, for the withheld audit (kiln.spawn logs it)")
    ap.add_argument("--missing", default="", help="null-item: item ids (u32, decimal or 0x..., comma separated) a Kiln peer reports it lacks "
                    "(kiln:content message 3, flags 1); runs only that test, for mods/tests/repl-test's part missing-items")
    ap.add_argument("--hold", type=int, default=30, help="with --missing: seconds the peer stays connected")
    ap.add_argument("--no-report", action="store_true", help="with --missing: join as a Kiln build without the report (the part's other peer)")
    a = ap.parse_args()
    s = Suite(a.port, a.verbose, a.lab, a.game_templates, a.missing, a.hold, a.no_report)
    probe_server(a.port)
    order = ["handshake", "echo", "json", "fragments", "oversize", "garbage", "broadcast", "channel_mismatch", "ping",
             "rate_limit", "policy", "advert", "missing_mod", "vanilla", "admission", "admission_fallback", "withheld", "definitions", "content_join", "hotload", "reload", "netsample", "status"]
    only = [x for x in a.only.split(",") if x]
    if a.missing:
        only = ["missing"]
        order = ["missing"]
    for name in order:
        if only and name not in only:
            continue
        t0 = time.time()
        try:
            getattr(s, "t_" + name)()
        except SystemExit:
            raise
        except Exception as e:  # a crashed test is a FAIL, the rest still runs
            s.check(name, False, f"{type(e).__name__}: {e}")
        if a.verbose:
            print(f"  ({name}: {time.time() - t0:.1f} s)", flush=True)
    print(f"nettest: {s.passed} PASS, {s.failed} FAIL", flush=True)
    sys.exit(1 if s.failed else 0)


if __name__ == "__main__":
    main()
