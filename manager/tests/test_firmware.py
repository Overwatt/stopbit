import os
import unittest
import paths  # noqa: F401
import stopbitlib as sb
from fakecmm import FakeCmm, cmm_half, cmm_update_file
from fakeunit import FakeUnit
from test_ports import wait_job
from test_units import Base


def image(magic, version):
    b = bytearray(0x1000); b[0x2A0:0x2A4] = magic; b[0x2A8:0x2A8 + len(version)] = version.encode()
    return bytes(b)


def up(c, magic, version):
    return c.call("/api/firmware/upload", body=image(magic, version))


class T(Base):
    def setUp(self):
        super().setUp(); self.c.call("/api/units/scan")
        self.add_key(self.a, "pw-unit"); self.add_key(self.b, "pw-unit")

    def test_library_checks_files(self):
        self.assertEqual(self.c.call("/api/firmware/upload", body=b"not an image")[0], 400)
        self.assertEqual(up(self.c, b"N5LD", "ldr-1")[0], 400)
        self.assertEqual(up(self.c, b"CMAP", "cmm-1")[0], 400)
        self.assertEqual(self.c.call("/api/firmware")[1]["library"], {"n540": [], "n580": [], "cmm366a": []})
        self.assertFalse(os.path.exists(self.tmp + "/firmware/cmm366a"))
        for bad in ("../x", "..", "a b", ""):
            self.assertEqual(up(self.c, b"N5AP", bad)[0], 400, bad)
        self.assertEqual(self.c.call("/api/firmware/upload", body=image(b"N5AP", "v") + b"\0" * (2 * 1024 * 1024))[0], 400)
        r = up(self.c, b"N8AP", "2026.49.1")[1]
        self.assertEqual((r["board"], r["version"], r["size"]), ("n580", "2026.49.1", 0x1000))
        self.assertTrue(os.path.isfile(self.tmp + "/firmware/n580/2026.49.1.bin"))
        lib = self.c.call("/api/firmware")[1]["library"]
        self.assertEqual([i["version"] for i in lib["n580"]], ["2026.49.1"]); self.assertEqual(lib["n540"], [])
        self.assertEqual(self.c.call("/api/firmware/delete", {"board": "n580", "version": "../x"})[0], 400)
        self.assertEqual(self.c.call("/api/firmware/delete", {"board": "n580", "version": "nope"})[0], 404)
        self.assertEqual(self.c.call("/api/firmware/delete", {"board": "n580", "version": "2026.49.1"})[0], 200)
        self.assertEqual(self.c.call("/api/firmware")[1]["library"]["n580"], [])

    def test_install_checks_board_and_confirms(self):
        up(self.c, b"N8AP", "2026.49.1")
        st, r = self.c.call("/api/firmware/install", {"hosts": [self.a.host], "board": "n580", "version": "2026.49.1"})
        self.assertEqual(st, 400); self.assertIn("is an N540; this file is for the N580", r["error"] if isinstance(r, dict) else str(r))
        self.assertEqual(self.a.version, "fake-1")
        j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.b.host], "board": "n580", "version": "2026.49.1"})[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        self.assertEqual((self.b.version, self.b.confirmed), ("2026.49.1", True))
        self.assertIn(f"{self.b.host} runs 2026.49.1, kept", j["steps"])

    def test_install_stops_at_first_failure(self):
        up(self.c, b"N5AP", "v2")
        with FakeUnit(ports=4, board="n540") as third:
            self.c.call("/api/units/add", {"addr": third.addr}); self.add_key(third, "pw-unit")
            self.a.refuse_install = True
            j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.a.host, third.host], "board": "n540", "version": "v2"})[1]["job"], 200)
            self.assertEqual(j["state"], "failed"); self.assertIn(self.a.host, j["error"])
            self.assertEqual(third.version, "fake-1")

    def test_install_two_units_one_at_a_time(self):
        up(self.c, b"N5AP", "v2")
        with FakeUnit(ports=4, board="n540") as third:
            self.c.call("/api/units/add", {"addr": third.addr}); self.add_key(third, "pw-unit")
            j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.a.host, third.host], "board": "n540", "version": "v2"})[1]["job"], 400)
            self.assertEqual(j["state"], "done", j)
            self.assertEqual((self.a.version, third.version), ("v2", "v2"))
            s = j["steps"]
            self.assertLess(s.index(f"{self.a.host} runs v2, kept"), s.index(f"installing on {third.host}"))

    def test_install_rejects_bad_requests(self):
        up(self.c, b"N5AP", "v2")
        ok = {"hosts": [self.a.host], "board": "n540", "version": "v2"}
        for k, v in (("hosts", []), ("hosts", "x"), ("hosts", ["nobody"]), ("board", "n999"), ("version", "../v2")):
            self.assertEqual(self.c.call("/api/firmware/install", dict(ok, **{k: v}))[0], 400, k)
        self.assertEqual(self.c.call("/api/firmware/install", dict(ok, version="v9"))[0], 404)
        with self.ctx.units.reg:
            self.ctx.units.units[self.a.host]["board"] = None
        st, r = self.c.call("/api/firmware/install", ok)
        self.assertEqual(st, 400); self.assertIn("board unknown", str(r))

    def test_units_view_and_rollback(self):
        up(self.c, b"N5AP", "v2")
        wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.a.host], "board": "n540", "version": "v2"})[1]["job"], 200)
        us = {u["host"]: u for u in self.c.call("/api/firmware")[1]["units"]}
        self.assertEqual(us[self.a.host]["board"], "n540"); self.assertIs(us[self.b.host]["update_key"], False)
        old = next(i for i in us[self.a.host]["kept"] if i["version"] == "fake-1")
        self.assertEqual(self.c.call("/api/firmware/rollback", {"host": self.a.host, "sha": "0" * 64})[0], 404)
        self.assertEqual(self.c.call("/api/firmware/rollback", {"host": self.a.host, "sha": "x\ny"})[0], 400)
        j = wait_job(self.c, self.c.call("/api/firmware/rollback", {"host": self.a.host, "sha": old["sha"]})[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        self.assertEqual((self.a.version, self.a.confirmed), ("fake-1", True))

    def test_bad_types_are_400(self):
        up(self.c, b"N5AP", "v2")
        ok = {"hosts": [self.a.host], "board": "n540", "version": "v2"}
        for k, v in (("hosts", [[1]]), ("hosts", [1]), ("hosts", [""]), ("hosts", [self.a.host, self.a.host]),
                     ("hosts", {"a": 1}), ("board", ["n540"]), ("board", {}), ("version", 5), ("version", ["v2"])):
            self.assertEqual(self.c.call("/api/firmware/install", dict(ok, **{k: v}))[0], 400, (k, v))
        for k, v in (("host", 5), ("host", [1]), ("host", ""), ("sha", 5), ("sha", ["a"]), ("sha", None)):
            self.assertEqual(self.c.call("/api/firmware/rollback", dict({"host": self.a.host, "sha": "0" * 64}, **{k: v}))[0], 400, (k, v))
        for k, v in (("board", ["n540"]), ("version", 5), ("version", None)):
            self.assertEqual(self.c.call("/api/firmware/delete", dict({"board": "n540", "version": "v2"}, **{k: v}))[0], 400, (k, v))
        for path in ("/api/firmware/install", "/api/firmware/rollback", "/api/firmware/delete"):
            self.assertEqual(self.c.call(path, body=b"[1]")[0], 400, path)
            self.assertEqual(self.c.call(path, body=b'"x"')[0], 400, path)

    def test_versions_differing_in_case_collide(self):
        a = up(self.c, b"N5AP", "V2")
        self.assertEqual(a[0], 200)
        other = image(b"N5AP", "v2") + b"x"
        st, r = self.c.call("/api/firmware/upload", body=other)
        self.assertEqual(st, 409); self.assertIn("a file named V2 is already in the library", str(r))
        same = bytearray(image(b"N5AP", "V2")); same[0x2A8:0x2AA] = b"v2"      # differs only in case, different bytes
        self.assertEqual(self.c.call("/api/firmware/upload", body=bytes(same))[0], 409)
        self.assertEqual([i["version"] for i in self.c.call("/api/firmware")[1]["library"]["n540"]], ["V2"])
        self.assertEqual(up(self.c, b"N5AP", "V2")[0], 200)

    def test_identical_bytes_in_other_case_return_the_existing_entry(self):
        up(self.c, b"N5AP", "V2")
        self.ctx.firmware.store.write_bytes("firmware/n540/V2.bin", image(b"N5AP", "v2"))   # same bytes as a "v2" upload
        r = up(self.c, b"N5AP", "v2")
        self.assertEqual((r[0], r[1]["version"]), (200, "V2"))
        self.assertEqual(os.listdir(self.tmp + "/firmware/n540"), ["V2.bin"])


    def rec(self, host):
        return {u["host"]: u for u in self.ctx.units.list()}[host]

    def test_unit_in_its_loader_is_refused(self):
        up(self.c, b"N5AP", "v2")
        ok = {"hosts": [self.a.host], "board": "n540", "version": "v2"}
        with self.ctx.units.reg:
            self.ctx.units.units[self.a.host]["mode"] = "loader"
        st, r = self.c.call("/api/firmware/install", ok)
        self.assertEqual((st, r["error"]), (409, f"{self.a.host} is in its loader: update it with tools/n540.py"))
        with self.ctx.units.reg:
            self.ctx.units.units[self.a.host]["mode"] = "app"
        self.a.mode = "loader"                                  # it went there since the last poll
        j = wait_job(self.c, self.c.call("/api/firmware/install", ok)[1]["job"], 200)
        self.assertEqual(j["state"], "failed"); self.assertIn("is in its loader: update it with tools/n540.py", j["error"])
        self.assertEqual(self.a.version, "fake-1"); self.assertNotIn("/install", [p for p, _ in self.a.posts])
        self.assertEqual(self.rec(self.a.host)["key_state"], "ok")

    def test_install_confirms_the_version_inside_the_image(self):
        self.ctx.firmware.store.write_bytes("firmware/n540/V2.bin", image(b"N5AP", "v2"))   # name and version differ
        j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.a.host], "board": "n540", "version": "V2"})[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        self.assertEqual((self.a.version, self.a.confirmed), ("v2", True))
        self.assertIn(f"{self.a.host} runs v2, kept", j["steps"])

    def test_same_version_with_other_contents_is_refused(self):
        self.assertEqual(up(self.c, b"N5AP", "v2")[0], 200)
        path = self.tmp + "/firmware/n540/v2.bin"
        before = os.stat(path).st_mtime_ns
        st, r = self.c.call("/api/firmware/upload", body=image(b"N5AP", "v2") + b"x")
        self.assertEqual((st, r["error"]), (409, "version v2 is already in the library with different contents; delete it first"))
        with open(path, "rb") as f:
            self.assertEqual(f.read(), image(b"N5AP", "v2"))
        r = up(self.c, b"N5AP", "v2")                          # the same bytes again: the entry there
        self.assertEqual((r[0], r[1]["version"], os.stat(path).st_mtime_ns), (200, "v2", before))

    def test_record_is_fresh_after_install_and_rollback(self):
        up(self.c, b"N5AP", "v2")                               # (tests run no poller: only the job can update it)
        j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.a.host], "board": "n540", "version": "v2"})[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        r = self.rec(self.a.host)
        self.assertEqual((r["version"], r["slot"], r["boots"]), ("v2", 1, self.a.boots))
        old = next(i for i in self.c.call("/api/firmware")[1]["units"] if i["host"] == self.a.host)["kept"]
        sha = next(i["sha"] for i in old if i["version"] == "fake-1")
        j = wait_job(self.c, self.c.call("/api/firmware/rollback", {"host": self.a.host, "sha": sha})[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        self.assertEqual((self.rec(self.a.host)["version"], self.rec(self.a.host)["slot"]), ("fake-1", 0))

    def test_an_unexpected_error_in_an_install_is_logged(self):
        import contextlib, io
        up(self.c, b"N5AP", "v2")
        orig = self.a.post
        self.a.post = lambda path, body: (200, "ok\n") if path == "/install" else orig(path, body)   # no slot=
        with contextlib.redirect_stderr(io.StringIO()) as err:
            j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.a.host], "board": "n540", "version": "v2"})[1]["job"], 200)
        self.assertEqual(j["state"], "failed"); self.assertTrue(j["error"].startswith(self.a.host + ": "), j)
        self.assertIn("IndexError", err.getvalue()); self.assertIn("install_app", err.getvalue())
        self.a.post, self.a.refuse_install = orig, True                 # a refusal is expected: no traceback
        with contextlib.redirect_stderr(io.StringIO()) as err:
            j = wait_job(self.c, self.c.call("/api/firmware/install", {"hosts": [self.a.host], "board": "n540", "version": "v2"})[1]["job"], 200)
        self.assertEqual((j["state"], err.getvalue()), ("failed", ""))


