import json, os, tempfile, unittest, http.client
import paths  # noqa: F401
from stopbit_manager.config import Config
from stopbit_manager import server
from client import AppClient

def start(tmp, env=None):
    cfg = Config.from_env({"STOPBIT_DATA": tmp, "STOPBIT_PORT": "0", "STOPBIT_HOST": "127.0.0.1", "STOPBIT_SCAN": "", **(env or {})})
    ctx = server.build_context(cfg)
    ctx.auth.slept = []
    ctx.auth.sleep = ctx.auth.slept.append
    srv = server.make_server(cfg, ctx)
    ctx.auth.on_fail = None
    import threading; threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, ctx, f"http://127.0.0.1:{srv.server_address[1]}"

class T(unittest.TestCase):
    def setUp(self):
        self.tmp = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))     # removed after tearDown
        self.srv, self.ctx, self.url = start(self.tmp)
    def tearDown(self):
        self.srv.shutdown(); self.srv.server_close()

    def test_config(self):
        c = Config.from_env({"STOPBIT_SCAN": "10.20.0.0/24, 127.0.0.1:8541,", "STOPBIT_BACKUP_AT": ""})
        self.assertEqual((c.scan, c.backup_at, c.keep, c.port), (["10.20.0.0/24", "127.0.0.1:8541"], None, 30, 8080))
        with self.assertRaises(ValueError):
            Config.from_env({"STOPBIT_BACKUP_AT": "3pm"})

    def test_bad_scan_stops_the_app_at_start(self):
        for bad in ("10.0.0.0/8", "bad name", "gw:0", "10.20.0.0/33"):
            with self.assertRaises(ValueError, msg=bad) as cm:
                Config.from_env({"STOPBIT_SCAN": bad})
            self.assertIn("STOPBIT_SCAN", str(cm.exception))
        self.assertEqual(Config.from_env({"STOPBIT_SCAN": "10.20.0.0/24,gw-a:8080"}).scan, ["10.20.0.0/24", "gw-a:8080"])
        import subprocess, sys
        root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
        env = {"PATH": os.environ.get("PATH", ""), "STOPBIT_DATA": self.tmp, "STOPBIT_SCAN": "10.0.0.0/8",
               "PYTHONPATH": os.pathsep.join([os.path.join(root, "manager"), os.path.join(root, "tools")])}
        p = subprocess.run([sys.executable, "-m", "stopbit_manager"], env=env, capture_output=True, text=True, timeout=30)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("stopbit_manager: STOPBIT_SCAN", p.stderr)

    @unittest.skipIf(os.geteuid() == 0, "root can write a read-only directory")
    def test_unwritable_data_stops_the_app_with_a_message(self):
        import subprocess, sys
        d = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
        os.chmod(d, 0o500)
        self.addCleanup(os.chmod, d, 0o700)
        root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
        env = {"PATH": os.environ.get("PATH", ""), "STOPBIT_DATA": d, "STOPBIT_PORT": "0", "STOPBIT_HOST": "127.0.0.1",
               "PYTHONPATH": os.pathsep.join([os.path.join(root, "manager"), os.path.join(root, "tools")])}
        p = subprocess.run([sys.executable, "-m", "stopbit_manager"], env=env, capture_output=True, text=True, timeout=30)
        self.assertNotEqual(p.returncode, 0)
        self.assertNotIn("Traceback", p.stderr)
        self.assertIn(f"stopbit_manager: cannot use the data directory {d}", p.stderr)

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
        self.assertEqual(self.ctx.auth.slept, [1])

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
        old = os.umask(0)
        try:
            c = AppClient(self.url); c.set_password("app-password-1")
            self.ctx.store.write("other.json", {"a": 1})
            self.ctx.store.write("sec.json", {"a": 1}, secret=True)
        finally:
            os.umask(old)
        for n in ("app.json", "other.json", "sec.json"):
            self.assertEqual(os.stat(os.path.join(self.tmp, n)).st_mode & 0o777, 0o600, n)

    def test_page_and_headers(self):
        h = http.client.HTTPConnection("127.0.0.1", self.srv.server_address[1]); h.request("GET", "/")
        r = h.getresponse(); r.read()
        self.assertEqual(r.status, 200)
        self.assertEqual(r.getheader("X-Frame-Options"), "DENY")
        self.assertIn("default-src 'self'", r.getheader("Content-Security-Policy"))

    def _req(self, method, path, host, body=b"", headers=None):
        """A request whose Host header is `host` (None: no Host header at all)."""
        h = http.client.HTTPConnection("127.0.0.1", self.srv.server_address[1])
        h.putrequest(method, path, skip_host=True)
        if host is not None:
            h.putheader("Host", host)
        for k, v in {**(headers or {}), "Content-Length": str(len(body))}.items():
            h.putheader(k, v)
        h.endheaders(body)
        r = h.getresponse(); out = r.read(); h.close()
        return r.status, out

    def test_answers_only_to_its_address_and_listed_names(self):
        # DNS rebinding: a page from evil.example, whose name the attacker then points at this
        # address, is "same-origin" to the browser but still sends Host: evil.example.
        port = self.srv.server_address[1]
        for host in (f"127.0.0.1:{port}", "127.0.0.1", f"localhost:{port}", f"[::1]:{port}", "10.20.0.5:8080",
                     "LOCALHOST", None):
            self.assertEqual(self._req("GET", "/", host)[0], 200, host)
        for host in (f"evil.example:{port}", "evil.example", "10.20.0.5.nip.io:8080", "manager.lan", "",
                     "[evil]:80", "localhost.evil.example", "127.0.0.1:80:80"):
            st, body = self._req("GET", "/nonce", host)
            self.assertEqual(st, 421, host)
            self.assertIn(b"STOPBIT_HOSTS", body)
        # the attack itself: setting the first password through such a name
        body = b"salt=" + b"0" * 32 + b"\nkey=" + b"1" * 64
        import hashlib
        st, _ = self._req("POST", "/api/app/password", "evil.example:8080", body,
                          {"X-Body-SHA256": hashlib.sha256(body).hexdigest()})
        self.assertEqual(st, 421)
        self.assertFalse(self.ctx.auth.password_set())

    def test_listed_names_are_answered(self):
        self.srv.shutdown(); self.srv.server_close()
        self.srv, self.ctx, self.url = start(self.tmp, {"STOPBIT_HOSTS": " Manager.LAN., gw-a "})
        self.assertEqual(self.ctx.cfg.hosts, ("manager.lan", "gw-a"))
        for host in ("manager.lan:8080", "MANAGER.lan", "manager.lan.", "gw-a"):
            self.assertEqual(self._req("GET", "/", host)[0], 200, host)
        self.assertEqual(self._req("GET", "/", "other.lan")[0], 421)
        # Docker service names may have underscores, and browsers send them
        self.srv.shutdown(); self.srv.server_close()
        self.srv, self.ctx, self.url = start(self.tmp, {"STOPBIT_HOSTS": "stopbit_manager"})
        self.assertEqual(self._req("GET", "/", "stopbit_manager:8080")[0], 200)

    def test_bad_hosts_setting_stops_the_app(self):
        for bad in ("http://manager.lan", "manager.lan:8080", "a b", "*.lan", "a..b", "-a.lan"):
            with self.assertRaises(ValueError, msg=bad) as cm:
                Config.from_env({"STOPBIT_HOSTS": bad})
            self.assertIn("STOPBIT_HOSTS", str(cm.exception))
        self.assertEqual(Config.from_env({}).hosts, ())

    # extras beyond the brief
    def _verify(self, n, key=b"k" * 32):
        import stopbitlib as sb
        a = self.ctx.auth
        a.key = key
        h = sb.sign_headers(key, n, "POST", "/api/x", b"")
        return a.verify("POST", "/api/x", b"", h["X-Auth"], h["X-Body-SHA256"], n)

    def test_asking_for_nonces_cannot_spoil_one_given_out(self):
        # anyone may ask for nonces; asking for many must not void the one a signed-in page holds
        a = self.ctx.auth
        held = a.new_nonce()
        for _ in range(5000):
            a.new_nonce()
        self.assertIsNotNone(self._verify(held))

    def test_nonce_expiry_reuse_and_forgery(self):
        a = self.ctx.auth
        import time
        now = time.monotonic()
        n = a.new_nonce()
        a.clock = lambda: now + 121                 # two minutes on: expired
        self.assertIsNone(self._verify(n))
        a.clock = time.monotonic
        n = a.new_nonce()
        self.assertIsNotNone(self._verify(n))
        self.assertIsNone(self._verify(n))          # used once only
        self.assertIsNone(self._verify(n.upper()))  # nor in another spelling
        # an expired nonce made to look new: only the MAC over its time can tell
        n = a.new_nonce()
        a.clock = lambda: now + 500
        renewed = format(int(now + 500 - a._t0), "08x") + n[8:]
        self.assertIsNone(self._verify(renewed))
        self.assertIsNotNone(self._verify(a.new_nonce()))       # while a real one made now passes
        a.clock = time.monotonic
        self.assertIsNone(self._verify("0" * 32))
        self.assertIsNone(self._verify("not hex at all"))
        self.assertEqual(len({a.new_nonce() for _ in range(1000)}), 1000)

    def test_a_password_change_voids_nonces_given_out(self):
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        held = c.nonce()
        self.assertEqual(c.change_password("app-password-2")[0], 200)
        c.sign_in("app-password-2")
        import stopbitlib as sb
        h = sb.sign_headers(c.key, held, "POST", "/api/units", b"{}"); h["X-Nonce"] = held
        self.assertEqual(c._req("POST", "/api/units", b"{}", h)[0], 401)

    def test_body_hash_must_match_and_size_limit(self):
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        n = c.nonce()
        import stopbitlib as sb
        h = sb.sign_headers(c.key, n, "POST", "/api/units", b"{}")
        h["X-Nonce"] = n
        self.assertEqual(c._req("POST", "/api/units", b'{"a":1}', h)[0], 401)   # signed a different body
        self.assertEqual(c.call("/api/units", body=b"x" * (64 * 1024 + 1))[0], 413)
        self.assertEqual(c.call("/api/firmware/upload", body=b"x" * (4 * 1024 * 1024 + 1))[0], 413)
        self.assertNotEqual(c.call("/api/firmware/upload", body=b"x" * (1024 * 1024))[0], 413)
        self.assertEqual(c._req("GET", "/api/units")[0], 405)

    def test_first_password_needs_matching_hash(self):
        c = AppClient(self.url)
        body = b"salt=" + b"a" * 32 + b"\nkey=" + b"b" * 64
        self.assertEqual(c._req("POST", "/api/app/password", body)[0], 400)
        self.assertEqual(c._req("POST", "/api/app/password", body, {"X-Body-SHA256": "00" * 32})[0], 400)
        self.assertFalse(self.ctx.auth.password_set())

    # fix round 1
    def _signed_change(self, c, pw):
        """A change request signed now with c.key, not yet sent."""
        import stopbitlib as sb
        salt = os.urandom(16); n = c.nonce()
        enc = sb.xor_pad(c.key, b"newkey\n", n, sb.derive(pw, salt))
        body = f"salt={salt.hex()}\nkey={enc.hex()}".encode()
        h = sb.sign_headers(c.key, n, "POST", "/api/app/password", body); h["X-Nonce"] = n
        return body, h

    def test_two_changes_signed_with_the_old_key(self):
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        a = self._signed_change(c, "app-password-2"); b = self._signed_change(c, "app-password-3")
        self.assertEqual(c._req("POST", "/api/app/password", a[0], a[1])[0], 200)
        self.assertEqual(c._req("POST", "/api/app/password", b[0], b[1])[0], 401)   # old key, via HTTP
        # the race itself: both verified before either changed
        auth = self.ctx.auth
        auth.key = None; auth._load()
        c.sign_in("app-password-2")
        n1, n2 = auth.new_nonce(), auth.new_nonce()
        import stopbitlib as sb
        v = []
        for n in (n1, n2):
            h = sb.sign_headers(c.key, n, "POST", "/x", b"")
            v.append(auth.verify("POST", "/x", b"", h["X-Auth"], h["X-Body-SHA256"], n))
        self.assertTrue(all(v))
        enc1 = sb.xor_pad(c.key, b"newkey\n", n1, sb.derive("app-password-4", b"s" * 16)).hex()
        enc2 = sb.xor_pad(c.key, b"newkey\n", n2, sb.derive("app-password-5", b"s" * 16)).hex()
        auth.change("73" * 16, enc1, n1, v[0][1])
        from stopbit_manager.auth import StaleKey
        with self.assertRaises(StaleKey):
            auth.change("73" * 16, enc2, n2, v[1][1])
        c.sign_in("app-password-4")
        self.assertNotEqual(c.call("/api/units")[0], 401)

    def test_damaged_app_json_fails_closed(self):
        from stopbit_manager.auth import Auth, AuthError
        from stopbit_manager.store import Store, StoreError
        d = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
        self.assertFalse(Auth(Store(d)).password_set())            # missing file: first-password state
        p = os.path.join(d, "app.json")
        for bad in (b'{"salt": "ab', b"\xff\xfe", b'{"salt": "zz", "key": null}',
                    json.dumps({"salt": "ab" * 16, "key": "xy"}).encode(),
                    json.dumps({"key": "ab" * 32}).encode(), json.dumps({"salt": "ab" * 16, "key": "ab" * 32, "x": 1}).encode()[:-3]):
            with open(p, "wb") as f:
                f.write(bad)
            with self.assertRaises(AuthError) as cm:
                Auth(Store(d))
            self.assertIn("delete app.json", str(cm.exception))
        with self.assertRaises(StoreError):
            Store(d).read("app.json", {})
        cfg = Config.from_env({"STOPBIT_DATA": d})
        with self.assertRaises(AuthError):
            server.build_context(cfg)

    def test_unsigned_headers_missing_cost_nothing(self):
        c = AppClient(self.url); c.set_password("app-password-1")
        self.assertEqual(c._req("POST", "/api/units", b"{}", {})[0], 401)
        self.assertEqual(c._req("POST", "/api/units", b"{}", {"X-Nonce": c.nonce(), "X-Auth": "00"})[0], 401)
        self.assertEqual((self.ctx.auth.failures, self.ctx.auth.slept), (0, []))

    def test_cross_site_refused(self):
        c = AppClient(self.url); c.set_password("app-password-1")
        for site in ("cross-site", "same-site"):
            self.assertEqual(c._req("GET", "/nonce", b"", {"Sec-Fetch-Site": site})[0], 403)
            self.assertEqual(c._req("POST", "/api/units", b"{}", {"Sec-Fetch-Site": site})[0], 403)
        self.assertEqual(c._req("GET", "/nonce", b"", {"Sec-Fetch-Site": "same-origin"})[0], 200)

    def test_headers_everywhere_and_errors(self):
        h = http.client.HTTPConnection("127.0.0.1", self.srv.server_address[1])
        for method, path, hdrs in (("GET", "/nope", {}), ("GET", "/api/app", {}), ("POST", "/", {"Content-Length": "0"}),
                                   ("POST", "/api/units", {"Transfer-Encoding": "chunked"}), ("DELETE", "/", {})):
            h.request(method, path, headers=hdrs); r = h.getresponse(); r.read()
            self.assertEqual(r.getheader("X-Content-Type-Options"), "nosniff", (method, path))
            self.assertIn("frame-ancestors 'none'", r.getheader("Content-Security-Policy"), (method, path))
            if hdrs.get("Transfer-Encoding"):
                self.assertEqual(r.status, 411)
            h.close()

    def test_get_exception_is_json_500(self):
        import unittest.mock as m
        with m.patch.object(self.ctx.auth, "new_nonce", side_effect=RuntimeError("x")):
            st, b = AppClient(self.url)._req("GET", "/nonce")
        self.assertEqual(st, 500)
        self.assertEqual(json.loads(b), {"error": "internal error"})

    def test_busy_is_503_for_posts_only(self):
        for _ in range(32):
            self.assertTrue(self.srv.slots.acquire(blocking=False))
        try:
            self.assertEqual(AppClient(self.url)._req("POST", "/api/units", b"{}", {})[0], 503)
            for p in ("/", "/nonce", "/api/app"):
                self.assertEqual(AppClient(self.url)._req("GET", p)[0], 200, p)
        finally:
            for _ in range(32):
                self.srv.slots.release()

    def test_slow_body_is_408(self):
        import socket, time
        server.Handler.body_deadline = 0.5
        self.addCleanup(setattr, server.Handler, "body_deadline", 30.0)
        s = socket.create_connection(("127.0.0.1", self.srv.server_address[1]))
        s.sendall(b"POST /api/units HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 100\r\n\r\nabc")
        t = time.monotonic()
        data = s.recv(4096)
        self.assertIn(b" 408 ", data.split(b"\r\n")[0])
        self.assertLess(time.monotonic() - t, 5)
        s.close()
        self.assertEqual(self.srv.slots._value, 32)   # the slot came back

    def test_null_app_json_is_damage(self):
        from stopbit_manager.auth import Auth, AuthError
        from stopbit_manager.store import Store
        d = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
        for bad in ("null", "[]", "5"):
            with open(os.path.join(d, "app.json"), "w") as f:
                f.write(bad)
            with self.assertRaises(AuthError):
                Auth(Store(d))

    def test_data_format_is_recorded_and_a_newer_one_refused(self):
        from stopbit_manager.store import StoreError
        def ctx_for(d):
            return server.build_context(Config.from_env({"STOPBIT_DATA": d, "STOPBIT_SCAN": ""}))
        def fmt(d):
            with open(os.path.join(d, "format.json")) as f:
                return json.load(f)
        # the volume of the test server, made by this version, says which format it holds
        self.assertEqual(fmt(self.tmp), {"format": 1})
        # data from before the format was recorded is format 1
        d = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
        with open(os.path.join(d, "units.json"), "w") as f:
            f.write("{}")
        ctx_for(d)
        self.assertEqual(fmt(d), {"format": 1})
        # a newer app's data, or a damaged record of it: the app does not start, nothing is written
        for bad, why in (('{"format": 2}', "newer"), ("{x", "damaged"), ('{"format": "1"}', "not valid"), ("null", "not valid"),
                         ('{"format": true}', "not valid"), ('{"format": 0}', "not valid"), ("[]", "not valid")):
            d = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
            with open(os.path.join(d, "format.json"), "w") as f:
                f.write(bad)
            with self.assertRaises(StoreError, msg=bad) as cm:
                ctx_for(d)
            self.assertIn("format.json", str(cm.exception))
            self.assertIn(why, str(cm.exception))
            self.assertEqual(os.listdir(d), ["format.json"], bad)

    def test_on_fail_error_does_not_skip_delay(self):
        c = AppClient(self.url); c.set_password("app-password-1")
        def boom(*a): raise RuntimeError("log broke")
        self.ctx.auth.on_fail = boom
        bad = AppClient(self.url); bad.sign_in("nope")
        self.assertEqual(bad.call("/api/units")[0], 401)
        self.assertEqual(self.ctx.auth.slept, [1])

    def test_log_line_escapes_control_characters(self):
        import io, contextlib
        buf = io.StringIO()
        with contextlib.redirect_stderr(buf):
            server.log_failure("POST", "/api/x\n\x1b[31mFAKE\u00e9", "1.2.3.4")
        out = buf.getvalue()
        self.assertEqual(out.count("\n"), 1)
        self.assertNotIn("\x1b", out)
        self.assertIn("\\n", out)

    def test_request_carries_the_verified_key(self):
        seen = []
        server.ROUTES["/api/_probe"] = lambda ctx, req: (seen.append(req.key) or (200, {}))
        self.addCleanup(server.ROUTES.pop, "/api/_probe")
        c = AppClient(self.url); c.set_password("app-password-1"); c.sign_in("app-password-1")
        self.assertEqual(c.call("/api/_probe")[0], 200)
        self.assertEqual(seen, [c.key])

    def test_failure_is_logged_once_per_failure(self):
        import io, contextlib
        c = AppClient(self.url); c.set_password("app-password-1")
        lines = []
        self.ctx.auth.on_fail = lambda m, p, w: lines.append((m, p, w))
        ok = AppClient(self.url); ok.sign_in("app-password-1"); ok.call("/api/units")
        self.assertEqual(lines, [])
        bad = AppClient(self.url); bad.sign_in("nope"); bad.call("/api/units")
        self.assertEqual(lines, [("POST", "/api/units", "127.0.0.1")])

    def test_store_paths(self):
        for bad in ("../x", "/etc/x", "a/../b"):
            with self.assertRaises(ValueError):
                self.ctx.store.path(bad)

if __name__ == "__main__":
    unittest.main()
