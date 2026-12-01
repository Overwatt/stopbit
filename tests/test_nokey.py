#!/usr/bin/env python3
"""Builds without an update key (cmake -DUPDATE_KEY=none, the compile definition NO_UPDATE_KEY).

  tests/test_nokey.py HOST window    first-password window: the sim starts with no web password
  tests/test_nokey.py HOST slow      headers in the window, the body after it (fresh sim)
  tests/test_nokey.py HOST late      the same sim, started longer ago than the window
  tests/test_nokey.py HOST default   a default sim: an unsigned password request is refused

  SIM_FLAGS="-DNO_UPDATE_KEY -DSIM_NO_PW -DFIRST_PW_WINDOW_S=8" tests/sim/run.sh &
  tests/test_nokey.py 127.0.0.1:8541 window            (restart it, wait 8 seconds, then `late`)

The simulator stands in for api.c's password handling (tests/sim/sim.c) but uses http.c as it is."""
import hashlib, hmac, json, os, socket, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import n540
d = n540.Device(sys.argv[1])
mode = sys.argv[2]
d.load_key()

def post(path, body, key=None, signed=True):
    nonce = d.get("/nonce").decode().strip()
    sha = hashlib.sha256(body).hexdigest()
    h = f"X-Body-SHA256: {sha}\r\n"
    if signed:
        h += "X-Auth: " + hmac.new(key, f"{nonce}\nPOST {path}\n{sha}".encode(), hashlib.sha256).hexdigest() + "\r\n"
    s = socket.create_connection((d.host, d.port), timeout=20)
    s.sendall(f"POST {path} HTTP/1.1\r\n{h}Content-Length: {len(body)}\r\n\r\n".encode() + body)
    r = b""
    while (x := s.recv(4096)): r += x
    return r.decode(errors="replace").split("\r\n")[0]

def login():
    return json.loads(d.get("/api/login"))

SALT, NEWKEY = bytes(range(16)), bytes(range(100, 132))
PW = f"salt={SALT.hex()}\nkey={NEWKEY.hex()}".encode()
OPEN = " 401 "                       # what a refusal looks like

if mode == "default":
    assert OPEN in post("/api/password", PW, signed=False), "unsigned password accepted"
    assert OPEN in post("/api/password", b"clear", signed=False)
    print("ok: default build refuses an unsigned password request")
    sys.exit(0)

l = login()
if mode == "slow":      # headers inside the window, the body after it
    assert not l["password_set"] and 0 < l["pw_first_s"] <= 8, l
    sha = hashlib.sha256(PW).hexdigest()
    sk = socket.create_connection((d.host, d.port), timeout=30)
    sk.sendall(f"POST /api/password HTTP/1.1\r\nX-Body-SHA256: {sha}\r\nContent-Length: {len(PW)}\r\n\r\n".encode() + PW[:5])
    time.sleep(l["pw_first_s"] + 2)
    sk.sendall(PW[5:])
    r = b""
    while (x := sk.recv(4096)): r += x
    assert " 401 " in r.decode(errors="replace").split("\r\n")[0], r[:80]
    assert not login()["password_set"], "a body that came after the window took effect"
    print("ok: a body that trickles in after the window is refused")
    sys.exit(0)
if mode == "late":
    assert not l["password_set"] and l["update_key"] is False and l["pw_first_s"] == 0, l
    assert OPEN in post("/api/password", PW, signed=False), "window closed but unsigned password accepted"
    assert OPEN in post("/api/password", PW, key=d.key), "update key accepted"
    print("ok: after the window an unsigned password request is refused")
    sys.exit(0)

assert mode == "window"
assert not l["password_set"] and l["update_key"] is False and 0 < l["pw_first_s"] <= 8, l
assert " 200 " not in post("/api/password", b"clear", signed=False), "unsigned clear accepted"
r = post("/api/password", b"salt=zz\nkey=zz", signed=False)
assert " 200 " not in r, r                                  # malformed: not accepted
assert OPEN in post("/rollback", b"sha=" + b"0" * 64, key=d.key), "update key accepted"
assert OPEN in post("/rollback", b"sha=" + b"0" * 64, signed=False), "unsigned rollback accepted"
r = post("/api/password", PW, signed=False)
assert " 200 " in r, ("first password refused in the window", r)
l = login()
assert l["password_set"] and l["pw_first_s"] == 0, l
assert OPEN in post("/api/password", PW, signed=False), "second unsigned password not a 401"   # the page then asks /api/login
assert " 200 " not in post("/api/password", b"clear", signed=False)
assert OPEN not in post("/rollback", b"sha=" + b"0" * 64, key=NEWKEY), "the new password's key does not work"
assert OPEN in post("/rollback", b"sha=" + b"0" * 64, key=d.key)
print("ok: first password only in the window, once, never a clear; update key refused")
