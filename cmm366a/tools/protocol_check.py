#!/usr/bin/env python3
"""Check the CMM366A's protocol on the board, with tools/stopbitlib.py (the Manager's client).

usage: tools/protocol_check.py HOST PASSWORD_FILE
PASSWORD_FILE: a password= line, or the password alone on its first line. It is never printed,
nor is the key. Reads first, then refusals (an unsigned request and a wrong key, then a good
request; a reused nonce, then a good request: at most two bad signatures in a row, well below
the lock's five), then a round trip. The only change is poll_s, moved by one and put back,
even if a check fails midway; if putting it back fails, the script says which value to restore.
"""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import stopbitlib as sb  # noqa: E402

fails = 0


def check(name, ok, detail=""):
    global fails
    print(("ok    " if ok else "FAIL  ") + name + (f": {detail}" if detail and not ok else ""))
    if not ok:
        fails += 1


def password(path):
    lines = [l.rstrip("\r\n") for l in open(path)]
    for l in lines:
        if l.startswith("password="):
            return l.split("=", 1)[1]
    return lines[0] if lines else ""


def status_of(d, method, path, body=b"", headers=None):
    st, _ = d.raw(method, path, body, headers or {}, timeout=10)
    return st


def settings(d):
    return d.get_json("/api/settings")["text"]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    d = sb.Device(sys.argv[1])
    pw = password(sys.argv[2])

    st = d.get_json("/status")
    good = {"mode": st.get("mode") == "app", "board": st.get("board") == "cmm366a",
            "running_slot": st.get("running_slot") == 0, "boots": isinstance(st.get("boots"), int),
            "host": str(st.get("host", "")).startswith("cmm366a-"), "mac": str(st.get("mac", "")).startswith("02:")}
    # only the names of the wrong fields: /status carries the board's real host and MAC
    check("/status names a CMM366A", all(good.values()), "wrong or missing: " + ", ".join(k for k in good if not good[k]))
    lg = d.get_json("/api/login")
    check("/api/login: a password is set, a salt, no update key", lg.get("password_set") is True
          and len(lg.get("salt", "")) == 32 and lg.get("update_key") is False)
    check("/api/hardware", d.get_json("/api/hardware").get("board") == "cmm366a")
    text = settings(d)
    check("/api/settings has the network settings", text.startswith("writers=") and "usb_power=" in text)

    check("an unsigned POST is refused (401)", status_of(d, "POST", "/api/check", b"", {"Content-Length": "0"}) == 401)
    wrong = sb.Device(sys.argv[1], sb.derive(pw + "x", bytes.fromhex(lg["salt"])))
    try:
        wrong.auth("POST", "/api/check")
        check("a wrong key is refused", False, "200")
    except sb.GatewayError as e:
        check("a wrong key is refused (401)", e.status == 401, str(e))

    d.key = sb.derive(pw, bytes.fromhex(lg["salt"]))
    d.auth("POST", "/api/check")
    check("the right key is taken", True)

    nonce = d.nonce()
    hdr = sb.sign_headers(d.key, nonce, "POST", "/api/check", b"")
    hdr["Content-Length"] = "0"
    check("a signed POST", status_of(d, "POST", "/api/check", b"", hdr) == 200)
    check("the same nonce again is refused (401)", status_of(d, "POST", "/api/check", b"", hdr) == 401)
    d.auth("POST", "/api/check")                          # a good one: the count of bad ones resets

    d.auth("POST", "/api/config", text.encode())
    check("its own settings posted back change nothing", settings(d) == text)
    try:
        d.auth("POST", "/api/config", b"http_port=80")
        check("a USB-only setting is refused", False, "200")
    except sb.GatewayError as e:
        check("a USB-only setting is refused (400)", e.status == 400, str(e))
    d.auth("POST", "/api/check")

    poll_s = int(dict(l.split("=", 1) for l in text.splitlines() if "=" in l)["poll_s"])
    moved = poll_s + 1 if poll_s < 3600 else poll_s - 1
    try:
        d.auth("POST", "/api/config", f"poll_s={moved}".encode())
        check("poll_s changed", f"poll_s={moved}\n" in settings(d))
    finally:
        try:
            d.auth("POST", "/api/config", f"poll_s={poll_s}".encode())
        except Exception as e:
            print(f"FAIL  poll_s NOT put back: set it to {poll_s} by hand ({type(e).__name__})")
            sys.exit(1)
    check("poll_s put back", settings(d) == text)

    print("all ok" if not fails else f"{fails} FAILED")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
