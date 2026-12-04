#!/usr/bin/env python3
"""A small MQTT 3.1.1 broker for testing the CMM366A on the Mac (QoS 0, retained messages, last
will, keepalive: a client silent for 1.5 times its keepalive is dropped and its will published;
a new connection with a live client's id closes the old one first, its will published, as
brokers do; one line per packet). Never prints a password.

usage: tools/mqtt_broker.py [--port N] [--user NAME --password-file FILE] [--refuse-login]
                            [--drop-after S] [--no-pingresp] [--birth-after S] [--secs S]
                            [--report FILE]
                            [--retain TOPIC=PAYLOAD] [--publish-after S TOPIC=PAYLOAD ...]
       tools/mqtt_broker.py --selftest

  --port N             listen on N (default 18830), all interfaces
  --user, --password-file   require this login (FILE: a password= line, or the password alone);
                       a wrong one gets CONNACK 5 (not authorized)
  --refuse-login       answer every CONNECT with CONNACK 5
  --drop-after S       close each connection S seconds after its CONNACK, without a word (the
                       client's last will is published, as when a broker or link fails)
  --no-pingresp        never answer PINGREQ
  --birth-after S      S seconds after a client subscribes to <prefix>/status, publish "online"
                       there (Home Assistant restarting)
  --secs S             stop after S seconds (default: run until Ctrl-C)
  --report FILE        at the end, check the retained messages as Home Assistant would and
                       write the findings (also printed)
  --retain TOPIC=PAYLOAD   store PAYLOAD as TOPIC's retained message at the start (a stale
                       command left on the broker, say): a client subscribing gets it with
                       RETAIN set
  --publish-after S TOPIC=PAYLOAD
                       S seconds after a client subscribes to TOPIC, send it PAYLOAD there, not
                       retained (another client's command); may be given more than once

Python standard library only.
"""
import json
import re
import socket
import sys
import threading
import time

T0 = time.monotonic()
LOCK = threading.Lock()
RETAINED = {}              # topic -> payload (bytes)
CLIENTS = []               # live connections
COUNTS = {"config": 0, "state": 0, "connects": 0, "wills": 0}


def log(*a):
    print(f"{time.monotonic() - T0:8.3f}", *a, flush=True)


def enc_len(n):
    out = bytearray()
    while True:
        b, n = n % 128, n // 128
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def packet(first, body):
    return bytes([first]) + enc_len(len(body)) + body


def utf8(s):
    b = s.encode() if isinstance(s, str) else s
    return len(b).to_bytes(2, "big") + b


def publish_packet(topic, payload, retain):
    return packet(0x30 | (1 if retain else 0), utf8(topic) + payload)


def matches(filt, topic):
    f, t = filt.split("/"), topic.split("/")
    for i, part in enumerate(f):
        if part == "#":
            return True
        if i >= len(t) or (part != "+" and part != t[i]):
            return False
    return len(f) == len(t)


def short(b):
    s = b[:60].decode(errors="replace")
    return repr(s + ("…" if len(b) > 60 else ""))


