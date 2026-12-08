"""The gateways the manager knows: finding them, polling them, and holding their keys."""
import contextlib
import ipaddress
import json
import re
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import stopbitlib as sb

from .server import ApiError, route
from .store import StoreError

ONLINE_S = 90
LOGIN_S = 3600              # /api/login: read at a scan or add, after a key change, then at most hourly
PROBE_MAX = 16 * 1024       # bytes of a probe's reply read at most (a scan reads whatever answers)
GATEWAYS = ("n540", "n580")
BOARDS = GATEWAYS + ("cmm366a",)
NO_PASSWORD = ("this unit has no web password yet: set one on its own page or with "
               "tools/n540.py HOST passwd")
NO_PASSWORD_CMM = ("this unit has no web password yet: set one over USB with webpass "
                   "(cmm366a/tools/console.py)")
NETWORK_ERRORS = (OSError, sb.GatewayError, ValueError)


def is_cmm(rec_or_board):
    """True for a unit record, or a board name, of the CMM366A."""
    b = rec_or_board.get("board") if isinstance(rec_or_board, dict) else rec_or_board
    return b == "cmm366a"


def no_password(board):
    return NO_PASSWORD_CMM if is_cmm(board) else NO_PASSWORD


NAME = re.compile(r"[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?")


def expand(scan, limit=4096):
    out, budget = [], 0
    for item in scan:
        item = item.strip()
        if not item:
            continue
        if "/" in item:
            try:
                net = ipaddress.ip_network(item, strict=False)
            except ValueError:
                raise ValueError(f"scan range {item!r} is not an address range") from None
            budget += net.num_addresses          # an upper bound, checked before any host is built
            if budget > limit:
                raise ValueError(f"scan ranges cover more than {limit} addresses")
            out += [str(h) for h in net.hosts()] if net.num_addresses > 1 else [str(net.network_address)]
        else:
            name, _, port = item.partition(":")
            if not NAME.fullmatch(name):
                raise ValueError(f"scan entry {item!r} is not an address or a host name")
            if port and not (port.isdigit() and 1 <= int(port) <= 65535):
                raise ValueError(f"scan entry {item!r} has a bad port (1 to 65535)")
            budget += 1
            if budget > limit:
                raise ValueError(f"scan ranges cover more than {limit} addresses")
            out.append(item)
    return out


def identify(status):
    return (isinstance(status, dict)
            and all(isinstance(status.get(k), str) and status[k] for k in ("mode", "version", "host", "mac"))
            and isinstance(status.get("running_slot"), int) and not isinstance(status["running_slot"], bool))


class UnitDevice(sb.Device):
    """A unit's Device whose signed requests survive a lost nonce. A gateway has ONE nonce, handed
    to every client until a signed request uses it (src/http/http.c), so when its own page,
    tools/n540.py or a second app signs at the same moment, one of the two requests gets 401. A
    refused request is checked before anything is done, so it is sent once more with a fresh nonce;
    only a second 401 means the key is wrong."""

    def auth(self, method, path, body=b"", nonce=None, timeout=60):
        try:
            return super().auth(method, path, body, nonce, timeout)
        except sb.GatewayError as e:
            if e.status != 401 or nonce is not None:      # a caller's own nonce cannot be renewed here
                raise
        return super().auth(method, path, body, None, timeout)


def running_trial(status):
    """True while the running slot is not confirmed, from /status `slots`; None without them. Not
    `start`: that says how this boot's slot was chosen and stays "trial" after a confirm."""
    slots, n = status.get("slots"), status.get("running_slot")
    if not isinstance(slots, list) or not 0 <= n < len(slots) or not isinstance(slots[n], dict):
        return None
    c = slots[n].get("confirmed")
    return (not c) if isinstance(c, bool) else None


