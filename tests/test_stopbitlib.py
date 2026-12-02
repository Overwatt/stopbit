#!/usr/bin/env python3
"""stopbitlib: known answers, batching, image identity. Prints 'ok' on success."""
import os, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import stopbitlib as sb

KEY = bytes.fromhex("8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195")

class T(unittest.TestCase):
    def test_derive(self):
        self.assertEqual(sb.derive("correct horse", bytes.fromhex("00112233445566778899aabbccddeeff")), KEY)
    def test_sign(self):
        h = sb.sign_headers(KEY, "0123abcd", "POST", "/api/config", b"port1.baud=9600")
        self.assertEqual(h["X-Body-SHA256"], "13314c3f52d054b7c2c2a927dc2d196bab78f6ecf8967a5e84fa5cf450b21161")
        self.assertEqual(h["X-Auth"], "88e085f476a2e059a6d446b41a32c71961a06572fbe7ae6b35cae97d6c92f69d")
    def test_pads(self):
        self.assertEqual(sb.xor_pad(KEY, b"unitkey\n", "0123abcd", bytes(range(32))).hex(),
                         "57814ce512dd9e0d9aa8599e48e1a900144720b0376b6463b770b243e6c1148c")
        self.assertEqual(sb.xor_pad(KEY, b"newkey\n", "0123abcd", bytes(range(32, 64))).hex(),
                         "65f269b9824789686417b53d35f69f1c56e0d3c3bd8ca8d3f862825dd5482955")
    def test_batches_order_and_limit(self):
        lines = ["net.mode=dhcp", "dev2.profile=x", "port1.baud=9600", "dev2.port=1", "dev1.profile=y", "device.name=a"]
        b = sb.config_batches(lines)
        self.assertEqual(b, [["port1.baud=9600", "device.name=a", "dev2.profile=x", "dev2.port=1", "dev1.profile=y", "net.mode=dhcp"]])
        big = ["port1.name=" + "x" * 30] * 300
        bs = sb.config_batches(big)
        self.assertTrue(len(bs) > 1 and all(len("\n".join(x)) <= 4000 for x in bs))
        self.assertEqual(sum(bs, []), big)
    def test_batches_keep_device_whole(self):
        dev = ["dev3.%s=%s" % (k, "v" * 300) for k in ("profile", "name", "label", "prefix")]
        lines = ["port1.name=" + "p" * 3000] + dev
        bs = sb.config_batches(lines)
        self.assertEqual(bs, [lines[:1], dev])
    def test_image_identity(self):
        img = bytearray(0x400)
        img[0x2A0:0x2A4] = b"N8AP"; img[0x2A8:0x2B0] = b"2026.49\0"
        self.assertEqual(sb.image_identity(bytes(img)), {"board": "n580", "kind": "app", "version": "2026.49"})
        img[0x2A0:0x2A4] = b"N5LD"
        self.assertEqual(sb.image_identity(bytes(img))["board"], "n540")
        self.assertEqual(sb.image_identity(bytes(img))["kind"], "loader")
        self.assertEqual(sb.image_identity(b"short"), {"board": None, "kind": None, "version": ""})
        img[0x2A0:0x2A4] = b"XXXX"
        self.assertEqual(sb.image_identity(bytes(img))["kind"], None)
    def test_error_text(self):
        e = sb.GatewayError("POST /x: 401 bad auth", 401)
        self.assertEqual((str(e), e.status), ("POST /x: 401 bad auth", 401))

if __name__ == "__main__":
    r = unittest.main(exit=False, verbosity=0).result
    if r.wasSuccessful(): print("ok")
    sys.exit(0 if r.wasSuccessful() else 1)
