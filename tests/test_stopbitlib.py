#!/usr/bin/env python3
"""stopbitlib: known answers, batching, image identity. Prints 'ok' on success."""
import http.client, os, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import stopbitlib as sb

KEY = bytes.fromhex("8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195")

def cmm_img(link, size, version=b"v-1", magic=b"CMAP"):
    img = bytearray(b"\xa5" * size)
    img[0x2A0:0x2A4] = magic
    img[0x2A4:0x2A8] = link.to_bytes(4, "little")
    img[0x2A8:0x2C0] = version.ljust(24, b"\0")
    img[0x2C0:0x2C4] = (link + size).to_bytes(4, "little")
    return bytes(img)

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
    def test_error_text_reads_json_replies(self):
        self.assertEqual(sb.error_text(b'{"ok":false,"error":"line 3: bad"}'), "line 3: bad")
        self.assertEqual(sb.error_text(b"Bad request\n"), "Bad request")
        self.assertEqual(sb.error_text(b'{"ok":false}'), '{"ok":false}')
        self.assertEqual(sb.error_text(b'{"error":5}'), '{"error":5}')
    def test_cmm_identity_and_split(self):
        a, b = cmm_img(0x0800C000, 2048), cmm_img(0x08040000, 2052)
        self.assertEqual(sb.image_identity(a + b), {"board": "cmm366a", "kind": "app", "version": "v-1"})
        self.assertEqual(sb.image_identity(cmm_img(0x08000000, 2048, magic=b"CMLD"))["kind"], "loader")
        self.assertEqual(sb.cmm_split(a + b), [a, b])
        for bad, why in [(a, "no slot B image where one should start"),
                         (b + a, "no slot A image where one should start"),
                         (a + b[:-4], "slot B image is cut short"),
                         (a + b + b"x", "bytes after slot B's image"),
                         (a + cmm_img(0x08040000, 2052, b"v-2"), "its two images differ in version")]:
            with self.assertRaises(sb.GatewayError) as c:
                sb.cmm_split(bad)
            self.assertEqual(str(c.exception), "not a CMM366A update file: " + why)

class Stub(sb.Device):
    def __init__(self, replies, key=b"k" * 32):
        self.name, self.port, self.host, self.key = "stub", 80, "stub", key
        self.replies, self.sent, self.bodies = list(replies), [], []
    def resolve(self): pass
    def raw(self, method, path, body=b"", headers=None, timeout=60):
        self.sent.append((method, path))
        self.bodies.append(body)
        r = self.replies.pop(0) if self.replies else (200, b"")
        if isinstance(r, Exception): raise r
        return r