class Conn:
    def __init__(self, sock, opts):
        self.s, self.o = sock, opts
        self.subs, self.will, self.id = [], None, "?"
        self.clean_end = False
        self.t_up = None
        self.keep = 0              # the client's keepalive, s
        self.t_rx = 0              # its last packet
        self.ended = False

    def send(self, b):
        try:
            self.s.sendall(b)
        except OSError:
            pass

    def read_packet(self):
        h = self.s.recv(1)                    # may time out (nothing read yet): the caller waits on
        if not h:
            return None
        t = self.s.gettimeout()
        self.s.settimeout(10)                 # the rest of the packet is on its way
        try:
            return self.read_rest(h)
        finally:
            self.s.settimeout(t)

    def read_rest(self, h):
        n, mult = 0, 1
        for _ in range(4):
            b = self.s.recv(1)
            if not b:
                return None
            n += (b[0] & 0x7F) * mult
            mult *= 128
            if not b[0] & 0x80:
                break
        else:
            raise ValueError("bad remaining length")
        body = b""
        while len(body) < n:
            k = self.s.recv(n - len(body))
            if not k:
                return None
            body += k
        return h[0], body

    def on_connect(self, body):
        if body[:6] != b"\x00\x04MQTT" or body[6] != 4:
            log("CONNECT with a bad protocol name or level")
            return False
        flags, keep = body[7], int.from_bytes(body[8:10], "big")
        self.keep = keep
        at = 10

        def field():
            nonlocal at
            k = int.from_bytes(body[at:at + 2], "big")
            v = body[at + 2:at + 2 + k]
            at += 2 + k
            return v
        self.id = field().decode(errors="replace")
        if flags & 0x04:
            wt, wm = field().decode(errors="replace"), field()
            self.will = (wt, wm, bool(flags & 0x20))
        user = field().decode(errors="replace") if flags & 0x80 else None
        pw = field().decode(errors="replace") if flags & 0x40 else None
        good = not self.o["refuse"] and (self.o["user"] is None or (user == self.o["user"] and pw == self.o["password"]))
        log(f"CONNECT id={self.id} keepalive={keep} clean={bool(flags & 2)} user={'yes' if user is not None else 'no'} "
            f"password={'yes' if pw is not None else 'no'} will={self.will[0] if self.will else None} -> "
            f"{'accepted' if good else 'refused (5)'}")
        if good:
            with LOCK:
                old = [c for c in CLIENTS if c is not self and c.id == self.id and c.t_up is not None]
            for c in old:
                log(f"TAKEOVER {self.id}: closing its old connection")
                c.end()
        self.send(packet(0x20, bytes([0, 0 if good else 5])))
        if good:
            with LOCK:
                COUNTS["connects"] += 1
            self.t_up = time.monotonic()
        return good

    def on_publish(self, first, body):
        k = int.from_bytes(body[:2], "big")
        topic = body[2:2 + k].decode(errors="replace")
        qos, retain = (first >> 1) & 3, bool(first & 1)
        payload = body[2 + k + (2 if qos else 0):]
        kind = "config" if topic.endswith("/config") else "state" if topic.endswith("/state") else None
        with LOCK:
            if kind:
                COUNTS[kind] += 1
            if retain:
                if payload:
                    RETAINED[topic] = payload
                else:
                    RETAINED.pop(topic, None)
            targets = [c for c in CLIENTS if c is not self and any(matches(f, topic) for f in c.subs)]
        log(f"PUBLISH {topic} ({len(payload)} bytes{', retained' if retain else ''}) {short(payload)}")
        for c in targets:
            c.send(publish_packet(topic, payload, False))

    def on_subscribe(self, body):
        pid, at, granted, new = body[:2], 2, bytearray(), []
        while at < len(body):
            k = int.from_bytes(body[at:at + 2], "big")
            f = body[at + 2:at + 2 + k].decode(errors="replace")
            at += 3 + k
            new.append(f)
            granted.append(0)
        self.subs += new
        log(f"SUBSCRIBE {', '.join(new)}")
        self.send(packet(0x90, pid + bytes(granted)))
        with LOCK:
            keep = [(t, p) for t, p in RETAINED.items() if any(matches(f, t) for f in new)]
        for t, p in keep:
            self.send(publish_packet(t, p, True))
        for f in new:
            if f.endswith("/status") and self.o["birth"] is not None:
                threading.Timer(self.o["birth"], self.birth, (f,)).start()
        for f in new:
            for s, t, p in self.o.get("pubs", ()):
                if f == t:
                    threading.Timer(s, self.later, (t, p)).start()

    def birth(self, topic):
        log(f"BIRTH: online on {topic} (Home Assistant restarting)")
        self.send(publish_packet(topic, b"online", False))

    def later(self, topic, payload):
        log(f"PUBLISH-AFTER: {short(payload)} on {topic} (another client's command)")
        self.send(publish_packet(topic, payload, False))

    def run(self):
        try:
            p = self.read_packet()
            if not p or p[0] >> 4 != 1 or not self.on_connect(p[1]):
                return
            self.s.settimeout(0.2)
            self.t_rx = time.monotonic()
            while True:
                now = time.monotonic()
                if self.o["drop"] is not None and now - self.t_up >= self.o["drop"]:
                    log(f"DROP {self.id}: closing without a word")
                    return
                if self.keep and now - self.t_rx > 1.5 * self.keep:
                    log(f"KEEPALIVE {self.id}: nothing for {now - self.t_rx:.0f} s (1.5 x {self.keep} s), closing")
                    return
                try:
                    p = self.read_packet()
                except socket.timeout:
                    continue
                if p is None:
                    return
                self.t_rx = time.monotonic()
                first, body = p
                t = first >> 4
                if t == 3:
                    self.on_publish(first, body)
                elif t == 8:
                    self.on_subscribe(body)
                elif t == 12:
                    log("PINGREQ" + (" (not answered)" if self.o["no_ping"] else ""))
                    if not self.o["no_ping"]:
                        self.send(packet(0xD0, b""))
                elif t == 14:
                    log(f"DISCONNECT {self.id}")
                    self.clean_end = True
                    return
                else:
                    log(f"packet type {t} ({len(body)} bytes), ignored")
        except (OSError, ValueError, IndexError) as e:
            if not self.ended:                    # not after a takeover closed it
                log(f"connection error: {e}")
        finally:
            self.end()

    def end(self):
        with LOCK:
            if self.ended:
                return
            self.ended = True
            if self in CLIENTS:
                CLIENTS.remove(self)
        if self.will and not self.clean_end and self.t_up is not None:
            wt, wm, wr = self.will
            log(f"WILL {wt} = {short(wm)}{' (retained)' if wr else ''}")
            with LOCK:
                COUNTS["wills"] += 1
                if wr:
                    RETAINED[wt] = wm
                targets = [c for c in CLIENTS if any(matches(f, wt) for f in c.subs)]
            for c in targets:
                c.send(publish_packet(wt, wm, False))
        try:
            self.s.close()
        except OSError:
            pass
        log(f"closed {self.id}")


