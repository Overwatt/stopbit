#!/usr/bin/env python3
"""Run commands on the CMM366A console over USB serial and print the replies.

usage: tools/console.py "cmd" ["cmd" ...]    run each command, print its reply
       tools/console.py "cmd|answer|answer"   answer the command's prompts in turn
       tools/console.py --wifi-from FILE      run `wifi` with ssid= and password= from FILE;
                                              neither is printed
       tools/console.py --webpass-from FILE   run `webpass`, both answers from FILE (a password=
                                              line, or the password alone on the first line);
                                              it shows as <webpass>
       tools/console.py --mqtt-from FILE      run `mqtt` with host=, port=, user= and password=
                                              from FILE (port, user, password may be left out);
                                              the host, user and password show as <mqtt>
       (either may be followed by more commands)
       tools/console.py --port               print the serial device and exit
Interactive use: screen $(tools/console.py --port)   (Ctrl-A K quits)

Finds the board by its USB product name, so it never writes to another device.
Python standard library only.
"""
import os
import select
import sys
import termios
import time

import usbserial

PRODUCT = "CMM366A"
PROMPT = b"\r\n> "


def find_port():
    return usbserial.find_port(PRODUCT)


def open_raw(port):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = 0
    a[1] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[3] = 0
    a[6][termios.VMIN] = 0
    a[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    return fd


def read_until(fd, marker, timeout):
    buf = b""
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                chunk = os.read(fd, 4096)
            except BlockingIOError:
                chunk = b""
            except OSError:
                break          # device went away (dfu, reset)
            buf += chunk
            if buf.endswith(marker):
                return buf, True
    return buf, False


def run(fd, cmd, timeout, answers=()):
    os.write(fd, cmd.encode() + b"\r")
    pre = b""
    for a in answers:                  # each prompt ends in ": "
        got, ok = read_until(fd, b": ", timeout)
        pre += got
        if not ok:
            break
        os.write(fd, a.encode() + b"\r")
    buf, ok = read_until(fd, PROMPT, timeout)
    buf = pre + buf
    text = buf.decode(errors="replace")
    if ok:
        text = text[: -len(PROMPT)]
    lines = text.split("\r\n")
    if lines and lines[0].strip() == cmd.strip():
        lines = lines[1:]              # drop the echo
    return "\n".join(lines).rstrip(), ok


def webpass_from(path):
    """The web password from FILE: a password= line, or else the first line."""
    lines = [l.rstrip("\r\n") for l in open(path)]
    for l in lines:
        if l.startswith("password="):
            return l.split("=", 1)[1]
    return lines[0] if lines else ""


def main():
    port = find_port()
    if len(sys.argv) > 1 and sys.argv[1] == "--port":
        if not port:
            sys.exit("no CMM366A console on USB")
        print(port)
        return
    if not port:
        sys.exit("no CMM366A console on USB")
    hide = []
    cmds = sys.argv[1:]
    if cmds[:1] == ["--wifi-from"] and len(cmds) > 1:
        vals = dict(l.rstrip("\r\n").split("=", 1) for l in open(cmds[1]) if "=" in l)
        hide = [(vals["ssid"], "<ssid>"), (vals["password"], "<key>")]
        cmds = [("wifi", [vals["ssid"], vals["password"]])] + cmds[2:]
    elif cmds[:1] == ["--webpass-from"] and len(cmds) > 1:
        pw = webpass_from(cmds[1])
        if not pw:
            sys.exit("no password in " + cmds[1])
        hide = [(pw, "<webpass>")]
        cmds = [("webpass", [pw, pw])] + cmds[2:]
    elif cmds[:1] == ["--mqtt-from"] and len(cmds) > 1:
        vals = dict(l.rstrip("\r\n").split("=", 1) for l in open(cmds[1]) if "=" in l)
        if not vals.get("host"):
            sys.exit("no host= in " + cmds[1])
        hide = sorted([(vals["host"], "<mqtt>"), (vals.get("user", ""), "<mqtt>"),
                       (vals.get("password", ""), "<mqtt>")], key=lambda h: -len(h[0]))   # longest first
        cmds = [("mqtt", [vals["host"], vals.get("port", ""), vals.get("user", ""), vals.get("password", "")])] + cmds[2:]
    fd = open_raw(port)
    try:
        read_until(fd, b"\x00", 0.2)            # drain
        os.write(fd, b"\r")                      # an empty line gives a prompt
        read_until(fd, PROMPT, 2)
        for item in cmds:
            cmd, answers = item if isinstance(item, tuple) else (item.split("|")[0], item.split("|")[1:])
            slow = cmd.split()[0] in ("scan", "watch", "blink", "pins", "eedump", "eeprom")
            out, ok = run(fd, cmd, 120 if slow else 10, answers)
            for secret, label in hide:
                if secret:
                    out = out.replace(secret, label)
            print(f"> {cmd}")
            if out:
                print(out)
            if not ok and cmd.split()[0] not in ("dfu", "reset"):
                print("(no prompt came back)")
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
