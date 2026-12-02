"""tools/restorerun.py: the backups are checked, the order is safe, a dry run writes nothing."""
import hashlib, os, re, sys, tempfile, zlib
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import restorerun as rr

E0, E1, INT = bytes([1]) * rr.EXT_SIZE, bytes([2]) * rr.EXT_SIZE, bytes([3]) * rr.INT_SIZE


def dumps(d, files, sums=None):
    for n, b in files.items():
        with open(os.path.join(d, n), "wb") as f:
            f.write(b)
    with open(os.path.join(d, "SHA256SUMS"), "w") as f:
        for n, b in (sums or files).items():
            f.write(f"{hashlib.sha256(b).hexdigest()}  {n}\n")


good = {"extflash0.bin": E0, "extflash1.bin": E1, "internal_bootloader.bin": INT}
with tempfile.TemporaryDirectory() as d:
    dumps(d, good)
    imgs = rr.check_dumps(d)
    assert imgs == {0: E0, 1: E1, 2: INT}
    # a byte changed since the checksums were taken, a file missing from them, a wrong size
    for files, sums, why in (({**good, "extflash1.bin": E1[:-1] + b"\0"}, good, "extflash1.bin"),
                             (good, {k: v for k, v in good.items() if k != "extflash0.bin"}, "extflash0.bin"),
                             ({**good, "internal_bootloader.bin": INT[:-4]}, None, "internal_bootloader.bin")):
        dumps(d, files, sums)
        try:
            rr.check_dumps(d); raise SystemExit(f"accepted bad dumps ({why})")
        except ValueError as e:
            assert why in str(e), e

# The order: the settings chip, then the program chip, then the internal flash, last and once.
for real in (False, True):
    s = rr.steps({0: E0, 1: E1, 2: INT}, real)
    assert [x.dev for x in s] == [1] * 8 + [0] * 8 + [2]
    assert [x.addr for x in s[:8]] == [i * rr.CHUNK for i in range(8)] == [x.addr for x in s[8:16]]
    assert all(len(x.data) == rr.CHUNK for x in s[:16]) and s[16].data == INT
    assert all(x.crc == zlib.crc32(x.data) for x in s)
    if real:
        assert [x.cmd for x in s] == [rr.RC_WRITE] * 16 + [rr.RC_INTERNAL]
    else:
        assert all(x.cmd == rr.RC_COMPARE for x in s)          # a dry run writes nothing

# The script: every step but the last is checked before the next one starts; a dry run never
# sends the internal-flash command.
for real in (False, True):
    s = rr.steps({0: E0, 1: E1, 2: INT}, real)
    t = rr.script(s, 8268, 0x20020000, 0x24060299)
    calls = re.findall(r"^\s*if \{!\[step (\d+) (\S+) (\d+) (\d+) (0x[0-9a-f]+) (\d+) (0x[0-9a-f]+)\]\} return$", t, re.M)
    assert [int(c[0]) for c in calls] == list(range(1, 18)), calls
    assert [int(c[2]) for c in calls] == [x.cmd for x in s]
    assert ("3" in [c[2] for c in calls]) == real
    assert "mww 0x3001FF00 0x52545352" in t and "reg pc 0x24060299" in t and "reg msp 0x20020000" in t
    assert t.rstrip().endswith("resume\nrun\nshutdown")
# Over the network each step is a signed POST whose path carries the numbers, in the form the
# firmware's restore_parse() accepts (tests/test_restore.c): /restore/<cmd>/<dev>/<addr hex>/<crc, 8 hex>.
s = rr.steps({0: E0, 1: E1, 2: INT}, True)
paths = [rr.net_path(x) for x in s]
assert all(re.fullmatch(r"/restore/[123]/[012]/[0-9a-f]{1,8}/[0-9a-f]{8}", p) for p in paths), paths
assert paths[1] == f"/restore/2/1/40000/{zlib.crc32(E1[rr.CHUNK:2 * rr.CHUNK]):08x}"
assert paths[-1] == f"/restore/3/2/0/{zlib.crc32(INT):08x}"
print("ok")