def serve(opts, ready=None):
    ls = socket.socket()
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("", opts["port"]))
    ls.listen(4)
    ls.settimeout(0.5)
    log(f"listening on port {ls.getsockname()[1]}")
    if ready:
        ready(ls.getsockname()[1])
    end = time.monotonic() + opts["secs"] if opts["secs"] else None
    try:
        while end is None or time.monotonic() < end:
            try:
                s, a = ls.accept()
            except socket.timeout:
                continue
            log(f"connection from port {a[1]}")
            c = Conn(s, opts)
            with LOCK:
                CLIENTS.append(c)
            threading.Thread(target=c.run, daemon=True).start()
    except KeyboardInterrupt:
        pass
    ls.close()


CONFIG = re.compile(r"^(.+)/(sensor|binary_sensor|switch)/(cmm366a_[0-9a-f]{6})/([a-z0-9_]+)/config$")
SWITCH = re.compile(r"^(.+)/switch/(cmm366a_[0-9a-f]{6})/relay/config$")


def report():
    """The retained messages, checked as Home Assistant would read them."""
    out, bad = [], []
    with LOCK:
        ret = dict(RETAINED)
    configs = {t: p for t, p in ret.items() if CONFIG.match(t)}
    nodes = {CONFIG.match(t).group(3) for t in configs}
    ids = []
    for t, p in sorted(configs.items()):
        try:
            j = json.loads(p)
        except ValueError:
            bad.append(f"config not JSON: {t}")
            continue
        ids.append(j.get("uniq_id"))
        for k in ("name", "uniq_id", "stat_t", "dev"):
            if k not in j:
                bad.append(f"config without {k}: {t}")
    if len(set(ids)) != len(ids):
        bad.append("uniq_id repeated")
    # 110 controller entities, the link, the USB power's switch and the CMM366A's 23; and the
    # relay's switch while relay_control is on
    want = 136 if any(SWITCH.match(t) for t in configs) else 135
    out.append(f"discovery configs: {len(configs)} (want {want}), nodes: {', '.join(sorted(nodes)) or 'none'}")
    for n in sorted(nodes):
        base = f"cmm366a/{n}"
        st = ret.get(base + "/state")
        if st is None:
            out.append("state: none retained")
            bad.append("no retained state")
        else:
            try:
                j = json.loads(st)
                out.append(f"state: {len(j)} values (want 110), {len(st)} bytes")
                if len(j) != 110:
                    bad.append("state does not hold 110 values")
            except ValueError:
                bad.append("state not JSON")
        for k in ("status", "controller", "usb"):
            if base + "/" + k not in ret:
                bad.append("no retained " + k)
        cm = ret.get(base + "/cmm")
        if cm is None:
            out.append("cmm: none retained")
            bad.append("no retained cmm")
        else:
            try:
                j = json.loads(cm)
                out.append(f"cmm: {len(j)} values (want 23)")
                if len(j) != 23:
                    bad.append("cmm does not hold 23 values")
            except ValueError:
                bad.append("cmm not JSON")
        out.append(f"status: {ret.get(base + '/status', b'none').decode(errors='replace')}")
        out.append(f"controller: {ret.get(base + '/controller', b'none').decode(errors='replace')}")
        out.append(f"usb: {ret.get(base + '/usb', b'none').decode(errors='replace')}")
        sw = any((mm := SWITCH.match(t)) and mm.group(2) == n for t in ret)
        out.append(f"relay: {ret.get(base + '/relay', b'none').decode(errors='replace')}, "
                   f"switch config: {'yes' if sw else 'none'}")
    if len(configs) != want:
        bad.append(f"not {want} configs")
    out.append(f"published: {COUNTS['config']} configs, {COUNTS['state']} states; connects {COUNTS['connects']}, "
               f"wills {COUNTS['wills']}")
    out.append("verdict: " + ("OK" if not bad else "PROBLEMS: " + "; ".join(bad)))
    return "\n".join(out)


