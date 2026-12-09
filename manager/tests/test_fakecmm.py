"""The fake CMM366A answers as the firmware's web code does (cmm366a/src/app)."""
import hashlib, http.client, json, re, time, unittest
import paths  # noqa: F401
import stopbitlib as sb
from fakecmm import FakeCmm, cmm_half, cmm_update_file

NAMES = ["writers", "line", "rs485_baud", "rs485_format", "rs485_timeout_ms", "rs485_turn_ms", "mqtt_host",
         "mqtt_port", "mqtt_user", "mqtt_prefix", "poll", "poll_s", "poll_unit", "relay_control", "input1",
         "input2", "usb_power"]


def raw(u, method, path, body=b"", headers=None):
    c = http.client.HTTPConnection(*u.addr.split(":"), timeout=10)
    try:
        c.request(method, path, body=body or None, headers=headers or {})
        r = c.getresponse()
        return r.status, r.getheader("Content-Type"), r.read()
    finally:
        c.close()


class Base(unittest.TestCase):
    def setUp(self):
        self.u = FakeCmm(version="cmm-1").__enter__()
        self.addCleanup(self.u.__exit__, None, None, None)
        self.d = sb.Device(self.u.addr, self.u.key)

    def post(self, path, body=b"", d=None):
        """(status, content-type, body) of a signed POST, a refusal included."""
        d = d or self.d
        nonce = d.nonce()
        hdr = {**sb.sign_headers(d.key, nonce, "POST", path, body), "Content-Length": str(len(body))}
        return raw(self.u, "POST", path, body, hdr)

    def config(self, text):
        st, _, body = self.post("/api/config", text.encode())
        return st, json.loads(body)


