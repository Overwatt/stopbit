# CMM366A open firmware

Replacement firmware for the SmartGen CMM366A-WiFi, a small box that links a generator
controller (here an HSC941) to WiFi. The stock firmware talks to the vendor's cloud. This
firmware stays on the local network:

- a **Modbus TCP gateway** on port 502: clients on the LAN reach the controller's Modbus RTU
  (RS485, or RS232 by a setting), one request on the line at a time;
- **MQTT** to your broker, with **Home Assistant discovery**: the controller's 110 values and a
  "Controller link" show up as a "Generator" device, and the CMM's own health as a "CMM366A"
  device;
- a **settings page** on port 80, and a **USB console**, to set it up.

Project 1 was the gateway; project 2 added MQTT with Home Assistant discovery; then a setting
let the controller's line use the RS232 port; project 3 added a loader with two firmware slots,
so the firmware can be updated over WiFi, safely.
The hardware findings are in [NOTES.md](NOTES.md); the design is in
[docs/superpowers/specs/](docs/superpowers/specs/).

## Safety

- **Writes reach the controller only from listed addresses.** A client may write (anything but
  function codes 1, 2, 3, 4 and 43/14) only if its IP is in the write list. With the list empty,
  nobody may write. Others get exception 01, and the request never reaches the controller.
- **The firmware's own Modbus requests are two reads,** FC01 coils 0 to 87 and FC03 registers
  0x0007 to 0x0041, to `poll_unit`, and only while a broker is set and `poll` is on. Nothing
  from MQTT can make it send anything else: it subscribes only to Home Assistant's status topic,
  the USB power's command topic, which reaches only the USB port's 5 V, and, while
  `relay_control` is on, the relay's command topic, which reaches only the relay.
- **The relay (PC0) is driven only while `relay_control` is on,** and it is off after every
  start. With `relay_control off` (the default) the firmware never drives it.
- **The USB host port's 5 V (PC8) follows `usb_power`,** off by default. That is all the
  firmware does with the type-A port: no USB data. The console's type-B port is a separate
  port; PC8 doesn't power it.
- **The inputs (PA6, PA7) are read only.** The firmware never drives them, and they change
  nothing but what it reports: not the relay, not the controller's line.
- **One serial port at a time.** With `line rs232`, the RS485 transceiver is held in receive and
  the firmware never drives the RS485 bus. With `line rs485` (the default), the RS232 port is
  never driven.
- The WiFi password, the web password and the MQTT password are never shown, by the console or
  the page.
- **MQTT is plain** (no TLS): the broker's password crosses the network readable. Use a broker
  on a network you trust.
- A debug build (`-DFW_DEBUG=ON`) adds `modlog`, which hides passwords and client data as it
  records the module's bytes. That relies on following the module's byte stream: if the stream
  is damaged (a lost byte), client data, page requests included, can be recorded as text. Use a
  debug build on the bench only, never with passwords you care about. Its parser also keeps the
  first 40 bytes of the module's echo of the join command (the network name and the start of
  the WiFi password) in RAM; they are never printed.
- The firmware wipes its copies of secrets once used: the typed line, the console's print
  buffer, the parsed page requests, the settings copies. Some buffers keep the last traffic
  until newer traffic overwrites it:
  - TinyUSB's USB serial buffers, which can't be wiped (1 KB in, 4 KB out): what was last typed
    and printed, the password `webpass new` shows once included;
  - the module's send path (the 2 KB serial ring): the last commands, among them the join
    command `AT+WJAP=` with the WiFi password, and the MQTT login (with its password) after
    each connect, until about 2 KB more has gone to the module;
  - the module's receive path (the 2 KB serial ring and the AT parser's buffer): the module's
    echo of that join command, and the page's last requests.
- **Updates are safe to fail.** A loader in the first flash sector keeps two firmware slots. A
  new image that doesn't prove itself over the network goes back to the old one. See
  [Updating over the network](#updating-over-the-network).
- **The web password can install firmware, which is full control** of the unit. Treat it as the
  unit's master key, and use a strong one.
- A generator can start. Point write tests at a test device, never at a live controller.

## Build

Needs CMake, Ninja and the Arm GNU toolchain (15.3; `cmake/gcc-arm-none-eabi.cmake` looks in
`toolchain/` first, then the PATH). CMSIS and TinyUSB are fetched at configure time.

    cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake
    ninja -C build                    # the files below, and the bring-up console
    tests/host.sh                     # the unit tests, on the computer (ASan, UBSan)

The build makes, in `build/`:

- `cmm366a-loader.bin`: the loader (sector 0, under 16 KB).
- `cmm366a-a.bin` and `cmm366a-b.bin`: the app, linked twice, for slot A (`0x0800C000`) and slot
  B (`0x08040000`). Each must be 208 KB or less.
- `cmm366a-update.bin`: slot A's image, then slot B's. For network updates.
- `cmm366a-factory.bin`: for USB: the loader, slot A's record, a blank record for slot B, and
  slot A's image.

The version is the release tag when built from one, else the short commit, with `-dirty` for a
changed tree, as on the gateway. It is set when CMake configures, so configure again after a
commit. Each slot's link is checked by `tools/check_ramfunc.py` (the code that runs from RAM
while flash is written must not touch flash).

