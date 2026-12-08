import datetime, os, unittest
import paths  # noqa: F401
from stopbit_manager.backups import next_run, restore_lines, wait_until
from stopbit_manager import settings as S
from test_ports import wait_job
from test_units import Base

class Clock:
    """A wall clock (local time, as datetime.now gives it) that moves by `jump` once `at_s`
    seconds have really passed, as on a daylight-saving night."""
    def __init__(self, start, at_s, jump):
        self.start, self.at_s, self.jump, self.passed = start, at_s, jump, 0.0
    def now(self):
        j = self.jump if self.passed >= self.at_s else datetime.timedelta(0)
        return self.start + datetime.timedelta(seconds=self.passed) + j
    def sleep(self, s):
        assert s > 0
        self.passed += s

class Pure(unittest.TestCase):
    def test_next_run(self):
        now = datetime.datetime(2026, 12, 2, 4, 0)
        self.assertEqual(next_run(now, "03:30"), datetime.datetime(2026, 12, 3, 3, 30))
        self.assertEqual(next_run(now, "05:00"), datetime.datetime(2026, 12, 2, 5, 0))

    def test_backups_run_at_their_time_across_a_clock_change(self):
        night, hour = datetime.datetime(2027, 3, 28, 0, 0), datetime.timedelta(hours=1)
        for at, jump_at_s, jump, want in (
                ("03:30", 5400, hour, datetime.datetime(2027, 3, 28, 3, 30)),     # spring forward at 01:30
                ("03:30", 5400, -hour, datetime.datetime(2027, 3, 28, 3, 30)),    # fall back at 01:30
                ("02:30", 7200, hour, datetime.datetime(2027, 3, 28, 3, 0))):     # 02:30 never comes: at 03:00
            c = Clock(night, jump_at_s, jump)
            wait_until(at, c.now, c.sleep)
            self.assertLess(abs((c.now() - want).total_seconds()), 61, (at, jump))
            self.assertEqual(next_run(c.now(), at).date(), datetime.date(2027, 3, 29))   # once that night

    def test_a_time_in_the_repeated_hour_runs_once(self):
        # autumn: the clock goes from 03:00 back to 02:00, so 02:30 comes twice; one backup only
        c = Clock(datetime.datetime(2027, 10, 31, 0, 0), 3 * 3600, -datetime.timedelta(hours=1))
        wait_until("02:30", c.now, c.sleep)
        self.assertLess(abs(c.passed - 2.5 * 3600), 61)
        wait_until("02:30", c.now, c.sleep)
        self.assertEqual(c.now().date(), datetime.date(2027, 11, 1))
        self.assertLess(abs(c.passed - 27.5 * 3600), 61)           # the next night (3 h + 24.5 h), not 3.5 h in

    def test_a_clock_set_far_back_is_followed(self):
        # started with a clock a month fast, then corrected: the next 03:30 on the right clock
        c = Clock(datetime.datetime(2027, 1, 5, 12, 0), 3600, -datetime.timedelta(days=34))
        wait_until("03:30", c.now, c.sleep)
        self.assertEqual(c.now().replace(second=0, microsecond=0), datetime.datetime(2026, 12, 3, 3, 30))
        self.assertLess(c.passed, 86400)
    def test_restore_lines(self):
        cur = S.parse("port1.baud=9600\nport1.ip=\n")
        lines, unknown = restore_lines(cur, "# note\nport1.baud=19200\nport1.ip=\nport1.newthing=1\n")
        self.assertEqual((lines, unknown), (["port1.baud=19200"], ["port1.newthing"]))
    def test_restore_lines_add_device_fields_for_a_gateway_only(self):
        cur, text = {"poll_s": "5"}, "poll_s=30\ndev1.profile=eg4-bms\n"
        self.assertEqual(restore_lines(cur, text, "cmm366a"), (["poll_s=30"], ["dev1.profile"]))
        self.assertEqual(restore_lines(cur, text, "n540"), (["poll_s=30", "dev1.profile=eg4-bms"], []))

