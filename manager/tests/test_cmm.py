import time
import paths  # noqa: F401
from fakecmm import FakeCmm
from stopbit_manager import settings as S
from test_units import Base
from test_ports import wait_job


class T(Base):
    def setUp(self):
        super().setUp()
        self.m = FakeCmm().__enter__()
        self.addCleanup(self.m.__exit__, None, None, None)
        self.c.call("/api/units/scan")
        self.ctx.units.scan([self.m.addr])
        self.add_key(self.a, "pw-unit")
        self.add_key(self.m, "pw-unit")

    def configs(self):
        return [b for p, b in self.m.posts if p == "/api/config"]

    def rows(self):
        return self.c.call("/api/cmm")[1]["units"]

    def test_keys(self):
        self.assertEqual(len(S.CMM_KEYS), 17)
        self.assertEqual(S.CMM_KEYS, tuple(self.m.settings))

    def test_read_only_cmm_units(self):
        rows = self.rows()
        self.assertEqual([r["host"] for r in rows], [self.m.host])
        r = rows[0]
        self.assertEqual(r["status"], self.m.status_json())
        self.assertEqual(r["settings"], self.m.settings)
        self.assertEqual((r["version"], r["slot"], r["start"], r["key_state"]), ("cmm-1", 0, "normal", "ok"))

    def test_cached_five_seconds(self):
        self.rows(); self.rows()
        self.assertEqual(self.m.gets.count("/api/status"), 1)
        self.assertEqual(self.m.gets.count("/api/settings"), 1)

    def test_offline(self):
        self.m.__exit__(None, None, None)
        with self.ctx.units.reg:
            self.ctx.units.units[self.m.host]["seen"] = time.time() - 1000
        r = self.rows()[0]
        self.assertEqual(r["error"], "offline")
        self.assertNotIn("status", r)
        self.assertNotIn("settings", r)

    def test_online_but_unreadable(self):
        real = self.m.get
        self.m.get = lambda path: self.m.err(500, "broken") if path == "/api/status" else real(path)
        r = self.rows()[0]
        self.assertTrue(r["online"])
        self.assertIn("error", r)
        self.assertNotIn("status", r)
        self.assertNotIn("settings", r)

    def test_apply_many_lines_in_one_post(self):
        st, r = self.c.call("/api/cmm/apply", {"host": self.m.host, "set": {"poll_s": "30", "mqtt_port": "1884"}})
        j = wait_job(self.c, r["job"])
        self.assertEqual((j["state"], j["result"]), ("done", {"applied": 2}), j)
        self.assertEqual(self.configs(), ["mqtt_port=1884\npoll_s=30"])

    def test_preview(self):
        self.assertEqual((self.m.settings["line"], self.m.settings["poll_s"]), ("rs485", "5"))     # the defaults relied on
        st, r = self.c.call("/api/cmm/preview", {"host": self.m.host, "set": {"poll_s": 30, "line": "rs485"}})
        self.assertEqual(st, 200, r)
        self.assertEqual(r["lines"], ["poll_s=30"])
        self.assertEqual(r["diff"], [{"key": "poll_s", "before": "5", "after": "30"}])

    def test_apply(self):
        self.rows()
        st, r = self.c.call("/api/cmm/apply", {"host": self.m.host, "set": {"poll_s": "30", "line": "rs485"}})
        self.assertEqual(st, 200, r)
        j = wait_job(self.c, r["job"])
        self.assertEqual((j["state"], j["result"]), ("done", {"applied": 1}), j)
        self.assertEqual(self.configs(), ["poll_s=30"])
        self.assertEqual(self.rows()[0]["settings"]["poll_s"], "30")

    def test_apply_refused_by_unit_changes_nothing(self):
        before = dict(self.m.settings)
        st, r = self.c.call("/api/cmm/apply", {"host": self.m.host,
                            "set": {"poll_s": "30", "mqtt_port": "1884", "usb_power": "x"}})
        j = wait_job(self.c, r["job"])
        self.assertEqual(j["state"], "failed")
        self.assertIn("usb_power: on or off", j["error"])
        self.assertLessEqual(len(self.configs()), 1)
        self.assertEqual(self.m.settings, before)

    def test_refusals(self):
        for want in ({"wifi_ssid": "x"}, {"port1.baud": "9600"}, {"poll_s": "3\n4"}, {"poll_s": "3\x07"}, {}):
            for path in ("preview", "apply"):
                self.assertEqual(self.c.call(f"/api/cmm/{path}", {"host": self.m.host, "set": want})[0], 400, want)
        for path in ("preview", "apply"):
            st, r = self.c.call(f"/api/cmm/{path}", {"host": self.a.host, "set": {"poll_s": "3"}})
            self.assertEqual((st, r["error"]), (400, f"{self.a.host} is not a CMM366A"))
            self.assertEqual(self.c.call(f"/api/cmm/{path}", {"host": "nope", "set": {"poll_s": "3"}})[0], 404)
        self.assertEqual(self.configs(), [])

    def test_no_key(self):
        self.c.call("/api/units/remove", {"host": self.m.host})
        self.ctx.units.scan([self.m.addr])
        want = {"host": self.m.host, "set": {"poll_s": "30"}}
        self.assertEqual(self.c.call("/api/cmm/apply", want)[0], 409)
        self.assertEqual(self.c.call("/api/cmm/preview", want)[0], 200)
