"""tools/usrcrypt.py, the stock web page's update encryption. Only a dummy key is used here.

The known-answer vector was made with an emulation of the stock firmware's own seed and
per-byte routines (run unprivately, outside this repo): the dummy key was written into the
emulated RAM buffer the seed routine reads its key from, the plaintext was encrypted byte by
byte with those routines, and the stock stream routine decrypted it back to the plaintext."""
import os, random, subprocess, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import usrcrypt

KEY = bytes(range(16))
PLAIN = b'{"len":4,"crc":256,"offset":4096,"flag":"ST-7","spareoffset":8192,"backup":0,"Image_Addr":"0x90000000"}'[:64]
CIPHER = bytes.fromhex(
    "5fc8268936ac44a1ca5cfa8917d99494bc14a035a6ffa476c85a6d730ea4dbff"
    "be61b87d032c1cc1255e6145a814c0dce3407a623b00823e9aa2c8c73cd642f4")

def check_vector():
    assert usrcrypt.encrypt(PLAIN, KEY) == CIPHER
    assert usrcrypt.decrypt(CIPHER, KEY) == PLAIN
    assert usrcrypt.pack(PLAIN, KEY) == b"\0\0\0\0" + CIPHER
    assert usrcrypt.unpack(b"\0\0\0\0" + CIPHER, KEY) == PLAIN

def check_roundtrip():
    r = random.Random(7)
    for n in (0, 1, 15, 16, 17, 1000, 20000):
        d = bytes(r.randrange(256) for _ in range(n))
        assert usrcrypt.decrypt(usrcrypt.encrypt(d, KEY), KEY) == d
        assert usrcrypt.unpack(usrcrypt.pack(d, KEY), KEY) == d
    assert usrcrypt.encrypt(d, KEY) != d

def check_chunks():
    r = random.Random(8)
    d = bytes(r.randrange(256) for _ in range(5000))
    c = usrcrypt.encrypt(d, KEY)
    o = usrcrypt.Cipher(KEY)
    out = b""; i = 0
    while i < len(c):
        n = r.randrange(1, 300)
        out += o.decrypt(c[i:i + n]); i += n
    assert out == d
    e = usrcrypt.Cipher(KEY); out = b""; i = 0
    while i < len(d):
        n = r.randrange(1, 300)
        out += e.encrypt(d[i:i + n]); i += n
    assert out == c

def check_keys():
    for bad in (b"", bytes(15), bytes(17)):
        try:
            usrcrypt.encrypt(b"x", bad); raise SystemExit("bad key accepted")
        except ValueError:
            pass
    assert usrcrypt.read_key("00 01 02 03 04 05 06 07\n08090a0b0c0d0e0f\n") == KEY
    for bad in ("", "00" * 15, "00" * 17, "zz" * 16, "0x" + "00" * 15):
        try:
            usrcrypt.read_key(bad); raise SystemExit("bad key text accepted")
        except ValueError:
            pass

def check_cli():
    with tempfile.TemporaryDirectory() as t:
        k, i, o, bad = (os.path.join(t, x) for x in ("k", "i", "o", "bad"))
        open(k, "w").write(KEY.hex() + "\n"); open(i, "wb").write(PLAIN)
        open(bad, "w").write("1234\n")
        tool = os.path.join(os.path.dirname(__file__), "..", "tools", "usrcrypt.py")
        subprocess.run([sys.executable, "-I", tool, k, i, o], check=True)
        assert open(o, "rb").read() == b"\0\0\0\0" + CIPHER
        p = subprocess.run([sys.executable, "-I", tool, bad, i, o + "2"], capture_output=True)
        assert p.returncode != 0 and not os.path.exists(o + "2")

check_vector(); check_roundtrip(); check_chunks(); check_keys(); check_cli()
print("ok")