class Reads(Base):
    def test_status(self):
        s = self.d.get_json("/status")
        self.assertEqual(list(s), ["mode", "board", "version", "host", "mac", "ip", "uptime_ms", "boots",
                                   "running_slot", "slots", "crashes", "start", "loader"])
        self.assertEqual((s["mode"], s["board"], s["version"], s["ip"], s["boots"], s["running_slot"]),
                         ("app", "cmm366a", "cmm-1", "127.0.0.1", 1, 0))
        self.assertRegex(s["host"], r"^cmm366a-[0-9a-f]{6}$")
        self.assertRegex(s["mac"], r"^02(:[0-9a-f]{2}){5}$")
        self.assertEqual((s["crashes"], s["start"], s["loader"]), (0, "normal", "cmm-ldr-1"))
        self.assertEqual(s["slots"][0], {"valid": True, "seq": 1, "version": "cmm-1", "confirmed": True,
                                         "tries": 3, "dropped": False})
        self.assertEqual(s["slots"][1], {"valid": False, "seq": 0, "version": "", "confirmed": False,
                                         "tries": 0, "dropped": False})
        self.assertEqual(self.u.host, s["host"])
        self.assertEqual(FakeCmm(host="cmm366a-0a1b2c").host, "cmm366a-0a1b2c")

    def test_login_and_hardware(self):
        self.assertEqual(self.d.get_json("/api/login"),
                         {"password_set": True, "salt": self.u.salt.hex(), "update_key": False})
        self.u.password_set = False
        self.assertEqual(self.d.get_json("/api/login"), {"password_set": False, "salt": "", "update_key": False})
        self.assertEqual(self.d.get_json("/api/hardware"),
                         {"board": "cmm366a", "mcu": "STM32F205RE", "wifi": "EMC3290"})

    def test_settings_have_the_firmwares_defaults_in_its_order(self):
        text = self.d.get_json("/api/settings")["text"]
        self.assertEqual([l.split("=")[0] for l in text.splitlines()], NAMES)
        self.assertEqual(list(self.u.settings), NAMES)
        self.assertEqual(text, "writers=none\nline=rs485\nrs485_baud=9600\nrs485_format=8N1\nrs485_timeout_ms=1000\n"
                               "rs485_turn_ms=0\nmqtt_host=\nmqtt_port=1883\nmqtt_user=\nmqtt_prefix=homeassistant\n"
                               "poll=on\npoll_s=5\npoll_unit=1\nrelay_control=off\ninput1=off\ninput2=off\nusb_power=off\n")

    def test_api_status_shape(self):
        s = self.d.get_json("/api/status")
        self.assertEqual(list(s), ["fw", "host", "slot", "trial", "serial", "up", "boots", "boots_lost", "pw", "alarm",
                                   "wifi", "gw", "clients", "relay", "usb", "inputs", "mqtt"])
        self.assertEqual(list(s["wifi"]), ["state", "rssi", "ip", "restarts"])
        self.assertEqual(list(s["gw"]), ["line", "requests", "replies", "exceptions", "timeouts", "bad", "busy",
                                         "refused", "turned_away", "replaced", "idle_closed", "last_ms", "max_ms",
                                         "avg_ms"])
        self.assertEqual(list(s["clients"][0]), ["ip", "write"])
        self.assertEqual(list(s["inputs"][0]), ["use", "closed", "active"])
        self.assertEqual(list(s["mqtt"]), ["on", "up", "state", "why", "retry", "broker", "port", "user", "node",
                                           "published", "connects", "discovery", "entities", "poll"])
        self.assertEqual(list(s["mqtt"]["poll"]), ["on", "from", "online", "known", "age", "failed"])
        self.assertEqual((s["fw"], s["trial"], s["pw"], s["relay"], s["usb"], s["mqtt"]["on"]),
                         ("cmm-1", False, True, {"control": False, "on": False}, {"on": False}, False))
        self.assertEqual(len(s["inputs"]), 2)

    def test_api_status_follows_the_unit(self):
        self.u.relay_on = True
        self.u.slots[0]["confirmed"] = False
        self.u.settings.update(relay_control="on", mqtt_host="broker.example", usb_power="on", input1="closed")
        s = self.d.get_json("/api/status")
        self.assertEqual((s["trial"], s["relay"], s["usb"], s["inputs"][0]["use"], s["mqtt"]["on"], s["mqtt"]["broker"]),
                         (True, {"control": True, "on": True}, {"on": True}, "closed", True, "broker.example"))

    def test_library_one_entry_per_valid_slot(self):
        lib = self.d.get_json("/api/library")
        self.assertEqual((lib["spaces"], lib["job"], lib["percent"]), (2, "idle", 0))
        (im,) = lib["images"]
        self.assertEqual(list(im), ["version", "size", "seq", "kept", "tried", "running", "slot", "sha", "dropped"])
        half = cmm_half("cmm-1", 0)
        self.assertEqual((im["version"], im["size"], im["seq"], im["kept"], im["tried"], im["running"], im["slot"],
                          im["sha"], im["dropped"]),
                         ("cmm-1", len(half), 1, True, True, True, 0, hashlib.sha256(half).hexdigest(), False))

    def test_errors_are_json(self):
        for method, path, status, msg in (("GET", "/nope", 404, "not found"),
                                          ("GET", "/install", 405, "Use a signed POST."),
                                          ("POST", "/api/status", 405, "GET only."),
                                          ("POST", "/nope", 404, "not found")):
            st, ctype, body = raw(self.u, method, path, b"x" if method == "POST" else b"")
            self.assertEqual((st, ctype, json.loads(body)), (status, "application/json", {"ok": False, "error": msg}))


class Images(unittest.TestCase):
    def test_update_file_is_accepted_by_cmm_split(self):
        a, b = sb.cmm_split(cmm_update_file("cmm-7"))
        self.assertEqual((a, b), (cmm_half("cmm-7", 0), cmm_half("cmm-7", 1)))
        self.assertEqual(sb.image_identity(cmm_update_file("cmm-7")),
                         {"board": "cmm366a", "kind": "app", "version": "cmm-7"})
        self.assertGreaterEqual(len(a), 1024)
        self.assertLess(len(cmm_update_file("cmm-7")), 8192)
        self.assertNotEqual(cmm_half("cmm-7", 0), cmm_half("cmm-8", 0))