def selftest():
    """The broker against a scripted client: login, retained, will, ping, subscribe, birth,
    keepalive."""
    got = {}
    opts = {"port": 0, "user": "u", "password": "p", "refuse": False, "drop": None, "no_ping": False,
            "birth": 0.2, "secs": 6}
    th = threading.Thread(target=serve, args=(opts, lambda p: got.setdefault("port", p)), daemon=True)
    th.start()
    while "port" not in got:
        time.sleep(0.01)

    def connect(user, pw, will=None, keep=60):
        s = socket.create_connection(("127.0.0.1", got["port"]))
        flags = 0x02 | (0x80 if user else 0) | (0x40 if pw else 0) | (0x24 if will else 0)
        body = utf8("MQTT") + bytes([4, flags, 0, keep]) + utf8("t1")
        if will:
            body += utf8(will[0]) + utf8(will[1])
        if user:
            body += utf8(user)
        if pw:
            body += utf8(pw)
        s.sendall(packet(0x10, body))
        return s, s.recv(4)

    s, a = connect("u", "wrong")
    assert a == b"\x20\x02\x00\x05", a
    s.close()
    s, a = connect("u", "p", ("x/status", "offline"))
    assert a == b"\x20\x02\x00\x00", a
    s.sendall(publish_packet("x/status", b"online", True) + publish_packet("homeassistant/sensor/cmm366a_abcdef/k/config",
                                                                          b'{"name":"K","uniq_id":"k","stat_t":"~/state","dev":{}}', True))
    s.sendall(packet(0xC0, b""))
    assert s.recv(2) == b"\xd0\x00"
    s.sendall(packet(0x82, b"\x00\x01" + utf8("homeassistant/status") + b"\x00"))
    assert s.recv(5) == b"\x90\x03\x00\x01\x00"
    s.settimeout(2)
    birth = s.recv(64)
    assert birth == publish_packet("homeassistant/status", b"online", False), birth
    s.close()                                         # abruptly: the will
    time.sleep(0.3)
    with LOCK:
        assert RETAINED["x/status"] == b"offline", RETAINED
        assert COUNTS["config"] == 1 and COUNTS["wills"] == 1
    s2, a = connect("u", "p")
    s2.sendall(packet(0x82, b"\x00\x02" + utf8("x/#") + b"\x00"))
    s2.settimeout(2)
    want = b"\x90\x03\x00\x02\x00" + publish_packet("x/status", b"offline", True)   # SUBACK, then the retained will
    d = b""
    while len(d) < len(want):
        d += s2.recv(64)
    assert d == want, d
    s2.sendall(packet(0xE0, b""))
    s2.close()
    s3, a = connect("u", "p", ("y/status", "offline"), keep=1)   # then silent: dropped after 1.5 s
    assert a == b"\x20\x02\x00\x00", a
    time.sleep(2.2)
    with LOCK:
        assert RETAINED.get("y/status") == b"offline" and COUNTS["wills"] == 2, RETAINED
    s3.close()
    a1, _ = connect("u", "p", ("z/status", "offline"))          # a client restarts: same id, old link dead
    a2, ack = connect("u", "p", ("z/status", "offline"))
    assert ack == b"\x20\x02\x00\x00", ack
    a2.sendall(publish_packet("z/status", b"online", True))
    time.sleep(0.3)
    with LOCK:
        assert RETAINED.get("z/status") == b"online" and COUNTS["wills"] == 3, RETAINED   # the old will, then online
    a1.close()
    a2.close()
    print("selftest ok")


