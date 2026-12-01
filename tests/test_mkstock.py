"""The stock firmware header (tools/mkstock.py) against the stock images' own headers.
The images are private (dumps/); without them only the arithmetic is checked."""
import os, subprocess, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import mkstock

def check_arith():
    p = bytes([1, 2, 3, 250])
    h = mkstock.header(p)
    assert len(h) == 4096 and h.rstrip(b"\0") == b'{"len":4,"crc":256,"offset":4096,"flag":"ST-7","spareoffset":8192,"backup":0,"Image_Addr":"0x90000000"}'
    assert mkstock.header(bytes(4096 * 3 - 4096))[:40].startswith(b'{"len":8192,')
    try:
        mkstock.header(bytes(0x163001)); raise SystemExit("too big accepted")
    except ValueError:
        pass

def check_dump(path):
    d = open(path, "rb").read()
    n = int(d[7:d.index(b",")])           # {"len":N,...: digits start at 7
    assert mkstock.header(d[4096:4096 + n]) == d[:4096], path

check_arith()
seen = 0
for p in ("dumps/n580/extflash0.bin", "dumps/extflash0.bin"):
    if os.path.exists(p):
        check_dump(p); seen += 1
print("ok (%d stock images)" % seen)
