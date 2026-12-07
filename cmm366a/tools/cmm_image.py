#!/usr/bin/env python3
"""The CMM366A's update and factory files (docs/superpowers/specs/2026-12-07-cmm366a-loader-design.md).

usage: tools/cmm_image.py LOADER.bin SLOT_A.bin SLOT_B.bin OUTDIR
  OUTDIR/cmm366a-update.bin   slot A's image, then slot B's: what tools/update.py and the Manager
                              send from (the half for the slot being written)
  OUTDIR/cmm366a-factory.bin  for USB DFU at 0x08000000: the loader, slot A's record (sequence 1,
                              confirmed), a blank sector for slot B's record, then slot A's image
Each image's identity block (magic, link address, end, version) and size are checked first."""
import hashlib, struct, sys

FW_ID = 0x2A0
LOADER_ADDR, SLOT_A, SLOT_B = 0x08000000, 0x0800C000, 0x08040000
SECTOR = 16 * 1024                         # sectors 0 to 3: the loader, and the two records
LOADER_MAX, IMAGE_MAX = 16 * 1024, 208 * 1024
CONFIRMED = 140                            # the confirmed word's offset in a record's sector


def identity(img):
    magic = img[FW_ID:FW_ID + 4]
    link, = struct.unpack_from("<I", img, FW_ID + 4)
    version = img[FW_ID + 8:FW_ID + 32].split(b"\0")[0].decode("ascii", "replace")
    end, = struct.unpack_from("<I", img, FW_ID + 32)
    return magic, link, version, end


def check(img, magic, link, limit, name):
    """img's version, or SystemExit naming what is wrong with it."""
    if len(img) < FW_ID + 36:
        raise SystemExit(f"{name}: too short for an identity block")
    m, l, v, e = identity(img)
    if m != magic or l != link:
        raise SystemExit(f"{name}: not a {magic.decode()} image linked for {link:#x}")
    if e - l != len(img):
        raise SystemExit(f"{name}: its identity block says {e - l} bytes, the file has {len(img)}")
    if len(img) > limit:
        raise SystemExit(f"{name}: {len(img)} bytes, more than {limit}")
    if not 1 <= len(v) <= 23 or not all(c.isascii() and (c.isalnum() or c in "._+-") for c in v):
        raise SystemExit(f"{name}: bad version {v!r}")
    return v


def record(img, seq, confirmed):
    """A slot record (slots.h's slot_rec_t, then its flags) for img, padded to its 16 KB sector."""
    version = identity(img)[2].encode()
    r = b"CMSL" + struct.pack("<II", seq, len(img)) + hashlib.sha256(img).digest() + version.ljust(24, b"\0")
    r = r.ljust(SECTOR, b"\xff")
    if confirmed:
        r = r[:CONFIRMED] + b"\0\0\0\0" + r[CONFIRMED + 4:]
    return r


def make(loader, a, b):
    """(the update file, the factory file)."""
    va = check(a, b"CMAP", SLOT_A, IMAGE_MAX, "slot A image")
    vb = check(b, b"CMAP", SLOT_B, IMAGE_MAX, "slot B image")
    check(loader, b"CMLD", LOADER_ADDR, LOADER_MAX, "loader")
    if va != vb:
        raise SystemExit(f"the two images differ in version ({va}, {vb})")
    factory = loader.ljust(SECTOR, b"\xff") + record(a, 1, True) + b"\xff" * SECTOR + a
    return a + b, factory


def main(argv):
    if len(argv) != 5:
        raise SystemExit(__doc__)
    loader, a, b = (open(p, "rb").read() for p in argv[1:4])
    update, factory = make(loader, a, b)
    with open(f"{argv[4]}/cmm366a-update.bin", "wb") as f:
        f.write(update)
    with open(f"{argv[4]}/cmm366a-factory.bin", "wb") as f:
        f.write(factory)


if __name__ == "__main__":
    main(sys.argv)
