"""The Stopbit gateway protocol, shared by tools/n540.py and the manager (manager/).

Requests that change something are signed: X-Auth = HMAC-SHA256(key, nonce "\n" METHOD " " path
"\n" sha256hex(body)), X-Body-SHA256 = sha256hex(body); the nonce comes from GET /nonce and is
good once. Keys are PBKDF2-HMAC-SHA256(password, the unit's salt, 30000 rounds)."""
import hashlib, hmac, http.client, json, re, socket, time

PBKDF2_ROUNDS = 30000        # must match web/shared/sign.js and manager/web/crypto.js
DEV_LINE = re.compile(r"dev(\d+)\.")
MAGIC = {b"N5AP": ("n540", "app"), b"N8AP": ("n580", "app"), b"N5LD": ("n540", "loader"), b"N8LD": ("n580", "loader"),
         b"CMAP": ("cmm366a", "app"), b"CMLD": ("cmm366a", "loader")}
CMM_SLOTS = (0x0800C000, 0x08040000)  # a CMM366A update file holds an image linked for each


class GatewayError(Exception):
    def __init__(self, message, status=None):
        super().__init__(message)
        self.status = status


def error_text(data):
    """A unit's error reply as text: the `error` of a JSON object reply (the CMM366A's), else the
    reply as it is (a gateway sends plain text)."""
    text = data.decode(errors="replace").strip()
    try:
        obj = json.loads(text)
    except ValueError:
        return text
    if isinstance(obj, dict) and isinstance(obj.get("error"), str):
        return obj["error"]
    return text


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

    def raw(self, method, path, body=b"", headers=None, timeout=60, limit=None):
        """`limit`: read at most that many bytes of the reply; a longer one is a GatewayError."""
        c = http.client.HTTPConnection(self.host, self.port, timeout=timeout)
        try:
            c.request(method, path, body=body or None, headers=headers or {})
            r = c.getresponse()
            data = r.read() if limit is None else r.read(limit + 1)
        finally:
            c.close()
        if limit is not None and len(data) > limit:
            raise GatewayError(f"{method} {path}: the reply is longer than {limit} bytes")
        return r.status, data

    def get(self, path, timeout=10, limit=None):
        st, data = self.raw("GET", path, timeout=timeout, **({} if limit is None else {"limit": limit}))
        if st != 200:
            raise GatewayError(f"GET {path}: {st} {error_text(data)}", st)
        return data

    def get_json(self, path, timeout=10, limit=None):
        return json.loads(self.get(path, timeout, limit))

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
            raise GatewayError(f"{method} {path}: {st} {error_text(data)}", st)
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
        except (GatewayError, OSError, http.client.HTTPException, ValueError) as e:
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


def cmm_split(img):
    """The two images of a CMM366A update file, slot A's then slot B's, each checked."""
    halves, at = [], 0
    for s, link in enumerate(CMM_SLOTS):
        part = img[at:]
        if len(part) < 0x2C4 or part[0x2A0:0x2A4] != b"CMAP" or int.from_bytes(part[0x2A4:0x2A8], "little") != link:
            raise GatewayError(f"not a CMM366A update file: no slot {'AB'[s]} image where one should start")
        size = int.from_bytes(part[0x2C0:0x2C4], "little") - link
        if size < 0x2C4 or size > len(part):
            raise GatewayError(f"not a CMM366A update file: slot {'AB'[s]} image is cut short")
        halves.append(part[:size])
        at += size
    if at != len(img):
        raise GatewayError("not a CMM366A update file: bytes after slot B's image")
    if halves[0][0x2A8:0x2C0] != halves[1][0x2A8:0x2C0]:
        raise GatewayError("not a CMM366A update file: its two images differ in version")
    return halves


# No answer: the request may or may not have reached the unit. A CMM366A's WiFi module now and
# then cannot send on a connection (cmm366a/NOTES.md): the reply never comes and the connection
# stays open until the timeout. Only requests that are safe to repeat are asked again.
NO_ANSWER = (OSError, http.client.HTTPException)
TRIES = 3


def _again(what, ask, tries=TRIES, wait=2.0):
    for k in range(tries):
        try:
            return ask()
        except NO_ANSWER as e:
            last = e
            if k + 1 < tries:
                time.sleep(wait)
    raise GatewayError(f"{what}: no answer in {tries} tries ({type(last).__name__}: {last})")