def login_fields(lg):
    """What the units list keeps from a unit's /api/login reply (ValueError if it is not one)."""
    if not isinstance(lg, dict):
        raise ValueError("not a login reply")
    return {"update_key": lg.get("update_key") is not False, "password_set": bool(lg.get("password_set"))}


def board_of(host):
    h = str(host).lower()
    for b in BOARDS:
        if h.startswith(b + "-"):
            return b
    return None


KEY_HEX = re.compile(r"[0-9a-f]{64}")


def _check_tables(store, units, keys):
    """keys.json: unit name -> 64 hex digits; units.json: unit name -> a record with host and addr
    strings. Anything else stops the app naming the file (as a damaged app.json does)."""
    def bad(name, why):
        return StoreError(f"{store.path(name)} is not valid ({why}); restore it from a copy of the "
                          f"data volume, or delete it and add the units again")
    if not isinstance(keys, dict):
        raise bad("keys.json", "not a table")
    for h, k in keys.items():
        if not (isinstance(k, str) and KEY_HEX.fullmatch(k)):
            raise bad("keys.json", f"the key for {h!r} is not 64 hex digits")
    if not isinstance(units, dict):
        raise bad("units.json", "not a table")
    for h, u in units.items():
        if not (isinstance(u, dict) and isinstance(u.get("host"), str) and isinstance(u.get("addr"), str)):
            raise bad("units.json", f"the record for {h!r} has no host and addr")


