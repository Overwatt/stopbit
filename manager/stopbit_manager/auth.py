"""The app's own sign-in: the gateways' scheme (single-use nonce, HMAC over it)."""
import hmac
import os
import re
import threading
import time

import stopbitlib as sb
from .store import StoreError

NONCE_LIFE = 120.0
NONCE = re.compile(r"[0-9a-f]{32}")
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
        self.clock = time.monotonic
        self._t0 = self.clock()
        self._nsecret = os.urandom(32)     # nonces are checked against it, not stored
        self.used = {}                    # nonce bytes -> when used, kept while it could still be fresh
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
        with self.nlock:                  # the nonces given out before the change are void
            self._nsecret = os.urandom(32)
            self.used.clear()

    def new_nonce(self):
        """32 hex digits: when it was made (4 bytes, seconds since start), 4 random bytes, and 8
        bytes of HMAC over those under a secret made at start. It is checked by computing that again,
        so nothing is kept per nonce, and asking for any number cannot void one given out earlier."""
        made = int(self.clock() - self._t0).to_bytes(4, "big") + os.urandom(4)
        with self.nlock:
            mac = hmac.new(self._nsecret, made, "sha256").digest()[:8]
        return (made + mac).hex()

    def _take_nonce(self, nonce):
        """True, once, for a nonce this app gave out under its present secret less than NONCE_LIFE
        ago; it is then used up. Used nonces are remembered until they would have expired anyway."""
        if not (isinstance(nonce, str) and NONCE.fullmatch(nonce)):
            return False
        raw, now = bytes.fromhex(nonce), self.clock()
        with self.nlock:
            if not hmac.compare_digest(hmac.new(self._nsecret, raw[:8], "sha256").digest()[:8], raw[8:]):
                return False
            if not 0 <= now - self._t0 - int.from_bytes(raw[:4], "big") < NONCE_LIFE:
                return False
            for k in [k for k, t in self.used.items() if now - t > NONCE_LIFE + 2]:
                del self.used[k]
            if raw in self.used:
                return False
            self.used[raw] = now
            return True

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
            if self._take_nonce(nonce) and isinstance(x_auth, str) and isinstance(x_sha, str):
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
