import json, pathlib, tempfile, unittest
import paths  # noqa: F401
import stopbitlib as sb
from fakeunit import FakeUnit
from fakecmm import FakeCmm
from stopbit_manager import units as U
from stopbit_manager.store import Store, StoreError
from test_auth import start
from client import AppClient

class Pure(unittest.TestCase):
    def test_expand(self):
        self.assertEqual(U.expand(["10.20.0.0/30"]), ["10.20.0.1", "10.20.0.2"])
        self.assertEqual(U.expand(["10.20.0.5/32", "127.0.0.1:8541", "gw-a"]), ["10.20.0.5", "127.0.0.1:8541", "gw-a"])
        with self.assertRaises(ValueError):
            U.expand(["10.0.0.0/19"])
    def test_identify_and_board(self):
        self.assertTrue(U.identify({"mode": "app", "version": "v", "host": "h", "mac": "m", "running_slot": 0}))
        self.assertFalse(U.identify({"mode": "app"}))
        self.assertEqual((U.board_of("n580-abc123"), U.board_of("pump")), ("n580", None))
    def test_cmm_board(self):
        self.assertEqual(U.BOARDS, ("n540", "n580", "cmm366a"))
        self.assertEqual(U.GATEWAYS, ("n540", "n580"))
        self.assertEqual(U.board_of("cmm366a-0a1b2c"), "cmm366a")
        self.assertTrue(U.is_cmm("cmm366a") and U.is_cmm({"board": "cmm366a"}))
        self.assertFalse(U.is_cmm("n540") or U.is_cmm({"board": None}) or U.is_cmm({}))
    def test_running_trial(self):
        st = {"running_slot": 1, "slots": [{"confirmed": True}, {"confirmed": False}]}
        self.assertIs(U.running_trial(st), True)
        self.assertIs(U.running_trial({**st, "running_slot": 0}), False)
        for bad in ({"running_slot": 0}, {"running_slot": 2, "slots": st["slots"]}, {"running_slot": 0, "slots": [{}]},
                    {"running_slot": 0, "slots": "x"}, {"running_slot": 0, "slots": [{"confirmed": 1}]}):
            self.assertIsNone(U.running_trial(bad), bad)
    def test_expand_limits_and_names(self):
        import time
        t = time.time()
        with self.assertRaises(ValueError):
            U.expand(["10.0.0.0/8"])
        self.assertLess(time.time() - t, 0.5)
        self.assertEqual(U.expand(["", " ", "gw-a.local:80"]), ["gw-a.local:80"])
        for bad in ("bad name", "gw:0", "gw:70000", "gw:x", "a/b"):
            with self.assertRaises(ValueError, msg=bad):
                U.expand([bad])
    def test_identify_types(self):
        ok = {"mode": "app", "version": "v", "host": "h", "mac": "m", "running_slot": 0}
        self.assertTrue(U.identify(ok))
        for k, v in (("host", 5), ("mac", None), ("version", 1), ("mode", []), ("running_slot", "0"), ("running_slot", True)):
            self.assertFalse(U.identify({**ok, k: v}), k)
    def test_damaged_files_refused(self):
        for name in ("keys.json", "units.json"):
            d = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
            pathlib.Path(d, name).write_text("{not json")
            with self.assertRaises(StoreError):
                U.Units(Store(d))
            self.assertEqual(pathlib.Path(d, name).read_text(), "{not json")
    def test_invalid_tables_refused_naming_the_file(self):
        bad = {"keys.json": ([], "x", {"h": 5}, {"h": "ab"}, {"h": "zz" * 32}, {"h": "AB" * 32}, {"h": None}),
               "units.json": ([], "x", {"h": "x"}, {"h": {}}, {"h": {"host": "h"}}, {"h": {"addr": "a"}},
                              {"h": {"host": 5, "addr": "a"}}, {"h": {"host": "h", "addr": None}}, {"h": None})}
        for name, values in bad.items():
            for v in values:
                with tempfile.TemporaryDirectory() as d:
                    pathlib.Path(d, name).write_text(json.dumps(v))
                    with self.assertRaises(StoreError, msg=(name, v)) as cm:
                        U.Units(Store(d))
                    self.assertIn(name, str(cm.exception))
        with tempfile.TemporaryDirectory() as d:
            pathlib.Path(d, "keys.json").write_text(json.dumps({"h": "ab" * 32}))
            pathlib.Path(d, "units.json").write_text(json.dumps({"h": {"host": "h", "addr": "10.20.0.5", "board": None}}))
            self.assertEqual([u["host"] for u in U.Units(Store(d)).list()], ["h"])

