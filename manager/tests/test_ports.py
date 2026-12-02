import time, unittest
import paths  # noqa: F401
from test_units import Base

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

if __name__ == "__main__":
    unittest.main()
