"""HTTP server: the page, the nonce, and the signed JSON API."""
import hashlib
import hmac
import ipaddress
import json
import os
import re
import sys
import threading
import time
import traceback
from dataclasses import dataclass
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from .auth import Auth, StaleKey
from .config import HOST_NAME
from .store import Store, check_format

MAX_BODY = 64 * 1024
UPLOAD_PATH = "/api/firmware/upload"
MAX_UPLOAD = 4 * 1024 * 1024
MAX_BUSY = 32
ROUTES = {}

SECURITY_HEADERS = {
    "Cache-Control": "no-store",
    "X-Frame-Options": "DENY",
    "X-Content-Type-Options": "nosniff",
    "Content-Security-Policy": "default-src 'self'; style-src 'self' 'unsafe-inline'; script-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'",
}
STATIC = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/crypto.js": ("crypto.js", "text/javascript; charset=utf-8"),
    "/app.js": ("app.js", "text/javascript; charset=utf-8"),
}


def host_name(header):
    """The name or address a Host header gives, lower case, without its port or a trailing dot;
    None if the header is malformed."""
    h = header.strip().lower()
    if h.startswith("["):                                   # [IPv6]:port
        lit, close, rest = h[1:].partition("]")
        if not close or (rest and not re.fullmatch(r":[0-9]{1,5}", rest)):
            return None
        return "[" + lit + "]"
    name, colon, port = h.partition(":")
    if colon and not re.fullmatch(r"[0-9]{1,5}", port):
        return None
    return name.rstrip(".") or None


def host_allowed(header, names):
    """Whether a request's Host header names this app: an IP address, localhost, or one of `names`
    (STOPBIT_HOSTS). Any other name is refused, so a page whose own name an attacker has pointed at
    this address (DNS rebinding) cannot use the app, nor set its first password. Browsers always
    send Host: a request without one is not from a page."""
    if header is None:
        return True
    name = host_name(header)
    if name is None:
        return False
    try:
        ipaddress.ip_address(name[1:-1] if name.startswith("[") else name)
        return True
    except ValueError:
        pass
    return name == "localhost" or name in names


class ApiError(Exception):
    def __init__(self, status, message):
        super().__init__(message)
        self.status, self.message = status, message


def route(path):
    """Register fn(ctx, req) -> (status, obj) for a signed POST path."""
    def deco(fn):
        ROUTES[path] = fn
        return fn
    return deco


@dataclass
class Context:
    cfg: object
    store: Store
    auth: Auth
    units: object = None
    backups: object = None
    firmware: object = None
    jobs: object = None


def build_context(cfg):
    """One place that wires the parts; later tasks add theirs here."""
    from .units import Units       # imported here: units registers its routes with this module
    from .jobs import Jobs
    from .backups import Backups
    from .firmware import Firmware
    from . import ports            # noqa: F401  (registers its routes)
    from . import cmm              # noqa: F401  (registers its routes)
    store = Store(cfg.data)
    check_format(store)            # before anything reads the files
    units = Units(store)
    jobs = Jobs()
    return Context(cfg, store, Auth(store), units=units, jobs=jobs, backups=Backups(store, units, cfg.keep),
                   firmware=Firmware(store, units, jobs))


class Request:
    """What a handler gets. `key` is the app key this request was verified with (not a later
    read of ctx.auth.key): use it to unwrap data the browser XORed under the app key."""

    def __init__(self, body, nonce, key=None):
        self.body, self.nonce, self.key, self._json = body, nonce, key, None

    @property
    def json(self):
        """The body as a JSON object (an empty body is {}); anything else is a 400."""
        if self._json is None:
            if not self.body.strip():
                self._json = {}
            else:
                try:
                    obj = json.loads(self.body.decode())
                except ValueError:
                    raise ApiError(400, "body is not JSON") from None
                if not isinstance(obj, dict):
                    raise ApiError(400, "the request body must be a JSON object")
                self._json = obj
        return self._json


def _kv(body):
    out = {}
    for line in body.decode("ascii", "replace").split("\n"):
        k, _, v = line.partition("=")
        out[k.strip()] = v.strip()
    return out