def steal_first(unit, when=lambda path: True):
    """The gateway's one nonce is taken by another client just before our next signed request
    (when(path)) is checked, as two signers at once do to a real unit. Returns the thefts."""
    real, thefts = unit.verify, []
    def verify(path, body, headers):
        if not thefts and when(path):
            h = sb.sign_headers(unit.key, unit.nonce, "POST", "/api/check", b"")
            thefts.append(real("/api/check", b"", h))
        return real(path, body, headers)
    unit.verify = verify
    return thefts

class Base(unittest.TestCase):
    def setUp(self):
        self.a = FakeUnit(ports=4, board="n540").__enter__()
        self.b = FakeUnit(ports=8, board="n580", update_key=False).__enter__()
        self.tmp = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))     # removed after tearDown
        self.srv, self.ctx, self.url = start(self.tmp, {"STOPBIT_SCAN": f"{self.a.addr},{self.b.addr}"})
        self.c = AppClient(self.url); self.c.set_password("app-password-1"); self.c.sign_in("app-password-1")
    def tearDown(self):
        self.srv.shutdown(); self.srv.server_close()
        self.a.__exit__(None, None, None); self.b.__exit__(None, None, None)

    def add_key(self, u, pw):
        st, r = self.c.call("/api/units/salt", {"host": u.host}); self.assertEqual(st, 200, r)
        k = sb.derive(pw, bytes.fromhex(r["salt"]))
        n = self.c.nonce()
        return self.c.call("/api/units/key", {"host": u.host, "enc": sb.xor_pad(self.c.key, b"unitkey\n", n, k).hex()}, nonce=n)

class WithUnits(Base):
    def test_scan_list_keys(self):
        self.assertEqual(self.c.call("/api/units/scan")[1], {"found": 2})
        us = {u["host"]: u for u in self.c.call("/api/units")[1]["units"]}
        self.assertEqual(us[self.a.host]["board"], "n540")
        self.assertEqual((us[self.a.host]["key_state"], us[self.a.host]["update_key"]), ("none", True))
        self.assertIs(us[self.b.host]["update_key"], False)
        self.assertEqual(self.add_key(self.a, "wrong")[0], 400)
        self.assertEqual(self.add_key(self.a, "pw-unit")[0], 200)
        self.assertEqual({u["host"]: u for u in self.c.call("/api/units")[1]["units"]}[self.a.host]["key_state"], "ok")
        self.assertNotIn("pw-unit", pathlib.Path(self.tmp, "keys.json").read_text())

    def test_key_refused_later_marks_needs_password(self):
        self.c.call("/api/units/scan"); self.add_key(self.a, "pw-unit")
        self.a.key = b"\1" * 32                      # the unit's password changed
        with self.assertRaises(Exception):
            self.ctx.units.call(self.a.host, "POST", "/api/check")
        self.assertEqual({u["host"]: u for u in self.ctx.units.list()}[self.a.host]["key_state"], "needs password")

    def test_add_by_hand_and_address_followed(self):
        self.assertEqual(self.c.call("/api/units/add", {"addr": "127.0.0.1:1"})[0], 400)
        self.assertEqual(self.c.call("/api/units/add", {"addr": self.a.addr})[0], 200)
        self.ctx.units.scan([self.a.addr])
        self.assertEqual(len(self.ctx.units.list()), 1)

    # extras
    def test_no_key_busy_remove_poll(self):
        self.ctx.units.scan([self.a.addr])
        st, r = self.c.call("/api/units/key", {"host": self.a.host, "enc": "zz"}); self.assertEqual(st, 400)
        with self.assertRaises(Exception) as cm:
            self.ctx.units.call(self.a.host, "POST", "/api/check")
        self.assertEqual(cm.exception.status, 409)
        self.add_key(self.a, "pw-unit")
        lk = self.ctx.units.lock(self.a.host); lk.acquire()
        try:
            with self.assertRaises(Exception) as cm:
                self.ctx.units.call(self.a.host, "POST", "/api/check")
            self.assertIn("busy", str(cm.exception))
        finally:
            lk.release()
        self.assertEqual(self.ctx.units.call(self.a.host, "POST", "/api/check"), b"{}")
        self.a.boots = 7; self.ctx.units.poll_once()
        self.assertEqual(self.ctx.units.list()[0]["boots"], 7)
        self.assertTrue(self.ctx.units.list()[0]["online"])
        self.c.call("/api/units/remove", {"host": self.a.host})
        self.assertEqual(self.ctx.units.list(), [])
        self.assertEqual(pathlib.Path(self.tmp, "keys.json").read_text().count(self.a.host), 0)


