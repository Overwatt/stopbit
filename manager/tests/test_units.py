import tempfile, unittest
import paths  # noqa: F401
import stopbitlib as sb
from fakeunit import FakeUnit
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
    def test_damaged_files_refused(self):
        for name in ("keys.json", "units.json"):
            d = tempfile.mkdtemp(); open(d + "/" + name, "w").write("{not json")
            with self.assertRaises(StoreError):
                U.Units(Store(d))
            self.assertEqual(open(d + "/" + name).read(), "{not json")

class WithUnits(unittest.TestCase):
    def setUp(self):
        self.a = FakeUnit(ports=4, board="n540").__enter__()
        self.b = FakeUnit(ports=8, board="n580", update_key=False).__enter__()
        self.tmp = tempfile.mkdtemp()
        self.srv, self.ctx, self.url = start(self.tmp, {"STOPBIT_SCAN": f"{self.a.addr},{self.b.addr}"})
        self.c = AppClient(self.url); self.c.set_password("app-password-1"); self.c.sign_in("app-password-1")
    def tearDown(self):
        self.srv.shutdown(); self.a.__exit__(None, None, None); self.b.__exit__(None, None, None)

    def add_key(self, u, pw):
        st, r = self.c.call("/api/units/salt", {"host": u.host}); self.assertEqual(st, 200, r)
        k = sb.derive(pw, bytes.fromhex(r["salt"]))
        n = self.c.nonce()
        return self.c.call("/api/units/key", {"host": u.host, "enc": sb.xor_pad(self.c.key, b"unitkey\n", n, k).hex()}, nonce=n)

    def test_scan_list_keys(self):
        self.assertEqual(self.c.call("/api/units/scan")[1], {"found": 2})
        us = {u["host"]: u for u in self.c.call("/api/units")[1]["units"]}
        self.assertEqual(us[self.a.host]["board"], "n540")
        self.assertEqual((us[self.a.host]["key_state"], us[self.a.host]["update_key"]), ("none", True))
        self.assertIs(us[self.b.host]["update_key"], False)
        self.assertEqual(self.add_key(self.a, "wrong")[0], 400)
        self.assertEqual(self.add_key(self.a, "pw-unit")[0], 200)
        self.assertEqual({u["host"]: u for u in self.c.call("/api/units")[1]["units"]}[self.a.host]["key_state"], "ok")
        self.assertNotIn("pw-unit", open(self.tmp + "/keys.json").read())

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
        self.assertEqual(open(self.tmp + "/keys.json").read().count(self.a.host), 0)

if __name__ == "__main__":
    unittest.main()
