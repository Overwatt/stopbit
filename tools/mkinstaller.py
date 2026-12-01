#!/usr/bin/env python3
"""Pack the N580 installer file: the stub, the install program, the application and the loader,
behind the stock firmware header (tools/mkstock.py). The stock boot code starts the payload in
place at 0x90001000 + payload offset.
    tools/mkinstaller.py STUB INSTALL APP LOADER OUT

Payload: 0x0000 stub (padded with 0xFF to 0x1000); 0x1000 table: "NSTB", {offset, size} for the
install program, the app and the loader (offsets from the payload start), CRC-32 of the three
pieces' bytes in that order (zlib's), 32 bytes in all; 0x1040 the pieces, each 4-byte aligned. All little-endian."""
import struct, sys, zlib, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkstock

STUB_MAX = 0x1000
INSTALL_MAX = 0x20000
APP_MAX = 0x60000
LOADER_MAX = 0x20000 - 32       # the install program's self_flash pads its write past the loader's end: leave 32 bytes of RAM
FIRST = 0x1040

def payload(stub, install, app, loader, limit=mkstock.MAX):
    for name, d, mx in (("stub", stub, STUB_MAX), ("install program", install, INSTALL_MAX),
                        ("app", app, APP_MAX), ("loader", loader, LOADER_MAX)):
        if not 0 < len(d) <= mx:
            raise ValueError("%s is %d bytes: 1 to %d allowed" % (name, len(d), mx))
    out = bytearray(stub + b"\xff" * (STUB_MAX - len(stub)))
    out += bytes(FIRST - STUB_MAX)
    table = []
    for d in (install, app, loader):
        table += [len(out), len(d)]
        out += d + b"\xff" * (-len(d) % 4)
    crc = zlib.crc32(install + app + loader)
    out[STUB_MAX:STUB_MAX + 32] = b"NSTB" + struct.pack("<6I", *table) + struct.pack("<I", crc)
    if len(out) > limit:
        raise ValueError("payload of %d bytes: over %d" % (len(out), limit))
    return bytes(out)

def image(stub, install, app, loader, limit=mkstock.MAX):
    p = payload(stub, install, app, loader, limit)
    return mkstock.header(p) + p

if __name__ == "__main__":
    if len(sys.argv) != 6:
        sys.exit(__doc__)
    parts = [open(a, "rb").read() for a in sys.argv[1:5]]
    try:
        data = image(*parts)
    except ValueError as e:
        sys.exit("mkinstaller: %s" % e)
    open(sys.argv[5], "wb").write(data)
    print("%s: %d bytes" % (sys.argv[5], len(data)))
