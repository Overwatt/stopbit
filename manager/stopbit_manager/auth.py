"""The app's own sign-in: the gateways' scheme (single-use nonce, HMAC over it)."""
import hmac
import os
import re
import threading
import time

import stopbitlib as sb
from .store import StoreError

NONCE_LIFE = 120.0
MAX_NONCES = 64
MISSING = object()   # Store.read default: tells an absent file from one holding `null`
RECOVERY = "delete app.json in the data volume to set a new app password"


class AuthError(Exception):
    """app.json is present but unusable; the app refuses to start."""


class StaleKey(Exception):
    """The password changed between the signature check and the change."""


class Auth:
    def __init__(self, store):
        self.store = store
        self.lock = threading.Lock()      # one check at a time
        self.nonces = {}                  # nonce -> monotonic birth, oldest first
        self.nlock = threading.Lock()
        self.sleep = time.sleep
        self.on_fail = None               # fn(method, path, who), called for each counted failure
        self.failures = 0
        self.generation = 0               # bumped on every set_first/change
        self.key = None
        self.salt = None
        self._load()

    def _load(self):
        try:
            app = self.store.read("app.json", MISSING)
        except StoreError as e:
            raise AuthError(f"{e}; {RECOVERY}") from None
        if app is MISSING:
            return
        s = app.get("salt") if isinstance(app, dict) else None
        k = app.get("key") if isinstance(app, dict) else None
        if not (isinstance(s, str) and re.fullmatch(r"[0-9a-f]{32}", s)) or \
                not (k is None or (isinstance(k, str) and re.fullmatch(r"[0-9a-f]{64}", k))):
            raise AuthError(f"app.json is not valid; {RECOVERY}")
        self.salt = s
        self.key = bytes.fromhex(k) if k else None

    def _save(self, salt_hex, key):
        self.store.write("app.json", {"salt": salt_hex, "key": key.hex() if key else None}, secret=True)

    def password_set(self):
        return self.key is not None

    def salt_hex(self):
        s = self.salt
        if s is not None:
            return s
        with self.lock:
            if self.salt is None:         # only possible while no key exists
                s = os.urandom(16).hex()
                self._save(s, None)
                self.salt = s
            return self.salt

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
            self.key, self.salt = bytes.fromhex(key_hex), salt_hex
            self.generation += 1

    def change(self, new_salt_hex, enc_key_hex, nonce, generation):
        if not (isinstance(enc_key_hex, str) and re.fullmatch(r"[0-9a-f]{64}", enc_key_hex)):
            raise ValueError("key must be 64 hex digits")
        with self.lock:
            if self.key is None:
                raise PermissionError("no password is set")
            if generation != self.generation:
                raise StaleKey("the password was changed meanwhile; sign in again")
            new = sb.xor_pad(self.key, b"newkey\n", nonce, bytes.fromhex(enc_key_hex))
            self._check_pair(new_salt_hex, new.hex())
            self._save(new_salt_hex, new)
            self.key, self.salt = new, new_salt_hex
            self.generation += 1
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

    def verify(self, method, path, body, x_auth, x_sha, nonce, who=""):
        """(nonce, key generation, key) if signed with the current key, else None. The key is the
        one the signature was checked against, taken under the lock: handlers must use it (via
        Request.key), never a later read of Auth.key, which a concurrent change may have replaced.
        A wrong signature costs a 1 s delay and is counted; a request without a nonce, MAC
        or body hash (no guess was made) or with no password set is refused at once."""
        if not (nonce and x_auth and x_sha):
            return None
        with self.lock:
            if self.key is None:
                return None
            ok = False
            with self.nlock:
                born = self.nonces.pop(nonce, None)
            if (born is not None and time.monotonic() - born < NONCE_LIFE
                    and isinstance(x_auth, str) and isinstance(x_sha, str)):
                want = sb.sign_headers(self.key, nonce, method, path, body)
                a = hmac.compare_digest(want["X-Auth"].encode(), x_auth.encode())
                b = hmac.compare_digest(want["X-Body-SHA256"].encode(), x_sha.encode())
                ok = a and b
            if not ok:
                self.failures += 1
                self.sleep(1)                 # the delay first: a logging error must not skip it
                if self.on_fail:
                    try:
                        self.on_fail(method, path, who)
                    except Exception:
                        pass
                return None
            return nonce, self.generation, self.key
