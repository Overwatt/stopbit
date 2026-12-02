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
            with e:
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
