"""Routes of the CMM366A tab's card: one read of every CMM366A unit, and its settings changes."""
import hashlib
import hmac
import re
import sys
import traceback
from concurrent.futures import ThreadPoolExecutor

import stopbitlib as sb

from . import ports
from . import settings as S
from .server import ApiError, route
from .units import is_cmm

CACHE_S = 5
MAX_BODY = 3500     # the unit's HTTP_REQ_MAX, 4096 bytes, covers the whole request, headers included: room for them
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


RELAY_ON = ("The relay is on: turning relay control off would release it. Switch the relay off on the "
            "unit's own page first.")


def relay_guard(ctx, host, current, lines):
    """409 when `lines` would turn relay_control from on to off while the unit's relay is on: the unit
    releases the relay at once (cmm366a/src/app/relay.c, main.c relay_follow), it may be wired to the
    generator, and the Manager never switches it. The relay is read now, not from the cache."""
    if current.get("relay_control") != "on" or "relay_control=off" not in lines:
        return
    st = ctx.units.get_json(host, "/api/status", cache_s=0)
    relay = st.get("relay") if isinstance(st, dict) else None
    if not isinstance(relay, dict) or not isinstance(relay.get("on"), bool):
        raise ApiError(502, f"{host} sent a status the manager cannot read")
    if relay["on"]:
        raise ApiError(409, RELAY_ON)


def _send(d, lines):
    body = "\n".join(lines).encode()
    if len(body) > MAX_BODY:
        raise ApiError(400, f"the changes are {len(body)} bytes: the unit takes at most {MAX_BODY} in one request")
    d.auth("POST", "/api/config", body)


@route("/api/cmm")
def r_cmm(ctx, req):
    def one(u):
        row = {"host": u["host"], "online": u["online"], "key_state": u["key_state"], "password_set": u["password_set"],
               "version": u.get("version"), "slot": u.get("slot"), "start": u.get("start")}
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
    return ports._preview(ctx, req, ONLY, key_ok=KEY_OK, check=relay_guard)


@route("/api/cmm/apply")
def r_cmm_apply(ctx, req):
    _unit(ctx, req)
    return ports._apply(ctx, req, ONLY, "Change CMM366A settings", key_ok=KEY_OK, send=_send, check=relay_guard)


HEX128 = re.compile(r"[0-9a-fA-F]{128}")


def pads(key, nonce):
    """The 64 bytes the MQTT password is XORed with (the unit's proto_take_mqtt_pass labels)."""
    n = nonce.encode()
    return b"".join(hmac.new(key, lab + n, hashlib.sha256).digest() for lab in (b"mqttpw0\n", b"mqttpw1\n"))


def _xor(a, b):
    return bytes(x ^ y for x, y in zip(a, b))


def _xor_into(buf, pad):
    """buf ^= pad, in place in the bytearray buf: no other copy of what it ends up holding."""
    for i in range(len(buf)):
        buf[i] ^= pad[i]


def check_plain(buf):
    """The length of a 64-byte password buffer: 1 to 63 printable ASCII bytes, then zeros. Read by
    index: a slice would be a copy of the password that nobody zeroes."""
    m = buf.find(0)
    m = len(buf) if m < 0 else m
    if (not 1 <= m <= 63 or any(buf[i] for i in range(m, len(buf)))
            or not all(0x20 <= buf[i] <= 0x7E for i in range(m))):
        raise ApiError(400, "the MQTT password must be 1 to 63 printable characters")
    return m


@route("/api/cmm/mqttpass")
def r_cmm_mqttpass(ctx, req):
    _unit(ctx, req)
    host = ports._host(req)
    enc = req.json.get("enc")
    if not isinstance(enc, str) or not HEX128.fullmatch(enc):
        raise ApiError(400, "enc must be 128 hex digits")
    ctx.units.device(host)                                      # a missing key is refused before a job
    plain = bytearray(bytes.fromhex(enc))                       # the browser's encryption until the XOR
    try:
        _xor_into(plain, pads(req.key, req.nonce))
        check_plain(plain)
    except BaseException:
        plain[:] = bytes(len(plain))
        raise

    def run(job):
        try:
            with ctx.units.session(host) as d:
                job.step(f"sending the MQTT password to {host}")
                for attempt in (0, 1):
                    n = d.nonce()
                    line = b"mqtt_pass_enc=" + _xor(plain, pads(d.key, n)).hex().encode()
                    try:
                        d.auth("POST", "/api/config", line, nonce=n)
                        break
                    except sb.GatewayError as e:
                        if e.status != 401 or attempt:
                            raise
        finally:
            plain[:] = bytes(len(plain))
        job.done({})
    try:
        job = ctx.jobs.start(f"Change the MQTT password on {host}", run)
    except BaseException:
        plain[:] = bytes(len(plain))
        raise
    return 200, {"job": job}