def main():
    a = sys.argv[1:]
    if "-h" in a or "--help" in a:
        print(__doc__)
        return
    if a == ["--selftest"]:
        selftest()
        return

    def opt(name, conv=str, default=None):
        if name in a:
            i = a.index(name)
            if i + 1 >= len(a):
                sys.exit(f"{name} needs a value")
            return conv(a[i + 1])
        return default
    pwfile, user = opt("--password-file"), opt("--user")
    password = None
    if pwfile:
        lines = [l.rstrip("\r\n") for l in open(pwfile)]
        password = next((l.split("=", 1)[1] for l in lines if l.startswith("password=")), lines[0] if lines else "")
    if (user is None) != (password is None):
        sys.exit("--user and --password-file go together")
    opts = {"port": opt("--port", int, 18830), "user": user, "password": password, "refuse": "--refuse-login" in a,
            "drop": opt("--drop-after", float), "no_ping": "--no-pingresp" in a, "birth": opt("--birth-after", float),
            "secs": opt("--secs", float, 0)}
    pubs = []
    for i, x in enumerate(a):
        if x == "--publish-after":
            if i + 2 >= len(a) or "=" not in a[i + 2]:
                sys.exit("--publish-after needs S TOPIC=PAYLOAD")
            t, p = a[i + 2].split("=", 1)
            pubs.append((float(a[i + 1]), t, p.encode()))
    opts["pubs"] = pubs
    ret = opt("--retain")
    if ret is not None:
        if "=" not in ret:
            sys.exit("--retain needs TOPIC=PAYLOAD")
        t, p = ret.split("=", 1)
        RETAINED[t] = p.encode()
    serve(opts)
    r = report()
    print(r)
    rep = opt("--report")
    if rep:
        open(rep, "w").write(r + "\n")


if __name__ == "__main__":
    main()