def auth_again(d, method, path, body=b"", timeout=15, tries=TRIES):
    """d.auth, asked again with a new nonce when no answer comes. An answer, good or bad, is
    final. For requests that may be repeated: /api/check, /install/begin, /confirm."""
    return _again(f"{method} {path}", lambda: d.auth(method, path, body, timeout=timeout), tries)


def get_json_again(d, path, timeout=10, tries=TRIES):
    return _again(f"GET {path}", lambda: d.get_json(path, timeout=timeout), tries)


def _slot_of(out, what):
    slot = int(out.split(b"slot=")[1].split()[0]) if b"slot=" in out else -1
    if slot not in (0, 1):
        raise GatewayError(f"unexpected answer to {what}: {out[:60]!r}")
    return slot


def _cmm_begin(d):
    """POST /install/begin; returns the slot it erased. After a try with no answer the unit may
    still be busy with that try's erase: it then answers 409, and is asked again, 3 s apart."""
    lost = False

    def ask():
        nonlocal lost
        try:
            return d.auth("POST", "/install/begin", b"", timeout=15)
        except NO_ANSWER:
            lost = True
            raise

    for k in range(TRIES + 1):
        try:
            return _slot_of(_again("POST /install/begin", ask), "/install/begin")
        except GatewayError as e:
            if e.status != 409 or not lost or k == TRIES:
                raise
            time.sleep(3)


def _cmm_took(d, slot, want):
    """True: the unit runs the image just sent. False: it answers and does not. None: no answer."""
    try:
        st = d.get_json("/status", timeout=5)
    except NO_ANSWER + (ValueError, GatewayError):
        return None
    return st.get("mode") == "app" and st.get("running_slot") == slot and st.get("version") == want


def install_app(d, img, timeout=150):
    """Installs img into the unit's spare slot; returns the slot. A CMM366A first erases the slot
    (/install/begin, which names it), then takes the half of the update file linked for it. When
    it gives no answer to the image, it may have taken it and be restarting, or be dropping a cut
    one (for up to 30 s): its /status says which, and a cut image is sent once more."""
    if image_identity(img)["board"] != "cmm366a":
        return int(d.auth("POST", "/install", img, timeout=timeout).split(b"slot=")[1].split()[0])
    halves, want = cmm_split(img), image_identity(img)["version"]
    slot = _cmm_begin(d)
    for attempt in (1, 2):
        try:
            nonce = _again("GET /nonce", d.nonce)
            return _slot_of(d.auth("POST", "/install", halves[slot], nonce=nonce, timeout=timeout), "/install")
        except NO_ANSWER as e:
            lost = f"{type(e).__name__}: {e}"
        ready = False
        for k in range(15):                               # up to about 45 s
            took = _cmm_took(d, slot, want)
            if took:
                return slot                               # it took the image: only the answer was lost
            if took is False and attempt == 2:
                break
            if took is False:                             # the old image answers: ready for the image again?
                try:
                    slot = _slot_of(auth_again(d, "POST", "/install/begin"), "/install/begin")
                    ready = True
                    break
                except GatewayError as e:
                    if e.status != 409:
                        raise
            time.sleep(3)
        if not ready:
            break
    raise GatewayError(f"POST /install: no answer to the image, {'twice' if attempt == 2 else 'and the unit did not get ready for it again'} ({lost})")


def confirm_started(d, want, slot, before):
    """Wait for the image just installed, then keep it."""
    s = wait_back(d, 75, boots=before)                    # a unit's WiFi module may need a second start
    # The version alone can't tell a rollback apart from success; the slot can.
    if s["mode"] != "app" or s["running_slot"] != slot or s["version"] != want:
        raise GatewayError(f"new image did not come up (rolled back: now {s['mode']} "
                           f"{s['version']} slot {s['running_slot']}, wanted slot {slot}); not confirmed")
    auth_again(d, "POST", "/confirm")
    return s


def image_identity(img):
    if len(img) < 0x2C0:
        return {"board": None, "kind": None, "version": ""}
    board, kind = MAGIC.get(bytes(img[0x2A0:0x2A4]), (None, None))
    return {"board": board, "kind": kind, "version": bytes(img[0x2A8:0x2C0]).split(b"\0")[0].decode("ascii", "replace")}
