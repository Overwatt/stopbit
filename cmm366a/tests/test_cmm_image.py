#!/usr/bin/env python3
"""tools/cmm_image.py: the update and factory files. Prints 'ok' on success.
With --factory PATH, writes a factory file made from made-up images instead, for
tests/test_slots.c to read back."""
import hashlib, os, struct, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import cmm_image as ci  # noqa: E402


def fake(link, magic=b"CMAP", version=b"test-1", size=4096):
    img = bytearray(b"\x5a" * size)
    img[ci.FW_ID:ci.FW_ID + 4] = magic
    struct.pack_into("<I", img, ci.FW_ID + 4, link)
    img[ci.FW_ID + 8:ci.FW_ID + 32] = version.ljust(24, b"\0")
    struct.pack_into("<I", img, ci.FW_ID + 32, link + size)
    return bytes(img)


LOADER = fake(ci.LOADER_ADDR, b"CMLD", size=2048)
A, B = fake(ci.SLOT_A), fake(ci.SLOT_B, size=4100)


class T(unittest.TestCase):
    def test_update(self):
        self.assertEqual(ci.make(LOADER, A, B)[0], A + B)

    def test_factory(self):
        f = ci.make(LOADER, A, B)[1]
        self.assertEqual(len(f), 3 * ci.SECTOR + len(A))
        self.assertEqual(f[:len(LOADER)], LOADER)
        self.assertEqual(f[len(LOADER):ci.SECTOR], b"\xff" * (ci.SECTOR - len(LOADER)))
        rec = f[ci.SECTOR:2 * ci.SECTOR]
        self.assertEqual(struct.unpack_from("<4sII", rec), (b"CMSL", 1, len(A)))
        self.assertEqual(rec[12:44], hashlib.sha256(A).digest())
        self.assertEqual(rec[44:68], b"test-1".ljust(24, b"\0"))
        self.assertEqual(rec[68:140], b"\xff" * 72)                  # padding, then no attempts
        self.assertEqual(rec[140:144], b"\0" * 4)                    # confirmed
        self.assertEqual(rec[144:], b"\xff" * (ci.SECTOR - 144))     # not dropped; the rest blank
        self.assertEqual(f[2 * ci.SECTOR:3 * ci.SECTOR], b"\xff" * ci.SECTOR)   # slot B: no record
        self.assertEqual(f[3 * ci.SECTOR:], A)

    def test_refusals(self):
        for loader, a, b, why in [
            (LOADER, fake(ci.SLOT_B), B, "slot A image: not a CMAP image linked for 0x800c000"),
            (LOADER, A, fake(ci.SLOT_B, b"CMLD"), "slot B image: not a CMAP image linked for 0x8040000"),
            (fake(ci.LOADER_ADDR), A, B, "loader: not a CMLD image linked for 0x8000000"),
            (LOADER, A[:-4], B, "slot A image: its identity block says 4096 bytes, the file has 4092"),
            (LOADER, fake(ci.SLOT_A, size=ci.IMAGE_MAX + 4), B,
             f"slot A image: {ci.IMAGE_MAX + 4} bytes, more than {ci.IMAGE_MAX}"),
            (fake(ci.LOADER_ADDR, b"CMLD", size=ci.LOADER_MAX + 4), A, B,
             f"loader: {ci.LOADER_MAX + 4} bytes, more than {ci.LOADER_MAX}"),
            (LOADER, A, fake(ci.SLOT_B, version=b"test-2"), "the two images differ in version (test-1, test-2)"),
            (LOADER, fake(ci.SLOT_A, version=b'bad"v'), B, "slot A image: bad version 'bad\"v'"),
            (LOADER, A[:600], B, "slot A image: too short for an identity block"),
        ]:
            with self.assertRaises(SystemExit) as c:
                ci.make(loader, a, b)
            self.assertEqual(str(c.exception.code), why)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--factory":
        with open(sys.argv[2], "wb") as f:
            f.write(ci.make(LOADER, A, B)[1])
        sys.exit(0)
    r = unittest.main(exit=False, verbosity=0).result
    if r.wasSuccessful():
        print("ok")
    sys.exit(0 if r.wasSuccessful() else 1)