class Tracking(Base):
    def keyed(self):
        self.ctx.units.scan([self.a.addr]); self.add_key(self.a, "pw-unit")
    def rows(self):
        return {u["host"]: u for u in self.ctx.units.list()}

    def test_rename_migrates_record_and_key(self):
        self.keyed()
        old = self.a.host
        self.a.host = "renamed-unit"
        self.ctx.units.poll_once()
        r = self.rows()
        self.assertEqual(list(r), ["renamed-unit"])
        self.assertEqual((r["renamed-unit"]["key_state"], r["renamed-unit"]["added"]), ("ok", "scan"))
        self.assertNotIn(old, pathlib.Path(self.tmp, "keys.json").read_text())
        self.assertIn("renamed-unit", pathlib.Path(self.tmp, "keys.json").read_text())
        self.assertEqual(self.ctx.units.call("renamed-unit", "POST", "/api/check"), b"{}")

    def test_a_change_under_the_old_name_holds_off_one_under_the_new(self):
        self.keyed()
        with self.ctx.units.session(self.a.host):           # a change is under way...
            self.a.host = "renamed-unit"
            self.ctx.units.poll_once()                       # ...when the unit is seen renamed
            with self.assertRaises(Exception) as cm:
                self.ctx.units.call("renamed-unit", "POST", "/api/check")
            self.assertIn("busy", str(cm.exception))
        self.assertEqual(self.ctx.units.call("renamed-unit", "POST", "/api/check"), b"{}")

    def test_mac_conflict_blocks_and_clears(self):
        self.keyed()
        with FakeUnit(host=self.a.host) as other:
            self.ctx.units.scan([other.addr])
            r = self.rows()[self.a.host]
            self.assertEqual(r["addr"], self.a.addr)
            self.assertIn("another device", r["conflict"]); self.assertEqual(r["key_state"], "ok")
            with self.assertRaises(Exception) as cm:
                self.ctx.units.call(self.a.host, "POST", "/api/check")
            self.assertEqual(cm.exception.status, 409)
            self.assertIn("different device", str(cm.exception))
        self.ctx.units.poll_once()
        self.assertNotIn("conflict", self.rows()[self.a.host])
        self.assertEqual(self.ctx.units.call(self.a.host, "POST", "/api/check"), b"{}")

    def test_refused_key_sends_nothing_until_new_key(self):
        self.keyed()
        self.a.key = b"\1" * 32
        with self.assertRaises(Exception):
            self.ctx.units.call(self.a.host, "POST", "/api/check")
        seen = []
        orig = self.a.get
        self.a.get = lambda path: (seen.append(path), orig(path))[1]
        for _ in range(2):
            with self.assertRaises(Exception) as cm:
                self.ctx.units.call(self.a.host, "POST", "/api/check")
            self.assertEqual(cm.exception.status, 409)
            self.assertIn("refused the key", str(cm.exception))
        self.assertEqual(seen, [])
        self.a.key = sb.derive("pw-unit", self.a.salt)
        self.assertEqual(self.add_key(self.a, "pw-unit")[0], 200)
        self.assertEqual(self.ctx.units.call(self.a.host, "POST", "/api/check"), b"{}")

    def test_a_stolen_nonce_is_tried_once_more(self):
        self.ctx.units.scan([self.a.addr])
        thefts = steal_first(self.a)
        self.assertEqual(self.add_key(self.a, "pw-unit")[0], 200)          # the key check
        self.assertEqual(thefts, [True])
        thefts = steal_first(self.a)
        self.assertEqual(self.ctx.units.call(self.a.host, "POST", "/api/check"), b"{}")
        self.assertEqual(thefts, [True])
        self.assertEqual(self.rows()[self.a.host]["key_state"], "ok")
        with self.ctx.units.session(self.a.host) as d:                      # a signed request inside a job
            thefts = steal_first(self.a)
            self.assertEqual(d.auth("POST", "/api/check"), b"{}")
        self.assertEqual(thefts, [True])
        self.assertEqual(self.rows()[self.a.host]["key_state"], "ok")

    def test_a_wrong_key_is_tried_twice_then_needs_password(self):
        self.keyed()
        tries, real = [], self.a.verify
        self.a.verify = lambda path, body, headers: (tries.append(path), real(path, body, headers))[1]
        self.a.key = b"\1" * 32
        with self.assertRaises(Exception) as cm:
            self.ctx.units.call(self.a.host, "POST", "/api/check")
        self.assertEqual((cm.exception.status, tries), (409, ["/api/check"] * 2))
        self.assertEqual(self.rows()[self.a.host]["key_state"], "needs password")

    def test_removed_unit_stays_removed(self):
        self.keyed()
        u = self.ctx.units
        real = u._probe
        def probe(addr, *a):
            rec = real(addr, *a); u.remove(self.a.host); return rec
        u._probe = probe
        u.poll_once()
        self.assertEqual(u.list(), [])
        u._probe = real
        rec = real(self.a.addr, 1.0)
        self.assertIsNone(u._merge(rec, "scan"))
        self.assertEqual(u.list(), [])
        u.scan([self.a.addr])
        self.assertEqual(len(u.list()), 1)

