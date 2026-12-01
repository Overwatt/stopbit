#!/usr/bin/env python3
"""A build with no update key (cmake -DUPDATE_KEY=none): requests signed with the update key
are refused, the web password's key still works.

  SIM_FLAGS=-DNO_UPDATE_KEY tests/sim/run.sh &      (then)
  tests/test_nokey.py 127.0.0.1:8541

The simulator's web password key is 32 bytes of 0x77 (tests/sim/sim.c)."""
import hashlib, hmac, os, socket, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import n540
d = n540.Device(sys.argv[1])
d.load_key()

def post(key, path, body):
    nonce = d.get("/nonce").decode().strip()
    sha = hashlib.sha256(body).hexdigest()
    mac = hmac.new(key, f"{nonce}\nPOST {path}\n{sha}".encode(), hashlib.sha256).hexdigest()
    s = socket.create_connection((d.host, d.port), timeout=20)
    s.sendall(f"POST {path} HTTP/1.1\r\nX-Auth: {mac}\r\nX-Body-SHA256: {sha}\r\nContent-Length: {len(body)}\r\n\r\n".encode() + body)
    r = b""
    while (x := s.recv(4096)): r += x
    return r.decode(errors="replace").split("\r\n")[0]

for path, body in (("/rollback", b"sha=" + b"0" * 64), ("/install", b"x"), ("/confirm", b"")):
    r = post(d.key, path, body)
    assert " 401 " in r, (path, "update key accepted", r)
    r = post(bytes([0x77]) * 32, path, body)
    assert " 401 " not in r, (path, "web key refused", r)
print("ok: update key refused, web key accepted")