Add `-DFW_DEBUG=ON` to the first line for a debug build: it adds the console commands `modlog`
and `module off`, and `status` says "debug build". Its app's version ends in `-debug`, and a test
build's (`-DFW_TEST_HANG=ON`, which adds `hang`) in `-hang`, so neither shares a version with the
normal build. The loader keeps the plain version. With both options on a changed tree the
version is too long and CMake stops: commit first.

## Flash

### Over USB

With the ROM bootloader (DFU); no programmer needed. This is the only way to write the loader,
so it is for the first install and for a unit that can't start.

    tools/flash_dfu.sh build/cmm366a-factory.bin

It asks the running firmware to restart into the bootloader (the console's `dfu` command, which
goes through the loader), then runs `dfu-util`, and fails if `dfu-util` does. It writes the
loader and slot A. It should keep the settings and the web password (both are in the EEPROM) and
the boot count (backup registers 0 and 1), because DfuSe erases only sectors 0 to 5. Not yet
checked on the board. Slot B is left empty. It refuses any file that doesn't start with the loader
(`"CMLD"` at `0x2A0`), because an update file or a bare app written at `0x08000000` would leave
the board unable to start. `--any` skips the check, for `build/bringup.bin`:

    tools/flash_dfu.sh --any build/bringup.bin

If the firmware doesn't answer, start the bootloader by hand: hold the button (it is also BOOT0)
and pulse NRST (pin 7) to ground. A USB replug alone doesn't do it: the supercap keeps the chip
powered through it. A unit with no intact image goes to the ROM bootloader by itself, with no
button.

