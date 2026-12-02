import json, unittest
import paths  # noqa: F401
import stopbitlib as sb
from fakeunit import FakeUnit

class T(unittest.TestCase):
    def test_signed_config_and_settings(self):
        with FakeUnit(ports=8, board="n580") as u:
            d = sb.Device(u.addr, u.key)
            self.assertEqual(d.get_json("/status")["host"], u.host)
            self.assertTrue(u.host.startswith("n580-"))
            self.assertEqual(json.loads(d.auth("POST", "/api/config", b"port3.baud=19200")), {"net_pending": False})
            self.assertIn("port3.baud=19200\n", d.get_json("/api/settings")["text"])
            self.assertIn("port8.ip=\n", d.get_json("/api/settings")["text"])
    def test_bad_signature_and_nonce_reuse(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, b"\0" * 32)
            with self.assertRaises(sb.GatewayError) as e:
                d.auth("POST", "/api/check")
            self.assertEqual(e.exception.status, 401)
            good = sb.Device(u.addr, u.key)
            n = good.nonce()
            good.auth("POST", "/api/check", nonce=n)
            with self.assertRaises(sb.GatewayError):
                good.auth("POST", "/api/check", nonce=n)
    def test_one_nonce_for_everyone_like_the_gateway(self):
        with FakeUnit() as u:
            a, b = sb.Device(u.addr, u.key), sb.Device(u.addr, u.key)
            n = a.nonce()
            self.assertEqual(b.nonce(), n)                    # handed to everyone until it is used
            b.auth("POST", "/api/check", nonce=n)             # b signs with it first
            with self.assertRaises(sb.GatewayError) as e:
                a.auth("POST", "/api/check", nonce=n)         # so a's request fails
            self.assertEqual(e.exception.status, 401)
            m = a.nonce()
            self.assertNotEqual(m, n)                         # a new one after the use
            with self.assertRaises(sb.GatewayError):
                sb.Device(u.addr, b"\0" * 32).auth("POST", "/api/check", nonce=m)
            self.assertEqual(a.nonce(), m)                    # a refused request leaves it (src/http/http.c)
            self.assertEqual(a.auth("POST", "/api/check", nonce=m), b"{}")
    def test_unknown_key_is_all_or_nothing(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, u.key)
            with self.assertRaises(sb.GatewayError) as e:
                d.auth("POST", "/api/config", b"port1.baud=300\nport1.bogus=1")
            self.assertEqual(e.exception.status, 400)
            self.assertEqual(u.settings["port1.baud"], "9600")
    def test_net_pending_and_keep(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, u.key)
            self.assertTrue(sb.load_lines(d, ["net.mode=static", "net.ip=10.20.0.9"]))
            d.auth("POST", "/api/keep")
            self.assertFalse(d.get_json("/api/state")["net_pending"])
    def test_install_restarts_with_new_version(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, u.key)
            img = bytearray(0x400); img[0x2A0:0x2A4] = b"N5AP"; img[0x2A8:0x2B0] = b"newver\0\0"
            before = d.get_json("/status")["boots"]
            slot = sb.install_app(d, bytes(img))
            s = sb.confirm_started(d, "newver", slot, before)
            self.assertEqual((s["version"], s["running_slot"], u.confirmed), ("newver", slot, True))
    def test_login_without_update_key(self):
        with FakeUnit(update_key=False) as u:
            self.assertIs(sb.Device(u.addr).get_json("/api/login")["update_key"], False)

    def test_config_keeps_device_name(self):
        with FakeUnit() as u:
            d = sb.Device(u.addr, u.key)
            d.auth("POST", "/api/config", b"port1.baud=300")
            self.assertIn("device.name=fake\n", d.get_json("/api/settings")["text"])
    def test_devices_shape_and_find(self):
        with FakeUnit(ports=8) as u:
            d = sb.Device(u.addr, u.key)
            sb.load_lines(d, ["port2.enabled=1", "port2.mode=modbus", "dev1.profile=eg4-bms"])
            j = d.get_json("/api/devices")
            self.assertEqual((j["profiles"], j["line_use"], j["find"]), (["eg4-bms"], [0, 0, 0, 0], None))
            self.assertEqual((j["devices"][0]["n"], j["devices"][0]["port"]), (1, 1))
            self.assertEqual(d.auth("POST", "/api/devices/find", b"port=2\nprofile=eg4-bms"), b"{}")
            self.assertEqual(d.get_json("/api/devices")["find"]["port"], 2)
            self.assertEqual(len(u.find_started), 1)
            with self.assertRaises(sb.GatewayError) as e:
                d.auth("POST", "/api/devices/find", b"port=3\nprofile=eg4-bms")
            self.assertEqual((e.exception.status, str(e.exception).endswith("Port 3 is off, or not a Modbus gateway")), (400, True))

if __name__ == "__main__":
    unittest.main()
