import json, os, tempfile, unittest, http.client
import paths  # noqa: F401
from stopbit_manager.config import Config
from stopbit_manager import server
from client import AppClient

def start(tmp, env=None):
    cfg = Config.from_env({"STOPBIT_DATA": tmp, "STOPBIT_PORT": "0", "STOPBIT_SCAN": "", **(env or {})})
    ctx = server.build_context(cfg)
    ctx.auth.sleep = lambda s: None
    srv = server.make_server(cfg, ctx)
    import threading; threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, ctx, f"http://127.0.0.1:{srv.server_address[1]}"

class T(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.srv, self.ctx, self.url = start(self.tmp)
    def tearDown(self):
        self.srv.shutdown()

    def test_config(self):
        c = Config.from_env({"STOPBIT_SCAN": "10.20.0.0/24, 127.0.0.1:8541,", "STOPBIT_BACKUP_AT": ""})
        self.assertEqual((c.scan, c.backup_at, c.keep, c.port), (["10.20.0.0/24", "127.0.0.1:8541"], None, 30, 8080))
        with self.assertRaises(ValueError):
            Config.from_env({"STOPBIT_BACKUP_AT": "3pm"})

    def test_first_password_then_signed_only(self):
        c = AppClient(self.url)
        st, a = c.get_json("/api/app")
        self.assertEqual((st, a["password_set"]), (200, False))
        self.assertEqual(c.call("/api/units")[0], 401)
        c.set_password("app-password-1")
        self.assertTrue(c.get_json("/api/app")[1]["password_set"])
        self.assertEqual(AppClient(self.url).raw_first_password("x" * 32, "00" * 32)[0], 403)  # no second first password
        c.sign_in("app-password-1")
        self.assertNotEqual(c.call("/api/units")[0], 401)   # 200 once Task 4 adds the route; 404 before
        bad = AppClient(self.url); bad.sign_in("wrong")
        self.assertEqual(bad.call("/api/units")[0], 401)
        self.assertEqual(self.ctx.auth.failures, 1)

    def test_nonce_single_use(self):
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        n = c.nonce()
        self.assertNotEqual(c.call("/api/units", nonce=n)[0], 401)
        self.assertEqual(c.call("/api/units", nonce=n)[0], 401)

    def test_change_password(self):
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        self.assertEqual(c.change_password("app-password-2")[0], 200)
        self.assertEqual(c.call("/api/units")[0], 401)       # the old key no longer works
        c.sign_in("app-password-2")
        self.assertNotEqual(c.call("/api/units")[0], 401)

    def test_files_are_private(self):
        c = AppClient(self.url); c.set_password("app-password-1")
        self.assertEqual(os.stat(os.path.join(self.tmp, "app.json")).st_mode & 0o777, 0o600)

    def test_page_and_headers(self):
        h = http.client.HTTPConnection("127.0.0.1", self.srv.server_address[1]); h.request("GET", "/")
        r = h.getresponse(); r.read()
        self.assertEqual(r.status, 200)
        self.assertEqual(r.getheader("X-Frame-Options"), "DENY")
        self.assertIn("default-src 'self'", r.getheader("Content-Security-Policy"))

    # extras beyond the brief
    def test_nonce_expiry_and_cap(self):
        a = self.ctx.auth
        first = a.new_nonce()
        for _ in range(64):
            a.new_nonce()
        self.assertEqual(len(a.nonces), 64)
        self.assertNotIn(first, a.nonces)           # oldest dropped
        n = a.new_nonce()
        a.nonces[n] -= 121                          # expired
        a.key = b"k" * 32
        import stopbitlib as sb
        h = sb.sign_headers(a.key, n, "POST", "/api/x", b"")
        self.assertIsNone(a.verify("POST", "/api/x", b"", h["X-Auth"], h["X-Body-SHA256"], n))

    def test_body_hash_must_match_and_size_limit(self):
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        n = c.nonce()
        import stopbitlib as sb
        h = sb.sign_headers(c.key, n, "POST", "/api/units", b"{}")
        h["X-Nonce"] = n
        self.assertEqual(c._req("POST", "/api/units", b'{"a":1}', h)[0], 401)   # signed a different body
        self.assertEqual(c.call("/api/units", body=b"x" * (4 * 1024 * 1024 + 1))[0], 413)
        self.assertEqual(c._req("GET", "/api/units")[0], 405)

    def test_first_password_needs_matching_hash(self):
        c = AppClient(self.url)
        body = b"salt=" + b"a" * 32 + b"\nkey=" + b"b" * 64
        self.assertEqual(c._req("POST", "/api/app/password", body)[0], 400)
        self.assertEqual(c._req("POST", "/api/app/password", body, {"X-Body-SHA256": "00" * 32})[0], 400)
        self.assertFalse(self.ctx.auth.password_set())

if __name__ == "__main__":
    unittest.main()