class Handler(BaseHTTPRequestHandler):
    server_version = "StopbitManager"
    timeout = 30
    body_deadline = 30.0                  # seconds for the whole body, not per read

    def log_message(self, fmt, *args):
        pass

    @property
    def ctx(self):
        return self.server.ctx

    def _send(self, status, data, ctype):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def end_headers(self):
        # on every response, including http.server's own error pages
        for k, v in SECURITY_HEADERS.items():
            self.send_header(k, v)
        super().end_headers()

    def _json_out(self, status, obj):
        self._send(status, json.dumps(obj).encode(), "application/json")

    def _err(self, status, message):
        self._json_out(status, {"error": message})

    def _guarded(self, fn, limited=True):
        # Only POSTs take a slot (they read bodies and queue on the sign-in lock); the page,
        # scripts, /nonce and /api/app stay answerable when every slot is stalled.
        if limited and not self.server.slots.acquire(blocking=False):
            self.close_connection = True
            return self._err(503, "busy")
        try:
            fn()
        except ApiError as e:
            self._err(e.status, e.message)
        except Exception:
            traceback.print_exc(file=sys.stderr)
            try:
                self._err(500, "internal error")
            except OSError:
                pass
        finally:
            if limited:
                self.server.slots.release()

    def do_GET(self):
        if self._host_ok():
            self._guarded(self._get, limited=False)

    def do_POST(self):
        if self._host_ok():
            self._guarded(self._post_all)

    def _host_ok(self):
        h = self.headers.get("Host")
        if host_allowed(h, self.ctx.cfg.hosts):
            return True
        name = host_name(h) if h else None
        as_name = f"as {name}, add {name}" if name and HOST_NAME.fullmatch(name) else "by its name, add that name"
        self.close_connection = True
        self._send(421, (f"This app answers to its IP address, to localhost and to the names in STOPBIT_HOSTS. "
                         f"To open it {as_name} to STOPBIT_HOSTS in the stack and redeploy it.\n").encode(),
                   "text/plain; charset=utf-8")
        return False

    def _cross_site(self):
        if self.headers.get("Sec-Fetch-Site") in ("cross-site", "same-site"):
            raise ApiError(403, "cross-site request refused")

    def _get(self):
        path = self.path.split("?", 1)[0]
        if path in STATIC:
            name, ctype = STATIC[path]
            try:
                with open(os.path.join(self.ctx.cfg.web, name), "rb") as f:
                    return self._send(200, f.read(), ctype)
            except FileNotFoundError:
                return self._err(404, "not found")
        if path == "/nonce":
            self._cross_site()
            return self._send(200, (self.ctx.auth.new_nonce() + "\n").encode(), "text/plain")
        if path == "/api/app":
            a = self.ctx.auth
            return self._json_out(200, {"password_set": a.password_set(), "salt": a.salt_hex()})
        if path.startswith("/api/"):
            return self._err(405, "use a signed POST")
        self._err(404, "not found")

    def _read(self, n, keep=True):
        """n bytes of body within one overall deadline (a trickling sender gets 408 and is dropped)."""
        end = time.monotonic() + self.body_deadline
        out, left = [], n
        try:
            while left > 0:
                rest = end - time.monotonic()
                if rest <= 0:
                    raise TimeoutError
                self.connection.settimeout(rest)
                got = self.rfile.read1(min(65536, left)) if hasattr(self.rfile, "read1") else self.rfile.read(min(65536, left))
                if not got:
                    break
                left -= len(got)
                if keep:
                    out.append(got)
        except (TimeoutError, OSError):
            self.close_connection = True
            raise ApiError(408, "request body too slow") from None
        return b"".join(out)

    def _post_all(self):
        self._cross_site()
        if self.headers.get("Transfer-Encoding"):
            self.close_connection = True
            return self._err(411, "Content-Length required")
        try:
            n = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            return self._err(400, "bad Content-Length")
        if n < 0:
            return self._err(400, "bad Content-Length")
        path = self.path.split("?", 1)[0]
        if n > (MAX_UPLOAD if path == UPLOAD_PATH else MAX_BODY):
            self.close_connection = True
            self._read(min(n, 4 * MAX_UPLOAD), keep=False)
            return self._err(413, "body too large")
        body = self._read(n) if n else b""
        if not path.startswith("/api/"):
            return self._err(404, "not found")
        self._post(path, body)

    def _signed(self, path, body):
        h = self.headers
        nonce = h.get("X-Nonce")
        return self.ctx.auth.verify("POST", path, body, h.get("X-Auth"), h.get("X-Body-SHA256"), nonce,
                                      self.client_address[0])

    def _post(self, path, body):
        auth = self.ctx.auth
        if path == "/api/app/password":
            if not auth.password_set():
                sha = self.headers.get("X-Body-SHA256")
                if not sha or not hmac.compare_digest(sha.encode(), hashlib.sha256(body).hexdigest().encode()):
                    raise ApiError(400, "X-Body-SHA256 missing or wrong")
                kv = _kv(body)
                try:
                    auth.set_first(kv.get("salt"), kv.get("key"))
                except PermissionError:
                    raise ApiError(403, "a password is set") from None
                except ValueError as e:
                    raise ApiError(400, str(e)) from None
                return self._json_out(200, {"ok": True})
            if not self.headers.get("X-Auth"):
                raise ApiError(403, "a password is set")
            ok = self._signed(path, body)
            if ok is None:
                raise ApiError(401, "sign in")
            nonce, gen = ok[0], ok[1]
            kv = _kv(body)
            try:
                auth.change(kv.get("salt"), kv.get("key"), nonce, gen)
            except StaleKey as e:
                raise ApiError(409, str(e)) from None
            except ValueError as e:
                raise ApiError(400, str(e)) from None
            return self._json_out(200, {"ok": True})
        ok = self._signed(path, body)
        if ok is None:
            raise ApiError(401, "sign in")
        nonce = ok[0]
        fn = ROUTES.get(path)
        if fn is None:
            raise ApiError(404, "not found")
        status, obj = fn(self.ctx, Request(body, nonce, ok[2]))
        self._json_out(status, obj)


def log_failure(method, path, who):
    """One stderr line per counted failed sign-in; ascii() escapes control and non-ASCII characters."""
    print(time.strftime("%Y-%m-%d %H:%M:%S"), "sign-in failed from", ascii(who)[1:-1], method, ascii(path)[1:-1],
          file=sys.stderr, flush=True)


def make_server(cfg, ctx):
    srv = ThreadingHTTPServer((cfg.host, cfg.port), Handler)
    srv.daemon_threads = True
    srv.ctx = ctx
    srv.slots = threading.BoundedSemaphore(MAX_BUSY)
    ctx.auth.on_fail = log_failure
    return srv
