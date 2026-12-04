#!/usr/bin/env python3
"""A small Modbus TCP client for testing the gateway.

usage: tools/mbtcp.py [--host H] [--port P] read <unit> <fc 1-4> <addr> <count>
       tools/mbtcp.py [--host H] [--port P] write <unit> <addr> <value>     FC6, one register
       tools/mbtcp.py [--host H] [--port P] coil <unit> <addr> <0|1>        FC5, one coil
       tools/mbtcp.py [--host H] [--port P] clients <n>      n connections at once, one read each
       tools/mbtcp.py [--host H] [--port P] garbage          send junk; the gateway should close

The host comes from --host or the CMM_HOST environment variable; nothing is built in.
write and coil change a controller's state: point them only at a test controller.
Python standard library only.
"""
import os
import socket
import struct
import sys
import threading

EXC = {1: "illegal function", 2: "illegal data address", 3: "illegal data value", 4: "device failure",
       6: "busy", 0x0A: "gateway path unavailable", 0x0B: "target did not respond"}


def recv_frame(s):
    head = b""
    while len(head) < 7:
        got = s.recv(7 - len(head))
        if not got:
            return None
        head += got
    tid, proto, length, unit = struct.unpack(">HHHB", head)
    body = b""
    while len(body) < length - 1:
        got = s.recv(length - 1 - len(body))
        if not got:
            return None
        body += got
    return tid, unit, body


def describe(body):
    fc = body[0]
    if fc & 0x80:
        code = body[1]
        return f"exception {code:02X} ({EXC.get(code, 'unknown')}) for fc{fc & 0x7F}"
    if fc in (1, 2):
        bits = []
        for byte in body[2:2 + body[1]]:
            bits += [(byte >> i) & 1 for i in range(8)]
        return f"fc{fc}: bits " + "".join(map(str, bits))
    if fc in (3, 4):
        regs = struct.unpack(f">{body[1] // 2}H", body[2:2 + body[1]])
        return f"fc{fc}: " + " ".join(str(r) for r in regs)
    if fc in (5, 6):
        addr, value = struct.unpack(">HH", body[1:5])
        return f"fc{fc}: wrote addr {addr} value 0x{value:04X}"
    return f"fc{fc}: " + body[1:].hex()


def request(host, port, unit, pdu, tid=1, timeout=5.0):
    with socket.create_connection((host, port), timeout=timeout) as s:
        s.sendall(struct.pack(">HHHB", tid, 0, len(pdu) + 1, unit) + pdu)
        r = recv_frame(s)
    if r is None:
        return "connection closed, no reply"
    if r[0] != tid:
        return f"reply for transaction {r[0]}, expected {tid}"
    return describe(r[2])


def main():
    a = sys.argv[1:]
    host, port = os.environ.get("CMM_HOST"), 502
    while a and a[0].startswith("--"):
        if a[0] == "--host":
            host, a = a[1], a[2:]
        elif a[0] == "--port":
            port, a = int(a[1]), a[2:]
        else:
            sys.exit(__doc__)
    if not a or not host:
        sys.exit(__doc__ if not a else "no host: give --host or set CMM_HOST")
    cmd, n = a[0], [int(x, 0) for x in a[1:]]
    if cmd == "read" and len(n) == 4:
        if n[1] not in (1, 2, 3, 4):          # anything else may write (FC5 coil 0 ON is Start on an HSC941)
            sys.exit("read takes function codes 1 to 4 only; write and coil are the writes")
        print(request(host, port, n[0], struct.pack(">BHH", n[1], n[2], n[3])))
    elif cmd == "write" and len(n) == 3:
        print(request(host, port, n[0], struct.pack(">BHH", 6, n[1], n[2])))
    elif cmd == "coil" and len(n) == 3:
        print(request(host, port, n[0], struct.pack(">BHH", 5, n[1], 0xFF00 if n[2] else 0)))
    elif cmd == "clients" and len(n) == 1:
        results = [None] * n[0]
        socks = []
        for i in range(n[0]):                      # all connected before any request goes
            try:
                socks.append(socket.create_connection((host, port), timeout=5.0))
            except OSError as e:
                socks.append(None)
                results[i] = f"connect failed: {e}"

        def one(i):
            s = socks[i]
            if s is None:
                return
            try:
                s.sendall(struct.pack(">HHHB", i + 1, 0, 6, 1) + struct.pack(">BHH", 3, i, 2))
                r = recv_frame(s)
                results[i] = "closed, no reply" if r is None else describe(r[2])
            except OSError as e:
                results[i] = f"error: {e}"
            finally:
                s.close()
        threads = [threading.Thread(target=one, args=(i,)) for i in range(n[0])]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        for i, r in enumerate(results):
            print(f"client {i + 1}: {r}")
        answered = sum(1 for r in results if r and r.startswith("fc"))
        print(f"{answered} of {n[0]} answered")
    elif cmd == "garbage" and not n:
        with socket.create_connection((host, port), timeout=5.0) as s:
            s.sendall(bytes([0x01, 0x02, 0x03, 0x04]) + b"\xff" * 12)
            try:
                got = s.recv(64)
                print("closed by the gateway" if not got else f"got {got.hex()}")
            except socket.timeout:
                print("still open after 5 s")
            except ConnectionResetError:
                print("reset by the gateway")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
