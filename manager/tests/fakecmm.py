"""A fake CMM366A for the manager's tests, modelled on the firmware's web code (cmm366a/src/app: web.c,
proto.c, config.c, gate.c, fwup.c): the same routes, texts and defaults, the gate's one nonce and its
lock, the 17 network settings in the unit's order, a relay that relay_control off releases, and two
firmware slots that install, confirm, roll back and restart (/status `start` says how the last restart
chose its slot, "trial" or "normal", and a confirm leaves it). Use as `with FakeCmm() as u:` and talk to
`u.addr`. Unlike the real unit it does not
erase for a while, and a request whose body hash is wrong is a bad signature (the unit says "does not
match its signed hash" for /install)."""
import hashlib, hmac, ipaddress, json, math, os, re, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import paths  # noqa: F401
import stopbitlib as sb

SETTINGS = [("writers", "none"), ("line", "rs485"), ("rs485_baud", "9600"), ("rs485_format", "8N1"),
            ("rs485_timeout_ms", "1000"), ("rs485_turn_ms", "0"), ("mqtt_host", ""), ("mqtt_port", "1883"),
            ("mqtt_user", ""), ("mqtt_prefix", "homeassistant"), ("poll", "on"), ("poll_s", "5"),
            ("poll_unit", "1"), ("relay_control", "off"), ("input1", "off"), ("input2", "off"),
            ("usb_power", "off")]
BAUDS = (1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200)
IMAGE_MIN, IMAGE_MAX, TRIES = 1024, 208 * 1024, 3      # slots.h, fwup.c
MAX_FAILS = 5                                           # gate.h
POST_PATHS = ("/api/check", "/api/config", "/api/password", "/api/relay", "/install/begin", "/install",
              "/confirm", "/rollback")
GET_PATHS = ("/api/status", "/api/settings", "/status", "/nonce", "/api/login", "/api/hardware", "/api/library")
WRITERS_USE = "writers: use addresses like 192.0.2.10 or subnets like 192.0.2.0/24, comma separated"
VERSION_OK = re.compile(rb"[0-9A-Za-z._+-]{1,23}")
TEXT = "text/plain; charset=utf-8"


