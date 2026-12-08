"""Two fake gateways, a fake CMM366A and the app on 127.0.0.1, for working on the page in a browser.

    python3 manager/tests/devserver.py [--port 8088] [--data DIR]

Prints the page's address, the units' web password and two app images to upload. The units are
fakeunit.FakeUnit with a little life added: readings on their devices, traffic on their ports and a
search that finds two addresses. Nothing here talks to a real gateway. Ctrl-C stops it."""
import argparse
import os
import tempfile
import time

import paths  # noqa: F401
from fakecmm import FakeCmm, cmm_update_file
from fakeunit import FakeUnit
from stopbit_manager import server
from stopbit_manager.config import Config

PASSWORD = "pw-unit"


class DevUnit(FakeUnit):
    def devices(self):
        out, t = super().devices(), time.time()
        for d in out:
            d.update(online=d["enabled"], polls=int(t) % 10000, misses=1, ago_ms=1200, model="Demo battery", maker="Example",
                     values=[["soc", "State of charge", 80 + int(t / 10) % 20, "%"],
                             ["voltage", "Voltage", round(52 + t % 7 / 10, 1), "V"],
                             ["state", "State", "charging", ""]])
        return out

    def get(self, path):
        r = super().get(path)
        if path == "/api/state" and r:
            n = int(time.time())
            for i, p in enumerate(r[1]["ports"]):
                p.update(serial_rx=n % 100000 * (i + 1), serial_tx=n % 50000 * (i + 1), peers=i % 3)
        return r

    def start_find(self, text):
        status, body = super().start_find(text)
        if status == 200:
            self.find["found"] = [a for a in (self.find["from"] + 1, self.find["from"] + 3) if a <= self.find["to"]]
        return status, body


class DevCmm(FakeCmm):
    """A FakeCmm whose status moves: its uptime runs from the start, requests count up, the signal wanders."""
    def status_json(self):
        r, t = super().status_json(), time.time()
        r["gw"]["requests"] = r["up"] * 2 + 120
        r["gw"]["replies"] = r["gw"]["requests"] - 2
        r["wifi"]["rssi"] = -58 + int(t / 5) % 9 - 4
        return r


def seed(u, lines):
    ok, msg, _ = u.apply_config("\n".join(lines))
    assert ok, msg


def image(magic, version):
    b = bytearray(0x1000)
    b[0x2A0:0x2A4] = magic
    b[0x2A8:0x2A8 + len(version)] = version.encode()
    return bytes(b)


def main():
    ap = argparse.ArgumentParser(description="Two fake units and the app on 127.0.0.1.")
    ap.add_argument("--port", type=int, default=8088, help="the app's port (default 8088)")
    ap.add_argument("--data", help="the app's data directory (default: a new temporary one)")
    a = ap.parse_args()
    data = a.data or tempfile.mkdtemp(prefix="stopbit-dev-")
    one = DevUnit(ports=4, board="n540", password=PASSWORD, version="2026.48.3").__enter__()
    two = DevUnit(ports=8, board="n580", password=PASSWORD, version="2026.48.3", update_key=False).__enter__()
    cmm = DevCmm(password=PASSWORD, version="cmm-1").__enter__()
    seed(one, ["port1.name=inverter", "port1.enabled=1", "port1.mode=modbus", "port2.name=meter", "port2.enabled=1",
               "port3.name=bus tap", "port3.enabled=1", "port3.listen_only=1",
               "dev1.profile=eg4-bms", "dev1.name=bms1", "dev1.label=Battery 1", "dev1.port=1", "dev1.address=2"])
    seed(two, ["port1.name=meters", "port1.enabled=1", "port1.mode=modbus", "port5.name=spare"])
    images = tempfile.mkdtemp(prefix="stopbit-dev-images-")
    files = []
    for magic, name in ((b"N5AP", "n540"), (b"N8AP", "n580")):
        p = os.path.join(images, f"{name}-2026.49.0.bin")
        with open(p, "wb") as f:
            f.write(image(magic, "2026.49.0"))
        files.append(p)
    cmm_file = os.path.join(images, "cmm366a-cmm-2.bin")
    with open(cmm_file, "wb") as f:
        f.write(cmm_update_file("cmm-2"))
    cfg = Config.from_env({"STOPBIT_DATA": data, "STOPBIT_PORT": str(a.port), "STOPBIT_HOST": "127.0.0.1",
                           "STOPBIT_SCAN": f"{one.addr},{two.addr},{cmm.addr}", "STOPBIT_BACKUP_AT": ""})
    ctx = server.build_context(cfg)
    srv = server.make_server(cfg, ctx)
    ctx.units.scan(cfg.scan)                   # found before the page first asks
    ctx.units.start_poller()
    print(f"Stopbit Manager (fake units): http://127.0.0.1:{srv.server_address[1]}/", flush=True)
    print(f"  units: {one.host} at {one.addr} (has an update key), {two.host} at {two.addr}")
    print(f"  CMM366A: {cmm.host} at {cmm.addr}")
    print(f"  their web password: {PASSWORD}")
    print(f"  app images to upload: {files[0]}, {files[1]}")
    print(f"  CMM366A update file to upload: {cmm_file}")
    print(f"  data: {data}", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        one.__exit__(None, None, None)
        two.__exit__(None, None, None)
        cmm.__exit__(None, None, None)


if __name__ == "__main__":
    main()
