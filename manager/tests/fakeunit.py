"""A fake Stopbit gateway for the manager's tests: the real wire protocol (signed POSTs, one nonce
shared by every client), the real settings keys in the real order (src/app/cfg.c), and enough state to install,
confirm, roll back and reboot. Use as `with FakeUnit() as u:` and talk to `u.addr`."""
import hashlib, hmac, json, os, re, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import paths  # noqa: F401
import stopbitlib as sb

PORT_FIELDS = [("name", ""), ("enabled", "0"), ("mode", "server"), ("baud", "9600"), ("data_bits", "8"),
               ("parity", "none"), ("stop_bits", "1"), ("gap_ms", "0"), ("packet_len", "1400"),
               ("local_port", None), ("remote_host", ""), ("remote_port", "0"), ("echo_cancel", "0"),
               ("loopback", "0"), ("listen_only", "0"), ("quiet_min", "0"), ("access", ""),
               ("modbus_timeout", "1000"), ("modbus_broadcast", "0"), ("modbus_framing", "tcp"),
               ("modbus_tcp", "1"), ("ip", "")]
DEV_FIELDS = [("profile", ""), ("name", ""), ("label", ""), ("port", "1"), ("address", "1"),
              ("enabled", "1"), ("controls", "0"), ("ids", "own"), ("prefix", "")]
NET_KEYS = ["net.mode", "net.ip", "net.mask", "net.gateway", "net.dns", "net.ntp"]