class Gate(Base):
    def test_nonce_stays_until_a_signed_request_passes(self):
        n = raw(self.u, "GET", "/nonce")
        self.assertRegex(n[2].decode(), r"^[0-9a-f]{32}\n$")
        self.assertEqual(n[1], "text/plain; charset=utf-8")
        self.assertEqual(self.d.nonce(), n[2].decode().strip())
        self.assertEqual(self.post("/api/check")[0], 200)
        self.assertNotEqual(self.d.nonce(), n[2].decode().strip())

    def test_no_password(self):
        self.u.password_set = False
        st, ctype, body = self.post("/api/check")
        self.assertEqual((st, ctype, json.loads(body)),
                         (409, "application/json", {"ok": False, "error": "No web password is set. Set one over USB with webpass."}))

    def test_bad_signature_counts_and_locks(self):
        self.u.lock_s = 1
        wrong = sb.Device(self.u.addr, b"\x01" * 32)
        for _ in range(4):
            st, _, body = self.post("/api/check", d=wrong)
            self.assertEqual((st, json.loads(body)["error"]), (401, "Bad signature: sign in again."))
        self.assertEqual(self.post("/api/check")[0], 200)      # a good one resets the count
        for _ in range(5):
            self.assertEqual(self.post("/api/check", d=wrong)[0], 401)
        st, _, body = self.post("/api/check")                   # locked: the good key is refused unchecked
        self.assertEqual(st, 429)
        self.assertRegex(json.loads(body)["error"], r"^Too many bad signatures\. Try again in [01] s\.$")
        n = self.d.nonce()
        time.sleep(1.1)
        self.assertNotEqual(self.d.nonce(), n)                  # the lock's end clears the nonce
        self.assertEqual(self.post("/api/check")[0], 200)

    def test_missing_signature_is_refused(self):
        self.d.nonce()
        self.assertEqual(raw(self.u, "POST", "/api/check", b"")[0], 401)

    def test_a_refusal_before_the_gate_leaves_the_nonce(self):
        n = self.d.nonce()
        self.assertEqual(raw(self.u, "POST", "/nope", b"")[0], 404)
        self.assertEqual(self.d.nonce(), n)
        self.u.password_set = False
        self.assertEqual(self.post("/api/check")[0], 409)
        self.assertEqual(self.d.nonce(), n)

    def test_posts_lists_what_passed(self):
        self.post("/api/check")
        self.post("/api/check", d=sb.Device(self.u.addr, b"\x01" * 32))
        self.post("/api/config", b"poll_s=7")
        self.assertEqual(self.u.posts, [("/api/check", ""), ("/api/config", "poll_s=7")])

    def test_verify_can_be_replaced(self):
        real, calls = self.u.verify, []
        self.u.verify = lambda *a: calls.append(a[0]) or real(*a)
        self.d.auth("POST", "/api/check")
        self.assertEqual(calls, ["/api/check"])


