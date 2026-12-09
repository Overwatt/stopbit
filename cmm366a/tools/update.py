#!/usr/bin/env python3
"""Update a CMM366A over the network, with tools/stopbitlib.py (the Manager's client).

usage: tools/update.py HOST FILE --password-file PATH [--no-confirm]
       tools/update.py HOST --rollback --password-file PATH
       tools/update.py HOST --confirm --password-file PATH
FILE: build/cmm366a-update.bin, both of a version's images; the half for the slot being written
is sent. PATH: a password= line, or the password alone on its first line. It is never printed,
nor is the key. The unit erases its spare slot, takes the image, and restarts into it. Once it
answers from the new slot with the new version, the image is confirmed. With --no-confirm, it
isn't: the unit restarts 3 minutes after each start of it, and goes back to the old image after 3
starts. --rollback goes back to the other
slot's image, then confirms it. --confirm only confirms the running image (one left on trial by
--no-confirm): it says so and does nothing if that image is already confirmed. The unit refuses while its relay is on."""
import argparse, os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import stopbitlib as sb  # noqa: E402


def password(path):
    lines = [l.rstrip("\r\n") for l in open(path)]
    for l in lines:
        if l.startswith("password="):
            return l.split("=", 1)[1]
    return lines[0] if lines else ""


def connect(host, pwfile):
    d = sb.Device(host)
    login = sb.get_json_again(d, "/api/login")
    if not login.get("password_set"):
        sys.exit(f"{host} has no web password: set one over USB with webpass")
    d.key = sb.derive(password(pwfile), bytes.fromhex(login["salt"]))
    sb.auth_again(d, "POST", "/api/check")       # a wrong password fails here, once
    return d


def main(argv=None):
    ap = argparse.ArgumentParser(description="Update a CMM366A over the network.")
    ap.add_argument("host")
    ap.add_argument("file", nargs="?")
    ap.add_argument("--password-file", required=True)
    ap.add_argument("--no-confirm", action="store_true")
    ap.add_argument("--rollback", action="store_true")
    ap.add_argument("--confirm", action="store_true", help="confirm the running image, nothing else")
    a = ap.parse_args(argv)
    if bool(a.file) + a.rollback + a.confirm != 1:
        ap.error("give exactly one of: an update file, --rollback, --confirm")
    try:
        d = connect(a.host, a.password_file)
        st = sb.get_json_again(d, "/status")
        print(f"{a.host}: {st['version']} in slot {'AB'[st['running_slot']]}, boot {st['boots']}")
        if a.confirm:
            sl = st["slots"][st["running_slot"]]
            if sl["confirmed"]:
                print(f"{a.host}: {st['version']} in slot {'AB'[st['running_slot']]} is already confirmed")
                return
            sb.auth_again(d, "POST", "/confirm")
            print(f"{a.host}: {st['version']} in slot {'AB'[st['running_slot']]}, confirmed")
            return
        if a.rollback:
            other = [i for i in d.get_json("/api/library")["images"] if not i["running"]]
            if not other:
                sys.exit(f"{a.host} keeps no other image")
            want = other[0]["version"]
            print(f"rolling back to {want}")
            out = d.auth("POST", "/rollback", f"sha={other[0]['sha']}".encode(), timeout=60)
            slot = int(out.split(b"slot=")[1].split()[0])
        else:
            img = open(a.file, "rb").read()
            ident = sb.image_identity(img)
            if ident["board"] != "cmm366a" or ident["kind"] != "app":
                sys.exit(f"{a.file} is not a CMM366A update file")
            sb.cmm_split(img)                    # checked before anything is erased
            want = ident["version"]
            print(f"installing {want}: erasing the spare slot, then sending the image")
            t0 = time.time()
            slot = sb.install_app(d, img)
            print(f"written to slot {'AB'[slot]} in {time.time() - t0:.1f} s; the unit is restarting")
        if a.no_confirm:
            print("not confirmed: the unit restarts 3 minutes after each start of it, "
                  "and goes back to the old image after 3 starts")
            return
        s = sb.confirm_started(d, want, slot, st["boots"])
        print(f"{a.host}: {s['version']} in slot {'AB'[s['running_slot']]}, confirmed")
    except sb.GatewayError as e:
        sys.exit(f"{a.host}: {e}")


if __name__ == "__main__":
    main()