class FakeUnit:
    def __init__(self, ports=4, board="n540", password="pw-unit", host=None, version="fake-1", update_key=True):
        self.ports, self.board, self.password, self.update_key = ports, board, password, update_key
        self.host = host or f"{board}-{os.urandom(3).hex()}"
        self.salt = os.urandom(16)
        self.key = sb.derive(password, self.salt)
        self.mac = "02:00:00:" + ":".join(f"{b:02x}" for b in os.urandom(3))
        self.version, self.boots, self.running_slot, self.confirmed = version, 1, 0, True
        self.mode = "app"                 # "loader": as a unit started in its loader reports itself
        self.password_set = True          # False: a unit with no web password yet
        self.listen_only = set()          # port numbers the find-devices command refuses
        self.posts, self.find_started = [], []
        self.fail_next_config = None
        self.refuse_install = False
        self.find = None
        self.profiles = {"eg4-bms": [1, 16]}      # id -> scan range (a plausible one)
        self.net_pending = False
        self.nonce, self.seq, self.lock = None, 1, threading.RLock()
        self.slots = [{"valid": True, "seq": 1, "version": version, "confirmed": True, "tries": 3},
                      {"valid": False, "seq": 0, "version": "", "confirmed": False, "tries": 0}]
        self.images = [self._image(0, version, b"factory " + version.encode())]
        self.settings = {"device.name": "fake", **{k: "" for k in NET_KEYS}, "net.mode": "dhcp"}
        for i in range(1, ports + 1):
            for f, v in PORT_FIELDS:
                self.settings[f"port{i}.{f}"] = str(4000 + i) if v is None else v
        for n in range(1, 17):
            self.settings[f"dev{n}.profile"] = ""

    # -- state helpers
    def _image(self, slot, version, data):
        return {"version": version, "size": len(data), "sha": hashlib.sha256(data).hexdigest(),
                "seq": self.slots[slot]["seq"], "running": slot == self.running_slot, "kept": False,
                "tried": True, "slot": slot}

    def settings_text(self):
        return "".join(f"{k}={v}\n" for k, v in self.settings.items())

    def devices(self):
        out = []
        for n in range(1, 17):
            if self.settings[f"dev{n}.profile"]:
                g = lambda f: self.settings[f"dev{n}.{f}"]
                out.append({"n": n, "profile": g("profile"), "name": g("name"), "label": g("label"),
                            "port": int(g("port")), "address": int(g("address")), "enabled": g("enabled") == "1",
                            "controls": g("controls") == "1", "ids": g("ids"), "prefix": g("prefix"),
                            "error": "", "online": False, "polls": 0, "misses": 0, "why": "", "ago_ms": -1,
                            "values": []})
        return out

    def start_find(self, text):
        """Like api.c post_find and device_find: (status, body)."""
        q = {}
        for line in text.split("\n"):
            k, eq, v = line.partition("=")
            if eq:
                q[k] = v
        num = lambda v, d: int(m[0]) if (m := re.match(r"\s*[+-]?\d+", v or "")) else d
        port, lo_f, hi_f = num(q.get("port"), 0), num(q.get("from"), -1), num(q.get("to"), -1)
        if not 1 <= port <= self.ports:
            return 400, f"Choose a port, 1 to {self.ports}"
        profile = q.get("profile", "")
        if profile not in self.profiles:
            return 400, f"No profile '{profile[:24]}'"
        lo, hi = self.profiles[profile]
        lo, hi = min(lo_f, 999) if lo_f >= 0 else lo, min(hi_f, 999) if hi_f >= 0 else hi
        if lo < 1 or hi > 247 or lo > hi:
            return 400, "Addresses are 1 to 247, the first no higher than the last"
        if self.settings[f"port{port}.enabled"] != "1" or self.settings[f"port{port}.mode"] != "modbus":
            return 400, f"Port {port} is off, or not a Modbus gateway"
        self.find_started.append(text)       # finds complete at once, so none is ever "already running"
        self.find = {"port": port, "profile": profile, "from": lo, "to": hi, "at": lo, "done": True,
                     "found": [], "known": [], "error": ""}
        return 200, "{}"

    def apply_config(self, text):
        """All or nothing. Returns (ok, message, net_pending)."""
        pairs = []
        for line in text.splitlines():
            if not line.strip():
                continue
            k, eq, v = line.partition("=")
            if not eq or not self._known(k):
                return False, f"unknown setting {k}", False
            pairs.append((k, v))
        changed = any(k.startswith("net.") and self.settings.get(k) != v for k, v in pairs)
        new = dict(self.settings)
        new.update(pairs)
        # devices exist iff they have a profile; their other lines appear in the gateway's order
        self.settings = {}
        for k in [k for k in new if not re.match(r"dev\d+\.", k)]:
            self.settings[k] = new[k]
        for n in range(1, 17):
            self.settings[f"dev{n}.profile"] = new[f"dev{n}.profile"]
            if new[f"dev{n}.profile"]:
                for f, d in DEV_FIELDS[1:]:
                    self.settings[f"dev{n}.{f}"] = new.get(f"dev{n}.{f}", d)
        self.net_pending = self.net_pending or changed
        return True, "", changed

    def _known(self, k):
        if k in self.settings or k in NET_KEYS or k == "device.name":
            return True
        m = re.fullmatch(r"dev(\d+)\.(\w+)", k)
        return bool(m and 1 <= int(m[1]) <= 16 and m[2] in dict(DEV_FIELDS))

    def restart(self, slot=None, version=None, delay=0.2):
        def go():
            with self.lock:
                self.boots += 1
                if slot is not None:
                    self.running_slot, self.version = slot, version
                    self.confirmed = False
                    for im in self.images:
                        im["running"] = im["slot"] == slot
        threading.Timer(delay, go).start()

    # -- life cycle
    def __enter__(self):
        unit = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def reply(self, status, body, ctype="text/plain"):
                if isinstance(body, (dict, list)):
                    body, ctype = json.dumps(body), "application/json"
                if isinstance(body, str):
                    body = body.encode()
                self.send_response(status)
                self.send_header("Content-Type", ctype)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                with unit.lock:
                    r = unit.get(self.path.split("?")[0])
                self.reply(*r) if r else self.reply(404, "not found")

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                path = self.path.split("?")[0]
                with unit.lock:
                    if not unit.verify(path, body, self.headers):
                        return self.reply(401, "bad auth")
                    status, out = unit.post(path, body)
                    if status == 200:
                        unit.posts.append((path, body.decode(errors="replace")))
                self.reply(status, out)

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.server.daemon_threads = True
        self.addr = f"127.0.0.1:{self.server.server_address[1]}"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        return self

    def __exit__(self, *exc):
        self.server.shutdown()
        self.server.server_close()

    # -- protocol
    def verify(self, path, body, headers):
        sha, mac = headers.get("X-Body-SHA256", ""), headers.get("X-Auth", "")
        if not hmac.compare_digest(sha, hashlib.sha256(body).hexdigest()):
            return False
        # Like the gateway (src/http/http.c, authorised): ONE nonce, handed to every client that asks
        # until a signed request uses it. Two clients signing at once get the same one, and the
        # second to arrive fails with 401. A refused request leaves the nonce as it was.
        if not self.nonce:
            return False
        want = sb.sign_headers(self.key, self.nonce, "POST", path, body)["X-Auth"]
        if not hmac.compare_digest(mac, want):
            return False
        self.nonce = None
        return True

    def get(self, path):
        if path == "/status":
            return 200, {"mode": self.mode, "version": self.version, "host": self.host, "mac": self.mac,
                         "ip": self.addr.split(":")[0], "boots": self.boots,
                         "running_slot": self.running_slot, "slots": self.slots}
        if path == "/nonce":
            self.nonce = self.nonce or os.urandom(16).hex()
            return 200, self.nonce + "\n"
        if path == "/api/login":
            r = {"password_set": self.password_set, "salt": self.salt.hex() if self.password_set else ""}
            return 200, r if self.update_key else {**r, "update_key": False, "pw_first_s": 0}
        if path == "/api/settings":
            return 200, {"text": "# fake\n" + self.settings_text()}
        if path == "/api/state":
            ports = [{"state": "listening", "serial_rx": 0, "serial_tx": 0, "net_rx": 0, "net_tx": 0, "peers": 0}
                     for _ in range(self.ports)]
            return 200, {"version": self.version, "ports": ports, "net_pending": self.net_pending}
        if path == "/api/devices":
            return 200, {"profiles": list(self.profiles), "scan": self.profiles, "find": self.find,
                         "line_use": [0] * self.ports,   # one per port, as the firmware since its 8-port fix
                         "devices": self.devices()}
        if path == "/api/hardware":
            return 200, {"board": self.board, "cpu": {"id": "0x450"}}
        if path == "/api/library":
            keys = ("version", "size", "sha", "seq", "running", "kept", "tried")
            return 200, {"spaces": 7, "job": "", "percent": 0, "images": [{k: i[k] for k in keys} for i in self.images]}
        return None

    def post(self, path, body):
        text = body.decode(errors="replace")
        if path == "/api/check":
            return 200, "{}"
        if path == "/api/config":
            if self.fail_next_config:
                msg, self.fail_next_config = self.fail_next_config, None
                return 400, msg
            ok, msg, pending = self.apply_config(text)
            return (200, {"net_pending": pending}) if ok else (400, msg)
        if path == "/api/keep":
            self.net_pending = False
            return 200, "{}"
        if path == "/api/devices/find":
            return self.start_find(text)
        if path == "/install":
            if self.refuse_install:
                return 409, "refused"
            ident = sb.image_identity(body)
            if ident["kind"] != "app":
                return 400, "not an app image"
            slot = 1 - self.running_slot
            self.seq += 1
            self.slots[slot] = {"valid": True, "seq": self.seq, "version": ident["version"],
                                "confirmed": False, "tries": 3}
            self.images = [i for i in self.images if i["slot"] != slot] + [self._image(slot, ident["version"], body)]
            self.restart(slot, ident["version"])
            return 200, f"ok slot={slot}\n"
        if path == "/confirm":
            self.confirmed = self.slots[self.running_slot]["confirmed"] = True
            return 200, "ok"
        if path == "/rollback":
            sha = text.partition("sha=")[2].strip()
            for im in self.images:
                if im["sha"] == sha:
                    self.restart(im["slot"], im["version"])
                    return 200, f"ok slot={im['slot']}\n"
            return 404, "no such image"
        if path == "/reboot":
            self.restart()
            return 200, "ok"
        return 404, "not found"