class Reads(Base):
    """What the app reads by itself (spec: the 30 s poll reads /status only)."""
    def spy(self, unit):
        seen, orig = [], unit.get
        unit.get = lambda path: (seen.append(path), orig(path))[1]
        return seen
    def rows(self):
        return {u["host"]: u for u in self.ctx.units.list()}

    def test_poll_reads_status_and_login_only_when_due(self):
        u, seen = self.ctx.units, self.spy(self.a)
        u.scan([self.a.addr])
        self.assertEqual(seen, ["/status", "/api/login"])          # the board is in the name: no /api/hardware
        del seen[:]
        u.poll_once(); u.poll_once()
        self.assertEqual(seen, ["/status", "/status"])
        self.add_key(self.a, "pw-unit")
        del seen[:]
        u.poll_once(); u.poll_once()
        self.assertEqual(seen, ["/status", "/api/login", "/status"])   # once after a key change
        with u.reg:
            u._login_at[self.a.host] -= 3600                          # an hour later
        del seen[:]
        u.poll_once()
        self.assertEqual(seen, ["/status", "/api/login"])
        self.b.update_key = True                                       # what login says is still followed
        u.scan([self.b.addr])
        self.assertIs(self.rows()[self.b.host]["update_key"], True)

    def test_login_followed_while_no_password_and_by_the_salt_read(self):
        u, seen = self.ctx.units, self.spy(self.a)
        self.a.password_set = False
        u.scan([self.a.addr])
        self.assertIs(self.rows()[self.a.host]["password_set"], False)
        del seen[:]
        u.poll_once(); u.poll_once()
        self.assertEqual(seen, ["/status", "/api/login"] * 2)          # while it has no password
        self.a.password_set = True
        u.poll_once()
        self.assertIs(self.rows()[self.a.host]["password_set"], True)
        del seen[:]
        u.poll_once()
        self.assertEqual(seen, ["/status"])                            # once it has one, hourly again
        self.a.password_set = False                                     # the salt read updates the record
        st, r = self.c.call("/api/units/salt", {"host": self.a.host})
        self.assertEqual(st, 409)
        self.assertIs(self.rows()[self.a.host]["password_set"], False)
        self.a.password_set = True
        self.assertEqual(self.c.call("/api/units/salt", {"host": self.a.host})[0], 200)
        self.assertIs(self.rows()[self.a.host]["password_set"], True)

    def test_hardware_only_while_the_board_is_unknown(self):
        u = self.ctx.units
        self.a.host = "pump-room"                                      # no board in the name
        seen = self.spy(self.a)
        u.scan([self.a.addr])
        self.assertEqual(seen, ["/status", "/api/login", "/api/hardware"])
        self.assertEqual(self.rows()["pump-room"]["board"], "n540")
        del seen[:]
        u.poll_once(); u.scan([self.a.addr]); u.add(self.a.addr)
        self.assertNotIn("/api/hardware", seen)
        self.assertEqual(self.rows()["pump-room"]["board"], "n540")

    def test_probe_reads_are_capped(self):
        class Big(FakeUnit):
            def get(self, path):
                r = super().get(path)
                return (200, json.dumps(r[1]) + " " * (1 << 20)) if path == "/status" else r
        with Big() as big:
            big.server.handle_error = lambda *a: None                 # the reset when the app stops reading
            self.assertEqual(sb.Device(big.addr).get_json("/status")["host"], big.host)   # valid JSON, 1 MiB long
            self.assertIsNone(self.ctx.units._probe(big.addr, 2.0))
            self.assertEqual(self.ctx.units.scan([big.addr]), 0)


