"""Routes: every port of every unit in one table, devices, and the jobs that change them."""
import re
import sys
import traceback
from concurrent.futures import ThreadPoolExecutor

import stopbitlib as sb

from . import settings as S
from .server import ApiError, route
from .units import is_cmm

CACHE_S = 5
FIND_CACHE_S = 1        # while a unit runs a device search, /api/devices is read at most 1 s old
KEY_OK = re.compile(r"(port|dev)\d+\.\w+")
# Never in a settings value: control characters, and the ones str.splitlines() also ends a line at
# (settings.parse reads the unit's text with it), so a value cannot add a line.
CONTROL = re.compile("[\x00-\x1f\x7f-\x9f\u2028\u2029]")


def _host(req):
    h = req.json.get("host")
    if not isinstance(h, str) or not h:
        raise ApiError(400, "host missing")
    return h


def _cfg(ctx, host, cache_s=CACHE_S):
    obj = ctx.units.get_json(host, "/api/settings", cache_s=cache_s)
    text = obj.get("text") if isinstance(obj, dict) else None
    if not isinstance(text, str):
        raise ApiError(502, f"{host} sent settings the manager cannot read")
    return S.parse(text)


_with_dev_fields = S.with_dev_fields


def _gateway(ctx, host):
    """Devices belong to the gateways: a CMM366A has none."""
    with ctx.units.reg:
        u = ctx.units.units.get(host)
    if u is not None and is_cmm(u):
        raise ApiError(400, "a CMM366A has no devices")


def _want(req, only, key_ok=KEY_OK):
    want = req.json.get("set")
    if not isinstance(want, dict) or not want:
        raise ApiError(400, "set missing")
    out = {}
    for k, v in want.items():
        if isinstance(v, (int, float)) and not isinstance(v, bool):
            v = str(v)
        if not isinstance(v, str) or CONTROL.search(v):
            raise ApiError(400, f"bad value for {k}")
        if not only.match(k) or not key_ok.fullmatch(k):
            raise ApiError(400, f"{k} is not a setting this page changes")
        out[k] = v
    return out


def _lines(cfg, want):
    try:
        return S.changes(cfg, want)
    except ValueError as e:
        raise ApiError(400, str(e)) from None


def _preview(ctx, req, only, devices=False, key_ok=KEY_OK, check=None):
    host = _host(req)
    if devices:
        _gateway(ctx, host)
    want = _want(req, only, key_ok)
    cfg = _cfg(ctx, host, 0)
    cfg = _with_dev_fields(cfg) if devices else cfg
    lines = _lines(cfg, want)
    if check and lines:
        check(ctx, host, cfg, lines)
    return 200, {"lines": lines, "diff": S.diff(cfg, lines)}


def _apply(ctx, req, only, title, devices=False, key_ok=KEY_OK, send=None, check=None):
    """send(d, lines) puts the changed lines on the unit through its signed device d. check(ctx, host,
    settings, lines) refuses lines the unit must not get now (an ApiError): before the job, and again
    in it just before sending."""
    send = send or sb.load_lines
    host = _host(req)
    if devices:
        _gateway(ctx, host)
    want = _want(req, only, key_ok)
    cfg = _cfg(ctx, host, 0)
    cfg = _with_dev_fields(cfg) if devices else cfg
    lines = _lines(cfg, want)                                   # refuse bad keys before a job exists
    ctx.units.device(host)                                      # and a missing key
    if check and lines:
        check(ctx, host, cfg, lines)

    def run(job):
        with ctx.units.session(host) as d:
            fresh = _cfg(ctx, host, 0)             # read with the lock held, so nothing changes under it
            fresh = _with_dev_fields(fresh) if devices else fresh
            lines = _lines(fresh, want)
            if check and lines:
                check(ctx, host, fresh, lines)
            job.step(f"sending {len(lines)} lines to {host}")
            if lines:
                try:
                    send(d, lines)
                finally:
                    ctx.units.forget(host)
        job.done({"applied": len(lines)})
    return 200, {"job": ctx.jobs.start(f"{title} on {host}", run)}


