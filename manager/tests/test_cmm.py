import time
import paths  # noqa: F401
from fakecmm import FakeCmm
from stopbit_manager import settings as S
from test_units import Base, steal_first
from stopbit_manager import cmm
from stopbit_manager.server import ApiError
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

    def test_password_set_in_the_row(self):
        self.assertIs(self.rows()[0]["password_set"], True)
        self.m.password_set = False
        self.ctx.units.poll_once()                  # /api/login is read again after a key change
        self.assertIs(self.rows()[0]["password_set"], False)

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

    RELAY = ("The relay is on: turning relay control off would release it. Switch the relay off on the "
             "unit's own page first.")

    def test_relay_control_off_refused_while_the_relay_is_on(self):
        self.m.settings["relay_control"], self.m.relay_on = "on", True
        want = {"host": self.m.host, "set": {"relay_control": "off", "poll_s": "30"}}
        for path in ("preview", "apply"):
            st, r = self.c.call(f"/api/cmm/{path}", want)
            self.assertEqual((st, r.get("error")), (409, self.RELAY), path)
            self.assertNotIn("job", r)
        self.assertEqual(self.configs(), [])
        self.assertTrue(self.m.relay_on)
        j = wait_job(self.c, self.c.call("/api/cmm/apply", {"host": self.m.host, "set": {"poll_s": "30"}})[1]["job"])
        self.assertEqual((j["state"], self.configs()), ("done", ["poll_s=30"]), j)     # other changes go on
        self.assertTrue(self.m.relay_on)

    def test_relay_control_off_allowed_while_the_relay_is_off(self):
        self.m.settings["relay_control"] = "on"
        want = {"host": self.m.host, "set": {"relay_control": "off"}}
        st, r = self.c.call("/api/cmm/preview", want)
        self.assertEqual((st, r.get("lines")), (200, ["relay_control=off"]), r)
        j = wait_job(self.c, self.c.call("/api/cmm/apply", want)[1]["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.m.settings["relay_control"], "off")

    def test_relay_switched_on_after_the_review(self):
        self.m.settings["relay_control"] = "on"
        want = {"host": self.m.host, "set": {"relay_control": "off"}}
        self.assertEqual(self.c.call("/api/cmm/preview", want)[0], 200)
        self.m.relay_on = True                                      # on its own page, between review and apply
        st, r = self.c.call("/api/cmm/apply", want)
        self.assertEqual((st, r.get("error")), (409, self.RELAY))
        self.m.relay_on = False
        real = self.m.get

        def get(path):                         # switched on just after the apply's own check: the job sees it
            out = real(path)
            if path == "/api/status":
                self.m.relay_on = True
            return out
        self.m.get = get
        st, r = self.c.call("/api/cmm/apply", want)
        self.assertEqual(st, 200, r)
        j = wait_job(self.c, r["job"])
        self.assertEqual((j["state"], j["error"]), ("failed", self.RELAY), j)
        self.assertEqual(self.configs(), [])
        self.assertTrue(self.m.relay_on)
        self.assertEqual(self.m.settings["relay_control"], "on")

    def test_no_key(self):
        self.c.call("/api/units/remove", {"host": self.m.host})
        self.ctx.units.scan([self.m.addr])
        want = {"host": self.m.host, "set": {"poll_s": "30"}}
        self.assertEqual(self.c.call("/api/cmm/apply", want)[0], 409)
        self.assertEqual(self.c.call("/api/cmm/preview", want)[0], 200)

    PW = "s3cret-Pass"

    def enc(self, pw, n, key=None):
        raw = pw if isinstance(pw, bytes) else pw.encode()
        plain = raw + bytes(64 - len(raw))
        return bytes(a ^ b for a, b in zip(plain, cmm.pads(key or self.c.key, n))).hex()

    def post(self, enc=None, host=None, pw=None):
        n = self.c.nonce()
        return self.c.call("/api/cmm/mqttpass", {"host": host or self.m.host,
                           "enc": enc if enc is not None else self.enc(self.PW if pw is None else pw, n)}, nonce=n)

    def test_changes_password(self):
        st, r = self.post()
        self.assertEqual(st, 200, r)
        j = wait_job(self.c, r["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.m.mqtt_pass, self.PW)
        self.assertNotIn(self.PW, repr(j))
        self.assertIn(self.m.host, j["title"])
        for name in ("keys.json", "units.json"):
            with open(f"{self.tmp}/{name}") as f:
                self.assertNotIn(self.PW, f.read())

    def test_lost_nonce(self):
        thefts = steal_first(self.m, lambda path: path == "/api/config")
        st, r = self.post()
        j = wait_job(self.c, r["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(len(thefts), 1)
        self.assertEqual(self.m.mqtt_pass, self.PW)
        self.assertNotIn(self.PW, repr(j))

    def test_key_refused_twice(self):
        self.m.verify = lambda path, body, headers: False
        st, r = self.post()
        j = wait_job(self.c, r["job"])
        self.assertEqual(j["state"], "failed")
        self.assertNotIn(self.PW, repr(j))
        self.assertEqual(self.m.mqtt_pass, "")
        self.assertEqual(self.rows()[0]["key_state"], "needs password")

    def test_password_bounds(self):
        def length(raw):
            return cmm.check_plain(bytearray(raw.ljust(64, b"\0")))
        self.assertEqual((length(b"\x20"), length(b"\x7e"), length(b"\x20\x7e" * 31 + b"!")), (1, 1, 63))
        for raw in (b"\x7f", b"ab\x7f", b"\x1f", b"x" * 64, b"", b"ab\0c"):
            with self.assertRaises(ApiError, msg=raw):
                length(raw)
        for pw in ("\x20", "\x7e", "\x20\x7e" * 31 + "!"):
            st, r = self.post(pw=pw)
            self.assertEqual(st, 200, r)
            j = wait_job(self.c, r["job"])
            self.assertEqual((j["state"], self.m.mqtt_pass), ("done", pw), j)
        self.assertEqual(self.post(pw=b"\x7f")[0], 400)
        self.assertEqual(self.m.mqtt_pass, "\x20\x7e" * 31 + "!")

    def test_refused_before_a_job(self):
        for raw in (b"", b"x" * 64, b"ab\x07c", b"ab\0c", b"\xc3\xa9"):
            st, r = self.post(pw=raw)
            self.assertEqual(st, 400, raw)
        for enc in ("zz" * 64, "ab" * 63, "ab" * 65, "", 5):
            self.assertEqual(self.post(enc=enc)[0], 400, enc)
        self.assertEqual(self.post(host=self.a.host)[0], 400)
        self.assertEqual(self.post(host="nope")[0], 404)
        self.assertEqual(self.configs(), [])
        self.assertEqual(self.m.mqtt_pass, "")
