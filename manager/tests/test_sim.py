"""The manager against the real web server and firmware library (tests/sim/run.sh).
   STOPBIT_SIM=127.0.0.1:8541 python3 -m unittest test_sim   (from manager/tests; RESTARTS the simulator once)

The simulator has no /api/config or /api/state (and stubs /api/settings and /api/devices), so the
ports, devices and restore paths are covered by the fake unit (fakeunit.py) only; this test covers
the scan, the key check, a backup, and a firmware install and confirm."""
import hashlib, hmac, os, tempfile, unittest
import paths  # noqa: F401
import stopbitlib as sb
import n540
from client import AppClient
from test_auth import start
from test_ports import wait_job

SIM = os.environ.get("STOPBIT_SIM")

def sim_password(d, pw):
    """tools/n540.py's set_password, but with the salt /api/login reports: the simulator stubs login
    and always reports an empty salt (it keeps only the key), so the key must be derived from that."""
    d.load_key()
    nonce = d.get("/nonce").decode().strip()
    pad = hmac.new(d.key, b"newkey\n" + nonce.encode(), hashlib.sha256).digest()
    blob = bytes(x ^ y for x, y in zip(sb.derive(pw, b""), pad))
    d.auth("POST", "/api/password", f"salt=\nkey={blob.hex()}".encode(), nonce)

@unittest.skipUnless(SIM, "set STOPBIT_SIM=host:port of tests/sim/run.sh")
class Sim(unittest.TestCase):
    def test_end_to_end(self):
        d = n540.Device(SIM)
        sim_password(d, "sim-web-pw-1")                  # with the update key, as tools/n540.py passwd does
        tmp = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
        srv, ctx, url = start(tmp, {"STOPBIT_SCAN": SIM})
        try:
            c = AppClient(url); c.set_password("app-password-1"); c.sign_in("app-password-1")
            self.assertEqual(c.call("/api/units/scan")[1], {"found": 1})
            host = c.call("/api/units")[1]["units"][0]["host"]
            salt = c.call("/api/units/salt", {"host": host})[1]["salt"]
            n = c.nonce()
            enc = sb.xor_pad(c.key, b"unitkey\n", n, sb.derive("sim-web-pw-1", bytes.fromhex(salt)))
            self.assertEqual(c.call("/api/units/key", {"host": host, "enc": enc.hex()}, nonce=n)[0], 200)
            self.assertIsNotNone(c.call("/api/backups/now", {"host": host})[1]["taken"])
            img = bytearray(open(os.path.join(os.path.dirname(__file__), "..", "..", "build", "app.bin"), "rb").read())
            img[0x2A8:0x2C0] = b"manager-test".ljust(24, b"\0")
            r = c.call("/api/firmware/upload", body=bytes(img))[1]
            self.assertEqual(r["board"], "n540")
            j = wait_job(c, c.call("/api/firmware/install", {"hosts": [host], "board": "n540", "version": "manager-test"})[1]["job"], tries=1200)
            self.assertEqual(j["state"], "done", j)
            self.assertEqual(d.get_json("/status")["version"], "manager-test")
        finally:
            srv.shutdown(); srv.server_close()

if __name__ == "__main__":
    unittest.main()