@route("/api/ports")
def r_ports(ctx, req):
    def one(u):
        row = {"host": u["host"], "board": u.get("board"), "online": u["online"], "key_state": u["key_state"]}
        if not u["online"]:
            return {**row, "error": "offline"}      # no 10 s timeout on every read of the table
        try:
            cfg = _cfg(ctx, u["host"])
            try:
                st = ctx.units.get_json(u["host"], "/api/state", timeout=5, cache_s=CACHE_S)
                live = st.get("ports") if isinstance(st, dict) else None
            except ApiError:
                live = None
            out = []
            for p in S.ports(cfg):
                lv = live[p["n"] - 1] if isinstance(live, list) and 0 < p["n"] <= len(live) else None
                if isinstance(lv, dict):
                    lv = {k: lv.get(k) for k in ("state", "serial_rx", "serial_tx", "net_rx", "net_tx", "peers")}
                else:
                    lv = None
                out.append({**p, "live": lv})
            return {**row, "ports": out}
        except ApiError as e:
            return {**row, "error": e.message}
        except Exception as e:
            traceback.print_exc(file=sys.stderr)
            return {**row, "error": f"could not read {u['host']}: {type(e).__name__}"}
    units = [u for u in ctx.units.list() if not is_cmm(u)]
    with ThreadPoolExecutor(max_workers=8) as ex:
        return 200, {"units": list(ex.map(one, units))}


@route("/api/ports/preview")
def r_ports_preview(ctx, req):
    return _preview(ctx, req, S.PORT_ONLY)


@route("/api/ports/apply")
def r_ports_apply(ctx, req):
    return _apply(ctx, req, S.PORT_ONLY, "Change ports")


def _searching(obj):
    f = obj.get("find") if isinstance(obj, dict) else None
    return isinstance(f, dict) and not f.get("done")


@route("/api/devices")
def r_devices(ctx, req):
    host = _host(req)
    _gateway(ctx, host)
    obj = ctx.units.get_json(host, "/api/devices", cache_s=CACHE_S)     # an apply or a find forgets it
    if _searching(obj):                     # the page follows a search: keep its progress moving
        obj = ctx.units.get_json(host, "/api/devices", cache_s=FIND_CACHE_S)
    cfg = _cfg(ctx, host)
    if not isinstance(obj, dict):
        raise ApiError(502, f"{host} sent devices the manager cannot read")
    return 200, {**obj, "listen_only": [p["n"] for p in S.ports(cfg) if p.get("listen_only") == "1"]}


@route("/api/devices/preview")
def r_devices_preview(ctx, req):
    return _preview(ctx, req, S.DEV_ONLY, devices=True)


@route("/api/devices/apply")
def r_devices_apply(ctx, req):
    return _apply(ctx, req, S.DEV_ONLY, "Change devices", devices=True)


def _int(v, name, required=True):
    if v is None and not required:
        return None
    if isinstance(v, bool) or not isinstance(v, int):
        raise ApiError(400, f"{name} must be a number")
    return v


@route("/api/devices/find")
def r_find(ctx, req):
    j = req.json
    host = _host(req)
    _gateway(ctx, host)
    port = _int(j.get("port"), "port")
    if _int(j.get("confirm"), "confirm") != port:
        raise ApiError(400, "confirm the port")
    profile = j.get("profile")
    if not isinstance(profile, str) or not profile or "=" in profile or CONTROL.search(profile):
        raise ApiError(400, "profile missing")
    lo, hi = _int(j.get("from"), "from", False), _int(j.get("to"), "to", False)
    cfg = _cfg(ctx, host, 0)
    if cfg.get(f"port{port}.listen_only") == "1":
        raise ApiError(409, f"port {port} is listen-only: the app does not transmit there")
    body = f"port={port}\nprofile={profile}"
    if lo is not None:
        body += f"\nfrom={lo}"
    if hi is not None:
        body += f"\nto={hi}"
    try:
        ctx.units.call(host, "POST", "/api/devices/find", body.encode())
    finally:
        ctx.units.forget(host)              # the next /api/devices shows this search, not a cached one
    return 200, {"started": True}


@route("/api/jobs/get")
def r_job(ctx, req):
    jid = req.json.get("id")
    job = ctx.jobs.get(jid) if isinstance(jid, str) else None
    if job is None:
        raise ApiError(404, "no such job")
    return 200, job
