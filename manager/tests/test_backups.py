import datetime, os, unittest
import paths  # noqa: F401
from stopbit_manager.backups import next_run, restore_lines
from stopbit_manager import settings as S
from test_ports import wait_job
from test_units import Base

class Pure(unittest.TestCase):
    def test_next_run(self):
        now = datetime.datetime(2026, 12, 2, 4, 0)
        self.assertEqual(next_run(now, "03:30"), datetime.datetime(2026, 12, 3, 3, 30))
        self.assertEqual(next_run(now, "05:00"), datetime.datetime(2026, 12, 2, 5, 0))
    def test_restore_lines(self):
        cur = S.parse("port1.baud=9600\nport1.ip=\n")
        lines, unknown = restore_lines(cur, "# note\nport1.baud=19200\nport1.ip=\nport1.newthing=1\n")
        self.assertEqual((lines, unknown), (["port1.baud=19200"], ["port1.newthing"]))

class Api(Base):
    def setUp(self):
        super().setUp(); self.c.call("/api/units/scan")
        self.add_key(self.a, "pw-unit"); self.add_key(self.b, "pw-unit")
    def test_backup_dedupe_rotate_restore(self):
        self.ctx.backups.keep = 2
        first = self.c.call("/api/backups/now", {"host": self.a.host})[1]["taken"]
        self.assertIsNone(self.c.call("/api/backups/now", {"host": self.a.host})[1]["taken"])   # unchanged
        self.a.settings["port1.baud"] = "19200"
        import time; time.sleep(1.1)
        self.assertIsNotNone(self.c.call("/api/backups/now", {"host": self.a.host})[1]["taken"])
        self.a.settings["port1.baud"] = "38400"; time.sleep(1.1)
        self.c.call("/api/backups/now", {"host": self.a.host})
        names = [b["name"] for b in self.c.call("/api/backups", {"host": self.a.host})[1]["backups"]]
        self.assertEqual(len(names), 2); self.assertNotIn(first, names)
        d = self.c.call("/api/backups/diff", {"host": self.a.host, "name": names[1]})[1]["diff"]
        self.assertEqual(d, [{"key": "port1.baud", "before": "38400", "after": "19200"}])
        j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": self.a.host, "name": names[1]})[1]["job"])
        self.assertEqual((j["state"], self.a.settings["port1.baud"]), ("done", "19200"))
        self.assertEqual(self.c.call("/api/backups/get", {"host": self.a.host, "name": "../keys.json"})[0], 400)
    def test_restore_with_network_lines_keeps_them(self):
        self.c.call("/api/backups/now", {"host": self.a.host})
        self.a.settings["net.mode"] = "static"; self.a.settings["net.ip"] = "10.20.0.9"
        name = self.c.call("/api/backups", {"host": self.a.host})[1]["backups"][0]["name"]
        j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": self.a.host, "name": name})[1]["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.a.posts[-1][0], "/api/keep")
    def test_unreachable_unit_after_network_lines_fails_with_the_trial_message(self):
        from stopbit_manager import backups as B
        self.c.call("/api/backups/now", {"host": self.a.host})
        self.a.settings["net.mode"] = "static"
        name = self.c.call("/api/backups", {"host": self.a.host})[1]["backups"][0]["name"]
        orig, B.TRIAL_WAIT_S = B.sb.wait_back, 2
        def gone(d, secs=40, boots=None):
            raise B.sb.GatewayError("device did not come back")
        B.sb.wait_back = gone
        try:
            j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": self.a.host, "name": name})[1]["job"], 200)
        finally:
            B.sb.wait_back, B.TRIAL_WAIT_S = orig, 100
        self.assertEqual(j["state"], "failed")
        self.assertIn("will go back by themselves in 2 minutes", j["error"])
    def test_copy_port_between_units(self):
        self.b.settings["port6.baud"] = "115200"; self.b.settings["port6.ip"] = "10.20.0.16"
        body = {"from_host": self.b.host, "from_port": 6, "to_host": self.a.host, "to_port": 3, "devices": False}
        p = self.c.call("/api/copy/preview", body)[1]
        self.assertIn("port3.baud=115200", p["lines"])
        self.assertFalse(any(l.startswith("port3.ip") for l in p["lines"]))
        j = wait_job(self.c, self.c.call("/api/copy/apply", body)[1]["job"])
        self.assertEqual((j["state"], self.a.settings["port3.baud"]), ("done", "115200"))

    def test_names_and_self_copy_refused(self):
        h = self.a.host
        for bad in ("../keys.json", "2026-12-02T033000.txt/../x", "x.txt", "", None, 5):
            for route in ("get", "diff", "restore"):
                self.assertEqual(self.c.call("/api/backups/" + route, {"host": h, "name": bad})[0], 400, (route, bad))
        self.assertEqual(self.c.call("/api/backups/get", {"host": h, "name": "2026-12-02T033000.txt"})[0], 404)
        self.assertEqual(self.c.call("/api/backups", {"host": "../x"})[0], 400)
        same = {"from_host": h, "from_port": 2, "to_host": h, "to_port": 2, "devices": False}
        self.assertEqual(self.c.call("/api/copy/preview", same)[0], 400)
        self.assertEqual(self.c.call("/api/copy/apply", same)[0], 400)
        self.assertEqual(self.c.call("/api/copy/preview", dict(same, to_port=9))[0], 400)
    def test_last_backup_in_units_and_unknown_keys(self):
        h = self.a.host
        self.assertIsNone({u["host"]: u for u in self.c.call("/api/units")[1]["units"]}[h]["last_backup"])
        name = self.c.call("/api/backups/now", {"host": h})[1]["taken"]
        self.assertEqual({u["host"]: u for u in self.c.call("/api/units")[1]["units"]}[h]["last_backup"], name)
        self.assertEqual(sorted(self.c.call("/api/backups/now", {"all": True})[1]["taken"]), sorted([self.a.host, self.b.host]))
    def test_restore_brings_back_a_removed_device(self):
        h = self.a.host
        self.a.settings["dev2.profile"] = "eg4-bms"
        self.c.call("/api/backups/now", {"host": h})
        name = self.c.call("/api/backups", {"host": h})[1]["backups"][0]["name"]
        wait_job(self.c, self.c.call("/api/devices/apply", {"host": h, "set": {"dev2.profile": ""}})[1]["job"])
        self.assertEqual(self.a.settings["dev2.profile"], "")
        j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": h, "name": name})[1]["job"])
        self.assertEqual((j["state"], self.a.settings["dev2.profile"]), ("done", "eg4-bms"), j)
    def test_copy_with_devices_names_the_target_when_full(self):
        d = {"profile": "eg4-bms", "name": "bms", "port": "6", "address": "4", "enabled": "1"}
        for n in range(1, 17):
            self.a.settings[f"dev{n}.profile"] = "x"
        self.b.settings["dev1.profile"] = "eg4-bms"; self.b.settings["dev1.port"] = "6"
        r = self.c.call("/api/copy/preview", {"from_host": self.b.host, "from_port": 6, "to_host": self.a.host, "to_port": 3, "devices": True})
        self.assertEqual(r[0], 400); self.assertIn(self.a.host + " has room for 0 more devices", r[1]["error"])

if __name__ == "__main__":
    unittest.main()