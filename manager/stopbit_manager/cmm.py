"""Routes of the CMM366A tab's card: one read of every CMM366A unit, and its settings changes."""
import re
import sys
import traceback
from concurrent.futures import ThreadPoolExecutor

from . import ports
from . import settings as S
from .server import ApiError, route
from .units import is_cmm

CACHE_S = 5
MAX_BODY = 3500                     # the unit's request body limit is 4096 bytes
ONLY = re.compile(".*")
KEY_OK = re.compile("|".join(S.CMM_KEYS))


def _unit(ctx, req):
    host = ports._host(req)
    with ctx.units.reg:
        u = ctx.units.units.get(host)
    if u is None:
        raise ApiError(404, f"no unit {host}")
    if not is_cmm(u):
        raise ApiError(400, f"{host} is not a CMM366A")


def _send(d, lines):
    body = "\n".join(lines).encode()
    if len(body) > MAX_BODY:
        raise ApiError(400, f"the changes are {len(body)} bytes: the unit takes at most {MAX_BODY} in one request")
    d.auth("POST", "/api/config", body)


@route("/api/cmm")
def r_cmm(ctx, req):
    def one(u):
        row = {"host": u["host"], "online": u["online"], "key_state": u["key_state"], "version": u.get("version"),
               "slot": u.get("slot"), "start": u.get("start")}
        if not u["online"]:
            return {**row, "error": "offline"}
        try:
            cfg = ports._cfg(ctx, u["host"], CACHE_S)
            st = ctx.units.get_json(u["host"], "/api/status", cache_s=CACHE_S)
            if not isinstance(st, dict):
                raise ApiError(502, f"{u['host']} sent a status the manager cannot read")
            return {**row, "status": st, "settings": {k: cfg.get(k) for k in S.CMM_KEYS}}
        except ApiError as e:
            return {**row, "error": e.message}
        except Exception as e:
            traceback.print_exc(file=sys.stderr)
            return {**row, "error": f"could not read {u['host']}: {type(e).__name__}"}
    units = [u for u in ctx.units.list() if is_cmm(u)]
    with ThreadPoolExecutor(max_workers=8) as ex:
        return 200, {"units": list(ex.map(one, units))}


@route("/api/cmm/preview")
def r_cmm_preview(ctx, req):
    _unit(ctx, req)
    return ports._preview(ctx, req, ONLY, key_ok=KEY_OK)


@route("/api/cmm/apply")
def r_cmm_apply(ctx, req):
    _unit(ctx, req)
    return ports._apply(ctx, req, ONLY, "Change CMM366A settings", key_ok=KEY_OK, send=_send)