def cmm_half(version, slot, size=1536):
    """One CMM366A app image linked for slot 0 (A) or 1 (B), as cmm_split checks it."""
    link, v = sb.CMM_SLOTS[slot], version.encode("ascii")
    assert VERSION_OK.fullmatch(v), version
    seed = hashlib.sha256(v + bytes([slot])).digest()
    img = bytearray((seed * (size // 32 + 1))[:size])
    img[0x2A0:0x2A4] = b"CMAP"
    img[0x2A4:0x2A8] = link.to_bytes(4, "little")
    img[0x2A8:0x2C0] = v.ljust(24, b"\0")
    img[0x2C0:0x2C4] = (link + size).to_bytes(4, "little")
    return bytes(img)


def cmm_update_file(version):
    """An update file: the image for slot A, then the one for slot B."""
    return cmm_half(version, 0) + cmm_half(version, 1)


def _num(v):
    """config.c num(): a whole-string decimal of 1 to 9 digits."""
    return int(v) if re.fullmatch(r"[0-9]{1,9}", v) else None


def _enum(name, values, msg):
    def check(v):
        if v not in values:
            raise ValueError(msg)
        return v
    return name, check


def _plain(name, lo, hi, msg, limit=0xFFFFFFFF):
    def check(v):
        n = _num(v)
        if n is None:
            raise ValueError("expected a plain number")
        if n > limit:
            raise ValueError("number too large (max 65535)")
        if not lo <= n <= hi:
            raise ValueError(msg)
        return str(n)
    return name, check


def _ranged(name, hi, msg):
    def check(v):
        n = _num(v)
        if n is None or not 1 <= n <= hi:
            raise ValueError(msg)
        return str(n)
    return name, check


def _text(name, ok, msg):
    def check(v):
        if not ok(v):
            raise ValueError(msg)
        return v
    return name, check


def _writers(v):
    if v in ("", "none"):
        return "none"
    out = []
    for tok in v.split(","):
        tok = tok.strip(" ")
        if not tok or len(tok) > 20 or not re.fullmatch(r"[0-9./]+", tok):
            raise ValueError(WRITERS_USE)
        try:
            ipaddress.ip_interface(tok)
        except ValueError:
            raise ValueError("writers: bad address or subnet, or more than 8 entries") from None
        out.append(tok.removesuffix("/32"))
    if len(out) > 8:
        raise ValueError("writers: bad address or subnet, or more than 8 entries")
    return ", ".join(out)


CHECKS = dict([
    ("writers", _writers),
    _enum("line", ("rs485", "rs232"), "line: rs485 or rs232"),
    ("rs485_baud", None),                        # set below: a list, not a range
    _enum("rs485_format", ("8N1", "8E1", "8O1", "8N2"), "rs485_format: one of 8N1 8E1 8O1 8N2"),
    _plain("rs485_timeout_ms", 50, 5000, "rs485_timeout_ms: 50 to 5000", 65535),
    _plain("rs485_turn_ms", 0, 1000, "rs485_turn_ms: 0 to 1000", 65535),
    _text("mqtt_host", lambda v: len(v) <= 64 and re.fullmatch(r"[A-Za-z0-9.-]*", v),
          "mqtt_host: at most 64 characters: letters, digits, dots and dashes (empty turns MQTT off)"),
    _ranged("mqtt_port", 65535, "mqtt_port: 1 to 65535"),
    _text("mqtt_user", lambda v: len(v) <= 64 and all(0x20 <= ord(c) <= 0x7E for c in v),
          "mqtt_user: at most 64 printable characters"),
    _text("mqtt_prefix", lambda v: 1 <= len(v) <= 32 and re.fullmatch(r"[A-Za-z0-9_-]+(/[A-Za-z0-9_-]+)*", v),
          "mqtt_prefix: 1 to 32 characters: letters, digits, _ - and / (not first, last or twice in a row)"),
    _enum("poll", ("off", "on"), "poll: on or off"),
    _ranged("poll_s", 3600, "poll_s: 1 to 3600"),
    _ranged("poll_unit", 247, "poll_unit: 1 to 247"),
    _enum("relay_control", ("off", "on"), "relay_control: off or on"),
    _enum("input1", ("off", "closed", "open"), "input1: off, closed or open"),
    _enum("input2", ("off", "closed", "open"), "input2: off, closed or open"),
    _enum("usb_power", ("off", "on"), "usb_power: on or off"),
])


def _baud(v):
    n = _num(v)
    if n is None:
        raise ValueError("expected a plain number")
    if n not in BAUDS:
        raise ValueError("rs485_baud: 1200 2400 4800 9600 19200 38400 57600 115200")
    return str(n)


CHECKS["rs485_baud"] = _baud
assert list(CHECKS) == [n for n, _ in SETTINGS]


class FakeCmm:
    def __init__(self, password="pw-unit", host=None, version="cmm-1"):
        self.password = password
        self.host = host or f"cmm366a-{os.urandom(3).hex()}"
        self.mac = "02:" + ":".join(f"{b:02x}" for b in os.urandom(5))
        self.salt = os.urandom(16)
        self.key = sb.derive(password, self.salt)
        self.password_set = True            # False: a unit with no web password yet
        self.version, self.boots, self.running_slot = version, 1, 0
        self.start = "normal"               # how the loader chose this boot's slot: set at each restart
        self.settings = dict(SETTINGS)
        self.mqtt_pass, self.relay_on = "", False
        self.posts = []                     # (path, body) of every signed POST that passed the check
        self.gets = []                      # the path of every GET
        self.nonce, self.nonce_used = None, None
        self.fails, self.locked_until, self.lock_s = 0, 0.0, 60
        self.restart_delay, self.down_s = 0.3, 0.5      # reply to restart, and the restart itself
        self.restart_pending, self.restart_due, self.down = False, None, False
        self.ready_slot = None              # the slot /install/begin erased, waiting for its image
        self.boot_t = time.monotonic()
        self.lock = threading.RLock()
        self.timers = []
        self.slots = [self._record(cmm_half(version, 0), 1, version, True),
                      self._record(None, 0, "", False)]

    @staticmethod
    def _record(data, seq, version, confirmed):
        return {"data": data, "valid": data is not None, "seq": seq, "version": version,
                "confirmed": confirmed, "tries": TRIES if data else 0, "dropped": False}

    # -- views, as fwup_slots_json and fwup_library_json write them
    def slots_json(self):
        return [{k: s[k] for k in ("valid", "seq", "version", "confirmed", "tries", "dropped")} for s in self.slots]

    def library_json(self):
        images = [{"version": s["version"], "size": len(s["data"]), "seq": s["seq"], "kept": s["confirmed"],
                   "tried": s["confirmed"] or s["tries"] < TRIES, "running": n == self.running_slot, "slot": n,
                   "sha": hashlib.sha256(s["data"]).hexdigest(), "dropped": s["dropped"]}
                  for n, s in enumerate(self.slots) if s["valid"]]
        return {"spaces": 2, "job": "idle", "percent": 0, "images": images}

    def status_json(self):
        s, host, on = self.settings, self.settings["mqtt_host"], bool(self.settings["mqtt_host"])
        return {"fw": self.version, "host": self.host, "slot": self.running_slot,
                "trial": not self.slots[self.running_slot]["confirmed"], "serial": [0, 0],
                "up": int(self.uptime_ms() / 1000), "boots": self.boots, "boots_lost": False,
                "pw": self.password_set, "alarm": False,
                "wifi": {"state": "up", "rssi": -58, "ip": "127.0.0.1", "restarts": 0},
                "gw": {"line": s["line"], "requests": 120, "replies": 118, "exceptions": 1, "timeouts": 1,
                       "bad": 0, "busy": 0, "refused": 0, "turned_away": 0, "replaced": 0, "idle_closed": 0,
                       "last_ms": 42, "max_ms": 180, "avg_ms": 55},
                "clients": [{"ip": "192.0.2.20", "write": False}],
                "relay": {"control": s["relay_control"] == "on", "on": self.relay_on},
                "usb": {"on": s["usb_power"] == "on"},
                "inputs": [{"use": s[k], "closed": False, "active": False} for k in ("input1", "input2")],
                "mqtt": {"on": on, "up": False, "state": "waiting to retry" if on else "off", "why": "",
                         "retry": 0, "broker": host, "port": int(s["mqtt_port"]), "user": s["mqtt_user"],
                         "node": self.host, "published": 0, "connects": 0, "discovery": 0, "entities": 0,
                         "poll": {"on": s["poll"] == "on", "from": "poll", "online": False, "known": False,
                                  "age": None, "failed": 0}}}

    def uptime_ms(self):
        return int((time.monotonic() - self.boot_t) * 1000)

    def settings_text(self):
        return "".join(f"{k}={v}\n" for k, v in self.settings.items())

    # -- the gate (gate.c)
    def tick(self):
        if self.fails >= MAX_FAILS and time.monotonic() >= self.locked_until:
            self.fails, self.nonce = 0, None      # a request refused during the lock can't be replayed

    def verify(self, path, body, headers):
        """The signature check. One nonce, handed to every client that asks until a signed request
        uses it; a refused request leaves it. True uses the nonce up (and keeps it in nonce_used)."""
        sha, mac = headers.get("X-Body-SHA256", ""), headers.get("X-Auth", "")
        if not self.nonce or not hmac.compare_digest(sha, hashlib.sha256(body).hexdigest()):
            return False
        want = sb.sign_headers(self.key, self.nonce, "POST", path, body)["X-Auth"]
        if not hmac.compare_digest(mac, want):
            return False
        self.nonce_used, self.nonce = self.nonce, None
        return True

    def gate(self, path, body, headers):
        """None if the request may go on, else (status, message) as web.c's refusal."""
        if not self.password_set:
            return 409, "No web password is set. Set one over USB with webpass."
        self.tick()
        if self.fails >= MAX_FAILS:
            return 429, f"Too many bad signatures. Try again in {math.ceil(self.locked_until - time.monotonic())} s."
        if self.verify(path, body, headers):
            self.fails = 0
            return None
        self.fails += 1
        if self.fails >= MAX_FAILS:
            self.locked_until = time.monotonic() + self.lock_s
        return 401, "Bad signature: sign in again."

    # -- restarts
    def restarting(self):
        return "The unit restarts once the relay is off." if self.relay_on else "The unit is restarting."

    def schedule_restart(self, slot):
        self.restart_pending, self.restart_due = True, None
        t = threading.Timer(self.restart_delay, self._restart_due, (slot,))
        t.daemon = True
        self.timers.append(t)
        t.start()

    def _restart_due(self, slot):
        with self.lock:
            if self.relay_on:                # the restart would release the relay: it waits
                self.restart_due = slot
                return
            self._restart(slot)

    def _restart(self, slot):
        self.restart_due = None
        self.boots += 1
        self.running_slot, self.version = slot, self.slots[slot]["version"]
        self.start = "normal" if self.slots[slot]["confirmed"] else "trial"     # a confirm doesn't change it
        if not self.slots[slot]["confirmed"]:
            self.slots[slot]["tries"] = max(0, self.slots[slot]["tries"] - 1)
        self.boot_t = time.monotonic()
        self.restart_pending, self.down = False, True
        t = threading.Timer(self.down_s, self._up)
        t.daemon = True
        self.timers.append(t)
        t.start()

    def _up(self):
        with self.lock:
            self.down = False

    # -- life cycle
    def __enter__(self):
        unit = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def reply(self, status, body, ctype="application/json"):
                if isinstance(body, (dict, list)):
                    body = json.dumps(body, separators=(",", ":"))
                if isinstance(body, str):
                    body = body.encode()
                self.send_response(status)
                self.send_header("Content-Type", ctype)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def answer(self, r):
                status, body = r[0], r[1]
                self.reply(status, body, TEXT if isinstance(body, str) else "application/json")

            def do_GET(self):
                with unit.lock:
                    unit.tick()
                    unit.gets.append(self.path.split("?")[0])
                    self.answer(unit.get(self.path.split("?")[0]))

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                path = self.path.split("?")[0]
                with unit.lock:
                    unit.tick()
                    self.answer(unit.post(path, body, self.headers))

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.server.daemon_threads = True
        self.addr = f"127.0.0.1:{self.server.server_address[1]}"
        threading.Thread(target=self.server.serve_forever, args=(0.02,), daemon=True).start()   # quick to shut down
        return self

    def __exit__(self, *exc):
        self.server.shutdown()
        self.server.server_close()
        for t in self.timers:
            t.cancel()

    # -- routes (web.c app_get, app_post)
    @staticmethod
    def err(code, msg):
        return code, {"ok": False, "error": msg}

    def get(self, path):
        if self.down:
            return self.err(503, "The unit is restarting.")
        if path == "/status":
            return 200, {"mode": "app", "board": "cmm366a", "version": self.version, "host": self.host,
                         "mac": self.mac, "ip": "127.0.0.1", "uptime_ms": self.uptime_ms(), "boots": self.boots,
                         "running_slot": self.running_slot, "slots": self.slots_json(), "crashes": 0,
                         "start": self.start, "loader": "cmm-ldr-1"}
        if path == "/api/status":
            return 200, self.status_json()
        if path == "/api/settings":
            return 200, {"text": self.settings_text()}
        if path == "/api/library":
            return 200, self.library_json()
        if path == "/nonce":
            self.nonce = self.nonce or os.urandom(16).hex()
            return 200, self.nonce + "\n"
        if path == "/api/login":
            return 200, {"password_set": self.password_set, "salt": self.salt.hex() if self.password_set else "",
                         "update_key": False}
        if path == "/api/hardware":
            return 200, {"board": "cmm366a", "mcu": "STM32F205RE", "wifi": "EMC3290"}
        if path in POST_PATHS:
            return self.err(405, "Use a signed POST.")
        return self.err(404, "not found")

    def post(self, path, body, headers):
        if self.down:
            return self.err(503, "The unit is restarting.")
        if path not in POST_PATHS:
            return self.err(405, "GET only.") if path in GET_PATHS else self.err(404, "not found")
        if self.restart_pending and path in ("/rollback", "/install/begin", "/install"):
            return self.err(409, self.restarting())              # before the gate: no nonce used
        refused = self.gate(path, body, headers)
        if refused:
            return self.err(*refused)
        nonce, text = self.nonce_used, body.decode(errors="replace")
        self.posts.append((path, text))
        if path == "/api/check":
            return 200, {"ok": True}
        if path == "/api/config":
            return self.post_config(text, nonce)
        if path == "/api/password":
            return self.post_password(text, nonce)
        if path == "/api/relay":
            return self.post_relay(text)
        if path == "/install/begin":
            return self.begin_install()
        if path == "/install":
            return self.install(body)
        if path == "/confirm":
            self.slots[self.running_slot]["confirmed"] = True
            return 200, {"ok": True}
        return self.rollback(text)

    # -- POST /api/config (post_config, proto_take_mqtt_pass, cfg_apply_lines)
    def post_config(self, text, nonce):
        lines = text.split("\n")
        if text.endswith("\n"):
            lines.pop()
        bad = "mqtt_pass_enc: the MQTT password must be 1 to 63 printable characters."
        pw = None
        for i, line in enumerate(lines):
            if line.startswith("mqtt_pass_enc="):
                pw = self.take_mqtt_pass(line[14:].removesuffix("\r"), nonce)
                if pw is None:
                    return self.err(400, bad)
                del lines[i]
                break
        new, seen = dict(self.settings), set()
        for ln, line in enumerate(lines, 1):
            line = line.removesuffix("\r")
            if not line or line[0] == "#":
                continue
            name, eq, value = line.partition("=")
            if not eq or not name or len(name) >= 24:
                return self.err(400, f"line {ln}: not name=value (or too long)")
            if name not in CHECKS:
                return self.err(400, f"line {ln}: {name} can't be set over the network")
            if name in seen:
                return self.err(400, f"line {ln}: {name} is given twice")
            seen.add(name)
            try:
                new[name] = CHECKS[name](value)
            except ValueError as e:
                return self.err(400, f"line {ln}: {e}")
        self.settings = new
        if pw is not None:
            self.mqtt_pass = pw
        if new["relay_control"] == "off" and self.relay_on:      # main.c relay_follow: off also releases
            self.relay_on = False
            if self.restart_due is not None:                     # a restart waiting for the relay goes ahead
                self._restart(self.restart_due)
        return 200, {"ok": True}

    def take_mqtt_pass(self, hx, nonce):
        """The password under the two pads, or None: 1 to 63 printable ASCII bytes, then zeros."""
        if not re.fullmatch(r"[0-9a-fA-F]{128}", hx):
            return None
        raw = bytes.fromhex(hx)
        v = sb.xor_pad(self.key, b"mqttpw0\n", nonce, raw[:32]) + sb.xor_pad(self.key, b"mqttpw1\n", nonce, raw[32:])
        m = v.index(b"\0") if b"\0" in v else 64
        if not 1 <= m <= 63 or any(v[m:]) or not all(0x20 <= c <= 0x7E for c in v[:m]):
            return None
        return v[:m].decode("ascii")

    # -- POST /api/password (proto_new_key)
    def post_password(self, text, nonce):
        m = re.fullmatch(r"salt=([0-9a-f]{32})[&\n]key=([0-9a-f]{64})", text)
        key = m and sb.xor_pad(self.key, b"newkey\n", nonce, bytes.fromhex(m[2]))
        if not m or not any(key):
            return self.err(400, "Malformed password request.")
        self.salt, self.key, self.password, self.password_set = bytes.fromhex(m[1]), key, None, True
        return 200, {"ok": True}

    # -- POST /api/relay
    def post_relay(self, text):
        if text not in ("on", "off"):
            return self.err(400, "on or off")
        if self.settings["relay_control"] != "on":
            return self.err(409, "Relay control is off.")
        self.relay_on = text == "on"
        if not self.relay_on and self.restart_due is not None:
            self._restart(self.restart_due)
        return 200, {"ok": True, "on": self.relay_on}

    # -- the install flow (web.c begin_install, stream_open; fwup.c)
    def begin_install(self):
        if self.relay_on:
            return self.err(409, "The relay is on: an update restarts the unit, which releases it. Switch the relay off first.")
        if not self.slots[self.running_slot]["confirmed"]:
            return self.err(409, "The running firmware is on trial: confirm it or roll back first.")
        slot = self.ready_slot = 1 - self.running_slot
        self.slots[slot] = self._record(None, 0, "", False)      # erased: no record now
        return 200, f"ok slot={slot}\n"

    def install(self, img):
        if self.relay_on:
            return self.err(409, "The relay is on: an update restarts the unit, which releases it. Switch the relay off first.")
        slot = self.ready_slot
        if slot is None:
            return self.err(409, "Call /install/begin first.")
        if len(img) > IMAGE_MAX:
            return self.err(413, "The image is larger than the slot.")
        no = "Not a CMM366A app image for this slot."
        if len(img) < IMAGE_MIN:
            return self.err(400, no)
        link, end = (int.from_bytes(img[0x2A4:0x2A8], "little"), int.from_bytes(img[0x2C0:0x2C4], "little"))
        v = img[0x2A8:0x2C0].rstrip(b"\0")
        if img[0x2A0:0x2A4] != b"CMAP" or link != sb.CMM_SLOTS[slot] or end - link != len(img) \
                or not VERSION_OK.fullmatch(v) or img[0x2A8:0x2C0] != v.ljust(24, b"\0"):
            self.ready_slot = None                               # the write failed: begin again
            return self.err(400, no)
        self.ready_slot = None
        seq = max(s["seq"] for s in self.slots) + 1
        self.slots[slot] = self._record(bytes(img), seq, v.decode(), False)
        self.schedule_restart(slot)
        return 200, f"ok slot={slot}\n"

    def rollback(self, text):
        if self.relay_on:
            return self.err(409, "The relay is on: an update restarts the unit, which releases it. Switch the relay off first.")
        o = 1 - self.running_slot
        sha = text[4:68] if re.fullmatch(r"sha=[0-9a-fA-F]{64}\n?", text) else ""
        other = self.slots[o]
        if not sha or not other["valid"] or sha.lower() != hashlib.sha256(other["data"]).hexdigest():
            return self.err(404, "No kept firmware has that checksum.")
        if not other["confirmed"] or other["dropped"]:
            return self.err(409, "That firmware was never confirmed, or was dropped: it can't be started again.")
        self.slots[self.running_slot]["dropped"] = True
        self.schedule_restart(o)
        return 200, f"ok slot={o}\n"