class WithCmm(Base):
    def setUp(self):
        super().setUp()
        self.m = FakeCmm().__enter__()
        self.addCleanup(self.m.__exit__, None, None, None)
    def rows(self):
        return {u["host"]: u for u in self.ctx.units.list()}
    def test_scan_lists_it_with_board_and_start(self):
        self.assertEqual(self.c.call("/api/units/scan")[1], {"found": 2})
        self.ctx.units.scan([self.m.addr])
        r = self.rows()[self.m.host]
        self.assertEqual((r["board"], r["update_key"], r["start"]), ("cmm366a", False, "normal"))
        self.assertNotIn("start", self.rows()[self.a.host])
    def test_key_right_and_wrong_password(self):
        self.ctx.units.scan([self.m.addr])
        st, r = self.add_key(self.m, "wrong")
        self.assertEqual((st, r["error"]), (400, "that password is not this unit's"))
        self.assertEqual(self.add_key(self.m, "pw-unit")[0], 200)
        self.assertEqual(self.rows()[self.m.host]["key_state"], "ok")
    def test_no_password_text_by_board(self):
        self.c.call("/api/units/scan"); self.ctx.units.scan([self.m.addr])
        self.m.password_set = False
        st, r = self.c.call("/api/units/salt", {"host": self.m.host})
        self.assertEqual((st, r["error"]), (409, "this unit has no web password yet: set one over USB "
                                                 "with webpass (cmm366a/tools/console.py)"))
        self.a.password_set = False
        st, r = self.c.call("/api/units/salt", {"host": self.a.host})
        self.assertEqual((st, r["error"]), (409, U.no_password("n540")))
        self.assertIn("tools/n540.py", r["error"])
    def test_renamed_unit_still_a_cmm(self):
        m = FakeCmm(host="genset-shed").__enter__()
        self.addCleanup(m.__exit__, None, None, None)
        self.ctx.units.scan([m.addr])
        self.assertEqual(self.rows()["genset-shed"]["board"], "cmm366a")


if __name__ == "__main__":
    unittest.main()
