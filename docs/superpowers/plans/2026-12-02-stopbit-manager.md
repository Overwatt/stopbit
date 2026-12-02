# Stopbit Manager Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A Docker app (Python standard library only) that finds every Stopbit gateway on the LAN and configures their ports, devices, backups and firmware from one page.

**Architecture:** The gateway protocol moves from `tools/n540.py` into `tools/stopbitlib.py`, shared by the CLI and the app. The app (`manager/stopbit_manager/`) is a `ThreadingHTTPServer` with its own HMAC sign-in (the gateways' scheme), a unit registry (scan, poll, keys), and modules for settings (ports/devices/copy), backups and firmware. One plain page (`manager/web/index.html` + `crypto.js`) calls a signed-POST JSON API. Tests: unit tests against a Python fake gateway (`manager/tests/fakeunit.py`), one integration test against the C simulator, a Node known-answer test for the page's crypto.

**Tech Stack:** Python ≥ 3.12 stdlib (`http.server`, `hashlib`, `hmac`, `json`, `threading`, `ipaddress`, `unittest`); plain HTML/CSS/JS; Docker (`python:3.12-slim`); GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-02-config-app-design.md` (read it first; it is the authority).

## Global Constraints

- Python standard library only, in the app and its tests. Code must run on Python 3.12 (no 3.13+ syntax or modules). No pip installs, no `requirements.txt`.
- The page: plain HTML/CSS/JS in `manager/web/index.html` and `manager/web/crypto.js`; no frameworks, no CDN, no build step.
- Signing scheme (gateways and app): headers `X-Auth` = hex HMAC-SHA256(key, `"{nonce}\n{METHOD} {path}\n{sha256hex(body)}"`) and `X-Body-SHA256` = sha256hex(body); nonce from `GET /nonce`, single use. Keys: PBKDF2-HMAC-SHA256(password, salt, 30000 rounds, 32 bytes).
- Every app API call is `POST /api/...`, signed with the app key, except `POST /api/app/password` while no app password is set. Unsigned: `GET /`, `GET /crypto.js`, `GET /nonce`, `GET /api/app`.
- The app never holds or accepts an update key. Unit passwords never reach the app; only derived unit keys, sent XORed with HMAC(app_key, `"unitkey\n" + nonce`).
- `/data/keys.json` and `/data/app.json` mode 0600, written atomically (write temp, fsync, rename).
- Find devices is refused by the app on a `listen_only` port and needs the port number echoed back as confirmation.
- No pushes, no GitHub changes, no requests to real gateways in tests: tests use the fake gateway and the simulator (127.0.0.1:8541) only.
- Privacy: never write real LAN addresses, host names, MACs or paths in the repo; docs use 10.20.x / 10.0.0.x. Commit trailers as in the repo's recent commits:
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` and `Claude-Session: https://claude.ai/code/session_01Hdxzpr89WqZMTi7gea33YK`.
- `tests/host.sh` passes after every task; `tools/n540.py`'s behaviour and output do not change.

## File structure

| File | Responsibility |
|---|---|
| `tools/stopbitlib.py` | Gateway protocol: `Device`, `GatewayError`, `derive`, `sign_headers`, `xor_pad`, `config_batches`, `load_lines`, `wait_back`, `install_app`, `confirm_started`, `image_identity` |
| `tools/n540.py` | CLI, now importing stopbitlib (behaviour unchanged) |
| `tests/test_stopbitlib.py` | Known answers, batching, image identity |
| `manager/stopbit_manager/__init__.py` | version string |
| `manager/stopbit_manager/__main__.py` | entry point: env → `Config`, start server, poller, scheduler |
| `manager/stopbit_manager/config.py` | `Config` from environment |
| `manager/stopbit_manager/store.py` | `/data` files: atomic JSON, 0600 |
| `manager/stopbit_manager/auth.py` | app password, nonces, request verification |
| `manager/stopbit_manager/units.py` | registry: scan, identify, poll, keys, locks, per-unit `Device` |
| `manager/stopbit_manager/settings.py` | parse settings text, port/device views, diffs, copy rewrite |
| `manager/stopbit_manager/jobs.py` | background jobs with progress |
| `manager/stopbit_manager/backups.py` | backup store, rotation, schedule, restore lines |
| `manager/stopbit_manager/firmware.py` | firmware library, install/rollback jobs |
| `manager/stopbit_manager/server.py` | HTTP server and routing |
| `manager/web/index.html`, `manager/web/crypto.js` | the page |
| `manager/tests/fakeunit.py` | fake gateway for tests |
| `manager/tests/test_*.py` | unit tests; `test_sim.py` integration; `crypto_kat.mjs` |
| `manager/Dockerfile`, `manager/compose.yml`, `manager/.dockerignore`, `manager/README.md` | packaging, docs |
| `.github/workflows/manager.yml` | release → GHCR |
| `.github/workflows/tests.yml`, `tests/host.sh` | run the new tests |

Known-answer vectors used by Tasks 1, 3 and 8 (computed with Python's hashlib):

```
password "correct horse", salt 00112233445566778899aabbccddeeff, 30000 rounds
  key   = 8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195
body "port1.baud=9600", nonce "0123abcd", POST /api/config
  sha   = 13314c3f52d054b7c2c2a927dc2d196bab78f6ecf8967a5e84fa5cf450b21161
  X-Auth= 88e085f476a2e059a6d446b41a32c71961a06572fbe7ae6b35cae97d6c92f69d
unit key bytes 00..1f, label "unitkey\n", same key and nonce
  enc   = 57814ce512dd9e0d9aa8599e48e1a900144720b0376b6463b770b243e6c1148c
new key bytes 20..3f, label "newkey\n", same key and nonce
  enc   = 65f269b9824789686417b53d35f69f1c56e0d3c3bd8ca8d3f862825dd5482955
```

---

### Task 1: `tools/stopbitlib.py`, the shared gateway protocol

**Files:**
- Create: `tools/stopbitlib.py`, `tests/test_stopbitlib.py`
- Modify: `tools/n540.py` (import from stopbitlib; keep every command and message), `tests/host.sh` (run the new test like `test_usrcrypt.py`)

**Interfaces:**
- Produces (exact):
  - `PBKDF2_ROUNDS = 30000`
  - `class GatewayError(Exception)`: `__init__(self, message, status=None)`; `.status: int|None`; `str(e)` is the message.
  - `derive(password: str, salt: bytes) -> bytes`
  - `sign_headers(key: bytes, nonce: str, method: str, path: str, body: bytes) -> dict` → `{"X-Auth": hex, "X-Body-SHA256": hex}`
  - `xor_pad(key: bytes, label: bytes, nonce: str, data: bytes) -> bytes` → data XOR HMAC(key, label + nonce) (len(data) ≤ 32)
  - `class Device`: `__init__(self, host: str, key: bytes|None = None)`; attrs `name, port, host, key`; `resolve()`; `raw(method, path, body=b"", headers=None, timeout=60) -> (int, bytes)`; `get(path, timeout=10) -> bytes`; `get_json(path, timeout=10) -> dict`; `load_key()` (base: raises `GatewayError("no key for <name>")` if `key` is None); `nonce() -> str`; `auth(method, path, body=b"", nonce=None, timeout=60) -> bytes`. Non-200 → `GatewayError(f"{method} {path}: {status} {text}", status)`.
  - `config_batches(lines: list[str], limit: int = 4000) -> list[list[str]]` (n540.py `load` order: other lines, whole devices, `net.` last)
  - `load_lines(d: Device, lines: list[str]) -> bool` (POST each batch to `/api/config`; returns whether any reply had `net_pending`; on failure `GatewayError("batch k of n failed; batches 1 to k-1 were applied: …")` or `"batch 1 of n failed; nothing was applied: …"`)
  - `wait_back(d: Device, secs: float = 40, boots: int|None = None) -> dict` (raises `GatewayError("device did not come back")`)
  - `install_app(d: Device, img: bytes, timeout: float = 150) -> int` (POST /install, returns slot)
  - `confirm_started(d: Device, want: str, slot: int, before: int|None) -> dict` (wait_back, check mode/slot/version, POST /confirm; mismatch → `GatewayError("new image did not come up (rolled back: now …); not confirmed")`)
  - `image_identity(img: bytes) -> dict` → `{"board": "n540"|"n580"|None, "kind": "app"|"loader"|None, "version": str}`; magic bytes at 0x2A0: `b"N5AP"`, `b"N8AP"`, `b"N5LD"`, `b"N8LD"`; version = bytes 0x2A8..0x2C0 up to the first NUL, decoded ASCII (errors replaced); too short → all None/"".

- [ ] **Step 1: Write the failing test** `tests/test_stopbitlib.py`:

```python
#!/usr/bin/env python3
"""stopbitlib: known answers, batching, image identity. Prints 'ok' on success."""
import os, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import stopbitlib as sb

KEY = bytes.fromhex("8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195")

class T(unittest.TestCase):
    def test_derive(self):
        self.assertEqual(sb.derive("correct horse", bytes.fromhex("00112233445566778899aabbccddeeff")), KEY)
    def test_sign(self):
        h = sb.sign_headers(KEY, "0123abcd", "POST", "/api/config", b"port1.baud=9600")
        self.assertEqual(h["X-Body-SHA256"], "13314c3f52d054b7c2c2a927dc2d196bab78f6ecf8967a5e84fa5cf450b21161")
        self.assertEqual(h["X-Auth"], "88e085f476a2e059a6d446b41a32c71961a06572fbe7ae6b35cae97d6c92f69d")
    def test_pads(self):
        self.assertEqual(sb.xor_pad(KEY, b"unitkey\n", "0123abcd", bytes(range(32))).hex(),
                         "57814ce512dd9e0d9aa8599e48e1a900144720b0376b6463b770b243e6c1148c")
        self.assertEqual(sb.xor_pad(KEY, b"newkey\n", "0123abcd", bytes(range(32, 64))).hex(),
                         "65f269b9824789686417b53d35f69f1c56e0d3c3bd8ca8d3f862825dd5482955")
    def test_batches_order_and_limit(self):
        lines = ["net.mode=dhcp", "dev2.profile=x", "port1.baud=9600", "dev2.port=1", "dev1.profile=y", "device.name=a"]
        b = sb.config_batches(lines)
        self.assertEqual(b, [["port1.baud=9600", "device.name=a", "dev2.profile=x", "dev2.port=1", "dev1.profile=y", "net.mode=dhcp"]])
        big = ["port1.name=" + "x" * 30] * 300
        bs = sb.config_batches(big)
        self.assertTrue(len(bs) > 1 and all(len("\n".join(x)) <= 4000 for x in bs))
        self.assertEqual(sum(bs, []), big)
    def test_batches_keep_device_whole(self):
        dev = ["dev3.%s=%s" % (k, "v" * 300) for k in ("profile", "name", "label", "prefix")]
        lines = ["port1.name=" + "p" * 3000] + dev
        bs = sb.config_batches(lines)
        self.assertEqual(bs, [lines[:1], dev])
    def test_image_identity(self):
        img = bytearray(0x400)
        img[0x2A0:0x2A4] = b"N8AP"; img[0x2A8:0x2B0] = b"2026.49\0"
        self.assertEqual(sb.image_identity(bytes(img)), {"board": "n580", "kind": "app", "version": "2026.49"})
        img[0x2A0:0x2A4] = b"N5LD"
        self.assertEqual(sb.image_identity(bytes(img))["board"], "n540")
        self.assertEqual(sb.image_identity(bytes(img))["kind"], "loader")
        self.assertEqual(sb.image_identity(b"short"), {"board": None, "kind": None, "version": ""})
        img[0x2A0:0x2A4] = b"XXXX"
        self.assertEqual(sb.image_identity(bytes(img))["kind"], None)
    def test_error_text(self):
        e = sb.GatewayError("POST /x: 401 bad auth", 401)
        self.assertEqual((str(e), e.status), ("POST /x: 401 bad auth", 401))

if __name__ == "__main__":
    r = unittest.main(exit=False, verbosity=0).result
    if r.wasSuccessful(): print("ok")
    sys.exit(0 if r.wasSuccessful() else 1)
```

- [ ] **Step 2: Run it to see it fail**: `python3 -I tests/test_stopbitlib.py` → `ModuleNotFoundError: No module named 'stopbitlib'`.

- [ ] **Step 3: Write `tools/stopbitlib.py`** by moving the code from `tools/n540.py` (lines 36-128 today: `Device`, `has_library`, `started`, `wait_back`, `derive`; and `load`'s batching at the `cmd == "load"` branch):

```python
"""The Stopbit gateway protocol, shared by tools/n540.py and the manager (manager/).

Requests that change something are signed: X-Auth = HMAC-SHA256(key, nonce "\n" METHOD " " path
"\n" sha256hex(body)), X-Body-SHA256 = sha256hex(body); the nonce comes from GET /nonce and is
good once. Keys are PBKDF2-HMAC-SHA256(password, the unit's salt, 30000 rounds)."""
import hashlib, hmac, http.client, json, re, socket, time

PBKDF2_ROUNDS = 30000        # must match web/index.html and manager/web/crypto.js
DEV_LINE = re.compile(r"dev(\d+)\.")
MAGIC = {b"N5AP": ("n540", "app"), b"N8AP": ("n580", "app"), b"N5LD": ("n540", "loader"), b"N8LD": ("n580", "loader")}


class GatewayError(Exception):
    def __init__(self, message, status=None):
        super().__init__(message)
        self.status = status


def derive(password, salt):
    return hashlib.pbkdf2_hmac("sha256", password.encode(), salt, PBKDF2_ROUNDS)


def sign_headers(key, nonce, method, path, body):
    sha = hashlib.sha256(body).hexdigest()
    mac = hmac.new(key, f"{nonce}\n{method} {path}\n{sha}".encode(), hashlib.sha256).hexdigest()
    return {"X-Auth": mac, "X-Body-SHA256": sha}


def xor_pad(key, label, nonce, data):
    pad = hmac.new(key, label + nonce.encode(), hashlib.sha256).digest()
    if len(data) > len(pad):
        raise ValueError("at most 32 bytes")
    return bytes(a ^ b for a, b in zip(data, pad))


class Device:
    def __init__(self, host, key=None):
        # Resolve once, IPv4 only: macOS stalls 5 s waiting for a .local AAAA record.
        self.name, _, port = host.partition(":")
        self.port = int(port or 80)
        self.key = key
        self.resolve()

    def resolve(self):
        self.host = socket.getaddrinfo(self.name, self.port, socket.AF_INET)[0][4][0]

    def raw(self, method, path, body=b"", headers=None, timeout=60):
        c = http.client.HTTPConnection(self.host, self.port, timeout=timeout)
        try:
            c.request(method, path, body=body or None, headers=headers or {})
            r = c.getresponse()
            data = r.read()
        finally:
            c.close()
        return r.status, data

    def get(self, path, timeout=10):
        st, data = self.raw("GET", path, timeout=timeout)
        if st != 200:
            raise GatewayError(f"GET {path}: {st} {data.decode(errors='replace').strip()}", st)
        return data

    def get_json(self, path, timeout=10):
        return json.loads(self.get(path, timeout))

    def load_key(self):
        if self.key is None:
            raise GatewayError(f"no key for {self.name}")

    def nonce(self):
        return self.get("/nonce").decode().strip()

    def auth(self, method, path, body=b"", nonce=None, timeout=60):
        self.load_key()
        nonce = nonce or self.nonce()
        hdr = sign_headers(self.key, nonce, method, path, body)
        if method == "POST":
            hdr["Content-Length"] = str(len(body))
        st, data = self.raw(method, path, body, hdr, timeout)
        if st != 200:
            raise GatewayError(f"{method} {path}: {st} {data.decode(errors='replace').strip()}", st)
        return data


def config_batches(lines, limit=4000):
    units = [[l] for l in lines if not DEV_LINE.match(l) and not l.startswith("net.")]
    devs, net = {}, []
    for l in lines:                                         # a device's lines stay together
        m = DEV_LINE.match(l)
        if m:
            devs.setdefault(m.group(1), []).append(l)
        elif l.startswith("net."):
            net.append(l)
    units += list(devs.values()) + ([net] if net else [])   # the rest, whole devices, then net.*
    batches, batch = [], []
    for u in units:
        if batch and len("\n".join(batch + u)) > limit:
            batches.append(batch)
            batch = []
        batch += u
    if batch:
        batches.append(batch)
    return batches


def load_lines(d, lines):
    batches = config_batches(lines)
    pending = False
    for k, b in enumerate(batches):
        try:
            r = json.loads(d.auth("POST", "/api/config", "\n".join(b).encode()))
        except (GatewayError, OSError, ValueError) as e:
            raise GatewayError(f"batch {k + 1} of {len(batches)} failed; batches 1 to {k} were applied: {e}" if k else
                               f"batch 1 of {len(batches)} failed; nothing was applied: {e}",
                               getattr(e, "status", None))
        pending = pending or r.get("net_pending", False)
    return pending


def wait_back(d, secs=40, boots=None):
    """`boots`: the count before; an answer with the same count is from before the restart."""
    end = time.time() + secs
    time.sleep(1.5)
    while time.time() < end:
        try:
            d.resolve()      # loader and app may not share an address
            s = d.get_json("/status")
            if boots is None or s["mode"] != "app" or s["boots"] > boots:
                return s
            time.sleep(0.5)
        except (OSError, http.client.HTTPException, ValueError, GatewayError):
            time.sleep(0.5)
    raise GatewayError("device did not come back")


def install_app(d, img, timeout=150):
    return int(d.auth("POST", "/install", img, timeout=timeout).split(b"slot=")[1])


def confirm_started(d, want, slot, before):
    """Wait for the image just installed, then keep it."""
    s = wait_back(d, boots=before)
    # The version alone can't tell a rollback apart from success; the slot can.
    if s["mode"] != "app" or s["running_slot"] != slot or s["version"] != want:
        raise GatewayError(f"new image did not come up (rolled back: now {s['mode']} "
                           f"{s['version']} slot {s['running_slot']}, wanted slot {slot}); not confirmed")
    d.auth("POST", "/confirm")
    return s


def image_identity(img):
    if len(img) < 0x2C0:
        return {"board": None, "kind": None, "version": ""}
    board, kind = MAGIC.get(bytes(img[0x2A0:0x2A4]), (None, None))
    return {"board": board, "kind": kind, "version": bytes(img[0x2A8:0x2C0]).split(b"\0")[0].decode("ascii", "replace")}
```

- [ ] **Step 4: Rewire `tools/n540.py`** so behaviour and messages stay identical:
  - `import stopbitlib as sb`; `PBKDF2_ROUNDS = sb.PBKDF2_ROUNDS`; `derive = sb.derive`; `DEV_LINE = sb.DEV_LINE`.
  - `class Device(sb.Device)`: `__init__(self, host)` calls `super().__init__(host)`; `load_key()` reads `KEYFILE` when `self.key is None` (as today); keep `_raw = sb.Device.raw` as an alias (tests/test_install.py and others may call `d._raw`; grep `tests/` for `_raw(` and keep them working).
  - `has_library`, `wait_back`, `started` become thin wrappers: `wait_back = sb.wait_back`; `started(d, want, slot, before)` calls `s = sb.confirm_started(...)` then prints the same `running … from slot …, confirmed` line.
  - `load`: `pending = sb.load_lines(d, lines)` then the same print.
  - In `main`'s caller (`if __name__ == "__main__":`), wrap: `except sb.GatewayError as e: raise SystemExit(str(e))`, so every former `SystemExit(...)` message from `get`/`auth`/`wait_back`/`started`/`load` prints the same text.
  - Keep `KEYFILE`, `N540_KEY`, all commands and help text unchanged.
  - Check: `grep -n "SystemExit\|_raw\|\.get(\|\.auth(" tests/*.py tools/*.py` and make sure every caller still works (tests import `n540` and use `n540.Device`, `d.get`, `d.auth`, `d.load_key`, `d.key`, `d._raw`).

- [ ] **Step 5: Add to `tests/host.sh`** after the usrcrypt line:

```sh
if out=$(python3 -I tests/test_stopbitlib.py 2>&1); then echo "stopbitlib: $out"; else echo "stopbitlib: FAILED"; echo "$out"; fail=1; fi
```

- [ ] **Step 6: Run** `python3 -I tests/test_stopbitlib.py` → `ok`; `tests/host.sh` → passes; `python3 tools/n540.py --help` prints the same help; with the simulator running (`CC=clang tests/sim/run.sh > /tmp/sim.log 2>&1 &`, wait for `curl -s 127.0.0.1:8541/status`), run `python3 tests/test_install.py 127.0.0.1:8541` and `python3 tests/test_http.py 127.0.0.1:8541` if it takes that argument (check its docstring) → pass; stop the simulator (`pkill -f n540sim`).

- [ ] **Step 7: Commit** `git add tools/stopbitlib.py tools/n540.py tests/test_stopbitlib.py tests/host.sh` → message "Tools: stopbitlib, the gateway protocol shared by n540.py and the manager".

---

### Task 2: the fake gateway for tests

**Files:**
- Create: `manager/tests/fakeunit.py`, `manager/tests/test_fakeunit.py`, `manager/tests/__init__.py` (empty), `manager/tests/paths.py`
- Modify: `tests/host.sh` (run the manager tests)

**Interfaces:**
- Consumes: `stopbitlib.sign_headers`, `stopbitlib.derive`, `stopbitlib.Device`.
- Produces:
  - `manager/tests/paths.py`: puts `<repo>/manager` and `<repo>/tools` on `sys.path` (`import paths` first in every manager test).
  - `class FakeUnit` (context manager): `FakeUnit(ports=4, board="n540", password="pw-unit", host=None, version="fake-1", update_key=True)`; attributes `.addr` (`"127.0.0.1:<port>"`), `.host` (default `f"{board}-{random 6 hex}"`), `.salt` (16 bytes), `.key` (derived from password and salt), `.settings` (dict key → value, ordered as the gateway prints them), `.posts` (list of `(path, body_text)` of accepted signed POSTs), `.listen_only`, `.boots`, `.running_slot`, `.version`, `.confirmed`, `.find_started` (list of bodies), `.fail_next_config` (str or None: next `/api/config` answers 400 with this text).
  - Endpoints: `GET /status` (mode app, version, host, mac, ip, boots, running_slot, slots), `GET /nonce` (random 16 hex, single use), `GET /api/login` (`{"password_set":true,"salt":hex}` plus `"update_key":false,"pw_first_s":0` when `update_key=False`), `GET /api/settings` (`{"text": "# fake\n" + lines}`), `GET /api/state` (`{"version":…, "ports":[{"state":"listening","serial_rx":…,"serial_tx":…,"net_rx":…,"net_tx":…,"peers":0}…], "net_pending":false}`), `GET /api/devices` (`{"profiles":[{"id":"eg4-bms","name":"EG4 battery"}],"line_use":[0…],"devices":[…from dev lines…]}`), `GET /api/library` (`{"spaces":7,"job":"","percent":0,"images":[…]}`), signed `POST /api/check` (200 `ok`), `/api/config` (applies `key=value` lines all-or-nothing: unknown key → 400 `unknown setting <key>`; returns `{"net_pending": true}` if any `net.` value changed), `/api/keep` (clears pending), `/api/devices/find` (refuses 409 `port N is listen-only` on a listen_only port, else records), `/install` (body = image; slot = 1 - running_slot; returns `slot=N`; then after 0.2 s: boots += 1, running_slot = slot, version = image's version from 0x2A8), `/confirm`, `/rollback` (`sha=…`), `/reboot`. Wrong or reused signature → 401 `bad auth`.
  - Settings it starts with (exact keys, the gateway's order; values defaults): `device.name=fake`, `net.mode=dhcp`, `net.ip=`, `net.mask=`, `net.gateway=`, `net.dns=`, `net.ntp=`, then for each port i: `porti.name=`, `porti.enabled=0`, `porti.mode=server`, `porti.baud=9600`, `porti.data_bits=8`, `porti.parity=none`, `porti.stop_bits=1`, `porti.gap_ms=0`, `porti.packet_len=1400`, `porti.local_port=400i` (4001…), `porti.remote_host=`, `porti.remote_port=0`, `porti.echo_cancel=0`, `porti.loopback=0`, `porti.listen_only=0`, `porti.quiet_min=0`, `porti.access=`, `porti.modbus_timeout=1000`, `porti.modbus_broadcast=0`, `porti.modbus_framing=tcp`, `porti.modbus_tcp=1`, `porti.ip=`; then `dev1.profile=` … `dev16.profile=` (empty devices). A device set by config gets the lines `devN.profile, name, label, port, address, enabled, controls, ids, prefix` (defaults `""`, `""`, `""`, `1`, `1`, `1`, `0`, `own`, `""`).

- [ ] **Step 1: Write `manager/tests/paths.py`:**

```python
import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
for p in (os.path.join(ROOT, "manager"), os.path.join(ROOT, "tools")):
    if p not in sys.path:
        sys.path.insert(0, p)
```

- [ ] **Step 2: Write the failing test** `manager/tests/test_fakeunit.py`:

```python
import json, unittest
import paths  # noqa: F401
import stopbitlib as sb
from fakeunit import FakeUnit

class T(unittest.TestCase):
    def test_signed_config_and_settings(self):
        with FakeUnit(ports=8, board="n580") as u:
            d = sb.Device(u.addr, u.key)
            self.assertEqual(d.get_json("/status")["host"], u.host)
            self.assertTrue(u.host.startswith("n580-"))
            self.assertEqual(json.loads(d.auth("POST", "/api/config", b"port3.baud=19200")), {"net_pending": False})
            self.assertIn("port3.baud=19200\n", d.get_json("/api/settings")["text"])
            self.assertIn("port8.ip=\n", d.get_json("/api/settings")["text"])
    def test_bad_signature_and_nonce_reuse(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, b"\0" * 32)
            with self.assertRaises(sb.GatewayError) as e:
                d.auth("POST", "/api/check")
            self.assertEqual(e.exception.status, 401)
            good = sb.Device(u.addr, u.key)
            n = good.nonce()
            good.auth("POST", "/api/check", nonce=n)
            with self.assertRaises(sb.GatewayError):
                good.auth("POST", "/api/check", nonce=n)
    def test_unknown_key_is_all_or_nothing(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, u.key)
            with self.assertRaises(sb.GatewayError) as e:
                d.auth("POST", "/api/config", b"port1.baud=300\nport1.bogus=1")
            self.assertEqual(e.exception.status, 400)
            self.assertEqual(u.settings["port1.baud"], "9600")
    def test_net_pending_and_keep(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, u.key)
            self.assertTrue(sb.load_lines(d, ["net.mode=static", "net.ip=10.20.0.9"]))
            d.auth("POST", "/api/keep")
            self.assertFalse(d.get_json("/api/state")["net_pending"])
    def test_install_restarts_with_new_version(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, u.key)
            img = bytearray(0x400); img[0x2A0:0x2A4] = b"N5AP"; img[0x2A8:0x2B0] = b"newver\0\0"
            before = d.get_json("/status")["boots"]
            slot = sb.install_app(d, bytes(img))
            s = sb.confirm_started(d, "newver", slot, before)
            self.assertEqual((s["version"], s["running_slot"], u.confirmed), ("newver", slot, True))
    def test_login_without_update_key(self):
        with FakeUnit(update_key=False) as u:
            self.assertIs(sb.Device(u.addr).get_json("/api/login")["update_key"], False)

if __name__ == "__main__":
    unittest.main()
```

- [ ] **Step 3: Run it to see it fail**: `cd manager/tests && python3 -m unittest test_fakeunit` → `ModuleNotFoundError: No module named 'fakeunit'`.

- [ ] **Step 4: Write `manager/tests/fakeunit.py`** to the interface above: a `ThreadingHTTPServer` on `127.0.0.1:0` in a daemon thread started by `__enter__`, stopped by `__exit__`. Verification: read `X-Auth` and `X-Body-SHA256`, recompute with `sb.sign_headers(self.key, nonce, "POST", path, body)` for each outstanding nonce (a set; the matching one is removed), constant-time compare (`hmac.compare_digest`), also check the body's SHA-256 equals the header. `confirm_started` needs `wait_back` to see `boots` grow: do the restart in a `threading.Timer(0.2, …)`. `/status` `slots`: two dicts `{"valid":true,"seq":n,"version":v,"confirmed":bool,"tries":3}`. `/api/library` `images`: one entry per installed image `{"version","size","sha","seq","running","kept","tried"}` (`sha` = sha256 hex of the image). Keep it under ~250 lines; no third-party code.

- [ ] **Step 5: Run** `cd manager/tests && python3 -m unittest test_fakeunit -v` → 6 tests OK.

- [ ] **Step 6: Add to `tests/host.sh`** (after stopbitlib):

```sh
if out=$(cd manager/tests && python3 -m unittest -q 2>&1); then echo "manager: ok"; else echo "manager: FAILED"; echo "$out"; fail=1; fi
```

(`unittest` discovery in `manager/tests` picks up every `test_*.py`; `test_sim.py` from Task 9 must skip itself unless `STOPBIT_SIM` is set.)

- [ ] **Step 7: Commit**: "Manager: a fake gateway for its tests".

---

### Task 3: app core: config, store, sign-in, server skeleton

**Files:**
- Create: `manager/stopbit_manager/{__init__,__main__,config,store,auth,server}.py`, `manager/tests/test_auth.py`, `manager/tests/client.py`, `manager/web/index.html` (placeholder page: title "Stopbit Manager" and "loading"; Task 8 replaces it), `manager/web/crypto.js` (Task 8 fills it; for now copy the crypto block now, see Task 8 Step 1)

**Interfaces:**
- Produces:
  - `config.Config` (dataclass): `scan: list[str]` (from `STOPBIT_SCAN`, comma-separated, stripped, empty items dropped; each item a CIDR, an address, or `address:port`), `backup_at: str|None` (`STOPBIT_BACKUP_AT`, default `"03:30"`, `""` → None, else must match `^\d\d:\d\d$`), `keep: int` (`STOPBIT_KEEP`, default 30, min 1), `port: int` (`STOPBIT_PORT`, default 8080), `data: str` (`STOPBIT_DATA`, default `/data`), `web: str` (directory of the page, default `<package>/../web`, override `STOPBIT_WEB`). `Config.from_env(env: dict) -> Config`, `ValueError` with a clear message on bad values.
  - `store.Store(data_dir)`: `read(name, default)` → parsed JSON or default; `write(name, obj, secret=False)` (atomic: temp file in the same dir, `fsync`, `os.replace`; `secret=True` → mode 0600 before rename); `path(*parts)`; creates the dir.
  - `auth.Auth(store)`: `password_set() -> bool`; `salt_hex() -> str` (random 16-byte salt made on first call and stored in `app.json` with no key); `set_first(salt_hex, key_hex) -> None` (only while none set, else `PermissionError`); `change(new_salt_hex, enc_key_hex, nonce)` (new key = enc XOR HMAC(old key, `"newkey\n"+nonce`)); `new_nonce() -> str` (16 random bytes hex; at most 64 outstanding, oldest dropped; each lives 120 s); `verify(method, path, body, x_auth, x_sha) -> str|None` → returns the nonce used if valid (removing it), else None after a 1 s sleep (`time.sleep`, injectable as `self.sleep`) and `self.failures += 1`; a `threading.Lock` makes checks one at a time; `key: bytes|None`. `app.json` = `{"salt": hex, "key": hex|null}` written with `secret=True`.
  - `server.build_context(cfg) -> Context`: makes the `Store` and `Auth` (and, as later tasks add them, `Units`, `Jobs`, `Backups`, `Firmware`); `__main__.py` and the tests both call it, so each later task wires its part in one place.
  - `server.make_server(cfg, ctx) -> ThreadingHTTPServer` where `ctx` is `server.Context(cfg, store, auth, units=None, backups=None, firmware=None, jobs=None)`; `server.ROUTES: dict[str, callable]` filled by later tasks via `server.route(path)(fn)`; handler signature `fn(ctx, req) -> (status:int, obj)` where `req` has `.json` (parsed body or {}), `.body` (bytes), `.nonce` (str); errors raise `server.ApiError(status, message)` → JSON `{"error": message}`.
  - Unsigned: `GET /` → `web/index.html`; `GET /crypto.js`; `GET /nonce` → text; `GET /api/app` → `{"password_set": bool, "salt": hex}`; `POST /api/app/password` → if no password: body `salt=<32hex>\nkey=<64hex>` sets it (unsigned; needs `X-Body-SHA256` matching the body); if set: must be signed and body `salt=…\nkey=<enc>` (change).
  - Everything else `POST /api/...` must be signed (401 `{"error":"sign in"}` otherwise); `GET /api/...` other than `/api/app` → 405.
  - Responses: JSON, `Cache-Control: no-store`, `X-Frame-Options: DENY`, `X-Content-Type-Options: nosniff`, `Content-Security-Policy: default-src 'self'; style-src 'self' 'unsafe-inline'; script-src 'self'`; request bodies over 4 MiB → 413 (firmware uploads stay under that: images are < 1 MiB).
  - `manager/tests/client.py`: `class AppClient(base_url)` with `set_password(pw)`, `sign_in(pw)`, `call(path, obj=None, body=None) -> (status, obj)` signing with the derived key (same as the page).
  - `__main__.py`: `python3 -m stopbit_manager` reads `Config.from_env(os.environ)`, builds the context (Tasks 4-7 add theirs), serves on `0.0.0.0:<port>`; logs one line per start.

- [ ] **Step 1: Write the failing test** `manager/tests/test_auth.py`:

```python
import json, os, tempfile, unittest, http.client
import paths  # noqa: F401
from stopbit_manager.config import Config
from stopbit_manager import server
from client import AppClient

def start(tmp, env=None):
    cfg = Config.from_env({"STOPBIT_DATA": tmp, "STOPBIT_PORT": "0", "STOPBIT_SCAN": "", **(env or {})})
    ctx = server.build_context(cfg)
    ctx.auth.sleep = lambda s: None
    srv = server.make_server(cfg, ctx)
    import threading; threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, ctx, f"http://127.0.0.1:{srv.server_address[1]}"

class T(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.srv, self.ctx, self.url = start(self.tmp)
    def tearDown(self):
        self.srv.shutdown()

    def test_config(self):
        c = Config.from_env({"STOPBIT_SCAN": "10.20.0.0/24, 127.0.0.1:8541,", "STOPBIT_BACKUP_AT": ""})
        self.assertEqual((c.scan, c.backup_at, c.keep, c.port), (["10.20.0.0/24", "127.0.0.1:8541"], None, 30, 8080))
        with self.assertRaises(ValueError):
            Config.from_env({"STOPBIT_BACKUP_AT": "3pm"})

    def test_first_password_then_signed_only(self):
        c = AppClient(self.url)
        st, a = c.get_json("/api/app")
        self.assertEqual((st, a["password_set"]), (200, False))
        self.assertEqual(c.call("/api/units")[0], 401)
        c.set_password("app-password-1")
        self.assertTrue(c.get_json("/api/app")[1]["password_set"])
        self.assertEqual(AppClient(self.url).raw_first_password("x" * 32, "00" * 32)[0], 403)  # no second first password
        c.sign_in("app-password-1")
        self.assertNotEqual(c.call("/api/units")[0], 401)   # 200 once Task 4 adds the route; 404 before
        bad = AppClient(self.url); bad.sign_in("wrong")
        self.assertEqual(bad.call("/api/units")[0], 401)
        self.assertEqual(self.ctx.auth.failures, 1)

    def test_nonce_single_use(self):
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        n = c.nonce()
        self.assertNotEqual(c.call("/api/units", nonce=n)[0], 401)
        self.assertEqual(c.call("/api/units", nonce=n)[0], 401)

    def test_change_password(self):
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        self.assertEqual(c.change_password("app-password-2")[0], 200)
        self.assertEqual(c.call("/api/units")[0], 401)       # the old key no longer works
        c.sign_in("app-password-2")
        self.assertNotEqual(c.call("/api/units")[0], 401)

    def test_files_are_private(self):
        c = AppClient(self.url); c.set_password("app-password-1")
        self.assertEqual(os.stat(os.path.join(self.tmp, "app.json")).st_mode & 0o777, 0o600)

    def test_page_and_headers(self):
        h = http.client.HTTPConnection("127.0.0.1", self.srv.server_address[1]); h.request("GET", "/")
        r = h.getresponse(); r.read()
        self.assertEqual(r.status, 200)
        self.assertEqual(r.getheader("X-Frame-Options"), "DENY")
        self.assertIn("default-src 'self'", r.getheader("Content-Security-Policy"))

if __name__ == "__main__":
    unittest.main()
```

`client.py` (write it in this step; the page does the same in JS):

```python
import hashlib, json, os, urllib.request, urllib.error
import paths  # noqa: F401
import stopbitlib as sb

class AppClient:
    def __init__(self, url):
        self.url, self.key = url.rstrip("/"), None
    def _req(self, method, path, body=b"", headers=None):
        rq = urllib.request.Request(self.url + path, data=body if method == "POST" else None, method=method, headers=headers or {})
        try:
            with urllib.request.urlopen(rq, timeout=30) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            return e.code, e.read()
    def get_json(self, path):
        st, b = self._req("GET", path)
        return st, json.loads(b) if b else None
    def nonce(self):
        return self._req("GET", "/nonce")[1].decode().strip()
    def raw_first_password(self, salt_hex, key_hex):
        body = f"salt={salt_hex}\nkey={key_hex}".encode()
        st, b = self._req("POST", "/api/app/password", body, {"X-Body-SHA256": hashlib.sha256(body).hexdigest(), "Content-Type": "text/plain"})
        return st, b
    def set_password(self, pw):
        salt = self.get_json("/api/app")[1]["salt"]
        st, b = self.raw_first_password(salt, sb.derive(pw, bytes.fromhex(salt)).hex())
        assert st == 200, (st, b)
    def sign_in(self, pw):
        salt = self.get_json("/api/app")[1]["salt"]
        self.key = sb.derive(pw, bytes.fromhex(salt))
    def change_password(self, pw):
        salt = os.urandom(16)
        n = self.nonce()
        enc = sb.xor_pad(self.key, b"newkey\n", n, sb.derive(pw, salt))
        return self.call("/api/app/password", body=f"salt={salt.hex()}\nkey={enc.hex()}".encode(), nonce=n)
    def call(self, path, obj=None, body=None, nonce=None):
        body = body if body is not None else json.dumps(obj or {}).encode()
        n = nonce or self.nonce()
        h = sb.sign_headers(self.key or b"\0" * 32, n, "POST", path, body)
        h["X-Nonce"] = n
        h["Content-Type"] = "application/octet-stream" if obj is None and body is not None and not body.startswith(b"{") else "application/json"
        st, b = self._req("POST", path, body, h)
        try:
            return st, json.loads(b) if b else None
        except ValueError:
            return st, b
```

Note the `X-Nonce` header: the app's own requests carry the nonce they were signed with, so the server can check that nonce directly (the gateways try each outstanding nonce; the app need not). `server` reads `X-Nonce`, and `auth.verify` checks that nonce is outstanding, unexpired, and that the MAC matches; then removes it.

- [ ] **Step 2: Run it to see it fail**: `cd manager/tests && python3 -m unittest test_auth` → import errors.

- [ ] **Step 3: Implement** `config.py`, `store.py`, `auth.py`, `server.py`, `__init__.py` (`__version__ = "0.1"`), `__main__.py` to the interfaces. Key parts of `auth.verify`:

```python
def verify(self, method, path, body, x_auth, x_sha, nonce):
    with self.lock:
        ok = False
        born = self.nonces.pop(nonce, None) if nonce else None
        if self.key and born is not None and time.monotonic() - born < 120 and x_auth and x_sha:
            want = sb.sign_headers(self.key, nonce, method, path, body)
            ok = hmac.compare_digest(want["X-Auth"], x_auth) and hmac.compare_digest(want["X-Body-SHA256"], x_sha)
        if not ok:
            self.failures += 1
            self.sleep(1)
        return ok
```

`server` handler: reads the body (≤ 4 MiB, else 413), routes `GET` paths, `POST /api/app/password` (first: needs `X-Body-SHA256` = sha256(body), else 400; already set → 403 `{"error":"a password is set"}` unless signed → change), all other `POST /api/*`: `verify(...)` else 401 `{"error":"sign in"}`; unknown path → 404; handler exceptions: `ApiError` → its status; any other exception → 500 `{"error": "internal error"}` and the traceback to stderr.

- [ ] **Step 4: Run** `cd manager/tests && python3 -m unittest test_auth -v` → all pass (`/api/units` gives 404 until Task 4: the tests assert "not 401").

- [ ] **Step 5: Run** `tests/host.sh` → passes. **Commit**: "Manager: settings, data files, its own sign-in and the server".

---

### Task 4: units: scan, identify, poll, keys

**Files:**
- Create: `manager/stopbit_manager/units.py`, `manager/tests/test_units.py`
- Modify: `manager/stopbit_manager/server.py` (routes), `__main__.py` (start the poller)

**Interfaces:**
- Consumes: `stopbitlib.Device`, `GatewayError`, `xor_pad`; `store.Store`; `server.route`, `ApiError`.
- Produces:
  - `units.expand(scan: list[str], limit=4096) -> list[str]`: `"10.20.0.0/24"` → its hosts (`ipaddress.ip_network(strict=False).hosts()`, a /32 gives the one address) as `"a.b.c.d"`; `"a.b.c.d:port"` → itself; a name → itself; more than `limit` in all → `ValueError("scan ranges cover more than 4096 addresses")`.
  - `units.identify(status: dict) -> bool`: dict with keys `mode`, `version`, `host`, `mac`, `running_slot`.
  - `units.board_of(host: str) -> str|None`: prefix `n540-` / `n580-`. When the prefix says nothing (a renamed unit), `Units` asks the unit's `GET /api/hardware` (read `hwinfo_json` in `src/app/` for a board or model field and use it if there is one); still unknown → `board: null`, and firmware installs to that unit are refused with "board unknown".
  - `class Units(store, keep_seconds=…)`: 
    - `scan(addresses: list[str], workers=32, timeout=1.0) -> int` (number of units found or updated); records `{"host", "addr", "mac", "board", "version", "slot", "boots", "mode", "uptime_ms", "seen": epoch, "added": "scan"|"hand"}` in `units.json` keyed by `host`; an existing host with a new `addr` is updated (address followed).
    - `add(addr) -> dict` (GET /status; not a unit → `ApiError(400, "no Stopbit gateway answers at <addr>")`); `remove(host)` (also deletes its key).
    - `list() -> list[dict]` each with `key_state`: `"none"` | `"ok"` | `"needs password"`, `update_key: bool` (from `/api/login`: True unless `"update_key": false`), `password_set: bool`, `online: bool` (seen within 90 s).
    - `poll_once()`: GET /status for every known unit (timeout 3 s); updates fields and `seen`; if `addr` fails and the unit was found by name, re-resolve.
    - `salt(host) -> str` (from the unit's `/api/login`; `password_set` false → `ApiError(409, "this unit has no web password yet: set one on its own page or with tools/n540.py HOST passwd")`).
    - `set_key(host, enc_hex, nonce, app_key) -> None`: key = `xor_pad(app_key, b"unitkey\n", nonce, bytes.fromhex(enc_hex))`; check with signed `POST /api/check` on the unit (401 → `ApiError(400, "that password is not this unit's")`); store in `keys.json` (`{host: hex}`, `secret=True`).
    - `device(host) -> stopbitlib.Device` with the key (missing → `ApiError(409, "no key for <host>: add its password")`).
    - `call(host, method, path, body=b"", timeout=60) -> bytes`: signed call under the unit's lock; a 401 marks the unit `needs password` (stored flag) and raises `ApiError(409, "<host> refused the key: add its password again")`; other `GatewayError` → `ApiError(502, str(e))`; `OSError` → `ApiError(504, "<host> did not answer")`.
    - `get_json(host, path, timeout=10, cache_s=0) -> dict` (unsigned GET; `cache_s` > 0 caches per (host, path)).
    - `lock(host) -> threading.Lock` (one change at a time per unit; acquired with `timeout=0` in `call` for POSTs → `ApiError(409, "<host> is busy with another change")`).
    - `start_poller(interval=30)` (daemon thread) and `start_scanner(scan, interval=3600)` (daemon thread, first run at start).
  - Routes: `/api/units` → `{"units": list()}`; `/api/units/add {"addr"}`; `/api/units/remove {"host"}`; `/api/units/scan {}` → `{"found": n}`; `/api/units/salt {"host"}` → `{"salt": hex}`; `/api/units/key {"host","enc"}` (uses `req.nonce` and `ctx.auth.key`) → `{"ok": true}`.

- [ ] **Step 1: Write the failing test** `manager/tests/test_units.py`:

```python
import tempfile, unittest
import paths  # noqa: F401
import stopbitlib as sb
from fakeunit import FakeUnit
from stopbit_manager import units as U
from stopbit_manager.store import Store
from test_auth import start
from client import AppClient

class Pure(unittest.TestCase):
    def test_expand(self):
        self.assertEqual(U.expand(["10.20.0.0/30"]), ["10.20.0.1", "10.20.0.2"])
        self.assertEqual(U.expand(["10.20.0.5/32", "127.0.0.1:8541", "gw-a"]), ["10.20.0.5", "127.0.0.1:8541", "gw-a"])
        with self.assertRaises(ValueError):
            U.expand(["10.0.0.0/19"])
    def test_identify_and_board(self):
        self.assertTrue(U.identify({"mode": "app", "version": "v", "host": "h", "mac": "m", "running_slot": 0}))
        self.assertFalse(U.identify({"mode": "app"}))
        self.assertEqual((U.board_of("n580-abc123"), U.board_of("pump")), ("n580", None))

class WithUnits(unittest.TestCase):
    def setUp(self):
        self.a = FakeUnit(ports=4, board="n540").__enter__()
        self.b = FakeUnit(ports=8, board="n580", update_key=False).__enter__()
        self.tmp = tempfile.mkdtemp()
        self.srv, self.ctx, self.url = start(self.tmp, {"STOPBIT_SCAN": f"{self.a.addr},{self.b.addr}"})
        self.c = AppClient(self.url); self.c.set_password("app-password-1"); self.c.sign_in("app-password-1")
    def tearDown(self):
        self.srv.shutdown(); self.a.__exit__(None, None, None); self.b.__exit__(None, None, None)

    def add_key(self, u, pw):
        st, r = self.c.call("/api/units/salt", {"host": u.host}); self.assertEqual(st, 200, r)
        k = sb.derive(pw, bytes.fromhex(r["salt"]))
        n = self.c.nonce()
        return self.c.call("/api/units/key", {"host": u.host, "enc": sb.xor_pad(self.c.key, b"unitkey\n", n, k).hex()}, nonce=n)

    def test_scan_list_keys(self):
        self.assertEqual(self.c.call("/api/units/scan")[1], {"found": 2})
        us = {u["host"]: u for u in self.c.call("/api/units")[1]["units"]}
        self.assertEqual(us[self.a.host]["board"], "n540")
        self.assertEqual((us[self.a.host]["key_state"], us[self.a.host]["update_key"]), ("none", True))
        self.assertIs(us[self.b.host]["update_key"], False)
        self.assertEqual(self.add_key(self.a, "wrong")[0], 400)
        self.assertEqual(self.add_key(self.a, "pw-unit")[0], 200)
        self.assertEqual({u["host"]: u for u in self.c.call("/api/units")[1]["units"]}[self.a.host]["key_state"], "ok")
        self.assertNotIn("pw-unit", open(self.tmp + "/keys.json").read())

    def test_key_refused_later_marks_needs_password(self):
        self.c.call("/api/units/scan"); self.add_key(self.a, "pw-unit")
        self.a.key = b"\1" * 32                      # the unit's password changed
        with self.assertRaises(Exception):
            self.ctx.units.call(self.a.host, "POST", "/api/check")
        self.assertEqual({u["host"]: u for u in self.ctx.units.list()}[self.a.host]["key_state"], "needs password")

    def test_add_by_hand_and_address_followed(self):
        self.assertEqual(self.c.call("/api/units/add", {"addr": "127.0.0.1:1"})[0], 400)
        self.assertEqual(self.c.call("/api/units/add", {"addr": self.a.addr})[0], 200)
        self.ctx.units.scan([self.a.addr])
        self.assertEqual(len(self.ctx.units.list()), 1)

if __name__ == "__main__":
    unittest.main()
```

- [ ] **Step 2: Run to see it fail** (`ImportError: units`).
- [ ] **Step 3: Implement `units.py`** to the interface (threads via `concurrent.futures.ThreadPoolExecutor(max_workers=32)` for the scan; `units.json` written only when something changed; all dict access under one registry lock), register the routes in `server.py`, add `Units` to `server.build_context` and start its poller and scanner in `__main__.py` only (tests call `scan`/`poll_once` themselves).
- [ ] **Step 4: Run** `cd manager/tests && python3 -m unittest -v` → all pass; `tests/host.sh` passes.
- [ ] **Step 5: Commit**: "Manager: finds gateways, follows them, keeps their keys".

---

### Task 5: ports and devices

**Files:**
- Create: `manager/stopbit_manager/settings.py`, `manager/stopbit_manager/jobs.py`, `manager/tests/test_settings.py`, `manager/tests/test_ports.py`
- Modify: `server.py` (routes)

**Interfaces:**
- Produces in `settings.py` (pure functions, no I/O):
  - `parse(text: str) -> dict[str, str]` (ordered; skips blank and `#` lines; `key=value` split at the first `=`).
  - `ports(cfg: dict) -> list[dict]`: one dict per `portN.` group, `{"n": N, **{field: value}}`, N ascending.
  - `devices(cfg: dict) -> list[dict]`: `{"n": N, "profile", "name", "label", "port", "address", "enabled", "controls", "ids", "prefix"}` for each device with a non-empty profile.
  - `free_devices(cfg) -> list[int]` (device numbers with an empty profile, ascending).
  - `changes(cfg: dict, want: dict[str, str]) -> list[str]`: the `key=value` lines whose value differs (keys not in `cfg` → `ValueError(f"unknown setting {key}")`), in `cfg` order.
  - `diff(cfg: dict, lines: list[str]) -> list[dict]`: `[{"key", "before", "after"}]` per line (`before` `None` when absent).
  - `copy_port(src: dict, src_port: int, dst: dict, dst_port: int, with_devices: bool) -> list[str]`: lines for dst; every `port{src_port}.X` → `port{dst_port}.X` except `ip`; `local_port` kept only if no other port in `dst` (≠ dst_port) has that value, else dropped (dst keeps its own); with devices: each `src` device with `port == src_port` copied into the next of `free_devices(dst)` with `port = dst_port` (all its fields); not enough free slots → `ValueError("<dst> has room for k more devices, the port has m")`. Lines unchanged on dst are left out (use `changes`).
  - `PORT_ONLY = re.compile(r"port\d+\.")`, `DEV_ONLY = re.compile(r"dev\d+\.")`.
- `jobs.Jobs`: `start(title, fn) -> str` (runs `fn(job)` in a thread; `job.step(text)`, `job.done(result)`, exceptions → `error`), `get(id) -> {"id","title","state":"running"|"done"|"failed","steps":[...],"result","error"}`; finished jobs kept 1 hour.
- Routes (all `{"host": …}` plus):
  - `/api/ports {}` → `{"units": [{"host","board","online","key_state","ports":[{…settings…, "live": {state, serial_rx, serial_tx, net_rx, net_tx, peers} | null}]}]}` (settings from `/api/settings` cached 5 s; live from `/api/state` cached 5 s; a unit that does not answer has `"error"` and no ports).
  - `/api/ports/preview {"host","set":{key: value}}` → `{"lines":[…],"diff":[…]}` (only `portN.` keys allowed, else 400).
  - `/api/ports/apply {"host","set"}` → `{"job": id}`; the job: recompute lines against fresh settings, `stopbitlib.load_lines` via `units.device(host)` under the unit lock, then refresh the cache; result `{"applied": n_lines}`.
  - `/api/devices {"host"}` → `/api/devices` of the unit (real shape: `profiles` are id strings, `scan`, `find`, `line_use` (always 4 values in the firmware), `devices` entries keyed `n`) plus `"listen_only": [port numbers]` (from settings).
  - `/api/devices/preview` and `/api/devices/apply` → as ports, but only `devN.` keys; removing a device is `{"devN.profile": ""}`.
  - `/api/devices/find {"host","port","profile","from","to","confirm"}`: `confirm` must equal `port` (else 400 `confirm the port`); port `listen_only=1` → 409 `port N is listen-only: the app does not transmit there`; then signed `POST /api/devices/find` with body `port=N\nprofile=ID` (+ `\nfrom=A\nto=B` when given) → `{"started": true}`.
  - `/api/jobs/get {"id"}` → the job.

- [ ] **Step 1: Write the failing pure tests** `manager/tests/test_settings.py`:

```python
import unittest
import paths  # noqa: F401
from stopbit_manager import settings as S

def unit(ports, devs=()):
    t = "device.name=x\nnet.mode=dhcp\n"
    for i in range(1, ports + 1):
        t += f"port{i}.name=\nport{i}.mode=server\nport{i}.baud=9600\nport{i}.local_port={4000+i}\nport{i}.listen_only=0\nport{i}.ip=\n"
    for n in range(1, 17):
        d = dict(devs).get(n)
        t += f"dev{n}.profile=\n" if not d else "".join(f"dev{n}.{k}={v}\n" for k, v in d.items())
    return S.parse(t)

class T(unittest.TestCase):
    def test_parse_views(self):
        c = unit(2, {3: {"profile": "eg4-bms", "name": "bms", "label": "", "port": "2", "address": "4",
                         "enabled": "1", "controls": "0", "ids": "own", "prefix": ""}})
        self.assertEqual([p["n"] for p in S.ports(c)], [1, 2])
        self.assertEqual(S.ports(c)[1]["baud"], "9600")
        self.assertEqual([(d["n"], d["port"]) for d in S.devices(c)], [(3, "2")])
        self.assertEqual(S.free_devices(c)[:3], [1, 2, 4])
    def test_changes_and_diff(self):
        c = unit(2)
        self.assertEqual(S.changes(c, {"port2.baud": "19200", "port1.baud": "9600"}), ["port2.baud=19200"])
        with self.assertRaises(ValueError):
            S.changes(c, {"port9.baud": "1"})
        self.assertEqual(S.diff(c, ["port2.baud=19200"]), [{"key": "port2.baud", "before": "9600", "after": "19200"}])
    def test_copy_port_drops_ip_and_conflicting_tcp_port(self):
        src = unit(8); src["port6.ip"] = "10.20.0.16"; src["port6.baud"] = "115200"; src["port6.local_port"] = "4002"
        dst = unit(4)
        lines = S.copy_port(src, 6, dst, 3, False)
        self.assertIn("port3.baud=115200", lines)
        self.assertFalse(any(l.startswith("port3.ip=") for l in lines))
        self.assertFalse(any(l.startswith("port3.local_port=") for l in lines))   # 4002 is port 2's on dst
        src["port6.local_port"] = "4999"
        self.assertIn("port3.local_port=4999", S.copy_port(src, 6, dst, 3, False))
    def test_copy_port_with_devices(self):
        d = {"profile": "eg4-bms", "name": "bms", "label": "", "port": "6", "address": "4", "enabled": "1",
             "controls": "0", "ids": "own", "prefix": ""}
        src = unit(8, {1: d}); dst = unit(4, {1: dict(d, port="1")})
        lines = S.copy_port(src, 6, dst, 3, True)
        self.assertIn("dev2.profile=eg4-bms", lines)
        self.assertIn("dev2.port=3", lines)
        full = unit(4, {n: dict(d, port="1") for n in range(1, 17)})
        with self.assertRaises(ValueError):
            S.copy_port(src, 6, full, 3, True)

if __name__ == "__main__":
    unittest.main()
```

- [ ] **Step 2: Write the failing API test** `manager/tests/test_ports.py` (reuse `WithUnits` from `test_units.py` as a base class; scan and add keys for both fake units in `setUp`):

```python
import time, unittest
import paths  # noqa: F401
from test_units import WithUnits

def wait_job(c, jid, tries=100):
    for _ in range(tries):
        j = c.call("/api/jobs/get", {"id": jid})[1]
        if j["state"] != "running": return j
        time.sleep(0.05)
    raise AssertionError("job did not finish")

class T(WithUnits):
    def setUp(self):
        super().setUp(); self.c.call("/api/units/scan")
        self.add_key(self.a, "pw-unit"); self.add_key(self.b, "pw-unit")
    def test_table_has_every_port(self):
        r = self.c.call("/api/ports")[1]
        self.assertEqual(sorted(len(u["ports"]) for u in r["units"]), [4, 8])
    def test_preview_apply(self):
        p = self.c.call("/api/ports/preview", {"host": self.b.host, "set": {"port7.baud": "115200"}})[1]
        self.assertEqual(p["diff"], [{"key": "port7.baud", "before": "9600", "after": "115200"}])
        j = wait_job(self.c, self.c.call("/api/ports/apply", {"host": self.b.host, "set": {"port7.baud": "115200"}})[1]["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.b.settings["port7.baud"], "115200")
        self.assertEqual(self.c.call("/api/ports/preview", {"host": self.b.host, "set": {"dev1.profile": "x"}})[0], 400)
    def test_refused_batch_reports_the_unit_message(self):
        self.b.fail_next_config = "baud out of range"
        j = wait_job(self.c, self.c.call("/api/ports/apply", {"host": self.b.host, "set": {"port1.baud": "5"}})[1]["job"])
        self.assertEqual(j["state"], "failed"); self.assertIn("baud out of range", j["error"])
    def test_find_rules(self):
        for k, v in (("port1.listen_only", "1"), ("port1.enabled", "1"), ("port1.mode", "modbus"),
                     ("port2.enabled", "1"), ("port2.mode", "modbus")):
            self.a.settings[k] = v
        base = {"host": self.a.host, "profile": "eg4-bms"}
        self.assertEqual(self.c.call("/api/devices/find", dict(base, port=2, confirm=1))[0], 400)
        self.assertEqual(self.c.call("/api/devices/find", dict(base, port=1, confirm=1))[0], 409)
        self.assertEqual(self.c.call("/api/devices/find", dict(base, port=2, confirm=2))[0], 200)
        self.assertEqual(self.a.find_started, ["port=2\nprofile=eg4-bms"])

if __name__ == "__main__":
    unittest.main()
```

- [ ] **Step 3: Run both to see them fail.**
- [ ] **Step 4: Implement** `settings.py`, `jobs.py`, the routes (settings cache invalidated after an apply).
- [ ] **Step 5: Run** `cd manager/tests && python3 -m unittest -v`; `tests/host.sh`. **Commit**: "Manager: ports of every unit in one table, devices, Find devices".

---

### Task 6: backups, restore, copy

**Files:**
- Create: `manager/stopbit_manager/backups.py`, `manager/tests/test_backups.py`
- Modify: `server.py`, `__main__.py` (scheduler)

**Interfaces:**
- Consumes: `settings.parse/changes/diff/copy_port`, `Units`, `Jobs`, `stopbitlib.load_lines`, `wait_back`.
- Produces:
  - `class Backups(store, units, keep)`: `take(host) -> dict|None` (GET /api/settings; strip comment lines for the comparison; identical to the newest → None; else write `backups/<host>/<YYYY-MM-DDTHHMMSS>.txt` with the full text, then delete the oldest beyond `keep`); `list(host) -> list[{"name","size","when"}]` newest first; `read(host, name) -> str` (name must match `^\d{4}-\d\d-\d\dT\d{6}\.txt$`, else `ApiError(400)`, so no path tricks); `take_all() -> dict[host, name|None|error str]`.
  - `restore_lines(current: dict, backup_text: str) -> list[str]`: `changes(current, parse(backup_text))` but only keys present in `current` (a key the unit no longer knows is reported, not sent: return `(lines, unknown_keys)`).
  - `next_run(now: datetime, at: "HH:MM") -> datetime` (today at HH:MM if later than now, else tomorrow).
  - `start_scheduler(at)` (daemon thread sleeping until `next_run`, then `take_all()`).
  - Routes: `/api/backups {"host"}` → `{"backups": list}`; `/api/backups/now {"host"}` (or `{"all": true}`) → `{"taken": name|null}`; `/api/backups/get {"host","name"}` → `{"text"}`; `/api/backups/diff {"host","name"}` → `{"diff": diff(current, restore lines), "unknown": […]}`; `/api/backups/restore {"host","name"}` → `{"job"}` (job: `load_lines`; if `net_pending`: `wait_back` up to 100 s re-resolving by host name, then `POST /api/keep`, step text says so; not reachable → job failed with "the network settings will go back by themselves in 2 minutes"); `/api/copy/preview {"from_host","from_port","to_host","to_port","devices"}` → `{"lines","diff"}`; `/api/copy/apply` (same body) → `{"job"}`. `to_host` ≠ `from_host` or ports differ (copying a port onto itself → 400).
- `/api/units` gains `last_backup` (name or null) per unit, from `Backups`.
- Restore is to the same unit only: `restore` takes one `host` and that host's backup; there is no cross-unit restore route.

- [ ] **Step 1: Write the failing test** `manager/tests/test_backups.py`:

```python
import datetime, os, unittest
import paths  # noqa: F401
from stopbit_manager.backups import next_run, restore_lines
from stopbit_manager import settings as S
from test_ports import wait_job
from test_units import WithUnits

class Pure(unittest.TestCase):
    def test_next_run(self):
        now = datetime.datetime(2026, 12, 2, 4, 0)
        self.assertEqual(next_run(now, "03:30"), datetime.datetime(2026, 12, 3, 3, 30))
        self.assertEqual(next_run(now, "05:00"), datetime.datetime(2026, 12, 2, 5, 0))
    def test_restore_lines(self):
        cur = S.parse("port1.baud=9600\nport1.ip=\n")
        lines, unknown = restore_lines(cur, "# note\nport1.baud=19200\nport1.ip=\nport1.newthing=1\n")
        self.assertEqual((lines, unknown), (["port1.baud=19200"], ["port1.newthing"]))

class Api(WithUnits):
    def setUp(self):
        super().setUp(); self.c.call("/api/units/scan")
        self.add_key(self.a, "pw-unit"); self.add_key(self.b, "pw-unit")
    def test_backup_dedupe_rotate_restore(self):
        self.ctx.backups.keep = 2
        first = self.c.call("/api/backups/now", {"host": self.a.host})[1]["taken"]
        self.assertIsNone(self.c.call("/api/backups/now", {"host": self.a.host})[1]["taken"])   # unchanged
        self.a.settings["port1.baud"] = "19200"
        import time; time.sleep(1.1)
        self.assertIsNotNone(self.c.call("/api/backups/now", {"host": self.a.host})[1]["taken"])
        self.a.settings["port1.baud"] = "38400"; time.sleep(1.1)
        self.c.call("/api/backups/now", {"host": self.a.host})
        names = [b["name"] for b in self.c.call("/api/backups", {"host": self.a.host})[1]["backups"]]
        self.assertEqual(len(names), 2); self.assertNotIn(first, names)
        d = self.c.call("/api/backups/diff", {"host": self.a.host, "name": names[1]})[1]["diff"]
        self.assertEqual(d, [{"key": "port1.baud", "before": "38400", "after": "19200"}])
        j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": self.a.host, "name": names[1]})[1]["job"])
        self.assertEqual((j["state"], self.a.settings["port1.baud"]), ("done", "19200"))
        self.assertEqual(self.c.call("/api/backups/get", {"host": self.a.host, "name": "../keys.json"})[0], 400)
    def test_restore_with_network_lines_keeps_them(self):
        self.c.call("/api/backups/now", {"host": self.a.host})
        self.a.settings["net.mode"] = "static"; self.a.settings["net.ip"] = "10.20.0.9"
        name = self.c.call("/api/backups", {"host": self.a.host})[1]["backups"][0]["name"]
        j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": self.a.host, "name": name})[1]["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.a.posts[-1][0], "/api/keep")
    def test_copy_port_between_units(self):
        self.b.settings["port6.baud"] = "115200"; self.b.settings["port6.ip"] = "10.20.0.16"
        body = {"from_host": self.b.host, "from_port": 6, "to_host": self.a.host, "to_port": 3, "devices": False}
        p = self.c.call("/api/copy/preview", body)[1]
        self.assertIn("port3.baud=115200", p["lines"])
        self.assertFalse(any(l.startswith("port3.ip") for l in p["lines"]))
        j = wait_job(self.c, self.c.call("/api/copy/apply", body)[1]["job"])
        self.assertEqual((j["state"], self.a.settings["port3.baud"]), ("done", "115200"))

if __name__ == "__main__":
    unittest.main()
```

(Backup names have one-second resolution; the test sleeps 1.1 s between backups. If that is too slow, add milliseconds to names only if the format stays sortable; keep the name regex in step with it.)

- [ ] **Step 2: Run to see it fail.** **Step 3: Implement.** **Step 4: Run** all manager tests and `tests/host.sh`. **Step 5: Commit**: "Manager: daily backups, restore, and copying a port between units".

---

### Task 7: firmware library, install, rollback

**Files:**
- Create: `manager/stopbit_manager/firmware.py`, `manager/tests/test_firmware.py`
- Modify: `server.py`

**Interfaces:**
- Consumes: `stopbitlib.image_identity/install_app/confirm_started/wait_back`, `Units`, `Jobs`.
- Produces:
  - `class Firmware(store, units, jobs)`:
    - `add(img: bytes) -> dict`: `image_identity`; not `kind == "app"` or board None → `ApiError(400, "not a Stopbit app image (loader images are installed with tools/n540.py)")`; size > 2 MiB → 400; version must match `^[\w.+-]{1,24}$` (so it is a safe file name) else 400; saved as `firmware/<board>/<version>.bin`; returns `{"board","version","size","sha"}`.
    - `library() -> {"n540": [...], "n580": [...]}`, newest file first; `delete(board, version)`.
    - `units_view() -> list[{"host","board","version","slot","update_key","kept": /api/library images}]`.
    - `install(hosts: list[str], board: str, version: str) -> job id`: every host's board must equal `board` (else 400 before anything starts: `"<host> is an N540; this file is for the N580"`); the job installs one host at a time: step "installing on <host>", `before = status boots`, `slot = install_app`, step "waiting for <host> to restart", `confirm_started(d, version, slot, before)`, step "<host> runs <version>, kept"; the first failure stops the job (failed, naming the host; later hosts untouched).
    - `rollback(host, sha) -> job id`: `POST /rollback` `sha=<sha>`, then `confirm_started` with that image's version (from `/api/library`).
  - Routes: `/api/firmware {}` → `{"library", "units"}`; `/api/firmware/upload` (raw body = image, `Content-Type: application/octet-stream`) → the `add` result; `/api/firmware/delete {"board","version"}`; `/api/firmware/install {"hosts","board","version"}` → `{"job"}`; `/api/firmware/rollback {"host","sha"}` → `{"job"}`.
  - The page shows the update-key warning from `units_view()[…]["update_key"]` (Task 8); the server does not block on it.

- [ ] **Step 1: Write the failing test** `manager/tests/test_firmware.py`:

```python
import unittest
import paths  # noqa: F401
from fakeunit import FakeUnit
from test_ports import wait_job
from test_units import WithUnits

def image(magic, version):
    b = bytearray(0x1000); b[0x2A0:0x2A4] = magic; b[0x2A8:0x2A8 + len(version)] = version.encode()
    return bytes(b)

class T(WithUnits):
    def setUp(self):
        super().setUp(); self.c.call("/api/units/scan")
        self.add_key(self.a, "pw-unit"); self.add_key(self.b, "pw-unit")
    def test_library_checks_files(self):
        self.assertEqual(self.c.call("/api/firmware/upload", body=b"not an image")[0], 400)
        self.assertEqual(self.c.call("/api/firmware/upload", body=image(b"N5LD", "ldr-1"))[0], 400)
        self.assertEqual(self.c.call("/api/firmware/upload", body=image(b"N5AP", "../x"))[0], 400)
        r = self.c.call("/api/firmware/upload", body=image(b"N8AP", "2026.49.1"))[1]
        self.assertEqual((r["board"], r["version"]), ("n580", "2026.49.1"))
        self.assertEqual([i["version"] for i in self.c.call("/api/firmware")[1]["library"]["n580"]], ["2026.49.1"])
    def test_install_checks_board_and_confirms(self):
        self.c.call("/api/firmware/upload", body=image(b"N8AP", "2026.49.1"))
        self.assertEqual(self.c.call("/api/firmware/install", {"hosts": [self.a.host], "board": "n580", "version": "2026.49.1"})[0], 400)
        j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.b.host], "board": "n580", "version": "2026.49.1"})[1]["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual((self.b.version, self.b.confirmed), ("2026.49.1", True))
    def test_install_stops_at_first_failure(self):
        self.c.call("/api/firmware/upload", body=image(b"N5AP", "v2"))
        with FakeUnit(ports=4, board="n540") as third:
            self.c.call("/api/units/add", {"addr": third.addr}); self.add_key(third, "pw-unit")
            self.a.refuse_install = True
            j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.a.host, third.host], "board": "n540", "version": "v2"})[1]["job"])
            self.assertEqual(j["state"], "failed"); self.assertIn(self.a.host, j["error"])
            self.assertEqual(third.version, "fake-1")

if __name__ == "__main__":
    unittest.main()
```

(Add to `FakeUnit`: `refuse_install` → `/install` answers 409 `refused`. `confirm_started` sleeps 1.5 s first: pass `tries=200` to `wait_job` in the install tests.)

- [ ] **Step 2: Run to see it fail.** **Step 3: Implement.** **Step 4: Run** all manager tests, `tests/host.sh`. **Step 5: Commit**: "Manager: firmware library, installs one unit at a time, rollback".

---

### Task 8: the page

**Files:**
- Create/replace: `manager/web/crypto.js`, `manager/web/index.html`, `manager/tests/crypto_kat.mjs`
- Modify: `tests/host.sh` (run the KAT when `node` exists)

**Interfaces:**
- Consumes: every route above; `crypto.js` functions `sha`, `hmac`, `pbkdf2`, `hex`, `unhex`, `utf`, `cat`, `ROUNDS`.
- Produces: the page; `crypto.js` exports nothing (globals), and ends with `if (typeof module !== "undefined") module.exports = {sha, hmac, pbkdf2, hex, unhex, utf, cat, ROUNDS};`.

- [ ] **Step 1: `crypto.js`**: copy `web/index.html` lines 242-262 (from `const K=new Uint32Array(64),IV=…` through `const ROUNDS=30000;`) verbatim, wrapped so it loads in a browser (`<script src="crypto.js">`) and in Node (the `module.exports` line). Change the `ROUNDS` comment to `/* must match tools/stopbitlib.py */`.

- [ ] **Step 2: Write the failing KAT** `manager/tests/crypto_kat.mjs`:

```js
import { createRequire } from "node:module";
import assert from "node:assert/strict";
const require = createRequire(import.meta.url);
const c = require("../web/crypto.js");
const key = c.pbkdf2(c.utf("correct horse"), c.unhex("00112233445566778899aabbccddeeff"), c.ROUNDS);
assert.equal(c.hex(key), "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195");
const sha = c.hex(c.sha(c.utf("port1.baud=9600")));
assert.equal(sha, "13314c3f52d054b7c2c2a927dc2d196bab78f6ecf8967a5e84fa5cf450b21161");
assert.equal(c.hex(c.hmac(key, c.utf("0123abcd\nPOST /api/config\n" + sha))),
  "88e085f476a2e059a6d446b41a32c71961a06572fbe7ae6b35cae97d6c92f69d");
const pad = c.hmac(key, c.utf("unitkey\n0123abcd"));
assert.equal(c.hex(Uint8Array.from({length: 32}, (_, i) => i ^ pad[i])),
  "57814ce512dd9e0d9aa8599e48e1a900144720b0376b6463b770b243e6c1148c");
console.log("ok");
```

`.js` loaded through `require` is CommonJS, so `crypto.js` must not contain `import`/`export`. Run: `node manager/tests/crypto_kat.mjs` → fails until Step 1 exists, then `ok`.

- [ ] **Step 3: `tests/host.sh`**:

```sh
if command -v node > /dev/null; then
  if out=$(node manager/tests/crypto_kat.mjs 2>&1); then echo "manager page crypto: $out"; else echo "manager page crypto: FAILED"; echo "$out"; fail=1; fi
else echo "manager page crypto: skipped (no node)"; fi
```

- [ ] **Step 4: The page `index.html`** (one file, `<script src="crypto.js"></script>` then one inline-free script: the CSP forbids inline script, so put the app code in `manager/web/app.js` and serve it like `crypto.js`; add `GET /app.js` to `server.py`). Requirements:
  - **Sign-in**: `GET /api/app`; no password → "Set the app's password" form (two fields, ≥ 8 characters, `POST /api/app/password` with `X-Body-SHA256`); else password field → derive with `pbkdf2(utf(pw), unhex(salt), ROUNDS)`, keep the key in a variable (and `sessionStorage`, so a reload keeps the session; "Sign out" clears it); a 401 from any call → back to sign-in.
  - **`api(path, obj, raw)`**: `GET /nonce`; body = `raw` (Uint8Array) or `utf(JSON.stringify(obj||{}))`; headers `X-Auth` = `hex(hmac(key, utf(nonce+"\nPOST "+path+"\n"+hex(sha(body)))))`, `X-Body-SHA256`, `X-Nonce`; returns parsed JSON or throws `Error(json.error || status)`.
  - **Tabs**: Units, Ports, Devices, Backups, Firmware, plus an app tab: change the app password.
  - **Units**: the list (host, address, board, version/slot, online, key state, update key, last backup); "Scan now", "Add by address", "Remove"; "Add password" per unit: `POST /api/units/salt` → `pbkdf2` with the unit's salt → `enc = key XOR hmac(appKey, utf("unitkey\n"+nonce))` where the same nonce signs the `/api/units/key` call (fetch the nonce first, use it for both); the unit password never leaves the page.
  - **Ports**: one table, rows grouped by unit; columns: port, name, enabled, mode, baud, format (`data_bits`/`parity`/`stop_bits`), local TCP port, ip, listen-only, quiet, access, live (rx/tx bytes, clients); editable cells collect a per-unit pending set; "Review changes" → `/api/ports/preview` → a before/after table → "Apply" → `/api/ports/apply` → poll `/api/jobs/get` every second, showing steps; "Discard". Refresh every 10 s while the tab is visible (`document.visibilityState`), never overwriting a cell being edited.
  - **Devices**: per unit: devices with readings (`values`), online/polls/misses, edit/add/remove via preview/apply; "Find devices" dialog: port, profile, from/to, and a field "type the port number to confirm"; ports in `listen_only` are disabled in the dialog with the reason.
  - **Backups**: per unit list; "Back up now" (one/all); view (text in a `<pre>`); "Compare with now" (diff table, unknown keys listed); "Restore" (diff first, then confirm, then job); "Copy a port": from unit/port, to unit/port, "with its devices" → preview → apply.
  - **Firmware**: library by board (upload via `<input type=file>` → `arrayBuffer` → `api("/api/firmware/upload", null, bytes)`); per unit: version, slot, kept images; "Install" (choose units of that board; before the job, if any chosen unit has `update_key`, a confirmation: "Installing on <host>: this file must come from a build with your own update key, or tools/n540.py update stops working for that unit."), job progress; "Rollback" per kept image.
  - **Style**: system font, light and dark (`prefers-color-scheme`), tables readable at phone width (horizontal scroll inside the table container only), no external assets. Text plain and direct.
  - **Safety in the page**: every change goes through preview → Apply; errors from the unit are shown verbatim.

- [ ] **Step 5: Check** by hand in a browser if possible: run two fake units and the app (`cd manager && PYTHONPATH=../tools:tests STOPBIT_DATA=$(mktemp -d) STOPBIT_SCAN=… python3 -m stopbit_manager` with a small script under `manager/tests/devserver.py` that starts two `FakeUnit`s and prints their addresses), sign in, add keys, change a port, back up, copy, upload a fake image. If no browser is available to the implementer, say so in the report; the controller will check it. Add `manager/tests/devserver.py` to the repo (it is useful for anyone working on the page).
- [ ] **Step 6: Run** `node manager/tests/crypto_kat.mjs`, all manager tests, `tests/host.sh`. **Commit**: "Manager: the page".

---

### Task 9: against the simulator

**Files:**
- Create: `manager/tests/test_sim.py`
- Modify: `.github/workflows/tests.yml` (Simulator step: run it last, after `test_nokey.py … default`)

**Interfaces:**
- Consumes: the simulator at `127.0.0.1:8541` (`tests/sim/run.sh`, built with the update key in `secrets/n540.key` or `$N540_KEY`), `build/app.bin`, `tools/n540.py`'s `Device`/`set_password` to give the simulator a web password.
- Produces: an integration test that skips (unittest `skipUnless`) unless `STOPBIT_SIM` is set to `host:port`.

- [ ] **Step 1: Write** `manager/tests/test_sim.py`:

```python
"""The manager against the real web server and firmware library (tests/sim/run.sh).
   STOPBIT_SIM=127.0.0.1:8541 python3 -m unittest test_sim   (from manager/tests; RESTARTS the simulator once)"""
import json, os, tempfile, time, unittest
import paths  # noqa: F401
import stopbitlib as sb
import n540
from client import AppClient
from test_auth import start
from test_ports import wait_job

SIM = os.environ.get("STOPBIT_SIM")

@unittest.skipUnless(SIM, "set STOPBIT_SIM=host:port of tests/sim/run.sh")
class Sim(unittest.TestCase):
    def test_end_to_end(self):
        d = n540.Device(SIM)
        n540.set_password(d, "sim-web-pw-1")             # with the update key, as tools/n540.py passwd does
        tmp = tempfile.mkdtemp()
        srv, ctx, url = start(tmp, {"STOPBIT_SCAN": SIM})
        try:
            c = AppClient(url); c.set_password("app-password-1"); c.sign_in("app-password-1")
            self.assertEqual(c.call("/api/units/scan")[1], {"found": 1})
            host = c.call("/api/units")[1]["units"][0]["host"]
            salt = c.call("/api/units/salt", {"host": host})[1]["salt"]
            n = c.nonce()
            enc = sb.xor_pad(c.key, b"unitkey\n", n, sb.derive("sim-web-pw-1", bytes.fromhex(salt)))
            self.assertEqual(c.call("/api/units/key", {"host": host, "enc": enc.hex()}, nonce=n)[0], 200)
            self.assertIsNotNone(c.call("/api/backups/now", {"host": host})[1]["taken"])
            img = bytearray(open(os.path.join(os.path.dirname(__file__), "..", "..", "build", "app.bin"), "rb").read())
            img[0x2A8:0x2C0] = b"manager-test".ljust(24, b"\0")
            r = c.call("/api/firmware/upload", body=bytes(img))[1]
            self.assertEqual(r["board"], "n540")
            j = wait_job(c, c.call("/api/firmware/install", {"hosts": [host], "board": "n540", "version": "manager-test"})[1]["job"], tries=1200)
            self.assertEqual(j["state"], "done", j)
            self.assertEqual(d.get_json("/status")["version"], "manager-test")
        finally:
            srv.shutdown()

if __name__ == "__main__":
    unittest.main()
```

- [ ] **Step 2: Run locally**: build if needed (`cmake --build build`), start the simulator (`CC=clang tests/sim/run.sh > /tmp/sim.log 2>&1 &`; wait for `/status`), `cd manager/tests && STOPBIT_SIM=127.0.0.1:8541 python3 -m unittest test_sim -v` → OK; `pkill -f n540sim`. If the simulator's `/api/login` or install behaves differently from the fake, fix the manager (not the test's intent) and note it in the report. Note: `tests/sim/run.sh` runs the simulator in the foreground and never exits; always start it in the background and stop it after.
- [ ] **Step 3: CI**: in `.github/workflows/tests.yml`'s Simulator step, after `python3 tests/test_nokey.py 127.0.0.1:8541 default`, add `(cd manager/tests && STOPBIT_SIM=127.0.0.1:8541 python3 -m unittest test_sim -v)`. Also add a step "Manager page crypto" running `node manager/tests/crypto_kat.mjs`.
- [ ] **Step 4: Commit**: "Manager: tested against the simulator".

---

### Task 10: Docker, release workflow, docs

**Files:**
- Create: `manager/Dockerfile`, `manager/.dockerignore`, `manager/compose.yml`, `manager/README.md`, `.github/workflows/manager.yml`
- Modify: `.github/workflows/tests.yml` (a `manager-image` job: `docker build -f manager/Dockerfile .` only), `README.md` (a short "Managing several gateways" section pointing to `manager/README.md`)

- [ ] **Step 1: `manager/Dockerfile`** (build context = repo root):

```dockerfile
FROM python:3.12-slim
RUN useradd --system --uid 10001 --home-dir /app stopbit && mkdir -p /data && chown stopbit /data
WORKDIR /app
COPY tools/stopbitlib.py /app/stopbitlib.py
COPY manager/stopbit_manager /app/stopbit_manager
COPY manager/web /app/web
ENV STOPBIT_DATA=/data STOPBIT_WEB=/app/web PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
USER stopbit
VOLUME /data
EXPOSE 8080
HEALTHCHECK --interval=60s --timeout=5s CMD python -c "import urllib.request,os;urllib.request.urlopen('http://127.0.0.1:%s/nonce' % os.environ.get('STOPBIT_PORT','8080'),timeout=4)"
CMD ["python", "-m", "stopbit_manager"]
```

`.dockerignore` at the repo root is not ours to change for this; `docker build -f manager/Dockerfile .` sends the whole repo as context, so add `manager/.dockerignore`? Docker only reads `.dockerignore` from the context root, or `<Dockerfile>.dockerignore` next to the Dockerfile (BuildKit): create `manager/Dockerfile.dockerignore` with `*` then `!tools/stopbitlib.py`, `!manager/stopbit_manager`, `!manager/web` (and drop `manager/.dockerignore` from the file list).

- [ ] **Step 2: `manager/compose.yml`** (for Portainer → Stacks → Add stack → Web editor):

```yaml
services:
  stopbit-manager:
    image: ghcr.io/OWNER/stopbit-manager:latest   # OWNER: the GitHub account the repository is under, in lower case
    restart: unless-stopped
    ports:
      - "8080:8080"
    environment:
      STOPBIT_SCAN: "10.20.0.0/24"     # the ranges your gateways are on, comma-separated
      STOPBIT_BACKUP_AT: "03:30"       # daily settings backup; empty turns it off
      STOPBIT_KEEP: "30"               # backups kept per gateway
      TZ: "UTC"                        # your time zone, e.g. Europe/London
    volumes:
      - stopbit-manager-data:/data
volumes:
  stopbit-manager-data:
```

- [ ] **Step 3: `.github/workflows/manager.yml`**: on `release: types: [published]` and `workflow_dispatch`; one job `image`, `permissions: {contents: read, packages: write}` at job level; steps pinned by full commit SHA (look them up read-only with `gh api repos/<action>/git/ref/tags/<tag>`; dereference annotated tags; tag in a trailing comment): `actions/checkout` (persist-credentials false), `docker/login-action` (registry ghcr.io, username `${{ github.actor }}`, password `${{ secrets.GITHUB_TOKEN }}`), `docker/setup-buildx-action`, `docker/build-push-action` with `file: manager/Dockerfile`, `context: .`, `push: true`, tags `ghcr.io/${{ github.repository_owner }}/stopbit-manager:${{ github.event.release.tag_name || 'dispatch' }}` and `:latest` only on a release. Lower-case the owner in a prior step (`echo "OWNER=${GITHUB_REPOSITORY_OWNER,,}" >> "$GITHUB_ENV"`) because image names must be lower case. Run `actionlint` if installed; else parse with `ruby -ryaml -e 'YAML.load_file(ARGV[0])' FILE`.
- [ ] **Step 4: `tests.yml`**: a job `manager-image` (`runs-on: ubuntu-latest`, `timeout-minutes: 15`, `permissions: contents: read`) with checkout (pinned like the file's other uses) and `docker build -f manager/Dockerfile -t stopbit-manager:test .` then `docker run --rm stopbit-manager:test python -c "import stopbit_manager, stopbitlib"`.
- [ ] **Step 5: `manager/README.md`**: what it is; running it in Portainer (paste `compose.yml`, set `STOPBIT_SCAN`, open `http://HOST:8080`, set the app password, add each gateway's web password); the settings table; what it stores in `/data` (`app.json`, `keys.json`: derived keys that give full control of each gateway, so protect the volume and Portainer; backups; firmware) and that passwords are never stored; forgotten app password (stop, delete `app.json` in the volume, start: unit keys stay); plain HTTP (the app password never crosses the network, unit data does; use a reverse proxy for HTTPS); the safety rules (reads only on its own, preview before every change, Find devices confirmation and listen-only refusal); firmware (app images only, by board; update-key warning; loader updates with `tools/n540.py`); running it without Docker for development (`cd manager && PYTHONPATH=../tools python3 -m stopbit_manager` with `STOPBIT_DATA` set) and the tests. Use 10.20.x addresses only.
- [ ] **Step 6: Check**: `ruby -ryaml -e 'YAML.load_file(".github/workflows/manager.yml"); YAML.load_file(".github/workflows/tests.yml"); YAML.load_file("manager/compose.yml")'`; if a Docker daemon is reachable (`docker info`), build the image and run it once with a temp volume, `curl -s localhost:8080/nonce`; if not, say so in the report (CI's `manager-image` job will build it). `tests/host.sh` passes. Privacy grep over the diff prints nothing.
- [ ] **Step 7: Commit**: "Manager: Docker image, Portainer stack, release workflow, docs".