class TCmm(Base):
    def setUp(self):
        super().setUp()
        self.m = FakeCmm().__enter__()
        self.addCleanup(self.m.__exit__, None, None, None)
        self.c.call("/api/units/scan"); self.ctx.units.scan([self.m.addr])
        self.add_key(self.a, "pw-unit"); self.add_key(self.m, "pw-unit")

    def upload(self, data):
        return self.c.call("/api/firmware/upload", body=data)

    def install(self, host, version, board="cmm366a"):
        return self.c.call("/api/firmware/install", {"hosts": [host], "board": board, "version": version})

    def test_update_file_is_accepted(self):
        st, r = self.upload(cmm_update_file("cmm-2"))
        self.assertEqual((st, r["board"], r["version"]), (200, "cmm366a", "cmm-2"), r)
        self.assertTrue(os.path.isfile(self.tmp + "/firmware/cmm366a/cmm-2.bin"))
        lib = self.c.call("/api/firmware")[1]["library"]
        self.assertEqual([i["version"] for i in lib["cmm366a"]], ["cmm-2"])

    def test_wrong_files_are_refused(self):
        st, r = self.upload(cmm_half("cmm-2", 0))
        self.assertEqual(st, 400); self.assertIn("a CMM366A file must be the update file, cmm366a-update.bin", str(r))
        st, r = self.upload(cmm_half("cmm-2", 1))
        self.assertEqual(st, 400); self.assertIn("cmm366a-update.bin", str(r))
        loader = bytearray(0x1000); loader[0x2A0:0x2A4] = b"CMLD"
        st, r = self.upload(bytes(loader))
        self.assertEqual(st, 400); self.assertIn("the CMM366A factory file goes over USB with tools/flash_dfu.sh", str(r))
        st, r = self.upload(cmm_half("cmm-2", 0) + cmm_half("cmm-3", 1))
        self.assertEqual(st, 400); self.assertIn("differ in version", str(r))
        self.assertEqual(self.c.call("/api/firmware")[1]["library"]["cmm366a"], [])

    def test_install_and_rollback(self):
        self.upload(cmm_update_file("cmm-2"))
        j = wait_job(self.c, self.install(self.m.host, "cmm-2")[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        paths = [p for p, _ in self.m.posts]
        self.assertEqual([p for p in paths if p in ("/install/begin", "/install", "/confirm")],
                         ["/install/begin", "/install", "/confirm"])
        self.assertEqual((self.m.version, self.m.running_slot), ("cmm-2", 1))
        self.assertTrue(self.m.slots[1]["confirmed"])
        self.assertEqual(self.m.slots[1]["data"], cmm_half("cmm-2", 1))
        u = next(i for i in self.c.call("/api/firmware")[1]["units"] if i["host"] == self.m.host)
        self.assertEqual((u["version"], u["slot"]), ("cmm-2", 1))
        sha = next(i["sha"] for i in u["kept"] if i["version"] == "cmm-1")
        j = wait_job(self.c, self.c.call("/api/firmware/rollback", {"host": self.m.host, "sha": sha})[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        self.assertEqual((self.m.version, self.m.running_slot), ("cmm-1", 0))
        self.assertTrue(self.m.slots[0]["confirmed"])

    def test_trial_follows_the_running_slot_not_start(self):
        self.upload(cmm_update_file("cmm-2"))
        j = wait_job(self.c, self.install(self.m.host, "cmm-2")[1]["job"], 200)
        self.assertEqual(j["state"], "done", j)
        u = {x["host"]: x for x in self.c.call("/api/units")[1]["units"]}[self.m.host]
        self.assertEqual((u["version"], u["start"], u["trial"]), ("cmm-2", "trial", False))   # kept, until a restart says trial
        d = sb.Device(self.m.addr, self.m.key)                  # an install nobody confirms
        before = d.get_json("/status")["boots"]
        sb.install_app(d, cmm_update_file("cmm-3"))
        sb.wait_back(d, boots=before)
        self.ctx.units.poll_once()
        u = {x["host"]: x for x in self.c.call("/api/units")[1]["units"]}[self.m.host]
        self.assertEqual((u["version"], u["start"], u["trial"]), ("cmm-3", "trial", True))

    def test_install_refused_by_unit(self):
        self.upload(cmm_update_file("cmm-2")); self.m.relay_on = True
        j = wait_job(self.c, self.install(self.m.host, "cmm-2")[1]["job"], 200)
        self.assertEqual(j["state"], "failed"); self.assertIn("relay is on", j["error"])
        self.assertEqual(self.m.version, "cmm-1")

    def test_boards_do_not_mix(self):
        self.upload(cmm_update_file("cmm-2")); up(self.c, b"N5AP", "v2")
        st, r = self.install(self.a.host, "cmm-2")
        self.assertEqual((st, r["error"]), (400, f"{self.a.host} is an N540; this file is for the CMM366A"))
        st, r = self.install(self.m.host, "v2", "n540")
        self.assertEqual((st, r["error"]), (400, f"{self.m.host} is a CMM366A; this file is for the N540"))
        self.assertEqual((self.m.version, self.a.version), ("cmm-1", "fake-1"))


if __name__ == "__main__":
    unittest.main()