class Units:
    def __init__(self, store, keep_seconds=60):
        self.store, self.keep_seconds = store, keep_seconds
        self.reg = threading.RLock()
        self._locks, self._cache = {}, {}
        self._login_at = {}                            # host -> monotonic time /api/login was last read
        self.units = store.read("units.json", {})      # a damaged file raises StoreError: never replaced
        self.keys = store.read("keys.json", {})
        _check_tables(store, self.units, self.keys)
        self._saved = self._stable(self.units)

    # -- bookkeeping
    @staticmethod
    def _stable(units):
        return json.dumps({h: {k: v for k, v in u.items() if k not in ("seen", "uptime_ms")}
                           for h, u in units.items()}, sort_keys=True)

    def _save(self):
        s = self._stable(self.units)
        if s != self._saved:
            self.store.write("units.json", self.units)
            self._saved = s

    def lock(self, host):
        with self.reg:
            return self._locks.setdefault(host, threading.Lock())

    # -- probing
    def _probe(self, addr, timeout, login=True):
        """The unit answering at addr, as a record, or None. /api/login is read only when `login`,
        /api/hardware only while the unit's board is not known (from its name or an earlier read)."""
        try:
            d = sb.Device(addr)
            st = d.get_json("/status", timeout=timeout, limit=PROBE_MAX)
            if not identify(st):
                return None
            rec = {"host": st["host"], "addr": addr, "mac": st["mac"], "version": st["version"],
                   "slot": st["running_slot"], "boots": st.get("boots"), "mode": st["mode"],
                   "uptime_ms": st.get("uptime_ms"), "seen": time.time()}
            if isinstance(st.get("start"), str):
                rec["start"] = st["start"]      # how the loader chose this boot's slot: kept until a restart
            trial = running_trial(st)
            if trial is not None:
                rec["trial"] = trial
            if login:
                try:
                    rec.update(login_fields(d.get_json("/api/login", timeout=timeout, limit=PROBE_MAX)))
                    with self.reg:
                        self._login_at[st["host"]] = time.monotonic()
                except NETWORK_ERRORS:
                    pass
            rec["board"] = board_of(st["host"])
            if rec["board"] is None and not self._board_known(st["mac"]):
                try:
                    hw = d.get_json("/api/hardware", timeout=timeout, limit=PROBE_MAX)
                    b = str(hw.get("board", "")).lower()
                    rec["board"] = next((x for x in BOARDS if b.startswith(x)), None)
                except NETWORK_ERRORS:
                    pass
            return rec
        except Exception:        # one odd device must not abort a scan
            return None

    def _board_known(self, mac):
        """A unit with this MAC is known and its board with it (the board never changes)."""
        with self.reg:
            return any(u.get("mac") == mac and u.get("board") for u in self.units.values())

    def _merge(self, rec, added, allow_add=False):
        """Fold a probe result in. Hosts are tracked by name and MAC; returns the record, or None
        when the unit is unknown and allow_add is false (it was removed, or poll never adds)."""
        with self.reg:
            host, mac = rec["host"], rec["mac"]
            old = self.units.get(host)
            if old is not None and old.get("mac") not in (None, mac):
                old["conflict"] = f"another device (MAC {mac}) answers as {host} at {rec['addr']}"
                self._save()
                return dict(old)
            if old is None:
                other = next((h for h, u in self.units.items() if u.get("mac") == mac), None)
                if other is not None:                       # a rename: the record and key follow
                    old = self.units[other]
                    keys = None
                    if other in self.keys:
                        keys = {k: v for k, v in self.keys.items() if k != other}
                        keys[host] = self.keys[other]
                        self.store.write("keys.json", keys, secret=True)
                        self.keys = keys
                    del self.units[other]
                    lk = self._locks.pop(other, None)
                    if lk is not None:              # a change under way under the old name holds it still
                        self._locks[host] = lk
                elif not allow_add:
                    return None
                else:
                    old = {}
            new = {**old, **{k: v for k, v in rec.items() if v is not None or k not in old}}
            new.pop("conflict", None)
            if rec.get("board") is None and old.get("board"):
                new["board"] = old["board"]
            new["added"] = old.get("added", added)
            self.units[host] = new
            self._save()
            return dict(new)

    def stored_addr(self, host):
        with self.reg:
            return self._addr(host)

    def mark_key_bad(self, host):
        with self.reg:
            if host in self.units:
                self.units[host]["key_bad"] = True
                self._save()

    def moved(self, host, addr):
        """The unit answers at a new address: record it. Only a known unit with the same name and
        MAC is updated; nothing is ever added."""
        rec = self._probe(addr, 3.0)
        with self.reg:
            old = self.units.get(host)
            if not rec or old is None or rec["host"] != host or old.get("mac") != rec["mac"]:
                return False
        return self._merge(rec, "scan") is not None

    def refresh(self, host):
        """Read a known unit's /status now and fold it into its record (after an install or a
        rollback, so its version and slot are right at once). Never adds a unit."""
        with self.reg:
            u = self.units.get(host)
            addr = u["addr"] if u else None
        rec = self._probe(addr, 3.0, login=False) if addr else None
        if rec:
            self._merge(rec, "scan")

    def scan(self, addresses, workers=32, timeout=1.0):
        found = 0
        with ThreadPoolExecutor(max_workers=workers) as ex:
            for rec in ex.map(lambda a: self._probe(a, timeout), addresses):
                if rec and self._merge(rec, "scan", allow_add=True):
                    found += 1
        return found

    def add(self, addr):
        addr = (addr or "").strip()
        rec = self._probe(addr, 3.0) if addr else None
        if rec is None:
            raise ApiError(400, f"no Stopbit gateway answers at {addr}")
        return self._merge(rec, "hand", allow_add=True)

    def remove(self, host):
        with self.reg:
            if host in self.keys:
                keys = {k: v for k, v in self.keys.items() if k != host}
                self.store.write("keys.json", keys, secret=True)
                self.keys = keys
            self.units.pop(host, None)
            self._save()

    def poll_once(self):
        """/status of every known unit; /api/login too when it is due: hourly (LOGIN_S), and on every
        poll while the unit has no web password yet (so setting one shows within a poll)."""
        now = time.monotonic()
        with self.reg:
            todo = [(h, u["addr"], h not in self._login_at or now - self._login_at[h] >= LOGIN_S
                     or u.get("password_set") is False)
                    for h, u in self.units.items()]
        for host, addr, login in todo:
            rec = self._probe(addr, 3.0, login)     # Device() resolves the name again on every probe
            if rec:
                self._merge(rec, "scan")

    def list(self):
        now = time.time()
        with self.reg:
            out = []
            for h, u in sorted(self.units.items()):
                r = {k: v for k, v in u.items() if k != "key_bad"}
                r["key_state"] = "none" if h not in self.keys else ("needs password" if u.get("key_bad") else "ok")
                r["update_key"] = u.get("update_key", True)
                r["password_set"] = u.get("password_set", True)
                r["online"] = now - u.get("seen", 0) <= ONLINE_S
                out.append(r)
            return out

    # -- keys and calls
    def get_json(self, host, path, timeout=10, cache_s=0):
        now = time.monotonic()
        with self.reg:
            hit = self._cache.get((host, path))
            if cache_s > 0 and hit and now - hit[0] < cache_s:
                return hit[1]
            addr = self._addr(host)
        try:
            obj = sb.Device(addr).get_json(path, timeout=timeout)
        except sb.GatewayError as e:
            raise ApiError(502, str(e)) from None
        except ValueError as e:
            raise ApiError(502, f"{host} sent something unreadable: {e}") from None
        except OSError:
            raise ApiError(504, f"{host} did not answer") from None
        if cache_s > 0:
            with self.reg:
                self._cache = {k: v for k, v in self._cache.items() if now - v[0] < max(self.keep_seconds, cache_s)}
                self._cache[(host, path)] = (now, obj)
        return obj

    def _addr(self, host):
        u = self.units.get(host)
        if not u:
            raise ApiError(404, f"unknown unit {host}")
        return u["addr"]

    def salt(self, host):
        """The unit's salt from a fresh /api/login, which also updates its record."""
        lg = self.get_json(host, "/api/login", timeout=5)
        try:
            fields = login_fields(lg)
        except ValueError:
            raise ApiError(502, f"{host} sent a login reply the manager cannot read") from None
        with self.reg:
            if host in self.units:
                self.units[host].update(fields)
                self._login_at[host] = time.monotonic()
                self._save()
        if not fields["password_set"]:
            with self.reg:
                board = self.units.get(host, {}).get("board")
            raise ApiError(409, no_password(board))
        if not isinstance(lg.get("salt"), str):
            raise ApiError(502, f"{host} sent a login reply the manager cannot read")
        return lg["salt"]

    def set_key(self, host, enc_hex, nonce, app_key):
        try:
            enc = bytes.fromhex(enc_hex)
            if len(enc) != 32:
                raise ValueError
        except (ValueError, TypeError):
            raise ApiError(400, "enc must be 64 hex digits") from None
        key = sb.xor_pad(app_key, b"unitkey\n", nonce, enc)
        with self.reg:
            addr = self._addr(host)
            self._no_conflict(host)
        try:
            UnitDevice(addr, key).auth("POST", "/api/check", b"", timeout=10)
        except sb.GatewayError as e:
            if e.status == 401:
                raise ApiError(400, "that password is not this unit's") from None
            raise ApiError(502, str(e)) from None
        except ValueError as e:
            raise ApiError(502, f"{host} sent something unreadable: {e}") from None
        except OSError:
            raise ApiError(504, f"{host} did not answer") from None
        with self.reg:
            if host not in self.units:
                raise ApiError(404, f"unknown unit {host}")
            keys = {**self.keys, host: key.hex()}
            self.store.write("keys.json", keys, secret=True)
            self.keys = keys
            self._login_at.pop(host, None)          # the next poll reads /api/login again
            if host in self.units:
                self.units[host].pop("key_bad", None)
                self._save()

    def _no_conflict(self, host):
        if self.units[host].get("conflict"):
            raise ApiError(409, f"{host}: a different device answers at its address; "
                                "check it, then remove and add it again")

    def device(self, host):
        with self.reg:
            addr = self._addr(host)
            self._no_conflict(host)
            if self.units[host].get("key_bad"):
                raise ApiError(409, f"{host} refused the key: add its password again")
            k = self.keys.get(host)
        if not k:
            raise ApiError(409, f"no key for {host}: add its password")
        try:
            return UnitDevice(addr, bytes.fromhex(k))
        except OSError:
            raise ApiError(504, f"{host} did not answer") from None

    @contextlib.contextmanager
    def session(self, host, wait=0):
        """Hold the unit's lock and yield its signed Device (a UnitDevice: a 401 is tried once more
        with a fresh nonce). Errors raised inside map as call() maps them: a key refused twice marks
        the unit, other gateway errors are 502, a silent unit 504. The lock is taken before the unit's
        record is read: a rename meanwhile moves the lock with the record, and this name is then unknown."""
        with self.reg:
            self._addr(host)                                # an unknown name gets 404, and no lock
            lk = self._locks.setdefault(host, threading.Lock())
        if not lk.acquire(timeout=wait):
            raise ApiError(409, f"{host} is busy with another change")
        try:
            d = self.device(host)
            yield d
        except sb.GatewayError as e:
            if e.status == 401:
                with self.reg:
                    if host in self.units:
                        self.units[host]["key_bad"] = True
                        self._save()
                raise ApiError(409, f"{host} refused the key: add its password again") from None
            raise ApiError(502, str(e)) from None
        except OSError:
            raise ApiError(504, f"{host} did not answer") from None
        finally:
            lk.release()

    def call(self, host, method, path, body=b"", timeout=60):
        with self.session(host, 0 if method == "POST" else timeout) as d:
            return d.auth(method, path, body, timeout=timeout)

    def forget(self, host):
        """Drop the cached readings of one unit (after a change)."""
        with self.reg:
            self._cache = {k: v for k, v in self._cache.items() if k[0] != host}

    # -- background threads (started by __main__ only)
    def start_poller(self, interval=30):
        def loop():
            while True:
                time.sleep(interval)
                try:
                    self.poll_once()
                except Exception as e:
                    print("poll failed:", type(e).__name__, file=sys.stderr, flush=True)
        t = threading.Thread(target=loop, daemon=True, name="poller")
        t.start()
        return t

    def start_scanner(self, scan, interval=3600):
        def loop():
            while True:
                try:
                    self.scan(expand(scan))
                except Exception as e:
                    print("scan failed:", type(e).__name__, file=sys.stderr, flush=True)
                time.sleep(interval)
        t = threading.Thread(target=loop, daemon=True, name="scanner")
        t.start()
        return t


