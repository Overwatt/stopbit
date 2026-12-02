"""The app's own sign-in: the gateways' scheme (single-use nonce, HMAC over it)."""
import hmac
import os
import re
import threading
import time

import stopbitlib as sb

NONCE_LIFE = 120.0
MAX_NONCES = 64


class Auth:
    def __init__(self, store):
        self.store = store
        self.lock = threading.Lock()      # one check at a time
        self.nonces = {}                  # nonce -> monotonic birth, oldest first
        self.nlock = threading.Lock()
        self.sleep = time.sleep
        self.failures = 0
        self.key = None
        self._load()

    def _load(self):
        app = self.store.read("app.json", {}) or {}
        k = app.get("key")
        self.key = bytes.fromhex(k) if isinstance(k, str) and re.fullmatch(r"[0-9a-f]{64}", k) else None

    def _save(self, salt_hex, key):
        self.store.write("app.json", {"salt": salt_hex, "key": key.hex() if key else None}, secret=True)

    def password_set(self):
        return self.key is not None

    def salt_hex(self):
        with self.lock:
            app = self.store.read("app.json", {}) or {}
            s = app.get("salt")
            if not (isinstance(s, str) and re.fullmatch(r"[0-9a-f]{32}", s)):
                s = os.urandom(16).hex()
                self._save(s, self.key)
            return s

    @staticmethod
    def _check_pair(salt_hex, key_hex):
        if not (isinstance(salt_hex, str) and re.fullmatch(r"[0-9a-f]{32}", salt_hex)):
            raise ValueError("salt must be 32 hex digits")
        if not (isinstance(key_hex, str) and re.fullmatch(r"[0-9a-f]{64}", key_hex)):
            raise ValueError("key must be 64 hex digits")

    def set_first(self, salt_hex, key_hex):
        self._check_pair(salt_hex, key_hex)
        with self.lock:
            if self.key is not None:
                raise PermissionError("a password is set")
            self._save(salt_hex, bytes.fromhex(key_hex))
            self.key = bytes.fromhex(key_hex)

    def change(self, new_salt_hex, enc_key_hex, nonce):
        if not (isinstance(enc_key_hex, str) and re.fullmatch(r"[0-9a-f]{64}", enc_key_hex)):
            raise ValueError("key must be 64 hex digits")
        with self.lock:
            if self.key is None:
                raise PermissionError("no password is set")
            new = sb.xor_pad(self.key, b"newkey\n", nonce, bytes.fromhex(enc_key_hex))
            self._check_pair(new_salt_hex, new.hex())
            self._save(new_salt_hex, new)
            self.key = new
        with self.nlock:
            self.nonces.clear()

    def new_nonce(self):
        n = os.urandom(16).hex()
        now = time.monotonic()
        with self.nlock:
            for k in [k for k, b in self.nonces.items() if now - b >= NONCE_LIFE]:
                del self.nonces[k]
            while len(self.nonces) >= MAX_NONCES:
                del self.nonces[next(iter(self.nonces))]
            self.nonces[n] = now
        return n

    def verify(self, method, path, body, x_auth, x_sha, nonce):
        """The nonce if the request is signed with the current key, else None (after a 1 s delay)."""
        with self.lock:
            if self.key is None:          # nothing to guess yet: no delay, not counted
                return None
            ok = False
            with self.nlock:
                born = self.nonces.pop(nonce, None) if nonce else None
            if (self.key and born is not None and time.monotonic() - born < NONCE_LIFE
                    and isinstance(x_auth, str) and isinstance(x_sha, str)):
                want = sb.sign_headers(self.key, nonce, method, path, body)
                a = hmac.compare_digest(want["X-Auth"].encode(), x_auth.encode())
                b = hmac.compare_digest(want["X-Body-SHA256"].encode(), x_sha.encode())
                ok = a and b
            if not ok:
                self.failures += 1
                self.sleep(1)
                return None
            return nonce