class Candidates(unittest.TestCase):
    def test_order_and_port(self):
        from stopbit_manager.backups import trial_candidates as tc
        static = {"port1.baud": "1", "net.mode": "static", "net.ip": "10.20.0.9"}
        self.assertEqual(tc(static, "10.20.0.5", "gw-a"), ["10.20.0.9", "10.20.0.5", "gw-a"])
        self.assertEqual(tc(static, "10.20.0.5:8080", "gw-a"), ["10.20.0.9:8080", "10.20.0.5:8080", "gw-a:8080"])
        self.assertEqual(tc({"net.mode": "dhcp", "net.ip": ""}, "10.20.0.5", "gw-a"), ["10.20.0.5", "gw-a"])
        self.assertEqual(tc({"net.mode": "static", "net.ip": "10.20.0.5"}, "10.20.0.5", "gw-a"), ["10.20.0.5", "gw-a"])
    def test_static_to_static_takes_the_mode_from_the_whole_backup(self):
        from stopbit_manager.backups import trial_candidates as tc, restored
        cur = S.parse("net.mode=static\nnet.ip=10.20.0.5\nport1.baud=9600\n")
        lines, _ = restore_lines(cur, "net.mode=static\nnet.ip=10.20.0.9\nport1.baud=9600\n")
        self.assertEqual(lines, ["net.ip=10.20.0.9"])                  # only the address changes
        self.assertEqual(tc(restored(cur, lines), "10.20.0.5", "gw-a")[0], "10.20.0.9")
    def test_a_bad_address_is_no_candidate(self):
        from stopbit_manager.backups import trial_candidates as tc
        for ip in ("10.20.0.999", "gw-b", "10.20.0.9:80", "::1", " "):
            self.assertEqual(tc({"net.mode": "static", "net.ip": ip}, "10.20.0.5", "gw-a"), ["10.20.0.5", "gw-a"], ip)
        self.assertEqual(tc({"net.mode": "static", "net.ip": " 10.20.0.9 "}, "10.20.0.5", "gw-a")[0], "10.20.0.9")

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
    def test_unit_found_at_the_address_the_lines_set_and_key_refusal(self):
        from stopbit_manager import backups as B
        h = self.a.host
        port = self.a.addr.partition(":")[2]
        self.a.settings["net.mode"] = "static"; self.a.settings["net.ip"] = "127.0.0.1"
        self.c.call("/api/backups/now", {"host": h})
        name = self.c.call("/api/backups", {"host": h})[1]["backups"][0]["name"]
        self.a.settings["net.mode"] = "dhcp"; self.a.settings["net.ip"] = ""
        orig = B.sb.load_lines
        def lost(d, lines):                      # the unit moves: the job's own Device is now wrong
            r = orig(d, lines); d.port = 1; d.name = "127.0.0.2"; return r
        B.sb.load_lines = lost
        try:
            j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": h, "name": name})[1]["job"], 200)
        finally:
            B.sb.load_lines = orig
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.a.posts[-1][0], "/api/keep")
        self.assertEqual(self.ctx.units.stored_addr(h), "127.0.0.1:" + port)
    def test_static_to_static_restore_looks_at_the_new_address_first(self):
        h = self.a.host
        port = self.a.addr.partition(":")[2]
        self.a.settings["net.mode"] = "static"; self.a.settings["net.ip"] = "127.0.0.1"
        self.c.call("/api/backups/now", {"host": h})
        name = self.c.call("/api/backups", {"host": h})[1]["backups"][0]["name"]
        self.a.settings["net.ip"] = "127.0.0.3"                  # static elsewhere now: only net.ip differs
        with self.ctx.units.reg:
            self.ctx.units.units[h]["addr"] = "localhost:" + port     # the stored address answers too
        j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": h, "name": name})[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.a.posts[-1][0], "/api/keep")
        self.assertEqual(self.ctx.units.stored_addr(h), "127.0.0.1:" + port)   # found where the backup put it
    def test_keep_survives_a_stolen_nonce(self):
        from test_units import steal_first
        h = self.a.host
        self.c.call("/api/backups/now", {"host": h})
        self.a.settings["net.mode"] = "static"
        name = self.c.call("/api/backups", {"host": h})[1]["backups"][0]["name"]
        thefts = steal_first(self.a, lambda path: path == "/api/keep")
        j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": h, "name": name})[1]["job"], 200)
        self.assertEqual((j["state"], thefts), ("done", [True]), j)
        self.assertEqual(self.a.posts[-1][0], "/api/keep")
        self.assertEqual({u["host"]: u for u in self.ctx.units.list()}[h]["key_state"], "ok")
    def test_keep_refused_stops_with_the_key_message(self):
        h = self.a.host
        self.c.call("/api/backups/now", {"host": h})
        self.a.settings["net.mode"] = "static"
        name = self.c.call("/api/backups", {"host": h})[1]["backups"][0]["name"]
        # the unit rejects the signature of /api/keep: change its key between wait and keep
        from stopbit_manager import backups as B
        wb = B.sb.wait_back
        def swap(d, secs=40, boots=None):
            r = wb(d, secs, boots); self.a.key = b"\2" * 32; return r
        B.sb.wait_back = swap
        try:
            j = wait_job(self.c, self.c.call("/api/backups/restore", {"host": h, "name": name})[1]["job"], 200)
        finally:
            B.sb.wait_back = wb
        self.assertEqual(j["state"], "failed"); self.assertIn("refused the key while keeping", j["error"])
        self.assertEqual({u["host"]: u for u in self.ctx.units.list()}[h]["key_state"], "needs password")
    def test_moved_updates_only_known_matching_units(self):
        u = self.ctx.units
        self.assertFalse(u.moved("nobody", self.a.addr))
        self.assertFalse(u.moved(self.b.host, self.a.addr))            # a different unit answers there
        self.assertNotIn("nobody", {x["host"] for x in u.list()})
        self.assertTrue(u.moved(self.a.host, self.a.addr))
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

