#!/usr/bin/env python3
"""Talk to the board's RS485 port from the Mac through a USB-RS485 adapter.

usage: tools/rs485.py listen [secs] [baud]           print whatever arrives
       tools/rs485.py mark [secs] [baud] [text]      send a marker every 30 ms, print what arrives
       tools/rs485.py read <unit> <fc> <addr> <count> [baud]   one Modbus RTU read (FC 1-4)
       tools/rs485.py serve [secs] [baud] [--writes] answer as Modbus RTU unit 1, test data only;
                                                     --writes: accept FC5/FC6 (logged, not stored)
       tools/rs485.py serve [secs] [baud] --hsc941 [--unit U]   answer like an HSC941 (made-up,
                                                     changing values; reads only), as unit U (1)
       tools/rs485.py --port                         print the device and exit

Finds the adapter by its USB product name (ADAPTER below), so it never opens another device.
Python standard library only.
"""
import os
import select
import sys
import termios
import time

import usbserial

ADAPTER = "USB-RS485"
BAUDS = {9600: termios.B9600, 19200: termios.B19200, 38400: termios.B38400,
         57600: termios.B57600, 115200: termios.B115200}


def find_port():
    return usbserial.find_port(ADAPTER)


def open_port(baud):
    port = find_port()
    if not port:
        sys.exit("no USB-RS485 adapter found")
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = 0
    a[1] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[3] = 0
    a[4] = a[5] = BAUDS[baud]
    a[6][termios.VMIN] = 0
    a[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


def read_some(fd, wait):
    r, _, _ = select.select([fd], [], [], wait)
    if not r:
        return b""
    try:
        return os.read(fd, 4096)
    except BlockingIOError:
        return b""


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return bytes([crc & 0xFF, crc >> 8])


def show(t0, data):
    print(f"{time.monotonic() - t0:7.3f}s {len(data):4d} bytes: {data!r}", flush=True)


def cmd_listen(secs, baud, marker=None):
    fd = open_port(baud)
    t0 = time.monotonic()
    nxt = t0
    sent = 0
    while time.monotonic() - t0 < secs:
        if marker and time.monotonic() >= nxt:
            os.write(fd, marker)
            sent += 1
            nxt += 0.03
        data = read_some(fd, 0.01)
        if marker:
            data = data.replace(marker, b"")       # the adapter may hear its own sends
        if data:
            show(t0, data)
    os.close(fd)
    if marker:
        print(f"sent {sent} markers")


def cmd_read(unit, fc, addr, count, baud):
    fd = open_port(baud)
    req = bytes([unit, fc, addr >> 8, addr & 0xFF, count >> 8, count & 0xFF])
    req += crc16(req)
    os.write(fd, req)
    t0 = time.monotonic()
    buf = b""
    while time.monotonic() - t0 < 1.0:
        buf += read_some(fd, 0.05)
        if buf.startswith(req):
            buf = buf[len(req):]                   # own echo
        if len(buf) >= 5 and crc16(buf[:-2]) == buf[-2:]:
            break
    os.close(fd)
    print(f"request {req.hex(' ')}")
    print(f"reply   {buf.hex(' ') if buf else '(none)'}"
          + ("  CRC ok" if len(buf) >= 5 and crc16(buf[:-2]) == buf[-2:] else ""))


def hsc941_regs(n):
    """Holding registers 0x0000-0x0041 of a made-up HSC941 at standstill-to-running, poll n."""
    r = [0x7FFF] * 0x42                                   # "no data" where nothing is set
    lt = time.localtime()
    vals = {
        0x07: 229 + n % 3, 0x08: 230, 0x09: 231,          # phase voltages, V
        0x0A: 398, 0x0B: 399, 0x0C: 400,                  # line voltages, V
        0x0D: 4998 + n % 5,                               # frequency, 0.01 Hz
        0x0E: 105, 0x0F: 98, 0x10: 101,                   # currents, 0.1 A
        0x11: 78, 0x12: 1234,                             # coolant temperature, its sensor (0.1 ohm)
        0x13: 320, 0x14: 950,                             # oil pressure, kPa; sensor
        0x17: 1500, 0x18: 272, 0x19: 275,                 # engine speed, battery, charger (0.1 V)
        0x1A: lt.tm_year, 0x1B: lt.tm_mon, 0x1C: lt.tm_mday, 0x1D: (lt.tm_wday + 1) % 7,
        0x1E: lt.tm_hour, 0x1F: lt.tm_min, 0x20: lt.tm_sec,
        0x22: 3, 0x23: 0, 0x24: 1, 0x25: 0,               # statuses and delays
        0x2A: 0, 0x2B: 1234, 0x2C: 56, 0x2D: n % 60,      # total hours (high word first), minutes, seconds
        0x2E: 0, 0x2F: 321, 0x30: 0, 0x31: 45678,         # starts, energy (32-bit, high word first)
        0x32: 105, 0x33: 100,                             # software, hardware version
        0x34: 0, 0x35: 120, 0x36: (-120) & 0xFFFF,       # phase angles (signed)
        0x37: 240, 0x38: 225, 0x39: 232, 0x3A: 697,       # active power, 0.1 kW
        0x3B: 120, 0x3C: 710, 0x3D: 9, 0x3E: 35,         # reactive, apparent, power factor (1 decimal: 0.9), load %
        0x3F: 2024, 0x40: 6, 0x41: 18,                    # release date
    }
    for a, v in vals.items():
        r[a] = v & 0xFFFF
    return r


def cmd_serve(secs, baud, writes=False, hsc941=False, unit=1):
    """A tiny Modbus RTU slave (unit 1) with made-up values: coil i = i & 1, register i = i.
    With writes, FC5 and FC6 are answered with the usual echo and logged (nothing is stored).
    With hsc941, it answers FC1 and FC3 like an HSC941 (values change each poll; coil 0, the
    common alarm, toggles every 10th) and refuses every other function: no writes at all."""
    if hsc941 and writes:
        sys.exit("--hsc941 answers reads only")
    polls = 0
    fd = open_port(baud)
    t0 = time.monotonic()
    buf = b""
    last = t0
    while time.monotonic() - t0 < secs:
        data = read_some(fd, 0.005)
        if data:
            buf += data
            last = time.monotonic()
        if len(buf) < 8:
            if buf and time.monotonic() - last > 0.1:     # the adapter batches bytes up to 16 ms apart
                show(t0, b"partial frame " + buf)
                buf = b""
            continue
        frame, buf = buf[:8], buf[8:]                     # read requests are exactly 8 bytes
        if frame[0] != unit or crc16(frame[:-2]) != frame[-2:]:
            show(t0, b"bad frame " + frame)
            buf = b""
            continue
        fc = frame[1]
        addr, count = int.from_bytes(frame[2:4], "big"), int.from_bytes(frame[4:6], "big")
        if hsc941 and fc == 1 and addr + count <= 88:
            polls += 1
            bits = [1 if i == 0 and polls // 10 % 2 else 0 for i in range(addr, addr + count)]
            payload = bytearray((count + 7) // 8)
            for i, b in enumerate(bits):
                payload[i // 8] |= b << (i % 8)
            reply = bytes([unit, 1, len(payload)]) + payload
        elif hsc941 and fc == 3 and addr + count <= 0x42:
            regs = hsc941_regs(polls)
            reply = bytes([unit, 3, 2 * count]) + b"".join(regs[a].to_bytes(2, "big") for a in range(addr, addr + count))
        elif hsc941:
            reply = bytes([unit, fc | 0x80, 1 if fc not in (1, 3) else 2])   # 01 illegal function, 02 address
        elif fc in (1, 2):
            bits = [(addr + i) & 1 for i in range(count)]
            payload = bytearray((count + 7) // 8)
            for i, b in enumerate(bits):
                payload[i // 8] |= b << (i % 8)
            reply = bytes([1, fc, len(payload)]) + payload
        elif fc in (3, 4):
            reply = bytes([1, fc, 2 * count]) + b"".join((addr + i).to_bytes(2, "big") for i in range(count))
        elif writes and fc in (5, 6):
            reply = frame[:6]                         # the normal reply echoes the request
            show(t0, f"WRITE fc{fc} addr {addr} value 0x{count:04x}".encode())
        else:
            reply = bytes([1, fc | 0x80, 1])          # illegal function: this test slave takes no writes
        reply += crc16(reply)
        os.write(fd, reply)
        show(t0, f"fc{fc} addr {addr} count {count} -> {len(reply)} bytes".encode())
    os.close(fd)


def main():
    a = sys.argv[1:]
    if not a or a[0] in ("-h", "--help"):
        print(__doc__)
        return
    if a[0] == "--port":
        p = find_port()
        print(p or "no USB-RS485 adapter found")
        return
    if a[0] == "listen":
        cmd_listen(float(a[1]) if len(a) > 1 else 10, int(a[2]) if len(a) > 2 else 9600)
    elif a[0] == "mark":
        text = (a[3] if len(a) > 3 else "PC485") + "\r\n"
        cmd_listen(float(a[1]) if len(a) > 1 else 10, int(a[2]) if len(a) > 2 else 9600, text.encode())
    elif a[0] == "read":
        if len(a) < 5:
            sys.exit(__doc__)
        fc = int(a[2], 0)
        if fc not in (1, 2, 3, 4):            # anything else may write (FC5 coil 0 ON is Start on an HSC941)
            sys.exit("read takes function codes 1 to 4 only")
        cmd_read(int(a[1], 0), fc, int(a[3], 0), int(a[4], 0), int(a[5]) if len(a) > 5 else 9600)
    elif a[0] == "serve":
        w, h = "--writes" in a, "--hsc941" in a
        u = 1
        if "--unit" in a:
            i = a.index("--unit")
            u = int(a[i + 1])
            a = a[:i] + a[i + 2:]
        a = [x for x in a if x not in ("--writes", "--hsc941")]
        cmd_serve(float(a[1]) if len(a) > 1 else 30, int(a[2]) if len(a) > 2 else 9600, w, h, u)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
