#!/usr/bin/env python3
"""The encryption the USR-N540/N580 stock web page expects on an uploaded firmware file.
    tools/usrcrypt.py KEYFILE IN OUT       IN is the plain stock-format image, OUT the file to upload

The stock /upload handler ignores the first 4 bytes of the file and decrypts the rest as one
continuous stream with an autokey stream cipher (the key buffer follows the plaintext, so one
wrong byte garbles everything after it). A plain image uploaded as it is
decrypts to garbage and is refused.

The 16-byte key is a constant inside the stock firmware (the same on the N540 and the N580).
It is NOT in this repository: KEYFILE holds it as 32 hex characters (whitespace ignored).
Releases are built with it from a repository secret.

The cipher: the key buffer (16 bytes) is read as eight big-endian 16-bit words and mixed with a
linear congruential generator (multiplier 0x015A4E35, increment 1) into a 32-bit accumulator.
Per byte: the keystream byte is ((acc >> 8) ^ acc) & 0xFF, out = keystream ^ in, and then every
byte of the key buffer is XORed with the plaintext byte (so the state follows the plaintext
whichever direction is run). The mixer's two running words persist from byte to byte."""
import re, sys

M32 = 0xFFFFFFFF
LOW, HIGH = 0x4E35, 0x015A      # the LCG multiplier 0x015A4E35 as two halves

class Cipher:
    def __init__(self, key):
        if len(key) != 16:
            raise ValueError("the key is 16 bytes, not %d" % len(key))
        self.kb = bytearray(key)
        self.prev = 0
        self.run = 0

    def _keystream(self):
        acc = 0
        w = 0
        for i in range(8):
            t = ((self.kb[2 * i] << 8) | self.kb[2 * i + 1]) ^ w
            r = (self.run + i) & M32
            if r:
                r = (r * LOW) & M32
            old = self.prev
            self.prev = (t * HIGH) & M32
            self.run = (r + self.prev + old) & M32
            w = (t * LOW + 1) & M32
            acc ^= w ^ self.run
        return ((acc >> 8) ^ acc) & 0xFF

    def _feed(self, plain_byte):
        self.kb = bytearray(b ^ plain_byte for b in self.kb)

    def encrypt(self, data):
        out = bytearray()
        for p in data:
            out.append(self._keystream() ^ p)
            self._feed(p)
        return bytes(out)

    def decrypt(self, data):
        out = bytearray()
        for c in data:
            p = self._keystream() ^ c
            out.append(p)
            self._feed(p)
        return bytes(out)

def encrypt(plain, key):
    return Cipher(key).encrypt(plain)

def decrypt(data, key):
    return Cipher(key).decrypt(data)

def pack(plain, key):
    """The file the stock page takes: 4 ignored bytes, then the encrypted image."""
    return b"\0\0\0\0" + encrypt(plain, key)

def unpack(data, key):
    if len(data) < 4:
        raise ValueError("shorter than the 4 ignored bytes")
    return decrypt(data[4:], key)

def read_key(text):
    t = "".join(text.split())
    if not re.fullmatch(r"[0-9a-fA-F]{32}", t):
        raise ValueError("the key file must hold exactly 32 hex characters")
    return bytes.fromhex(t)

def main(argv):
    if len(argv) != 4:
        print(__doc__.split("\n")[1].strip(), file=sys.stderr)
        return 2
    try:
        key = read_key(open(argv[1]).read())
        data = open(argv[2], "rb").read()
    except (OSError, ValueError) as e:
        print("usrcrypt: %s" % e, file=sys.stderr)
        return 1
    with open(argv[3], "wb") as f:
        f.write(pack(data, key))
    return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