class CmmApi(Base):
    def setUp(self):
        super().setUp()
        from fakecmm import FakeCmm
        self.m, self.n = FakeCmm().__enter__(), FakeCmm().__enter__()
        self.addCleanup(self.m.__exit__, None, None, None)
        self.addCleanup(self.n.__exit__, None, None, None)
        self.c.call("/api/units/scan")
        self.ctx.units.scan([self.m.addr, self.n.addr])
        for u in (self.a, self.b, self.m, self.n):
            self.add_key(u, "pw-unit")
    def backup(self, u):
        self.assertIsNotNone(self.c.call("/api/backups/now", {"host": u.host})[1]["taken"])
        return self.c.call("/api/backups", {"host": u.host})[1]["backups"][0]["name"]
    def configs(self, u):
        return [b for p, b in u.posts if p == "/api/config"]
    def restore(self, u, name, to=None):
        body = {"host": u.host, "name": name}
        if to is not None:
            body["to"] = to
        return self.c.call("/api/backups/restore", body)
    def test_cmm_backup_is_stored_and_restored_to_itself(self):
        name = self.backup(self.m)
        self.m.settings["poll_s"] = "30"
        st, r = self.restore(self.m, name)
        self.assertEqual(st, 200, r)
        j = wait_job(self.c, r["job"])
        self.assertEqual((j["state"], j["result"]), ("done", {"applied": 1, "unknown": []}), j)
        self.assertEqual(self.configs(self.m), ["poll_s=5"])
        self.assertEqual(self.m.settings["poll_s"], "5")
        self.assertNotIn("/api/keep", [p for p, _ in self.m.posts])
    def test_cmm_backup_to_another_cmm(self):
        name = self.backup(self.m)
        self.n.settings["poll_s"] = "30"; self.m.settings["poll_s"] = "60"
        body = {"host": self.m.host, "name": name, "to": self.n.host}
        d = self.c.call("/api/backups/diff", body)
        self.assertEqual(d[0], 200, d)
        self.assertEqual(d[1]["diff"], [{"key": "poll_s", "before": "30", "after": "5"}])
        j = wait_job(self.c, self.restore(self.m, name, self.n.host)[1]["job"])
        self.assertEqual((j["state"], j["result"]), ("done", {"applied": 1, "unknown": []}), j)
        self.assertEqual(self.n.settings["poll_s"], "5")
        self.assertEqual((self.m.settings["poll_s"], self.configs(self.m)), ("60", []))
    def test_board_swap_with_the_source_gone(self):
        import time
        name = self.backup(self.m)
        self.n.settings["poll_s"] = "30"
        self.m.__exit__(None, None, None)                            # the old board is out
        with self.ctx.units.reg:
            self.ctx.units.units[self.m.host]["seen"] = time.time() - 1000
            self.ctx.units.keys.pop(self.m.host, None)               # and its key with it
        src = {u["host"]: u for u in self.c.call("/api/units")[1]["units"]}[self.m.host]
        self.assertEqual((src["online"], src["key_state"]), (False, "none"))
        body = {"host": self.m.host, "name": name, "to": self.n.host}
        d = self.c.call("/api/backups/diff", body)
        self.assertEqual((d[0], d[1].get("diff")), (200, [{"key": "poll_s", "before": "30", "after": "5"}]), d)
        j = wait_job(self.c, self.restore(self.m, name, self.n.host)[1]["job"])
        self.assertEqual((j["state"], j["result"]), ("done", {"applied": 1, "unknown": []}), j)
        self.assertEqual(self.n.settings["poll_s"], "5")
        self.assertEqual(self.restore(self.m, name)[0], 409)          # to the source itself: no key
    def test_to_equal_to_the_source_is_no_to(self):
        name = self.backup(self.a)
        self.a.settings["port1.baud"] = "19200"
        j = wait_job(self.c, self.restore(self.a, name, self.a.host)[1]["job"])
        self.assertEqual(j["state"], "done", j)
        self.assertEqual(self.c.call("/api/backups/diff", {"host": self.a.host, "name": name, "to": self.a.host})[0], 200)
    def test_board_rule_and_unknown_target(self):
        msg = "a gateway's backup goes back to the same unit only"
        ga, cm = self.backup(self.a), self.backup(self.m)
        for src, name, to in ((self.a, ga, self.b), (self.m, cm, self.a), (self.a, ga, self.m)):
            for route in ("diff", "restore"):
                st, r = self.c.call("/api/backups/" + route, {"host": src.host, "name": name, "to": to.host})
                self.assertEqual((st, r["error"]), (400, msg), (route, src.host, to.host))
            self.assertEqual(self.configs(to), [], to.host)          # the gateway targets too: nothing sent
        self.assertEqual((self.configs(self.a), self.configs(self.b), self.configs(self.m)), ([], [], []))
        for route in ("diff", "restore"):
            self.assertEqual(self.c.call("/api/backups/" + route, {"host": self.m.host, "name": cm, "to": "nobody"})[0], 404)
    RELAY = ("The relay is on: turning relay control off would release it. Switch the relay off on the "
             "unit's own page first.")
    def test_restore_turning_relay_control_off_refused_while_the_relay_is_on(self):
        name = self.backup(self.m)                                   # relay_control=off in the backup
        for u in (self.m, self.n):
            u.settings["relay_control"], u.relay_on = "on", True
        for to in (None, self.n.host):
            body = {"host": self.m.host, "name": name, **({"to": to} if to else {})}
            st, r = self.c.call("/api/backups/diff", body)          # the comparison still shows, with the reason
            self.assertEqual((st, r.get("refused")), (200, self.RELAY), to)
            self.assertIn({"key": "relay_control", "before": "on", "after": "off"}, r["diff"])
            st, r = self.c.call("/api/backups/restore", body)
            self.assertEqual((st, r.get("error")), (409, self.RELAY), to)
            self.assertNotIn("job", r)
        self.assertEqual((self.configs(self.m), self.configs(self.n)), ([], []))
        self.assertTrue(self.m.relay_on and self.n.relay_on)
        self.n.relay_on = False                                      # allowed once the relay is off
        r = self.c.call("/api/backups/diff", {"host": self.m.host, "name": name, "to": self.n.host})[1]
        self.assertEqual(r["diff"], [{"key": "relay_control", "before": "on", "after": "off"}])
        self.assertNotIn("refused", r)
        j = wait_job(self.c, self.restore(self.m, name, self.n.host)[1]["job"])
        self.assertEqual((j["state"], self.n.settings["relay_control"]), ("done", "off"), j)
    def test_relay_switched_on_before_the_restore_sends(self):
        name = self.backup(self.m)
        self.n.settings["relay_control"] = "on"
        self.assertEqual(self.c.call("/api/backups/diff", {"host": self.m.host, "name": name, "to": self.n.host})[0], 200)
        real = self.n.get
        def get(path):                         # switched on just after the restore's own check: the job sees it
            out = real(path)
            if path == "/api/status":
                self.n.relay_on = True
            return out
        self.n.get = get
        st, r = self.restore(self.m, name, self.n.host)
        self.assertEqual(st, 200, r)
        j = wait_job(self.c, r["job"])
        self.assertEqual((j["state"], j["error"]), ("failed", self.RELAY), j)
        self.assertEqual(self.configs(self.n), [])
        self.assertTrue(self.n.relay_on)
    def test_target_without_a_key_is_409_before_a_job(self):
        name = self.backup(self.m)
        with self.ctx.units.reg:
            self.ctx.units.keys.pop(self.n.host, None)
        st, r = self.restore(self.m, name, self.n.host)
        self.assertEqual(st, 409, r)
        self.assertNotIn("job", r)

if __name__ == "__main__":
    unittest.main()