class Config(Base):
    def test_lines_apply(self):
        st, r = self.config("# a comment\r\n\r\nline=rs232\r\nrs485_baud=19200\nwriters=192.0.2.10, 192.0.2.0/24\nmqtt_host=broker.example\n")
        self.assertEqual((st, r), (200, {"ok": True}))
        self.assertEqual(self.u.settings["line"], "rs232")
        self.assertEqual(self.u.settings["rs485_baud"], "19200")
        self.assertEqual(self.u.settings["writers"], "192.0.2.10, 192.0.2.0/24")
        self.assertIn("mqtt_host=broker.example\n", self.d.get_json("/api/settings")["text"])
        self.assertEqual(self.config("writers=none")[0], 200)
        self.assertEqual(self.u.settings["writers"], "none")

    def test_errors_name_the_line_and_change_nothing(self):
        before = dict(self.u.settings)
        cases = [("line=rs485\nwifi_ssid=home\n", "line 2: wifi_ssid can't be set over the network"),
                 ("\nwifi_pass=secretpass", "line 2: wifi_pass can't be set over the network"),
                 ("module_baud=460800", "line 1: module_baud can't be set over the network"),
                 ("http_port=8080", "line 1: http_port can't be set over the network"),
                 ("mbtcp_port=503", "line 1: mbtcp_port can't be set over the network"),
                 ("bogus=1", "line 1: bogus can't be set over the network"),
                 ("poll_s=7\npoll_s=8", "line 2: poll_s is given twice"),
                 ("poll_s=7\nnoequals", "line 2: not name=value (or too long)"),
                 ("line=rs422", "line 1: line: rs485 or rs232"),
                 ("rs485_format=9N9", "line 1: rs485_format: one of 8N1 8E1 8O1 8N2"),
                 ("poll=maybe", "line 1: poll: on or off"),
                 ("relay_control=1", "line 1: relay_control: off or on"),
                 ("input1=up", "line 1: input1: off, closed or open"),
                 ("input2=up", "line 1: input2: off, closed or open"),
                 ("usb_power=1", "line 1: usb_power: on or off"),
                 ("rs485_baud=1000", "line 1: rs485_baud: 1200 2400 4800 9600 19200 38400 57600 115200"),
                 ("rs485_baud=fast", "line 1: expected a plain number"),
                 ("rs485_timeout_ms=10", "line 1: rs485_timeout_ms: 50 to 5000"),
                 ("rs485_turn_ms=1001", "line 1: rs485_turn_ms: 0 to 1000"),
                 ("rs485_turn_ms=70000", "line 1: number too large (max 65535)"),
                 ("mqtt_port=0", "line 1: mqtt_port: 1 to 65535"),
                 ("poll_s=3601", "line 1: poll_s: 1 to 3600"),
                 ("poll_unit=248", "line 1: poll_unit: 1 to 247"),
                 ("mqtt_host=a b", "line 1: mqtt_host: at most 64 characters: letters, digits, dots and dashes (empty turns MQTT off)"),
                 ("mqtt_prefix=/x", "line 1: mqtt_prefix: 1 to 32 characters: letters, digits, _ - and / (not first, last or twice in a row)"),
                 ("writers=nonsense", "line 1: writers: use addresses like 192.0.2.10 or subnets like 192.0.2.0/24, comma separated")]
        for text, msg in cases:
            st, r = self.config(text)
            self.assertEqual((st, r), (400, {"ok": False, "error": msg}), text)
            self.assertEqual(self.u.settings, before, text)

    def test_all_or_nothing(self):
        self.assertEqual(self.config("poll_s=9\nusb_power=on\nline=bad")[0], 400)
        self.assertEqual((self.u.settings["poll_s"], self.u.settings["usb_power"]), ("5", "off"))

    def mqtt_line(self, password, nonce):
        data = password.encode().ljust(64, b"\0")
        return "mqtt_pass_enc=" + (sb.xor_pad(self.u.key, b"mqttpw0\n", nonce, data[:32]) +
                                   sb.xor_pad(self.u.key, b"mqttpw1\n", nonce, data[32:])).hex()

    def send_mqtt(self, line, extra=""):
        n = self.d.nonce()
        text = extra + (line(n) if callable(line) else line)
        st, _, body = raw(self.u, "POST", "/api/config", text.encode(),
                          {**sb.sign_headers(self.d.key, n, "POST", "/api/config", text.encode()),
                           "Content-Length": str(len(text))})
        return st, json.loads(body)

    def test_mqtt_password(self):
        self.assertEqual(self.send_mqtt(lambda n: self.mqtt_line("s3cret, ok!", n), "mqtt_user=bob\n"), (200, {"ok": True}))
        self.assertEqual((self.u.mqtt_pass, self.u.settings["mqtt_user"]), ("s3cret, ok!", "bob"))
        self.assertEqual(self.send_mqtt(lambda n: self.mqtt_line("x" * 63, n))[0], 200)
        self.assertEqual(self.u.mqtt_pass, "x" * 63)
        self.assertNotIn("x" * 63, self.d.get_json("/api/settings")["text"])
        text = self.d.get_json("/api/settings")["text"]
        self.assertNotIn("mqtt_pass", text)

    def test_mqtt_password_refusals(self):
        bad = "mqtt_pass_enc: the MQTT password must be 1 to 63 printable characters."
        n0 = self.d.nonce()
        for line in (lambda n: self.mqtt_line("", n), lambda n: self.mqtt_line("a\x01b", n),
                     lambda n: self.mqtt_line("x" * 64, n), "mqtt_pass_enc=abcd",
                     "mqtt_pass_enc=" + "zz" * 64, "mqtt_pass_enc=" + "00" * 64):
            self.u.mqtt_pass = "old"
            st, r = self.send_mqtt(line, "poll_s=9\n")
            self.assertEqual((st, r), (400, {"ok": False, "error": bad}))
            self.assertEqual((self.u.mqtt_pass, self.u.settings["poll_s"]), ("old", "5"))
        self.assertNotEqual(n0, self.d.nonce())     # the signature was good each time: its nonce is used
        # padded under another nonce: garbage after decryption
        n = self.d.nonce()
        wrong = self.mqtt_line("hunter2", "f" * 32)
        text = wrong.encode()
        st, _, body = raw(self.u, "POST", "/api/config", text,
                          {**sb.sign_headers(self.d.key, n, "POST", "/api/config", text), "Content-Length": str(len(text))})
        self.assertEqual(st, 400)


