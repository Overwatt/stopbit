"""Daily backups of each unit's settings, restoring one, and copying a port between units."""
import datetime
import ipaddress
import os
import re
import sys
import threading
import time

import stopbitlib as sb

from . import settings as S
from .cmm import relay_guard
from .jobs import Failed
from .ports import _cfg, _host, _int
from .server import ApiError, route
from .units import GATEWAYS, is_cmm

NAME = re.compile(r"\d{4}-\d\d-\d\dT\d{6}\.txt")
HOST = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*")
STAMP = "%Y-%m-%dT%H%M%S"
TRIAL_WAIT_S = 100
GONE = "the network settings will go back by themselves in 2 minutes"


def _strip(text):
    """The settings without comments and blank lines: what 'unchanged' compares."""
    return [l.strip() for l in text.splitlines() if l.strip() and not l.strip().startswith("#")]


def dev_fields(cfg, board):
    """cfg with the device fields a gateway can add; a CMM366A has none. An unknown board is a gateway."""
    return cfg if board not in (None, *GATEWAYS) else S.with_dev_fields(cfg)


def _board(ctx, host):
    with ctx.units.reg:
        return ctx.units.units.get(host, {}).get("board")


def restore_lines(current, backup_text, board=None):
    """(lines that make `current` like the backup, backup keys the unit no longer knows)."""
    cur = dev_fields(current, board)
    want = S.parse(backup_text)
    known = {k: v for k, v in want.items() if k in cur}
    return S.changes(cur, known), [k for k in want if k not in cur]


def next_run(now, at):
    h, m = int(at[:2]), int(at[3:])
    t = now.replace(hour=h, minute=m, second=0, microsecond=0)
    return t if t > now else t + datetime.timedelta(days=1)


CHECK_S = 60.0
REAIM_S = 86400 + 2 * 3600     # further off than a day and any daylight-saving shift: the clock went back


def wait_until(at, now=datetime.datetime.now, sleep=time.sleep):
    """Sleep until the clock next reads `at`, reading it again at least once a minute, so a clock
    change while waiting (daylight saving, a correction) still ends on `at`: one sleep of the whole
    span would end an hour off. A time the clock skips runs when the clock passes it; a time the
    clock repeats runs once. A clock set back by more than a day aims again, at its next `at`."""
    target = next_run(now(), at)
    while True:
        left = (target - now()).total_seconds()
        if left <= 0:
            return target
        if left > REAIM_S:
            target = next_run(now(), at)
            continue
        sleep(min(CHECK_S, left))


class Backups:
    def __init__(self, store, units, keep=30):
        self.store, self.units, self.keep = store, units, keep
        self._lock = threading.Lock()

    def _dir(self, host):
        if not HOST.fullmatch(host) or ".." in host:
            raise ApiError(400, "bad unit name")
        return self.store.path("backups", host)

    def _names(self, host):
        try:
            return sorted((n for n in os.listdir(self._dir(host)) if NAME.fullmatch(n)), reverse=True)
        except FileNotFoundError:
            return []

    def last(self, host):
        try:
            names = self._names(host)
        except ApiError:
            return None
        return names[0] if names else None

    def list(self, host):
        d = self._dir(host)
        out = []
        for n in self._names(host):
            out.append({"name": n, "size": os.path.getsize(os.path.join(d, n)),
                        "when": f"{n[:10]} {n[11:13]}:{n[13:15]}:{n[15:17]}"})
        return out

    def read(self, host, name):
        if not isinstance(name, str) or not NAME.fullmatch(name):
            raise ApiError(400, "bad backup name")
        try:
            with open(os.path.join(self._dir(host), name), "rb") as f:
                return f.read().decode("utf-8", "replace")
        except FileNotFoundError:
            raise ApiError(404, "no such backup") from None

    def take(self, host):
        obj = self.units.get_json(host, "/api/settings", cache_s=0)
        text = obj.get("text") if isinstance(obj, dict) else None
        if not isinstance(text, str):
            raise ApiError(502, f"{host} sent settings the manager cannot read")
        with self._lock:
            names = self._names(host)
            if names and _strip(self.read(host, names[0])) == _strip(text):
                return None
            t = datetime.datetime.now()
            name = t.strftime(STAMP) + ".txt"
            while names and name <= names[0]:           # never older than, or equal to, the newest
                t += datetime.timedelta(seconds=1)
                name = t.strftime(STAMP) + ".txt"
            self.store.write_bytes(f"backups/{host}/{name}", text.encode())
            d = self._dir(host)
            for old in self._names(host)[max(1, self.keep):]:
                os.unlink(os.path.join(d, old))
            return name

    def take_all(self):
        out = {}
        for u in self.units.list():
            h = u["host"]
            if not u["online"]:
                out[h] = "error: offline"
                continue
            try:
                out[h] = self.take(h)
            except Exception as e:
                out[h] = f"error: {getattr(e, 'message', None) or type(e).__name__}"
        return out

    def start_scheduler(self, at):
        def loop():
            while True:
                wait_until(at)
                try:
                    self.take_all()
                except Exception as e:
                    print("backup failed:", type(e).__name__, file=sys.stderr, flush=True)
                time.sleep(2)
        t = threading.Thread(target=loop, daemon=True, name="backups")
        t.start()
        return t