def _host(req):
    h = req.json.get("host")
    if not isinstance(h, str) or not h:
        raise ApiError(400, "host missing")
    return h


@route("/api/units")
def r_list(ctx, req):
    return 200, {"units": [{**u, "last_backup": ctx.backups.last(u["host"])} for u in ctx.units.list()]}


@route("/api/units/add")
def r_add(ctx, req):
    a = req.json.get("addr")
    if not isinstance(a, str):
        raise ApiError(400, "addr missing")
    return 200, ctx.units.add(a)


@route("/api/units/remove")
def r_remove(ctx, req):
    ctx.units.remove(_host(req))
    return 200, {"ok": True}


@route("/api/units/scan")
def r_scan(ctx, req):
    try:
        addrs = expand(ctx.cfg.scan)
    except ValueError as e:
        raise ApiError(400, str(e)) from None
    return 200, {"found": ctx.units.scan(addrs)}


@route("/api/units/salt")
def r_salt(ctx, req):
    return 200, {"salt": ctx.units.salt(_host(req))}


@route("/api/units/key")
def r_key(ctx, req):
    enc = req.json.get("enc")
    if not isinstance(enc, str):
        raise ApiError(400, "enc missing")
    ctx.units.set_key(_host(req), enc, req.nonce, req.key)
    return 200, {"ok": True}