class Relay(Base):
    def test_control_off_refuses(self):
        st, _, body = self.post("/api/relay", b"on")
        self.assertEqual((st, json.loads(body)), (409, {"ok": False, "error": "Relay control is off."}))
        self.assertFalse(self.u.relay_on)

    def test_on_and_off(self):
        self.config("relay_control=on")
        self.assertEqual(json.loads(self.post("/api/relay", b"on")[2]), {"ok": True, "on": True})
        self.assertTrue(self.u.relay_on)
        self.assertTrue(self.d.get_json("/api/status")["relay"]["on"])
        self.assertEqual(json.loads(self.post("/api/relay", b"off")[2]), {"ok": True, "on": False})
        st, _, body = self.post("/api/relay", b"maybe")
        self.assertEqual((st, json.loads(body)["error"]), (400, "on or off"))

    def test_control_off_releases_the_relay(self):
        self.config("relay_control=on")
        self.post("/api/relay", b"on")
        self.assertEqual(self.config("poll_s=9"), (200, {"ok": True}))       # another line leaves it on
        self.assertTrue(self.u.relay_on)
        self.assertEqual(self.config("relay_control=off"), (200, {"ok": True}))
        self.assertFalse(self.u.relay_on)
        self.assertEqual(self.d.get_json("/api/status")["relay"], {"control": False, "on": False})


class Password(Base):
    def test_change(self):
        salt, new = b"\x07" * 16, sb.derive("new-pw", b"\x07" * 16)
        n = self.d.nonce()
        body = f"salt={salt.hex()}&key={sb.xor_pad(self.u.key, b'newkey' + b'\n', n, new).hex()}".encode()
        self.assertEqual(self.d.auth("POST", "/api/password", body, nonce=n).strip(), b'{"ok":true}')
        self.assertEqual(self.d.get_json("/api/login")["salt"], salt.hex())
        self.assertEqual(self.post("/api/check")[0], 401)       # the old key no longer signs
        self.assertEqual(self.post("/api/check", d=sb.Device(self.u.addr, new))[0], 200)

    def test_malformed(self):
        st, _, body = self.post("/api/password", b"salt=00&key=00")
        self.assertEqual((st, json.loads(body)["error"]), (400, "Malformed password request."))