class Flow(unittest.TestCase):
    def setUp(self):
        self._sleep, sb.time.sleep = sb.time.sleep, lambda s: None
    def tearDown(self):
        sb.time.sleep = self._sleep
    def test_get_non200(self):
        with self.assertRaises(sb.GatewayError) as c: Stub([(503, b"busy\n")]).get("/x")
        self.assertEqual((str(c.exception), c.exception.status), ("GET /x: 503 busy", 503))
    def test_json_error_body_in_message(self):
        with self.assertRaises(sb.GatewayError) as c: Stub([(400, b'{"ok":false,"error":"nope"}')]).get("/x")
        self.assertEqual((str(c.exception), c.exception.status), ("GET /x: 400 nope", 400))
    def test_auth_no_key(self):
        d = Stub([], key=None)
        with self.assertRaises(sb.GatewayError) as c: d.auth("POST", "/x")
        self.assertEqual(str(c.exception), "no key for stub")
        self.assertEqual(d.sent, [])
    def test_load_lines_failures(self):
        lines = ["port1.name=" + "x" * 30] * 300 + ["net.mode=dhcp"]
        n = len(sb.config_batches(lines))
        self.assertTrue(n > 1)
        ok = (200, b'{"net_pending": false}')
        d = Stub([(200, b"0123"), (400, b"bad")])
        with self.assertRaises(sb.GatewayError) as c: sb.load_lines(d, lines)
        self.assertEqual(str(c.exception), f"batch 1 of {n} failed; nothing was applied: POST /api/config: 400 bad")
        d = Stub([(200, b"n1"), ok, (200, b"n2"), http.client.BadStatusLine("x")])
        with self.assertRaises(sb.GatewayError) as c: sb.load_lines(d, lines)
        self.assertTrue(str(c.exception).startswith(f"batch 2 of {n} failed; batches 1 to 1 were applied: "))
    def test_install_cmm(self):
        a, b = cmm_img(0x0800C000, 2048), cmm_img(0x08040000, 2052)
        d = Stub([(200, b"n1"), (200, b"ok slot=1\n"), (200, b"n2"), (200, b"ok slot=1\n")])
        self.assertEqual(sb.install_app(d, a + b), 1)
        self.assertEqual(d.sent, [("GET", "/nonce"), ("POST", "/install/begin"), ("GET", "/nonce"), ("POST", "/install")])
        self.assertEqual(d.bodies[1], b"")
        self.assertEqual(d.bodies[-1], b)
        d = Stub([(200, b"n1"), (200, b"ok slot=0\n"), (200, b"n2"), (200, b"ok slot=0\n")])
        self.assertEqual(sb.install_app(d, a + b), 0)
        self.assertEqual(d.bodies[-1], a)
        d = Stub([(200, b"n1"), (200, b"ok slot=7\n")])
        with self.assertRaises(sb.GatewayError) as c:
            sb.install_app(d, a + b)
        self.assertTrue(str(c.exception).startswith("unexpected answer to /install/begin: "))
        self.assertNotIn(("POST", "/install"), d.sent)
    def test_auth_again(self):
        d = Stub([(200, b"n1"), TimeoutError("timed out"), (200, b"n2"), (200, b"ok\n")])
        self.assertEqual(sb.auth_again(d, "POST", "/api/check"), b"ok\n")
        self.assertEqual(d.sent, [("GET", "/nonce"), ("POST", "/api/check")] * 2)
        d = Stub([ConnectionResetError(54, "reset"), (200, b"n2"), (200, b"ok\n")])     # the nonce itself
        self.assertEqual(sb.auth_again(d, "POST", "/confirm"), b"ok\n")
        self.assertEqual(d.sent, [("GET", "/nonce"), ("GET", "/nonce"), ("POST", "/confirm")])
        d = Stub([(200, b"n"), http.client.RemoteDisconnected("gone")] * 3)
        with self.assertRaises(sb.GatewayError) as c: sb.auth_again(d, "POST", "/confirm")
        self.assertEqual(str(c.exception), "POST /confirm: no answer in 3 tries (RemoteDisconnected: gone)")
        self.assertEqual(len(d.sent), 6)
        d = Stub([(200, b"n"), (401, b"bad auth")])                  # an answer is an answer: not asked again
        with self.assertRaises(sb.GatewayError) as c: sb.auth_again(d, "POST", "/confirm")
        self.assertEqual((c.exception.status, len(d.sent)), (401, 2))
    def test_get_json_again(self):
        d = Stub([TimeoutError("timed out"), (200, b'{"a":1}')])
        self.assertEqual(sb.get_json_again(d, "/status"), {"a": 1})
        d = Stub([TimeoutError("timed out")] * 3)
        with self.assertRaises(sb.GatewayError) as c: sb.get_json_again(d, "/status")
        self.assertEqual(str(c.exception), "GET /status: no answer in 3 tries (TimeoutError: timed out)")
        d = Stub([(404, b"not found")])
        with self.assertRaises(sb.GatewayError) as c: sb.get_json_again(d, "/x")
        self.assertEqual((c.exception.status, len(d.sent)), (404, 1))
    def test_install_cmm_begin_asked_again(self):
        a, b = cmm_img(0x0800C000, 2048), cmm_img(0x08040000, 2052)
        d = Stub([(200, b"n1"), TimeoutError("timed out"), (200, b"n2"), (200, b"ok slot=1\n"), (200, b"n3"), (200, b"ok slot=1\n")])
        self.assertEqual(sb.install_app(d, a + b), 1)
        self.assertEqual([p for m, p in d.sent if m == "POST"], ["/install/begin", "/install/begin", "/install"])
        busy = (409, b'{"ok":false,"error":"An update is already under way."}')
        d = Stub([(200, b"n1"), TimeoutError("timed out"), (200, b"n2"), busy,      # the first try's erase is still running
                  (200, b"n3"), (200, b"ok slot=0\n"), (200, b"n4"), (200, b"ok slot=0\n")])
        self.assertEqual(sb.install_app(d, a + b), 0)
        trial = (409, b'{"ok":false,"error":"The running firmware is on trial: confirm it or roll back first."}')
        d = Stub([(200, b"n1"), trial])                              # a refusal at the first try is a refusal
        with self.assertRaises(sb.GatewayError) as c: sb.install_app(d, a + b)
        self.assertEqual((c.exception.status, len(d.sent)), (409, 2))
    def test_install_cmm_image_taken_answer_lost(self):
        a, b = cmm_img(0x0800C000, 2048), cmm_img(0x08040000, 2052)
        new = b'{"mode":"app","version":"v-1","running_slot":1,"boots":9}'
        d = Stub([(200, b"n1"), (200, b"ok slot=1\n"), (200, b"n2"), ConnectionResetError(54, "reset"),
                  ConnectionRefusedError(61, "restarting"), (200, new)])
        self.assertEqual(sb.install_app(d, a + b), 1)
        self.assertEqual([p for m, p in d.sent if m == "POST"], ["/install/begin", "/install"])
        self.assertEqual(d.sent[-1], ("GET", "/status"))
    def test_install_cmm_image_sent_again(self):
        a, b = cmm_img(0x0800C000, 2048), cmm_img(0x08040000, 2052)
        old = (200, b'{"mode":"app","version":"v-0","running_slot":0,"boots":9}')
        busy = (409, b'{"ok":false,"error":"An update is already under way."}')
        d = Stub([(200, b"n1"), (200, b"ok slot=1\n"), (200, b"n2"), TimeoutError("timed out"),     # the image: no answer
                  old, (200, b"n3"), busy,                                                           # it is still dropping the cut one
                  old, (200, b"n4"), (200, b"ok slot=1\n"), (200, b"n5"), (200, b"ok slot=1\n")])
        self.assertEqual(sb.install_app(d, a + b), 1)
        self.assertEqual([p for m, p in d.sent if m == "POST"],
                         ["/install/begin", "/install", "/install/begin", "/install/begin", "/install"])
        self.assertEqual(d.bodies[-1], b)
        d = Stub([(200, b"n1"), (200, b"ok slot=1\n"), (200, b"n2"), TimeoutError("timed out"),     # and again: given up
                  old, (200, b"n3"), (200, b"ok slot=1\n"), (200, b"n4"), TimeoutError("timed out"), old])
        with self.assertRaises(sb.GatewayError) as c: sb.install_app(d, a + b)
        self.assertEqual(str(c.exception), "POST /install: no answer to the image, twice (TimeoutError: timed out)")
    def test_confirm_asked_again(self):
        st = b'{"mode":"app","version":"new","running_slot":1,"boots":5}'
        d = Stub([(200, st), (200, b"n1"), TimeoutError("timed out"), (200, b"n2"), (200, b"ok\n")])
        self.assertEqual(sb.confirm_started(d, "new", 1, 4)["boots"], 5)
        self.assertEqual(d.sent[-1], ("POST", "/confirm"))
    def test_install_n540_unchanged(self):
        img = bytearray(0x400)
        img[0x2A0:0x2A4] = b"N5AP"
        d = Stub([(200, b"n1"), (200, b"ok slot=0\n")])
        self.assertEqual(sb.install_app(d, bytes(img)), 0)
        self.assertEqual(d.sent, [("GET", "/nonce"), ("POST", "/install")])
    def test_confirm_rolled_back(self):
        st = b'{"mode":"app","version":"old","running_slot":0,"boots":5}'
        d = Stub([(200, st)])
        with self.assertRaises(sb.GatewayError) as c: sb.confirm_started(d, "new", 1, 4)
        self.assertTrue(str(c.exception).startswith("new image did not come up (rolled back: now app old slot 0, wanted slot 1)"))
        self.assertNotIn(("POST", "/confirm"), d.sent)

class Limit(unittest.TestCase):
    def test_reply_cap(self):
        import threading
        from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
        class H(BaseHTTPRequestHandler):
            def log_message(self, *a): pass
            def do_GET(self):
                body = b"x" * 100000
                self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers()
                try: self.wfile.write(body)
                except OSError: pass                          # the client stopped reading
        srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        try:
            d = sb.Device("127.0.0.1:%d" % srv.server_address[1])
            self.assertEqual(len(d.get("/big")), 100000)          # no cap unless asked (tools/n540.py)
            self.assertEqual(len(d.get("/big", limit=100000)), 100000)
            with self.assertRaises(sb.GatewayError) as c: d.get_json("/big", limit=16384)
            self.assertEqual(str(c.exception), "GET /big: the reply is longer than 16384 bytes")
        finally:
            srv.shutdown(); srv.server_close()

if __name__ == "__main__":
    r = unittest.main(exit=False, verbosity=0).result
    if r.wasSuccessful(): print("ok")
    sys.exit(0 if r.wasSuccessful() else 1)
