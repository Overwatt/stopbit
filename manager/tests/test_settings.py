import unittest
import paths  # noqa: F401
from stopbit_manager import settings as S

def unit(ports, devs=()):
    t = "device.name=x\nnet.mode=dhcp\n"
    for i in range(1, ports + 1):
        t += f"port{i}.name=\nport{i}.mode=server\nport{i}.baud=9600\nport{i}.local_port={4000+i}\nport{i}.listen_only=0\nport{i}.ip=\n"
    for n in range(1, 17):
        d = dict(devs).get(n)
        t += f"dev{n}.profile=\n" if not d else "".join(f"dev{n}.{k}={v}\n" for k, v in d.items())
    return S.parse(t)

class T(unittest.TestCase):
    def test_parse_views(self):
        c = unit(2, {3: {"profile": "eg4-bms", "name": "bms", "label": "", "port": "2", "address": "4",
                         "enabled": "1", "controls": "0", "ids": "own", "prefix": ""}})
        self.assertEqual([p["n"] for p in S.ports(c)], [1, 2])
        self.assertEqual(S.ports(c)[1]["baud"], "9600")
        self.assertEqual([(d["n"], d["port"]) for d in S.devices(c)], [(3, "2")])
        self.assertEqual(S.free_devices(c)[:3], [1, 2, 4])
    def test_changes_and_diff(self):
        c = unit(2)
        self.assertEqual(S.changes(c, {"port2.baud": "19200", "port1.baud": "9600"}), ["port2.baud=19200"])
        with self.assertRaises(ValueError):
            S.changes(c, {"port9.baud": "1"})
        self.assertEqual(S.diff(c, ["port2.baud=19200"]), [{"key": "port2.baud", "before": "9600", "after": "19200"}])
    def test_copy_port_drops_ip_and_conflicting_tcp_port(self):
        src = unit(8); src["port6.ip"] = "10.20.0.16"; src["port6.baud"] = "115200"; src["port6.local_port"] = "4002"
        dst = unit(4)
        lines = S.copy_port(src, 6, dst, 3, False)
        self.assertIn("port3.baud=115200", lines)
        self.assertFalse(any(l.startswith("port3.ip=") for l in lines))
        self.assertFalse(any(l.startswith("port3.local_port=") for l in lines))   # 4002 is port 2's on dst
        src["port6.local_port"] = "4999"
        self.assertIn("port3.local_port=4999", S.copy_port(src, 6, dst, 3, False))
    def test_copy_port_with_devices(self):
        d = {"profile": "eg4-bms", "name": "bms", "label": "", "port": "6", "address": "4", "enabled": "1",
             "controls": "0", "ids": "own", "prefix": ""}
        src = unit(8, {1: d}); dst = unit(4, {1: dict(d, port="1")})
        lines = S.copy_port(src, 6, dst, 3, True)
        self.assertIn("dev2.profile=eg4-bms", lines)
        self.assertIn("dev2.port=3", lines)
        full = unit(4, {n: dict(d, port="1") for n in range(1, 17)})
        with self.assertRaises(ValueError):
            S.copy_port(src, 6, full, 3, True)
    def test_copy_port_room_error_names_the_destination(self):
        d = {"profile": "eg4-bms", "name": "bms", "label": "", "port": "6", "address": "4", "enabled": "1",
             "controls": "0", "ids": "own", "prefix": ""}
        src = unit(8, {1: d, 2: d}); dst = unit(4, {n: dict(d, port="1") for n in range(1, 16)})
        with self.assertRaises(ValueError) as cm:
            S.copy_port(src, 6, dst, 1, True, dst_name="unit-b")
        self.assertEqual(str(cm.exception), "unit-b has room for 1 more devices, the port has 2")

if __name__ == "__main__":
    unittest.main()