class Install(Base):
    def setUp(self):
        super().setUp()
        self.u.restart_delay, self.u.down_s = 0.1, 0.2

    def test_install_and_confirm_end_to_end(self):
        before = self.d.get_json("/status")["boots"]
        slot = sb.install_app(self.d, cmm_update_file("cmm-2"))
        self.assertEqual(slot, 1)
        s = sb.confirm_started(self.d, "cmm-2", slot, before)
        self.assertEqual((s["running_slot"], s["version"], s["boots"], s["mode"]), (1, "cmm-2", before + 1, "app"))
        s = self.d.get_json("/status")
        self.assertEqual(s["slots"][1]["confirmed"], True)
        self.assertEqual(s["slots"][1]["seq"], 2)
        self.assertEqual([p for p, _ in self.u.posts], ["/install/begin", "/install", "/confirm"])
        lib = self.d.get_json("/api/library")["images"]
        self.assertEqual([(i["slot"], i["version"], i["running"], i["kept"]) for i in lib],
                         [(0, "cmm-1", False, True), (1, "cmm-2", True, True)])
        self.assertEqual(lib[1]["sha"], hashlib.sha256(cmm_half("cmm-2", 1)).hexdigest())
        self.assertFalse(self.d.get_json("/api/status")["trial"])

    def test_new_image_is_on_trial_until_confirmed(self):
        self.post("/install/begin")
        self.post("/install", cmm_half("cmm-2", 1))
        self.wait_boots(2)
        s = self.d.get_json("/status")
        self.assertEqual((s["version"], s["running_slot"], s["start"]), ("cmm-2", 1, "trial"))
        self.assertEqual((s["slots"][1]["confirmed"], s["slots"][1]["tries"]), (False, 2))
        self.assertTrue(self.d.get_json("/api/status")["trial"])
        st, _, body = self.post("/install/begin")           # not while on trial
        self.assertEqual((st, json.loads(body)["error"]), (409, "The running firmware is on trial: confirm it or roll back first."))

    def test_unit_is_unreachable_during_the_restart(self):
        self.u.restart_delay, self.u.down_s = 0.05, 0.4
        self.post("/install/begin")
        n = self.d.nonce()
        img = cmm_half("cmm-2", 1)
        self.d.auth("POST", "/install", img, nonce=n)
        time.sleep(0.2)
        self.assertEqual(raw(self.u, "GET", "/status")[0], 503)
        self.assertEqual(raw(self.u, "POST", "/api/check")[0], 503)
        time.sleep(0.5)
        self.assertEqual(raw(self.u, "GET", "/status")[0], 200)

    def test_begin_names_the_spare_slot_and_erases_it(self):
        st, ctype, body = self.post("/install/begin")
        self.assertEqual((st, ctype, body), (200, "text/plain; charset=utf-8", b"ok slot=1\n"))
        self.u.slots[1].update(self.u._record(cmm_half("cmm-9", 1), 5, "cmm-9", True))
        self.post("/install/begin")
        self.assertEqual(self.d.get_json("/status")["slots"][1]["valid"], False)
        self.assertEqual(len(self.d.get_json("/api/library")["images"]), 1)

    def test_install_refusals(self):
        st, _, body = self.post("/install", cmm_half("cmm-2", 1))
        self.assertEqual((st, json.loads(body)["error"]), (409, "Call /install/begin first."))
        wrong = [cmm_half("cmm-2", 0),                               # linked for the other slot
                 b"x" * 2000,                                        # no magic
                 cmm_half("cmm-2", 1, size=1100)[:-4]]              # end address beyond the body
        for img in wrong:
            self.post("/install/begin")
            st, _, body = self.post("/install", img)
            self.assertEqual((st, json.loads(body)["error"]), (400, "Not a CMM366A app image for this slot."), len(img))
            self.assertEqual(self.post("/install", cmm_half("cmm-2", 1))[0], 409)     # begin again after a failure
        self.post("/install/begin")
        st, _, body = self.post("/install", cmm_half("cmm-2", 1)[:700])     # too short to be an image: begin stands
        self.assertEqual((st, json.loads(body)["error"]), (400, "Not a CMM366A app image for this slot."))
        st, _, body = self.post("/install", cmm_half("cmm-2", 1, size=256 * 1024 + 4))
        self.assertEqual((st, json.loads(body)["error"]), (413, "The image is larger than the slot."))
        self.assertEqual(self.d.get_json("/status")["boots"], 1)

    def test_relay_blocks_install_and_rollback(self):
        self.u.relay_on = True
        relay = "The relay is on: an update restarts the unit, which releases it. Switch the relay off first."
        for path, body in (("/install/begin", b""), ("/rollback", b"sha=" + b"0" * 64)):
            st, _, out = self.post(path, body)
            self.assertEqual((st, json.loads(out)["error"]), (409, relay), path)
        self.u.relay_on = False
        self.post("/install/begin")
        self.u.relay_on = True
        st, _, out = self.post("/install", cmm_half("cmm-2", 1))
        self.assertEqual((st, json.loads(out)["error"]), (409, relay))

    def test_restart_waits_for_the_relay(self):
        self.u.settings["relay_control"] = "on"
        self.post("/install/begin")
        self.post("/install", cmm_half("cmm-2", 1))
        self.assertTrue(self.u.restart_pending)
        self.u.relay_on = True
        time.sleep(0.4)
        self.assertEqual(self.d.get_json("/status")["boots"], 1)
        st, _, out = self.post("/rollback", b"sha=" + b"0" * 64)
        self.assertEqual((st, json.loads(out)["error"]), (409, "The unit restarts once the relay is off."))
        self.post("/api/relay", b"off")
        self.wait_boots(2)
        self.assertEqual(self.d.get_json("/status")["running_slot"], 1)

    def test_relay_control_off_lets_a_waiting_restart_go(self):
        self.u.settings["relay_control"] = "on"
        self.post("/install/begin")
        self.post("/install", cmm_half("cmm-2", 1))
        self.u.relay_on = True
        time.sleep(0.4)
        self.assertEqual(self.d.get_json("/status")["boots"], 1)
        self.config("relay_control=off")                     # releases the relay: the restart goes ahead
        self.wait_boots(2)
        self.assertEqual(self.d.get_json("/status")["running_slot"], 1)

    def test_a_second_install_while_restarting(self):
        self.u.restart_delay = 5
        self.post("/install/begin")
        self.post("/install", cmm_half("cmm-2", 1))
        nonce = self.d.nonce()
        for path in ("/install/begin", "/install", "/rollback"):
            st, _, out = self.post(path, b"sha=" + b"0" * 64)
            self.assertEqual((st, json.loads(out)["error"]), (409, "The unit is restarting."), path)
        self.assertEqual(self.d.nonce(), nonce)             # refused before the gate

    def install_and_confirm(self):
        self.post("/install/begin")
        self.post("/install", cmm_half("cmm-2", 1))
        self.wait_boots(2)
        self.assertEqual(self.post("/confirm")[0], 200)

    def wait_boots(self, n):
        end = time.time() + 5
        while time.time() < end:
            if raw(self.u, "GET", "/status")[0] == 200 and self.d.get_json("/status")["boots"] >= n:
                return
            time.sleep(0.05)
        self.fail("no restart")

    def test_rollback(self):
        self.install_and_confirm()
        sha = self.d.get_json("/api/library")["images"][0]["sha"]
        st, ctype, body = self.post("/rollback", b"sha=" + sha.encode())
        self.assertEqual((st, ctype, body), (200, "text/plain; charset=utf-8", b"ok slot=0\n"))
        s = sb.wait_back(self.d, boots=2)           # the Manager's own wait, on a restart into the older slot
        self.assertEqual((s["running_slot"], s["version"], s["boots"]), (0, "cmm-1", 3))
        self.assertEqual((s["slots"][1]["dropped"], s["slots"][0]["dropped"]), (True, False))
        im = self.d.get_json("/api/library")["images"]
        self.assertEqual([(i["slot"], i["running"], i["dropped"]) for i in im], [(0, True, False), (1, False, True)])
        sha1 = im[1]["sha"]                                   # a dropped slot can't be started again
        st, _, out = self.post("/rollback", b"sha=" + sha1.encode())
        self.assertEqual((st, json.loads(out)["error"]),
                         (409, "That firmware was never confirmed, or was dropped: it can't be started again."))

    def test_start_says_how_this_boot_began(self):
        self.assertEqual(self.d.get_json("/status")["start"], "normal")
        self.install_and_confirm()
        s = self.d.get_json("/status")
        self.assertEqual((s["start"], s["slots"][1]["confirmed"]), ("trial", True))     # kept until a restart
        self.assertFalse(self.d.get_json("/api/status")["trial"])
        sha = self.d.get_json("/api/library")["images"][0]["sha"]
        self.post("/rollback", b"sha=" + sha.encode())
        self.wait_boots(3)
        self.assertEqual(self.d.get_json("/status")["start"], "normal")                 # into a kept slot

    def test_rollback_refusals(self):
        self.install_and_confirm()
        for body in (b"sha=" + b"0" * 64, b"sha=short", b"", b"sha=" + hashlib.sha256(cmm_half("cmm-2", 1)).hexdigest().encode()):
            st, _, out = self.post("/rollback", body)       # the last is the running slot's own image
            self.assertEqual((st, json.loads(out)["error"]), (404, "No kept firmware has that checksum."), body)
        self.u.slots[0]["confirmed"] = False
        sha = self.d.get_json("/api/library")["images"][0]["sha"]
        self.assertEqual(self.post("/rollback", b"sha=" + sha.encode() + b"\n")[0], 409)

    def test_confirm_marks_the_running_slot(self):
        self.u.slots[0]["confirmed"] = False
        st, ctype, body = self.post("/confirm")
        self.assertEqual((st, ctype, json.loads(body)), (200, "application/json", {"ok": True}))
        self.assertTrue(self.d.get_json("/status")["slots"][0]["confirmed"])


if __name__ == "__main__":
    unittest.main()