**Back up first.** The first start of this firmware erases the stock settings in the EEPROM
(stock's network, cloud and alarm settings). Save the stock flash and EEPROM before you flash.

### Updating over the network

Once the factory file is on the unit, updates go over WiFi. Put the web password in a file, then:

    tools/update.py cmm366a-1a2b3c build/cmm366a-update.bin --password-file pw.txt

`HOST` is the unit's address or name (for example `192.0.2.20`). The tool signs each request
with the web key, and never prints the password or the key. It:

1. asks the unit to erase its spare slot (`/install/begin`; about 2 s, at most about 5 s);
2. sends the half of the update file for that slot (`/install`), and the unit checks it and
   restarts;
3. waits for the unit, checks that it runs the new version in the new slot;
4. confirms it (`/confirm`).

The unit's WiFi module now and then fails to send one reply (NOTES.md). The tool asks again
when no answer comes: up to 3 times for a step that may be repeated, and for the image it first
reads `/status` to see whether the unit took it. An install then takes 15 to 20 s longer.

Options:

- `--no-confirm` stops before step 4. The new image stays on trial: the unit restarts 3 minutes
  after each start of it, and after 3 starts goes back to the old image.
- `--rollback`: `tools/update.py cmm366a-1a2b3c --rollback --password-file pw.txt` goes back to
  the other slot, then confirms it.
- `--confirm`: `tools/update.py cmm366a-1a2b3c --confirm --password-file pw.txt` only confirms the
  running image, for one left on trial. If it is already confirmed, it says so.

Give exactly one of the file, `--rollback` and `--confirm`.

Check with `fw` on the console, or `GET /status` (`running_slot`, `slots`).

An update is refused (409) while the relay is on, because the restart releases the relay and
that may stop the generator. Switch the relay off first. It is also refused while the running
image is on trial (confirm it or roll back first), while another update is under way, and while
a restart is pending.

The Stopbit Manager manages CMM366A units too: it installs the update file, confirms it and rolls
back, with the same refusals. See the CMM366A section of [manager/README.md](../manager/README.md).

### How the unit keeps from failing

- **Two slots.** An update is written to the slot that is not running. The running image is
  never touched.
- **Trial.** A new image is on trial until it is confirmed over the network. If it isn't
  confirmed within 3 minutes of starting, the unit restarts itself (once the relay is off). The
  image gets 3 starts; after that the old image starts again. So a new image that starts but
  can't be reached goes back to the old one by itself, in about 10 minutes.
- **Crashes.** The loader counts starts that didn't reach 30 s up. After 5 in a row, a confirmed
  image is dropped and the other slot starts, if it is usable.
- **Last resort.** With no usable slot, the loader starts the newest intact one, even a dropped
  one, and the unit then doesn't restart it after 3 minutes. With none intact, even when checked
  again at the slower reset clock, it goes to the ROM's USB bootloader.
- **A cut-off upload** leaves the spare slot with no record: it is never started, and the
  running image carries on.
- **Only USB replaces the loader.** The network never writes sector 0.

### If something goes wrong

- **An update is refused.** Read the message. "The relay is on": switch the relay off first.
  "On trial": run `--confirm`, or `--rollback`. "Restarting": wait and try again. Too big, not a
  CMM366A image, or hash: the file is wrong or damaged; make it again. `--rollback` with 404:
  the other slot keeps no image to go back to.
- **An install didn't confirm.** Run `--confirm` if the unit runs the new image; it restarts 3
  minutes after each start until then. If you do nothing, it goes back to the old image by itself
  after 3 starts.
- **Did it fall back?** `fw` shows it. The new slot says "on trial, 0 attempts left" or
  "dropped", and the start is `fallback`. Dropped means the slot is not started again; only a
  new install replaces it.
- **DAMAGED** means the slot's image no longer matches its record. It is never started while
  another slot is usable. Install again.
- **Start `last_resort`** means the unit runs the only intact image, though it was dropped or
  out of attempts. Install a good image.
- **Nothing starts.** With no intact image the unit waits in the ROM's USB bootloader: flash the
  factory file.

## First setup

Plug in USB; the board shows up as a serial port named "CMM366A gateway".

    screen $(tools/console.py --port)        # or: tools/console.py "<command>" ...

1. `wifi`: the network name, then its password (not echoed). Then `save`.
2. `webpass`: the web password (asked twice, not echoed), or `webpass new` for a random one,
   shown once. Then `save`. Signing in on the page needs it; `webpass off` clears it,
   and the page then changes nothing.
3. `set writers 192.0.2.10, 192.0.2.0/24`: who may write (addresses or subnets). Then `save`.
4. `status` shows the board's address once it has joined. Give it a fixed address in the
   router (DHCP reservation).
5. Optional: `mqtt` (see [MQTT and Home Assistant](#mqtt-and-home-assistant)). Then `save`.

Other commands: `status` (WiFi, the gateway's counters, the line's bytes sent and heard, the
relay, the USB power, the inputs, MQTT, the last restart's cause), `show` (the settings, never
the passwords), `set <name> <value>` (`writers`, `line`, `rs485_baud`, `rs485_format`,
`rs485_timeout_ms`, `rs485_turn_ms`, `mbtcp_port`, `http_port`, `module_baud`, `mqtt_host`,
`mqtt_port`, `mqtt_user`, `mqtt_prefix`, `poll`, `poll_s`, `poll_unit`, `relay_control`,
`input1`, `input2`, `usb_power`), `mqtt`, `mqtt off`, `relay on`, `relay off` (see
[The relay](#the-relay)), `fw` (the two firmware slots), `save`, `factory` (erase the settings), `reset`, `dfu`, `help`.

`fw` shows both slots: the version, `seq` and size, and whether the slot is confirmed, on trial
(with the attempts left) or DAMAGED, and "dropped" and "running" where they apply. It also shows
the loader's version and how this start was chosen (`normal`, `trial`, `fallback` or
`last_resort`). For example:

    running slot A (start: normal), loader 1a2b3c4
    slot A: 1a2b3c4, seq 1, 98304 bytes, confirmed, running
    slot B: empty

`line` chooses the controller's port: `rs485` (terminals 8 B(-), 9 A(+), 10 SCR; the default) or
`rs232` (terminals 11 RX, 12 TX, 13 GND). The four `rs485_*` settings (speed, format, reply
timeout, turnaround) apply to whichever port `line` chooses. A change takes effect at once; a
request on the line at that moment gets no reply, and its client gets exception 0B. `status`
counts the bytes sent and heard on the line: if nothing is ever heard, check the wiring.

In a debug build only (see Build): `modlog`, the last 4 KB to and from the WiFi module, and
`module off`, which cuts the module's power (the firmware should notice within about 25 s and
restart it). `modlog` hides as it records, so the secrets never enter its memory: the WiFi
password (in `AT+WJAP=` and the module's echo of it) and the broker's name and port (in
`AT+CIPSTART=3,` and its echo) show as `<hidden>`, and the data to and from clients and the
broker (the page's requests carry signatures and settings, the MQTT login its password) shows only as
`<N bytes>`. Commands and the module's answers show as they are. A pause of 100 ms or more shows
as `[+N ms]`. At the first trouble with the module (a send refused, a command unanswered, a
client dropped, a module restart) the trace stops 700 characters later, so what led to it stays;
`modlog go` records again.

The gateway serves 4 Modbus TCP clients at once. A 5th takes the slot of a client that has sent
nothing for 10 s and has no request waiting, one from its own address first, and that client's
connection is closed; with no such slot the 5th is closed. A client silent for 5 minutes with no
request waiting is closed too, freeing its slot and the module's connection. The WiFi module
doesn't always report a client's close, so without these a client that had gone could keep its
slot. The page and `/api/status` count all three (`turned_away`, `replaced`, `idle_closed`). (The WiFi module itself passes on only
about 5 clients per port: a 6th connects but its requests never arrive.)

## The page

`http://<board>/` shows the gateway's state: the Modbus TCP clients and counters, the controller
line (its port, RS485 or RS232, and its settings), the WiFi signal, the relay and the USB
power, the inputs. Anyone on the LAN can read it. To change anything, sign in once per visit
with the web password: the browser turns it into a key (PBKDF2, 30,000 rounds, with the
board's salt) and signs each change with that key. The password never crosses the network,
and neither does the key; a new password is sent as its key, encrypted under the current
one. After 5 bad signatures, changes are refused for 60 s; when that ends, the nonce is
replaced, so nothing signed before can be replayed. The WiFi network, the module's
speed and the two ports are set over USB only, so a mistake on the page can't take the board
off the network. The page is plain HTTP. Against someone who only listens, the password never
crosses the network and nothing can be changed without the key; what you read and the settings
you save can be seen, and a weak password can still be guessed offline from what is seen, so use a strong
one. Someone who can alter the traffic can alter the page and read the password as you type it,
so sign in from a network you trust.

The MQTT station shows the session's state, the broker, messages published, Home Assistant's
discovery progress, the controller link and the last good poll; its settings set the broker, the
prefix and the polling; "Read the controller" turns polling on or off. The broker password box
is write-only: left empty, the password is kept. The status anyone can read includes the
broker's name and the username, never the password.

## The API

The page uses the same API as Stopbit's gateways and its Manager (`tools/stopbitlib.py`). Reads
are open; every change is a POST signed with the web key.

| Method, path | Signed | What |
|---|---|---|
| `GET /status` | no | identity: `mode`, `board`, `version`, `host`, `mac`, `ip`, `uptime_ms`, `boots`, and `running_slot` (0 for A, 1 for B), `slots` (two of `valid`, `seq`, `version`, `confirmed`, `tries` (attempts left), `dropped`), `crashes`, `start` (`normal`, `trial`, `fallback` or `last_resort`), `loader` (its version) |
| `GET /nonce` | no | the nonce the next signed request signs (32 hex; one at a time, used up by a good request) |
| `GET /api/login` | no | `password_set`, the `salt`, `update_key` (false: the web key signs installs) |
| `GET /api/hardware` | no | the board, the MCU and the WiFi module |
| `GET /api/status` | no | the page's live status, with `host`, the slot, whether it is on trial, and the serial overrun counts |
| `GET /api/library` | no | `{"spaces":2,"job":"idle\|erase\|ready\|install","percent":N,"images":[…]}`: one entry per intact slot, each `version`, `size`, `seq`, `kept` (confirmed), `tried` (an attempt was used), `running`, `slot`, `sha`, `dropped` |
| `GET /api/config` | no | the settings, as JSON |
| `GET /api/settings` | no | `{"text": …}`: the settings the network may change, as `name=value` lines, never a secret |
| `POST /api/check` | yes | `{"ok":true}` if the key is right |
| `POST /api/config` | yes | `name=value` lines, all or nothing; an optional `mqtt_pass_enc=` line |
| `POST /api/password` | yes | `salt=<32 hex>\nkey=<64 hex>`: the new key under the current key's pad |
| `POST /api/relay` | yes | `on` or `off` (needs `relay_control on`) |
| `POST /install/begin` | yes | empty body. Erases the spare slot, a sector at a time while the WiFi module is idle, then answers `ok slot=N`. The slot stays ready for 5 minutes |
| `POST /install` | yes | the half of the update file for slot N, streamed. It is checked and recorded, then `ok slot=N`; the unit restarts about 1.5 s after the reply is queued. If the body stops for 30 s, the install is dropped |
| `POST /confirm` | yes | empty body. Confirms the running slot (`{"ok":true}`, also if it already is) |
| `POST /rollback` | yes | `sha=<64 hex>` of the other slot, which must be intact and confirmed: answers `ok slot=N`, then restarts into it |

A signed request carries `X-Body-SHA256` (hex SHA-256 of the body) and `X-Auth` (hex
HMAC-SHA256 with the key over the nonce, `\n`, the method and path, `\n`, and that hash). The key
is PBKDF2-HMAC-SHA256 of the password with the salt, 30,000 rounds. The install and rollback requests are refused like this:

| Code | Why |
|---|---|
| 409 | the relay is on (begin, install, rollback) |
| 409 | the running image is on trial (begin) |
| 409 | an update is already under way |
| 409 | a restart is pending: "The unit is restarting." or "The unit restarts once the relay is off." (it waits while the relay is on) |
| 409 | "Call /install/begin first." (install) |
| 409 | the other image was never confirmed, or is dropped (rollback) |
| 413 | the image is larger than the slot |
| 400 | not a CMM366A app image for this slot; the hash doesn't match; the body stopped for 30 s |
| 404 | no kept image has that checksum (rollback) |
| 500 | writing the flash failed, or the read-back didn't match |

Settings the network can't
change: `wifi_ssid`, `wifi_pass`, `module_baud`, `http_port` and `mbtcp_port` (USB only).
`mac` is made from the chip's unique ID (`02:` and 5 bytes of its SHA-256), not the WiFi
module's.

## MQTT and Home Assistant

`mqtt` asks for the broker's host name or address, the port (Enter for 1883), the username and
the password (not shown; Enter for none for either), and connects at once; `save` keeps it.
`mqtt off` clears the host, port, username and password; the prefix and the polling settings
stay. On the page, an empty broker host turns MQTT and polling off. `set` takes `mqtt_host`,
`mqtt_port`, `mqtt_user`, `mqtt_prefix` (default `homeassistant`), `poll` (`on`, the default,
or `off`), `poll_s` (1 to 3600, default 5) and `poll_unit` (the controller's Modbus address, 1
to 247, default 1), but never the password.

While a broker is set and `poll` is on, the CMM reads the controller every `poll_s` seconds and
publishes, under `cmm366a/<node>` (`<node>` is `cmm366a_` and 6 hex digits from the chip's
unique ID; it stays the same across restarts and settings resets):

| Topic | Retained | Payload |
|---|---|---|
| `…/status` | yes | `online` once connected; the last will, `offline`, when the CMM goes |
| `…/controller` | yes | `online`, or `offline` after 3 failed polls in a row; with `poll off`, from the gateway's traffic, and also `None` (unknown) while it hasn't heard the controller (see [Polling off](#polling-off)) |
| `…/state` | yes | one JSON object with every value; sent when a value changes, and at least once a minute |
| `…/cmm` | yes | one JSON object with the CMM's health, the gateway's counters and its settings; sent at once when a setting or the client count changes, and at least once a minute |
| `…/relay` | yes | `ON` or `OFF`, while `relay_control` is on: the relay's state |
| `…/relay/set` | (subscribed) | `ON` or `OFF`, while `relay_control` is on: switches the relay |
| `…/usb` | yes | `ON` or `OFF`: the USB port's power |
| `…/usb/set` | (subscribed) | `ON` or `OFF`: switches the USB port's power (unsaved) |
| `…/input1`, `…/input2` | yes | `ON` or `OFF`, while that input is on: active or not |

Discovery configs go to `<prefix>/sensor/<node>/<key>/config` (or `binary_sensor`), and the
relay's switch to `<prefix>/switch/<node>/relay/config` while `relay_control` is on, the USB
power's switch to `<prefix>/switch/<node>/usb/config`, and each input in use to
`<prefix>/binary_sensor/<node>/input1/config` (or `input2`), and the CMM366A's entities to
`<prefix>/sensor/<node>/cmm_<key>/config` (and
`<prefix>/binary_sensor/<node>/cmm_unsaved/config`), retained, after
every connect and whenever Home Assistant announces itself on `<prefix>/status`: about 50 KB, a
few seconds' work. Home Assistant then shows two devices. "Generator" has 111 entities with
polling on (one more with the relay's switch, and one for each input in use).
The 24 core ones are enabled: the voltages, currents, frequency, power and load, the engine's
temperature, oil pressure, speed, battery and charge voltages, hours, starts and energy, the
common alarm, warning and shutdown, on load, and the three mode indicators (auto, manual, stop).
The others (the rest of the controller's map) are disabled until you switch them on in Home
Assistant; the resistances, clock, versions, phase angles and delays are diagnostic.

**Controller link** is a connectivity sensor: connected while the controller answers the polls,
disconnected after 3 failures in a row. Every other entity then shows unavailable, rather than
a frozen value, and comes back with the next good poll.

**CMM366A** is the second device, with 23 diagnostic entities about the CMM itself: the WiFi
signal, uptime and last restart cause; the Modbus TCP clients, and the gateway's requests,
replies, exceptions and timeouts; the line's settings, the ports, polling, the poll period and
address, relay control, the inputs' use, how many addresses may write, and unsaved settings.
They come from `cmm366a/<node>/cmm`, with polling on or off. They never carry the WiFi name, a
password, the broker or an address. They turn unavailable 3 minutes after the last `…/cmm`,
which goes out at least once a minute. The CMM366A device also has the "USB power" switch, with
polling on or off (see [The USB port's power](#the-usb-ports-power)).

`status` has one line for it, for example `mqtt: connected, discovery 135/135; published 1774,
connects 14; controller online, last good poll 2 s ago, failed polls 0`. When it isn't
connected it says why and when it tries again: `could not connect`, `connection closed`,
`no answer` (the broker stopped answering pings), `login refused` (it then waits 5 minutes) or
`waiting for WiFi`. Retries start 5 s apart and double up to 5 minutes; a successful login
starts them over, so a broker that accepts and then drops the CMM sees it every 5 s, each time
with the discovery configs again.

Worth knowing:

- **The broker's name** must be one the LAN's DNS answers, or an address. A name that doesn't
  resolve shows as `could not connect`: the module reports it just like a refused connection.
  `.local` (mDNS) names weren't tried.
- **Modbus TCP and MQTT share the WiFi module.** Steady publishing costs Modbus TCP clients next
  to nothing (measured: the median reply 1 ms slower), but the module needs a second of quiet
  after it opens a connection, so each connect to the broker holds one Modbus reply back by
  about 1.2 s. While the controller doesn't answer, each poll also holds the controller's line
  for `rs485_timeout_ms`. Give Modbus clients a timeout of 2 s or more.
- **Changing the prefix** leaves the old discovery configs retained on the broker under the old
  prefix: clear them with an MQTT tool.

### Polling off

With `poll off` the CMM sends no Modbus request of its own. Use it when something else, such as
a screen or Home Assistant's Modbus integration, reads the controller through the gateway.
Discovery then removes the controller's 110 entities (empty configs) and clears `…/state`.
"Controller link" stays, and follows the gateway's traffic: connected while the controller
answers the gateway's clients, disconnected after 3 timeouts in a row, and unknown after 5
minutes without a reply or a timeout (nobody asked). The next reply makes it connected again.
After a restart or reconnect the link is unknown until the gateway hears the controller, so a
retained `online` from before doesn't outlive the restart. Switching `poll` needs no reconnect;
turning it back on re-creates the controller's entities, and Home Assistant customisations of
them (renamed entity ids, areas) may not survive the round trip. `status` says `polling off;
controller online (from the gateway)`, or `not heard lately`. The `status` discovery count is
25 (plus the relay's switch and the inputs in use) instead of 135.

## The relay

The relay (terminals 5 NO, 6 COM, 7 NC; contacts rated 1 A at 30 V DC) can be switched from the
page, from Home Assistant and over USB once `relay_control` is on: `set relay_control on` (then
`save`), or the Relay and USB station on the page. With it off (the default) the firmware never
drives the relay and refuses every command.

- **Off at every start.** The relay is released after every power-up and restart, and while the
  firmware is being updated or restarting (nothing drives it then). Its state is never saved. To
  keep something powered through those moments, wire it through NC (6 and 7): a released relay
  closes NC.
- **For a battery charger,** switch a contactor's coil or the charger's enable input, not the
  mains. Wired through NC, the switch reads "on" while charging is stopped.
- **The page:** the Relay and USB station shows the state and has Switch on and Switch off, once
  you are signed in (and the same lockout after bad signatures as saving settings).
- **USB:** `relay on`, `relay off`. `status` shows `relay: on (control on)`, `relay: off
  (control on)` or `relay: not in use (control off)`.
- **Home Assistant:** while a broker is set, a switch, "CMM relay", on the Generator device. It
  stays usable while the controller is offline (it depends only on the CMM's own status).
  Commands go to `cmm366a/<node>/relay/set` (exactly `ON` or `OFF`); the state comes back,
  retained, on `cmm366a/<node>/relay`. A retained command is ignored, so a stale `ON` left on
  the broker never switches the relay on after a restart. Anyone who may publish to that topic
  on your broker can switch the relay. Turning `relay_control` off removes the switch.
- A lost broker or WiFi, or the controller going offline, leaves the relay as it is.

## The inputs

The two dry-contact inputs, terminals 3 (INPUT1) and 4 (INPUT2), are active when connected to
terminal 1 (B-) through a switch or a relay contact: put no voltage on them. Each has a
setting, `input1` and `input2`:

- `off` (the default): not used. Home Assistant gets nothing; the page and `status` still show
  the contact, for checking the wiring.
- `closed`: active while the contact is closed.
- `open`: active while it is open.

Set them with `set input1 closed` (then `save`) or on the page's Inputs station. A change of
the contact counts once it has held for 0.1 s, so a bouncing contact changes the state once.

- **USB:** `status` shows, for example, `inputs: 1 closed, active; 2 open, not used`.
- **Home Assistant:** while a broker is set, each input in use is a binary sensor, "CMM input 1"
  or "CMM input 2", on the Generator device, available while the CMM is (it doesn't need the
  controller). Its state is retained on `cmm366a/<node>/input1` (or `input2`): `ON` while
  active. Setting an input off removes its sensor. Home Assistant lets you choose how each one
  shows (a door, a problem, power and so on) and its automations can wait with `for:`.

## The USB port's power

The type-A USB port can power a small device: the firmware switches its 5 V and does nothing
else with it (no USB data). Its current limit is unknown: keep to a small device, **about 500 mA
at most, until it is measured.** A green LED in a corner of the board, not on the panel, shows
the power.

- **The setting is the state.** `usb_power` is `off` (the default) or `on`. `set usb_power on`
  switches the port on at once; `save` keeps it, and at every start the firmware then switches
  the port on before it joins WiFi. Without a save, a restart brings back the saved setting.
- **USB:** `set usb_power on`, `set usb_power off`. `status` shows `usb: power on` or
  `usb: power off`.
- **The page:** the "Relay and USB" station shows it and has Switch on and Switch off once you
  are signed in; like every change on the page they save the setting, so it stays after a
  restart. The Settings under it have a "USB power" select of its own, with its own Save.
- **Home Assistant:** while a broker is set, a switch, "USB power", on the CMM366A device,
  whatever `poll` is. Commands go to `cmm366a/<node>/usb/set` (exactly `ON` or `OFF`); the state
  comes back, retained, on `cmm366a/<node>/usb`. A command switches the port but isn't saved:
  the CMM366A's "Unsaved settings" turns on, and `save` (or any save on the page) keeps it. A
  retained command is ignored, so a stale `ON` left on the broker never switches the port on
  after a restart. Anyone who may publish to that topic on your broker can switch the port.
- A lost broker or WiFi leaves the port as it is.

## Going back to older firmware

This firmware saves settings version 8, which adds the web key. Version 7 firmware reads a
version 8 slot with every setting but no web password (set it again with `webpass`), and this
firmware reads a version 7 slot the same way. Project 1's firmware reads version 1 only, project 2's
versions 1 and 2, so going back to either after a `save` (a save on the page counts) loses the
settings: after one save it finds the other slot's older save (the settings from before), but
only if that older firmware can read the other slot: project 1 can't read a version 2 slot, so
going back to project 1 can start from defaults even after one save here. After two or more
saves it starts with defaults. Note the settings with `show` before you go back (it never shows
the passwords: have those to hand), then set them again. The bring-up console
(`build/bringup.bin`) can also dump the EEPROM: `eedump 1024`.

Coming back to this firmware after saving on older firmware can bring back an older version 3
to 7 save: the older firmware, finding no slot it can read, saves to slot A with seq 1, and
the leftover version 3 to 7 slot has a higher seq and wins. Check `show` after coming back. A
version 4 save brings `relay_control` back as it was; the relay still starts off. A version 5
save brings the inputs' settings back too, a version 6 save `poll`, and a version 7 save
`usb_power` (a saved `on` switches the port on at start).

From version 3 on, firmware also reads later versions' saves (new settings are only ever added
at the end), so going back from a later firmware keeps the settings this one knows. The RS232
firmware (settings version 3) is one: going back to it keeps the settings, and it ignores
`relay_control` (it never drives the relay). The relay firmware (settings version 4) is another:
going back to it keeps the settings, and it ignores `input1` and `input2`. The firmware of
versions 3 to 5 reads a version 6 save too: it ignores `poll` and polls again. The firmware of
versions 3 to 6 reads a version 7 save too: it ignores `usb_power` and keeps the port off.

Older firmware doesn't know the relay. If `relay_control` is on, set it off and let the CMM
reconnect to the broker before you go back: that removes the "CMM relay" switch from Home
Assistant. Otherwise the switch stays on the broker, shown as available but doing nothing; clear
`<prefix>/switch/<node>/relay/config` and `cmm366a/<node>/relay` with an MQTT tool.

Older firmware doesn't know the CMM366A device either. Its entities stay on the broker and
turn unavailable 3 minutes later. Delete the CMM366A device in Home Assistant to remove them, or
clear `<prefix>/sensor/<node>/cmm_*/config` (and `<prefix>/binary_sensor/<node>/cmm_unsaved/
config`) and `cmm366a/<node>/cmm` with an MQTT tool.

Older firmware doesn't know the inputs either. If `input1` or `input2` is on, set it off while
the CMM is connected to the broker before you go back: its sensor goes from Home Assistant at
once, no reconnect needed. Otherwise clear `<prefix>/binary_sensor/<node>/input1/config` (and
`input2`'s) with an MQTT tool afterwards. Either way the last state stays retained on
`cmm366a/<node>/input1` (and `input2`); clear it too if you want the broker clean.

Older firmware doesn't know the USB power either: it keeps the port off, and the "USB power"
switch stays on the broker, shown as available but doing nothing. Clear
`<prefix>/switch/<node>/usb/config` and `cmm366a/<node>/usb` with an MQTT tool.

## The LEDs

| LED | Meaning |
|---|---|
| POWER/ALARM | green while running; red instead when the controller hasn't answered the last 3 requests (clients' and the MQTT polls alike) |
| RS485 | with `line rs485`: a short flash for each reply from the controller; lit steady while POWER/ALARM is red |
| RS232 | the same, with `line rs232` |
| WIFI | lit once joined and serving; blinking while the module starts or joins; off with no network set |
| LINK | lit while a Modbus TCP client is connected |
| USB | off (not used yet; the USB port's power shows on a green LED in a corner of the board) |

## Tools

All Python standard library only:

- `../tools/embed.py`: builds the page (`web/index.html` with Stopbit's shared styles, header
  parts and signing code from `../web/shared` put in) into the firmware; with `--page` it writes
  the page as a browser gets it.
- `tools/console.py`: run console commands; `--wifi-from FILE` enters WiFi settings from a file
  without printing them, and `--webpass-from FILE` likewise sets the web password (`webpass`,
  both prompts answered from the file; it prints `<webpass>` in its place). `--mqtt-from FILE`
  runs `mqtt` from `host=`, `port=`, `user=` and `password=` lines and prints `<mqtt>` for them.
- `tools/protocol_check.py HOST PASSWORD_FILE` checks the protocol on a board with
  `tools/stopbitlib.py`: reads, refusals, a signed round trip; its only change is `poll_s`,
  moved by one and put back. It never prints the password or the key.
- `tools/mqtt_broker.py`: a small MQTT broker for tests (retained messages, last will,
  keepalive, login), with faults on request (`--drop-after`, `--no-pingresp`, `--refuse-login`,
  `--birth-after`); `--report FILE` checks the retained messages as Home Assistant would read
  them and ends with a verdict. Never prints a password.
- `tools/flash_dfu.sh`: flash over USB (see [Flash](#flash)).
- `tools/update.py`: update, confirm or roll back over the network (see
  [Updating over the network](#updating-over-the-network)).
- `tools/cmm_image.py`: makes the update and factory files from the loader and the two links
  (the build runs it).
- `tools/check_ramfunc.py`: the build check that the code run from RAM touches no flash.
- `tools/mbtcp.py`: a Modbus TCP client (read, write, coil, many clients, garbage); `read`
  takes function codes 1 to 4 only.
- `tools/rs485.py`: through a USB-RS485 adapter: listen, send, read (function codes 1 to 4
  only), or act as a test controller (`serve`, `--writes`; `serve --hsc941` answers the two
  polls with made-up HSC941 values and refuses everything else, writes included).
- `tests/e2e_mqtt.c`: the firmware's own MQTT, Home Assistant and polling code, built for the
  computer, run against `tools/mqtt_broker.py` with a fake controller.
- `tools/privacy_grep.sh`: run before every commit; it refuses LAN addresses, MACs, home paths,
  the WiFi credentials, the MQTT brokers' names and passwords (`secrets/mqtt`,
  `secrets/mqtt-test`) and private names (from `secrets/`).

## Licence

Apache License 2.0: see [LICENSE](LICENSE).

The Modbus, ACL, address and SHA-256 code is the repository's shared [src/lib](../src/lib),
which the gateway firmware uses too, and the page's design follows Stopbit's. The build fetches CMSIS (Apache-2.0) and TinyUSB (MIT) at configure time; they are not
in this repository, and the firmware binary includes parts of both under their own licences.
