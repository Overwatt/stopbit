"""tools/mkinstaller.py: the payload layout the stub reads, and the limits."""
import os, struct, sys, zlib
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import mkinstaller, mkstock

stub = bytes(range(200))
inst = bytes([1]) * 1001          # not a multiple of 4
app = bytes([2]) * 4096
loader = bytes([3]) * 77

p = mkinstaller.payload(stub, inst, app, loader)
assert p[:200] == stub and p[200:0x1000] == b"\xff" * (0x1000 - 200)
assert p[0x1000:0x1004] == b"NSTB"
t = struct.unpack("<6II", p[0x1004:0x1020])
(io, isz, ao, asz, lo, lsz), crc = t[:6], t[6]
assert (isz, asz, lsz) == (1001, 4096, 77)
assert io == 0x1040 and io % 4 == 0 and ao % 4 == 0 and lo % 4 == 0
assert ao == io + 1004 and lo == ao + 4096
assert p[io:io + isz] == inst and p[ao:ao + asz] == app and p[lo:lo + lsz] == loader
assert crc == zlib.crc32(inst + app + loader)
assert len(p) == lo + 80 and len(p) % 4 == 0

for bad in ((bytes(0x1001), inst, app, loader), (stub, bytes(0x20001), app, loader),
            (stub, inst, bytes(0x60001), loader), (stub, inst, app, bytes(0x20001))):
    try:
        mkinstaller.payload(*bad); raise SystemExit("accepted a piece over its limit")
    except ValueError:
        pass
mkinstaller.payload(stub, inst, bytes(0x60000), bytes(0x20000 - 32))
try:
    mkinstaller.payload(stub, inst, app, bytes(0x20000 - 31)); raise SystemExit("loader over limit")
except ValueError:
    pass
try:
    mkinstaller.payload(stub, inst, app, loader, limit=0x1100); raise SystemExit("payload over MAX accepted")
except ValueError:
    pass

f = mkinstaller.image(stub, inst, app, loader)
n = len(p)
assert f[4096:] == p and f[:4096] == mkstock.header(p)
assert b'"len":%d,' % n in f[:100] and b'"crc":%d,' % (sum(p) & 0xFFFF) in f[:100]
print("ok")