def _name(req):
    n = req.json.get("name")
    if not isinstance(n, str) or not NAME.fullmatch(n):
        raise ApiError(400, "bad backup name")
    return n


@route("/api/backups")
def r_list(ctx, req):
    return 200, {"backups": ctx.backups.list(_host(req))}


@route("/api/backups/now")
def r_now(ctx, req):
    if req.json.get("all") is True:
        return 200, {"taken": ctx.backups.take_all()}
    return 200, {"taken": ctx.backups.take(_host(req))}


@route("/api/backups/get")
def r_get(ctx, req):
    return 200, {"text": ctx.backups.read(_host(req), _name(req))}


def _target(ctx, req, host):
    """The unit a backup of `host` is restored to: `to` when given, else `host`. A CMM366A's settings
    hold no identity, so its backup may go to another CMM366A; a gateway's holds its own address."""
    to = req.json.get("to")
    if to is None or to == host:
        return host
    if not isinstance(to, str) or not to:
        raise ApiError(400, "bad target name")
    with ctx.units.reg:
        known = to in ctx.units.units
    if not known:
        raise ApiError(404, f"unknown unit {to}")
    if not (is_cmm(_board(ctx, host)) and is_cmm(_board(ctx, to))):
        raise ApiError(400, "a gateway's backup goes back to the same unit only")
    return to


@route("/api/backups/diff")
def r_diff(ctx, req):
    host = _host(req)
    text = ctx.backups.read(host, _name(req))
    target = _target(ctx, req, host)
    board = _board(ctx, target)
    cur = dev_fields(_cfg(ctx, target, 0), board)
    lines, unknown = restore_lines(cur, text, board)
    out = {"diff": S.diff(cur, lines), "unknown": unknown}
    if is_cmm(board):
        try:                                    # the comparison still shows; the review names why a restore is refused
            relay_guard(ctx, target, cur, lines)
        except ApiError as e:
            if e.status != 409:
                raise
            out["refused"] = e.message
    return 200, out


def restored(current, lines):
    """The settings the unit has once `lines` are applied to `current`."""
    out = dict(current)
    for l in lines:
        k, _, v = l.partition("=")
        out[k] = v
    return out


def trial_candidates(cfg, stored_addr, host):
    """Where to look for a unit whose network lines are on trial, best guess first: its static
    address (on the stored port) when `cfg`, the settings it now has, make it static at a valid
    IPv4 address, then the stored address, then the host name."""
    port = stored_addr.partition(":")[2]
    out = []
    if cfg.get("net.mode", "").strip() == "static":
        try:
            ip = str(ipaddress.IPv4Address(cfg.get("net.ip", "").strip()))
        except ValueError:
            ip = None
        if ip:
            out.append(f"{ip}:{port}" if port else ip)
    out += [stored_addr, host + (f":{port}" if port else "")]
    return list(dict.fromkeys(out))


def _wait_and_keep(ctx, host, d, job, cfg):
    """The unit's network lines are on a 2-minute trial: find the unit (where its settings `cfg` put
    it, where it was, by its name), keep them, and record where it answered. If it cannot be reached
    they go back by themselves."""
    job.step("network settings changed: waiting for the unit, then keeping them")
    cands = trial_candidates(cfg, ctx.units.stored_addr(host), host)
    end, k = time.monotonic() + TRIAL_WAIT_S, 0
    while True:
        addr = cands[k % len(cands)]
        d.name, _, port = addr.partition(":")
        d.port = int(port or 80)
        try:
            sb.wait_back(d, min(8, max(1, end - time.monotonic())))
        except (sb.GatewayError, OSError, ValueError):
            k += 1
            if time.monotonic() >= end:
                raise Failed(GONE) from None
            continue
        try:
            d.auth("POST", "/api/keep", b"", timeout=10)
        except sb.GatewayError as e:
            if e.status == 401:                     # refused twice: d is the session's UnitDevice
                ctx.units.mark_key_bad(host)
                raise Failed(f"{host} refused the key while keeping the network settings: "
                             "they go back by themselves in 2 minutes") from None
            k += 1
            if time.monotonic() >= end:
                raise Failed(GONE) from None
            continue
        except (OSError, ValueError):
            k += 1
            if time.monotonic() >= end:
                raise Failed(GONE) from None
            continue
        job.step("kept the network settings")
        ctx.units.moved(host, addr)
        return


