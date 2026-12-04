#!/usr/bin/env python3
"""Talk to the WiFi module (EMC3290, MXCHIP AT) through the bring-up console's bridge.

usage: tools/modat.py [--log FILE] [--baud N] step [step ...]

--baud: the module's UART speed (default 115200; our firmware may have set 460800).

Steps:
  +power            drive PB0 high (module on) and wait 2 s
  +off              drive PB0 low (module off)
  +join             AT+WJAP=<ssid>,<key> from secrets/wifi; waits for the station to come up
  +wait:N           print whatever the module says for N seconds
  +send:ID,RPORT,HEX   AT+CIPSEND=ID,RPORT,<len>.<bytes> (RPORT empty for a client socket)
  +sendp:ID,RPORT,HEX  AT+CIPSEND=ID,RPORT,<len>, then the bytes after a '>' prompt
  AT...             any AT command; waits for OK or ERROR (5 s)

Secrets from secrets/wifi are replaced by <ssid> and <key> in everything printed or logged.
The log (--log) has every byte the module sent, with times, for building test transcripts.
Needs the bring-up firmware on the board.
"""
import os
import re
import sys
import time

import console

HERE = os.path.dirname(os.path.abspath(__file__))
SECRETS = os.path.join(HERE, "..", "secrets", "wifi")
BRIDGE_END = b"\x1d"


def load_secrets():
    try:
        kv = dict(l.split("=", 1) for l in open(SECRETS).read().splitlines() if "=" in l)
        return kv.get("ssid", ""), kv.get("password", "")
    except FileNotFoundError:
        return "", ""


SSID, KEY = load_secrets()


def redact(b):
    for secret, name in ((KEY, b"<key>"), (SSID, b"<ssid>")):
        if secret:
            b = b.replace(secret.encode(), name)
    # MAC addresses (the router's BSSID, the module's own), with or without colons
    b = re.sub(rb"\b[0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5}\b|(?<=[,:])[0-9A-Fa-f]{12}(?=[,\r])", b"<mac>", b)
    return b


class Module:
    def __init__(self, log_path=None, baud=115200):
        port = console.find_port()
        if not port:
            sys.exit("no CMM366A console on USB")
        self.fd = console.open_raw(port)
        self.t0 = time.monotonic()
        self.log = open(log_path, "ab") if log_path else None
        self.bridged = False
        self.baud = baud
        console.read_until(self.fd, b"\x00", 0.2)
        os.write(self.fd, b"\r")
        console.read_until(self.fd, console.PROMPT, 2)

    def console_cmd(self, cmd, timeout=10):
        out, ok = console.run(self.fd, cmd, timeout)
        print(f"> {cmd}\n{out}" if out else f"> {cmd}")
        return out

    def bridge(self):
        if self.bridged:
            return
        os.write(self.fd, f"bridge usart2 {self.baud}\r".encode())
        buf, _ = console.read_until(self.fd, b"Ctrl-] ends\r\n", 3)
        self.bridged = True

    def unbridge(self):
        if not self.bridged:
            return
        os.write(self.fd, BRIDGE_END)
        console.read_until(self.fd, console.PROMPT, 3)
        self.bridged = False

    def read(self, secs, until=None):
        buf = b""
        end = time.monotonic() + secs
        while time.monotonic() < end:
            chunk, _ = console.read_until(self.fd, b"\x00\xff\x00", 0.05)
            if chunk:
                buf += chunk
                if self.log:
                    self.log.write(f"{time.monotonic() - self.t0:.3f} ".encode() + repr(redact(chunk)).encode() + b"\n")
                if until and any(u in buf for u in until):
                    break
        return buf

    def show(self, label, buf):
        print(f"[{time.monotonic() - self.t0:7.2f}] {label}")
        for line in redact(buf).split(b"\r\n"):
            if line:
                print(f"    {line!r}")

    def at(self, cmd, timeout=5.0, until=(b"\r\nOK\r\n", b"\r\nERROR\r\n", b"+OK", b"+ERROR")):
        self.bridge()
        data = cmd if isinstance(cmd, bytes) else cmd.encode()
        os.write(self.fd, data + b"\r")
        buf = self.read(timeout, until)
        self.show(redact(data).decode(errors="replace")[:100], buf)
        return buf


def main():
    args = sys.argv[1:]
    log, baud = None, 115200
    while args[:1] in (["--log"], ["--baud"]) and len(args) > 1:
        if args[0] == "--log":
            log = args[1]
        else:
            baud = int(args[1])
        args = args[2:]
    if not args:
        sys.exit(__doc__)
    m = Module(log, baud)
    try:
        for step in args:
            if step == "+power":
                m.unbridge()
                m.console_cmd("out PB0 1")
                time.sleep(2)
            elif step == "+off":
                m.unbridge()
                m.console_cmd("out PB0 0")
            elif step == "+join":
                if not SSID:
                    sys.exit("secrets/wifi has no ssid")
                m.at(f"AT+WJAP={SSID},{KEY}", timeout=5)
                m.show("waiting for the station", m.read(25, (b"STATION_UP",)))
            elif step.startswith("+wait:"):
                m.bridge()
                m.show(f"{step[6:]} s of output", m.read(float(step[6:])))
            elif step.startswith("+sendp:"):         # length first, wait for a '>' prompt, then raw bytes
                sid, rport, hexdata = step[7:].split(",", 2)
                data = bytes.fromhex(hexdata)
                head = f"AT+CIPSEND={sid}," + (f"{rport}," if rport else "") + f"{len(data)}"
                buf = m.at(head, timeout=2, until=(b">", b"ERROR"))
                if b">" in buf:
                    os.write(m.fd, data)
                    m.show(f"{len(data)} raw bytes sent", m.read(3, (b"OK\r\n", b"ERROR")))
            elif step.startswith("+send:"):
                sid, rport, hexdata = step[6:].split(",", 2)
                data = bytes.fromhex(hexdata)
                head = f"AT+CIPSEND={sid}," + (f"{rport}," if rport else "") + f"{len(data)}."
                m.at(head.encode() + data, timeout=5)
            else:
                m.at(step, timeout=5)
    finally:
        m.unbridge()
        os.close(m.fd)


if __name__ == "__main__":
    main()
