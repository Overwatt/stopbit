#!/usr/bin/env python3
"""Wrap a payload in the USR stock firmware header, as the N540/N580's stock web page and
boot code expect: a JSON text header zero-padded to 4096 bytes, then the payload.
    tools/mkstock.py PAYLOAD OUT"""
import sys

OFFSET = 4096
MAX = 0x164000 - OFFSET          # the SPI chip's staging area holds header + payload

def header(payload: bytes) -> bytes:
    n = len(payload)
    if not 0 < n <= MAX:
        raise ValueError("payload of %d bytes: the stock updater takes 1 to %d" % (n, MAX))
    spare = (OFFSET + n + 4095) // 4096 * 4096
    j = ('{"len":%d,"crc":%d,"offset":%d,"flag":"ST-7","spareoffset":%d,"backup":0,'
         '"Image_Addr":"0x90000000"}' % (n, sum(payload) & 0xFFFF, OFFSET, spare)).encode()
    return j + bytes(OFFSET - len(j))

if __name__ == "__main__":
    data = open(sys.argv[1], "rb").read()
    open(sys.argv[2], "wb").write(header(data) + data)