@route("/api/backups/restore")
def r_restore(ctx, req):
    src, name = _host(req), _name(req)
    text = ctx.backups.read(src, name)                      # from the source's folder
    host = _target(ctx, req, src)                           # everything else is the target's
    ctx.units.device(host)                                  # a missing key now, not in the job
    if is_cmm(_board(ctx, host)):                           # and a restore the unit must not get now
        cur = _cfg(ctx, host, 0)
        relay_guard(ctx, host, cur, restore_lines(cur, text, "cmm366a")[0])

    def run(job):
        with ctx.units.session(host) as d:
            cur, board = _cfg(ctx, host, 0), _board(ctx, host)
            lines, unknown = restore_lines(cur, text, board)
            if lines and is_cmm(board):
                relay_guard(ctx, host, cur, lines)          # again, read with the lock held, before sending
            job.step(f"sending {len(lines)} lines to {host}" + (f" ({len(unknown)} unknown, skipped)" if unknown else ""))
            pending = False
            if lines:
                try:
                    pending = sb.load_lines(d, lines)
                finally:
                    ctx.units.forget(host)
            if pending:
                _wait_and_keep(ctx, host, d, job, restored(cur, lines))
        job.done({"applied": len(lines), "unknown": unknown})
    return 200, {"job": ctx.jobs.start(f"Restore {host} from {name}" if host == src else f"Restore {host} from {src} {name}", run)}


def _copy_args(req):
    j = req.json
    fh, th = j.get("from_host"), j.get("to_host")
    if not isinstance(fh, str) or not fh or not isinstance(th, str) or not th:
        raise ApiError(400, "from_host and to_host needed")
    fp, tp = _int(j.get("from_port"), "from_port"), _int(j.get("to_port"), "to_port")
    if fh == th and fp == tp:
        raise ApiError(400, "that would copy a port onto itself")
    dev = j.get("devices", False)
    if not isinstance(dev, bool):
        raise ApiError(400, "devices must be true or false")
    return fh, fp, th, tp, dev


def _copy_lines(ctx, fh, fp, th, tp, dev):
    src, dst = _cfg(ctx, fh, 0), dev_fields(_cfg(ctx, th, 0), _board(ctx, th))
    if not any(k.startswith(f"port{fp}.") for k in src):
        raise ApiError(400, f"{fh} has no port {fp}")
    if not any(k.startswith(f"port{tp}.") for k in dst):
        raise ApiError(400, f"{th} has no port {tp}")
    try:
        lines = S.copy_port(src, fp, dst, tp, dev, dst_name=th)
    except ValueError as e:
        raise ApiError(400, str(e)) from None
    unknown = sorted({l.partition("=")[0] for l in lines if l.partition("=")[0] not in dst})
    if unknown:
        raise ApiError(400, f"{th} does not know {', '.join(unknown)}")
    return lines, dst


@route("/api/copy/preview")
def r_copy_preview(ctx, req):
    lines, dst = _copy_lines(ctx, *_copy_args(req))
    return 200, {"lines": lines, "diff": S.diff(dst, lines)}


@route("/api/copy/apply")
def r_copy_apply(ctx, req):
    fh, fp, th, tp, dev = args = _copy_args(req)
    _copy_lines(ctx, *args)                                 # refuse a bad copy before a job exists
    ctx.units.device(th)

    def run(job):
        with ctx.units.session(th) as d:
            lines, _ = _copy_lines(ctx, *args)
            job.step(f"sending {len(lines)} lines to {th}")
            if lines:
                try:
                    sb.load_lines(d, lines)
                finally:
                    ctx.units.forget(th)
        job.done({"applied": len(lines)})
    return 200, {"job": ctx.jobs.start(f"Copy {fh} port {fp} to {th} port {tp}", run)}
