"""HTTP server: the page, the nonce, and the signed JSON API."""
import hashlib
import hmac
import json
import os
import re
import sys
import traceback
from dataclasses import dataclass
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from .auth import Auth
from .store import Store

MAX_BODY = 4 * 1024 * 1024
ROUTES = {}

SECURITY_HEADERS = {
    "Cache-Control": "no-store",
    "X-Frame-Options": "DENY",
    "X-Content-Type-Options": "nosniff",
    "Content-Security-Policy": "default-src 'self'; style-src 'self' 'unsafe-inline'; script-src 'self'",
}
STATIC = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/crypto.js": ("crypto.js", "text/javascript; charset=utf-8"),
    "/app.js": ("app.js", "text/javascript; charset=utf-8"),
}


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
    store = Store(cfg.data)
    return Context(cfg, store, Auth(store))


class Request:
    def __init__(self, body, nonce):
        self.body, self.nonce, self._json = body, nonce, None

    @property
    def json(self):
        if self._json is None:
            if not self.body.strip():
                self._json = {}
            else:
                try:
                    self._json = json.loads(self.body.decode())
                except ValueError:
                    raise ApiError(400, "body is not JSON") from None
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

    def log_message(self, fmt, *args):
        pass

    @property
    def ctx(self):
        return self.server.ctx

    def _send(self, status, data, ctype):
        self.send_response(status)
        for k, v in SECURITY_HEADERS.items():
            self.send_header(k, v)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _json_out(self, status, obj):
        self._send(status, json.dumps(obj).encode(), "application/json")

    def _err(self, status, message):
        self._json_out(status, {"error": message})

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        if path in STATIC:
            name, ctype = STATIC[path]
            try:
                with open(os.path.join(self.ctx.cfg.web, name), "rb") as f:
                    return self._send(200, f.read(), ctype)
            except FileNotFoundError:
                return self._err(404, "not found")
        if path == "/nonce":
            return self._send(200, (self.ctx.auth.new_nonce() + "\n").encode(), "text/plain")
        if path == "/api/app":
            a = self.ctx.auth
            return self._json_out(200, {"password_set": a.password_set(), "salt": a.salt_hex()})
        if path.startswith("/api/"):
            return self._err(405, "use a signed POST")
        self._err(404, "not found")

    def do_POST(self):
        try:
            n = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            return self._err(400, "bad Content-Length")
        if n < 0:
            return self._err(400, "bad Content-Length")
        if n > MAX_BODY:
            self.close_connection = True
            left = min(n, 16 * MAX_BODY)        # drain a little so the sender sees the answer
            while left > 0:
                got = self.rfile.read(min(65536, left))
                if not got:
                    break
                left -= len(got)
            return self._err(413, "body too large")
        body = self.rfile.read(n) if n else b""
        path = self.path.split("?", 1)[0]
        if not path.startswith("/api/"):
            return self._err(404, "not found")
        try:
            self._post(path, body)
        except ApiError as e:
            self._err(e.status, e.message)
        except Exception:
            traceback.print_exc(file=sys.stderr)
            self._err(500, "internal error")

    def _signed(self, path, body):
        h = self.headers
        nonce = h.get("X-Nonce")
        return self.ctx.auth.verify("POST", path, body, h.get("X-Auth"), h.get("X-Body-SHA256"), nonce)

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
            nonce = self._signed(path, body)
            if nonce is None:
                raise ApiError(401, "sign in")
            kv = _kv(body)
            try:
                auth.change(kv.get("salt"), kv.get("key"), nonce)
            except ValueError as e:
                raise ApiError(400, str(e)) from None
            return self._json_out(200, {"ok": True})
        nonce = self._signed(path, body)
        if nonce is None:
            raise ApiError(401, "sign in")
        fn = ROUTES.get(path)
        if fn is None:
            raise ApiError(404, "not found")
        status, obj = fn(self.ctx, Request(body, nonce))
        self._json_out(status, obj)


def make_server(cfg, ctx):
    srv = ThreadingHTTPServer(("0.0.0.0", cfg.port), Handler)
    srv.daemon_threads = True
    srv.ctx = ctx
    return srv
