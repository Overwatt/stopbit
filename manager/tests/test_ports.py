import time, unittest
import paths  # noqa: F401
from test_units import Base
from fakecmm import FakeCmm

def wait_job(c, jid, tries=100):
    for _ in range(tries):
        j = c.call("/api/jobs/get", {"id": jid})[1]
        if j["state"] != "running": return j
        time.sleep(0.05)
    raise AssertionError("job did not finish")

class T(Base):
    def setUp(self):
        super().setUp(); self.c.call("/api/units/scan")
        self.add_key(self.a, "pw-unit"); self.add_key(self.b, "pw-unit")
    def test_table_has_every_port(self):
        r = self.c.call("/api/ports")[1]
        self.assertEqual(sorted(len(u["ports"]) for u in r["units"]), [4, 8])
    def test_preview_apply(self):
        p = self.c.call("/api/ports/preview", {"host": self.b.host, "set": {"port7.baud": "115200"}})[1]
        self.assertEqual(p["diff"], [{"key": "port7.baud", "before": "9600", "after": "115200"}])
        j = wait_job(self.c, self.c.call("/api/ports/apply", {"host": self.b.host, "set": {"port7.baud": "115200"}})[1]["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.b.settings["port7.baud"], "115200")
        self.assertEqual(self.c.call("/api/ports/preview", {"host": self.b.host, "set": {"dev1.profile": "x"}})[0], 400)
    def test_refused_batch_reports_the_unit_message(self):
        self.b.fail_next_config = "baud out of range"
        j = wait_job(self.c, self.c.call("/api/ports/apply", {"host": self.b.host, "set": {"port1.baud": "5"}})[1]["job"])
        self.assertEqual(j["state"], "failed"); self.assertIn("baud out of range", j["error"])
    def test_session_busy_and_refused_key(self):
        u = self.ctx.units
        with u.session(self.a.host) as d:
            self.assertEqual(d.auth("POST", "/api/check", b""), b"{}")
            with self.assertRaises(Exception) as cm:
                with u.session(self.a.host):
                    pass
            self.assertEqual(cm.exception.status, 409); self.assertIn("busy", str(cm.exception))
        self.a.key = b"\1" * 32
        with self.assertRaises(Exception) as cm:
            with u.session(self.a.host) as d:
                d.auth("POST", "/api/check", b"")
        self.assertEqual(cm.exception.status, 409)
        self.assertEqual({x["host"]: x for x in u.list()}[self.a.host]["key_state"], "needs password")
        self.assertTrue(u.lock(self.a.host).acquire(timeout=0))      # released
    def test_devices_add_remove_and_listen_only(self):
        self.a.settings["port2.listen_only"] = "1"
        s = {"dev3.profile": "eg4-bms", "dev3.name": "bms", "dev3.port": "1", "dev3.address": "4"}
        pv = self.c.call("/api/devices/preview", {"host": self.a.host, "set": s})[1]
        self.assertEqual(len(pv["lines"]), 4)
        j = wait_job(self.c, self.c.call("/api/devices/apply", {"host": self.a.host, "set": s})[1]["job"])
        self.assertEqual(j["state"], "done", j)
        r = self.c.call("/api/devices", {"host": self.a.host})[1]
        self.assertEqual([d["n"] for d in r["devices"]], [3]); self.assertEqual(r["listen_only"], [2])
        self.assertEqual(self.c.call("/api/devices/preview", {"host": self.a.host, "set": {"port1.baud": "1"}})[0], 400)
        j = wait_job(self.c, self.c.call("/api/devices/apply", {"host": self.a.host, "set": {"dev3.profile": ""}})[1]["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.c.call("/api/devices", {"host": self.a.host})[1]["devices"], [])
    def test_devices_reads_are_cached(self):
        seen, orig = [], self.a.get
        self.a.get = lambda path: (seen.append(path), orig(path))[1]
        for _ in range(2):
            st, r = self.c.call("/api/devices", {"host": self.a.host})
            self.assertEqual((st, r["listen_only"]), (200, []), r)
        self.assertEqual((seen.count("/api/devices"), seen.count("/api/settings")), (1, 1), seen)
    def test_unit_without_key_and_offline(self):
        self.ctx.units.remove(self.b.host); self.ctx.units.scan([self.b.addr])    # key gone
        r = {u["host"]: u for u in self.c.call("/api/ports")[1]["units"]}
        self.assertEqual(len(r[self.b.host]["ports"]), 8)
        self.assertEqual(self.c.call("/api/ports/apply", {"host": self.b.host, "set": {"port1.baud": "1"}})[0], 409)
        self.b.__exit__(None, None, None)
        self.ctx.units._cache.clear()
        r = {u["host"]: u for u in self.c.call("/api/ports")[1]["units"]}
        self.assertIn("error", r[self.b.host]); self.assertNotIn("ports", r[self.b.host])
        self.b.__enter__()
    def test_find_rules(self):
        for k, v in (("port1.listen_only", "1"), ("port1.enabled", "1"), ("port1.mode", "modbus"),
                     ("port2.enabled", "1"), ("port2.mode", "modbus")):
            self.a.settings[k] = v
        base = {"host": self.a.host, "profile": "eg4-bms"}
        self.assertEqual(self.c.call("/api/devices/find", dict(base, port=2, confirm=1))[0], 400)
        self.assertEqual(self.c.call("/api/devices/find", dict(base, port=1, confirm=1))[0], 409)
        self.assertEqual(self.c.call("/api/devices/find", dict(base, port=2, confirm=2))[0], 200)
        self.assertEqual(self.a.find_started, ["port=2\nprofile=eg4-bms"])

    def test_table_survives_a_row_that_breaks_and_skips_offline_units(self):
        from stopbit_manager import ports as P
        orig = P.S.ports
        def boom(cfg):
            raise KeyError("odd")
        P.S.ports = boom
        try:
            import contextlib, io
            with contextlib.redirect_stderr(io.StringIO()) as err:
                st, r = self.c.call("/api/ports")
        finally:
            P.S.ports = orig
        self.assertEqual(st, 200)
        self.assertTrue(all(u["error"] and "Traceback" not in u["error"] for u in r["units"]))
        self.assertIn("Traceback", err.getvalue())
        with self.ctx.units.reg:
            self.ctx.units.units[self.b.host]["seen"] = 0
        self.ctx.units._cache.clear()
        n = len(self.b.posts)
        r = {u["host"]: u for u in self.c.call("/api/ports")[1]["units"]}
        self.assertEqual(r[self.b.host]["error"], "offline"); self.assertNotIn("ports", r[self.b.host])
        self.assertEqual(len(r[self.a.host]["ports"]), 4)
    def test_apply_reads_settings_with_the_lock_held(self):
        from stopbit_manager import ports as P
        seen, orig = [], P._cfg
        def spy(ctx, host, cache_s=P.CACHE_S):
            seen.append(ctx.units.lock(host).locked())
            return orig(ctx, host, cache_s)
        P._cfg = spy
        try:
            j = wait_job(self.c, self.c.call("/api/ports/apply", {"host": self.a.host, "set": {"port1.baud": "19200"}})[1]["job"])
        finally:
            P._cfg = orig
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(seen, [False, True])
    def test_find_refuses_line_breaks_and_equals(self):
        self.a.settings["port2.enabled"] = "1"; self.a.settings["port2.mode"] = "modbus"
        base = {"host": self.a.host, "port": 2, "confirm": 2, "profile": "eg4-bms"}
        for k, v in (("profile", "x\r\nport=1"), ("profile", "a=b"), ("profile", "x\ny"), ("profile", "eg4-bms\t"),
                     ("profile", "eg4\x00"), ("profile", "eg4\x7f")):
            self.assertEqual(self.c.call("/api/devices/find", dict(base, **{k: v}))[0], 400, (k, v))
        self.assertEqual(self.a.find_started, [])
    def test_find_then_devices_shows_the_new_search(self):
        self.a.settings["port2.enabled"] = "1"; self.a.settings["port2.mode"] = "modbus"
        self.assertIsNone(self.c.call("/api/devices", {"host": self.a.host})[1]["find"])     # cached for 5 s
        self.assertEqual(self.c.call("/api/devices/find", {"host": self.a.host, "port": 2, "confirm": 2, "profile": "eg4-bms"})[0], 200)
        f = self.c.call("/api/devices", {"host": self.a.host})[1]["find"]
        self.assertEqual((f["port"], f["done"]), (2, True), f)
    def test_a_search_in_progress_is_read_fresh(self):
        seen, orig = [], self.a.get
        self.a.get = lambda path: (seen.append(path), orig(path))[1]
        self.a.find = {"port": 2, "profile": "eg4-bms", "from": 1, "to": 16, "at": 3, "done": False,
                       "found": [], "known": [], "error": ""}
        self.assertEqual(self.c.call("/api/devices", {"host": self.a.host})[1]["find"]["at"], 3)
        self.a.find = dict(self.a.find, at=5)
        time.sleep(1.1)                                      # the page asks every 1.5 s
        self.assertEqual(self.c.call("/api/devices", {"host": self.a.host})[1]["find"]["at"], 5)
        self.a.find = dict(self.a.find, at=16, done=True, found=[4])
        time.sleep(1.1)
        self.assertEqual(self.c.call("/api/devices", {"host": self.a.host})[1]["find"]["found"], [4])
        n = seen.count("/api/devices")
        time.sleep(1.1)
        self.assertTrue(self.c.call("/api/devices", {"host": self.a.host})[1]["find"]["done"])
        self.assertEqual(seen.count("/api/devices"), n)       # finished: the 5 s cache again
    def test_values_with_control_characters_are_refused(self):
        for v in ("a\tb", "a\x00", "a\x7f", "a\x1b[31m", "a\rb", "a\nb", "\x01", "a\x85b", "a\u2028b", "a\u2029b"):
            for route in ("/api/ports/preview", "/api/ports/apply"):
                st, r = self.c.call(route, {"host": self.a.host, "set": {"port1.name": v}})
                self.assertEqual((st, r["error"]), (400, "bad value for port1.name"), (route, v))
        self.assertEqual(self.c.call("/api/ports/preview", {"host": self.a.host, "set": {"port1.name": "pump \u00e9 #2"}})[0], 200)
    def test_json_bodies_must_be_objects(self):
        routes = ("/api/units/add", "/api/units/remove", "/api/units/salt", "/api/units/key", "/api/ports/preview",
                  "/api/ports/apply", "/api/devices", "/api/devices/preview", "/api/devices/apply", "/api/devices/find",
                  "/api/jobs/get", "/api/backups", "/api/backups/now", "/api/backups/get", "/api/backups/diff",
                  "/api/backups/restore", "/api/copy/preview", "/api/copy/apply", "/api/firmware/delete",
                  "/api/firmware/install", "/api/firmware/rollback")
        for path in routes:
            for body in (b"[1]", b'"x"', b"null", b"5", b"true"):
                st, r = self.c.call(path, body=body)
                self.assertEqual((st, r), (400, {"error": "the request body must be a JSON object"}), (path, body))
        self.assertEqual(self.c.call("/api/units", body=b"")[0], 200)                 # an empty body is {}

class Jobs(unittest.TestCase):
    def run_job(self, fn):
        import contextlib, io
        from stopbit_manager.jobs import Jobs
        js = Jobs()
        with contextlib.redirect_stderr(io.StringIO()) as err:
            jid = js.start("t", fn)
            for _ in range(200):
                j = js.get(jid)
                if j["state"] != "running":
                    break
                time.sleep(0.01)
        return j, err.getvalue()
    def test_unexpected_errors_log_their_traceback(self):
        def boom(job):
            return {}["missing"]
        j, err = self.run_job(boom)
        self.assertEqual((j["state"], j["error"]), ("failed", "'missing'"))
        self.assertIn("Traceback", err); self.assertIn("KeyError: 'missing'", err)
    def test_expected_failures_log_nothing(self):
        from stopbit_manager.jobs import Failed
        from stopbit_manager.server import ApiError
        for e in (ApiError(502, "the unit said no"), Failed("gone for now")):
            def fail(job, e=e):
                raise e
            j, err = self.run_job(fail)
            self.assertEqual((j["state"], j["error"], err), ("failed", str(e), ""))


class WithCmm(Base):
    def setUp(self):
        super().setUp()
        self.m = FakeCmm().__enter__()
        self.addCleanup(self.m.__exit__, None, None, None)
        self.c.call("/api/units/scan"); self.ctx.units.scan([self.m.addr])
        self.add_key(self.a, "pw-unit"); self.assertEqual(self.add_key(self.m, "pw-unit")[0], 200)
        del self.m.posts[:]                 # the key check is the one signed POST so far
    def test_no_ports_row_for_it(self):
        hosts = [u["host"] for u in self.c.call("/api/ports")[1]["units"]]
        self.assertIn(self.a.host, hosts); self.assertNotIn(self.m.host, hosts)
    def test_devices_routes_refuse_it(self):
        s = {"dev1.profile": "eg4-bms"}
        for path, body in (("/api/devices", {}), ("/api/devices/preview", {"set": s}),
                           ("/api/devices/apply", {"set": s}),
                           ("/api/devices/find", {"port": 1, "confirm": 1, "profile": "eg4-bms"})):
            st, r = self.c.call(path, {"host": self.m.host, **body})
            self.assertEqual((st, r["error"]), (400, "a CMM366A has no devices"), path)
        self.assertEqual(self.m.posts, [])


if __name__ == "__main__":
    unittest.main()
