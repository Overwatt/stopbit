# CMM366A open firmware, project 2: MQTT with Home Assistant discovery

Status: design approved in chat on 2026-12-03, section by section. This written spec gets the
user's review before the implementation plan.

## Goal

The CMM366A reads the SmartGen HSC941 itself and publishes what it reads to an MQTT broker, with
Home Assistant discovery, so the generator appears in Home Assistant as one device with its
sensors and flags. Project 1 (the Modbus TCP gateway, the settings page, the USB console) keeps
working unchanged alongside it.

- **Polling:** every `poll_s` seconds (default 5), two reads on RS485: FC01 coils 0 to 87, and
  FC03 holding registers 0x0007 to 0x0041, to the controller's address (`poll_unit`, default 1).
  The same reads as the user's ESPHome component.
- **MQTT:** our own MQTT 3.1.1 client in the firmware, over a TCP client socket of the WiFi
  module, with a login, a last will, and retained messages.
- **Home Assistant:** one retained discovery config per entity; about 110 entities, a core set
  enabled by default and the rest available to switch on.
- **Settings:** the broker, its login, the discovery prefix and the poll interval, set over USB or
  on the page.

### Not in this project

- **Commands of any kind.** No command topics, no buttons, no Modbus writes from MQTT. Start,
  stop and mode changes stay out (the standing safety rule).
- TLS. The broker is on the LAN, plain MQTT with a login.
- The module's built-in MQTT client (`AT+MQTT…`): it has no retain and no last will.
- Reading the controller's configuration parameters (0x0042 to 0x00E9).
- Entities about the CMM itself (WiFi signal, gateway counters), beyond the one "Controller link"
  entity below.
- RS232 and LINK, updates over WiFi, the ESPHome change: later projects.

## Safety

- **The firmware's own Modbus requests are exactly two reads:** FC01 start 0, quantity 88 and
  FC03 start 0x0007, quantity 59, to the unit in `poll_unit`. `poll` builds them from constants
  (only the unit is a setting); nothing else in
  the firmware calls `modbus_local`. A host test checks that these are the only frames `poll`
  can produce.
- **Polling runs only while a broker is set** (`mqtt_host` not empty). With MQTT off, the
  firmware sends no Modbus requests of its own, as in project 1.
- **The only MQTT subscription is `<prefix>/status`** (Home Assistant's birth and last-will
  topic). Any other message that arrives is ignored. No MQTT message can lead to a Modbus request.
- Project 1's rules stand: writes reach the controller only from listed IP addresses; PC0 is
  never driven; PC8 stays high.
- The README's safety section is updated: "The firmware sends no Modbus requests of its own"
  becomes "only the two reads above, only while a broker is set".

## Architecture

Same model as project 1: one main loop, no operating system, every unit a small state machine
polled with the time. *Pure* units have no hardware access and are tested on the Mac.

| Unit | Job | Pure | New or changed |
|---|---|---|---|
| `hsc941` | the controller's map as one table: per entity its key, source (coil, or register with scale, signed or not, 16 or 32 bit), name, unit, device class, state class, enabled by default or not, diagnostic or not. Decodes raw coils and registers into a snapshot; writes the state JSON | yes | new |
| `poll` | schedules the two reads through `modbus_local`, collects the replies, keeps the snapshot and the controller's online state | yes (scheduling and reply handling) | new |
| `mqtt` | MQTT 3.1.1 packets (encode) and an incoming-bytes parser (any pieces); the session: connect, keepalive, reconnect with backoff | yes | new |
| `ha` | the discovery configs, one per entity, generated from the `hsc941` table; sends them a few at a time | yes | new |
| `net` | adds one TCP client socket (id 3) to the broker by host name, with its own connect, close and data events | yes | changed |
| `config` | settings v2 with the MQTT fields; reads v1 slots | yes | changed |
| `web` | an MQTT status card and settings card | | changed |
| `main` | wiring, the console's `mqtt` command, the `status` line | | changed |

### Data flow

1. `poll` queues FC01 then FC03 with `modbus_local`. They wait their turn behind any Modbus TCP
   client's request; one request is on the line at a time, as now.
2. Each reply is checked (function, byte count, register count) and `hsc941` decodes it into the
   snapshot. A missing or bad reply counts as a failed poll.
3. When the snapshot changes, and at least every 60 s, `mqtt` publishes the state JSON.
4. At each connect, and whenever Home Assistant announces `online` on `<prefix>/status`, `ha`
   sends every discovery config again, then the state.

A Modbus TCP client waits at most one poll's two requests, about 0.2 s at 9600 baud.

## The controller map (`hsc941`)

**Source:** the user's ESPHome component, `RAR/esphome-smartgen-hsc941` at commit 629af2d
(`components/smartgen_hsc941/`), and the protocol document in that repo
(`docs/HSC941_Protocol_en.pdf`). The table follows the component's keys, registers and scales.
Where the component and the protocol document disagree, the document wins and the plan notes
the difference.

- **Keys** are the component's configuration keys (`gen_voltage_a`, `common_alarm`, …). They
  become the JSON keys and the last part of each unique id.
- **Registers:** 16-bit unsigned or signed, with the component's ratio (1, 0.1, 0.01). Three
  values are 32-bit, high word first: total run hours, total starts, total energy.
- **No data:** an unsigned register reading 0x7FFE, 0x7FFF or 0xFFFF, or a signed one reading
  32766, 32767 or -32768, is "no data" (a sensor not fitted). It is published as JSON `null`, which
  Home Assistant shows as unknown.
- **Coils:** each binary sensor is one coil bit, published as `"ON"` or `"OFF"`.

**Enabled by default (the core set):**
- sensors: `gen_voltage_a`, `gen_voltage_b`, `gen_voltage_c`, `gen_frequency`,
  `phase_a_current`, `phase_b_current`, `phase_c_current`, `total_active_power`,
  `output_load_percent`, `water_temperature`, `oil_pressure`, `engine_speed`, `battery_voltage`,
  `charge_voltage`, `engine_total_hours`, `total_start_times`, `total_energy`;
- binary sensors: `common_alarm`, `common_warning`, `common_shutdown`, `gen_on_load`,
  `in_auto_mode`, `in_manual_mode`, `in_stop_mode`;
- and "Controller link" (below).

**Diagnostic category:** the sensor resistances, the controller's clock, software and hardware
versions and release date, the phase angles, and the engine and auto delay values. Everything
else is a normal entity, disabled by default.

## Topics and discovery (`ha`)

**Node id:** `cmm366a_` plus 6 hex digits of a hash of the chip UID. Stable across restarts and
settings resets; the raw UID is never sent.

**Topics,** with base `cmm366a/<node id>`:

| Topic | Retained | Payload |
|---|---|---|
| `…/status` | yes | `online` after connecting; the last will is `offline` |
| `…/controller` | yes | `online`, or `offline` after 3 failed polls in a row |
| `…/state` | yes | one JSON object with every key, e.g. `{"gen_voltage_a":231,"gen_frequency":50.02,…,"common_alarm":"ON"}` |

**Discovery:** `<prefix>/sensor/<node id>/<key>/config` or `<prefix>/binary_sensor/…`, retained,
using Home Assistant's abbreviated keys to keep each near 350 bytes:

    {"~":"cmm366a/<node id>","name":"Gen voltage A","uniq_id":"<node id>_gen_voltage_a",
     "stat_t":"~/state","val_tpl":"{{value_json.gen_voltage_a}}","unit_of_meas":"V",
     "dev_cla":"voltage","stat_cla":"measurement",
     "avty":[{"t":"~/status"},{"t":"~/controller"}],"avty_mode":"all",
     "dev":{"ids":["<node id>"],"name":"Generator","mf":"SmartGen","mdl":"HSC941"}}

- Non-core entities add `"en":false`; diagnostic ones add `"ent_cat":"diagnostic"`.
- Binary sensors use `"pl_on":"ON","pl_off":"OFF"` and the template `{{value_json.<key>}}`.
- **Availability needs both topics:** if the CMM drops or the controller stops answering, the
  entities show unavailable instead of frozen values.
- **"Controller link":** a `connectivity` binary sensor reading `…/controller`
  (`pl_on` `online`, `pl_off` `offline`), whose availability is `…/status` only, so it still
  reads "disconnected" while the controller is offline.
- **The prefix** is the setting `mqtt_prefix` (default `homeassistant`). Home Assistant's status
  topic is `<prefix>/status`.
- **Cost:** about 110 configs, roughly 38 KB, sent a few per pass of the main loop as the send
  queue has room; all reach Home Assistant within about 30 s of connecting.

## The MQTT client (`mqtt`)

- **Packets:** CONNECT (clean session, keepalive 60 s, username, password, will
  `…/status` = `offline`, retained, QoS 0), CONNACK, PUBLISH (QoS 0, retain flag as above),
  SUBSCRIBE (one topic, QoS 0) and SUBACK, PINGREQ and PINGRESP, DISCONNECT. Incoming PUBLISH is
  accepted only on `<prefix>/status`; others are read past and ignored.
- **Parser:** takes the module's bytes in any pieces; handles the remaining-length field's 1 to 4
  bytes; drops (and counts) any packet too large for its buffer without losing sync.
- **Publishing large messages:** the length is known before sending (the JSON is built into a
  buffer first), and the bytes go to `net` in pieces as the send queue has room.
- **Keepalive:** a PINGREQ after 30 s with nothing sent; no PINGRESP within 30 s closes the
  connection and starts a reconnect.
- **Reconnect:** after a failure (no connection, name not found, connection closed), wait 5 s,
  doubling up to 5 min; back to 5 s after a good CONNACK.
- **Login refused** (CONNACK codes 4 and 5): the state says so, and it retries every 5 min.
- **Clean shutdown:** when the settings change or MQTT is turned off, it publishes
  `…/status` = `offline` and sends DISCONNECT before closing.

## The broker socket (`net`)

- **Socket id 3,** opened with `AT+CIPSTART=3,tcp_client,<host>,<port>` once WiFi and the
  servers are up, with `AT+CIPAUTOCONN=3,0`. Ids 1 (Modbus TCP) and 2 (the page) are unchanged;
  id 0 stays unused.
- **Send:** `AT+CIPSEND=3,<len>`, then `>`, then the bytes, in pieces of at most `NET_PIECE`,
  through the same one-command-at-a-time queue as now.
- **Fair share of the send queue:** MQTT uses only the room above what is held back for Modbus
  TCP replies (as the page does, `RESERVE`). Modbus replies never wait behind MQTT.
- **To check on the board before building on it** (task 1 of the plan, through the bring-up
  bridge): how the module reports a client socket's data (`+CIPEVENT:SOCKET,3,<len>,…` or with a
  port), its connect and close events for a client socket, what `CIPSTART` answers when the name
  doesn't resolve or the broker refuses, and the largest `CIPSEND` it takes on a client socket.
  The results go into NOTES.md, and the plan follows them.

## Settings (`config` v2)

New fields, after the v1 fields:

| Setting | Values | Default |
|---|---|---|
| `mqtt_host` | name or address, at most 64 characters; empty turns MQTT and polling off | empty |
| `mqtt_port` | 1 to 65535 | 1883 |
| `mqtt_user` | at most 64 characters | empty |
| `mqtt_pass` | at most 64 characters; never shown; wiped after use | empty |
| `mqtt_prefix` | 1 to 32 characters: letters, digits, `_`, `-`, `/` (not first or last) | `homeassistant` |
| `poll_s` | 1 to 3600 | 5 |
| `poll_unit` | 1 to 247: the controller's Modbus address (the HSC941's parameter 49) | 1 |

- **Layout version 2.** A version 1 slot (project 1) is read as before, with the MQTT fields at
  their defaults; the next save writes version 2. Both versions fit the 1 KB slots.
- **Going back to project 1's firmware** after a version 2 save loses the settings (project 1
  reads version 1 only): the README says so.

### Console

- **`mqtt`:** asks for the host, the port (Enter keeps 1883), the username, then the password
  (not echoed). Then `save`.
- **`mqtt off`:** clears all MQTT settings (MQTT and polling stop at once).
- **`set mqtt_prefix …`, `set poll_s …`, `set poll_unit …`:** like the other `set` commands.
- **`show`:** the MQTT settings, with `mqtt_pass set` or `not set` in place of the password.
- **`status`:** an `mqtt:` line: off, connecting, connected, or the failure (name not found,
  refused, login refused); messages published; discovery progress (`discovery 64/110`); the
  controller link and the age of the last good poll.
- **`tools/console.py --mqtt-from FILE`:** runs `mqtt` and answers its prompts from a file
  (`host=`, `port=`, `user=`, `password=` lines, like `secrets/wifi`), printing `<mqtt>` in
  place of the answers. The user's broker details live in `secrets/mqtt` (mode 600), never in
  the repo.

### The page

- **MQTT status card:** the state, the broker's name, messages published, discovery progress,
  the controller link and the last good poll.
- **MQTT settings card:** host, port, username, password, prefix, poll interval, controller
  address. The password
  box is write-only: left empty, the password is kept. Saving needs the web password, like the
  other settings, and takes effect at once.
- The status JSON (readable by anyone on the LAN) includes the broker's name and the username,
  never the password.

## LEDs

Unchanged from project 1. With a broker set but the controller not answering (it isn't wired
yet), the polls time out, so POWER/ALARM is red and RS485 lit steady: the controller is not
answering, which is true. With MQTT off, nothing polls, and the LEDs behave as in project 1.

## Errors and recovery

- **Broker unreachable, name not found, connection closed:** reconnect with backoff (above).
- **The module restarts** (project 1's recovery): the socket is gone; `mqtt` reconnects once
  `net` is up again. Home Assistant sees `offline` through the last will meanwhile.
- **Controller not answering:** after 3 failed polls in a row, `…/controller` = `offline`; the
  first good poll sets `online` and publishes the state at once.
- **A reply that doesn't fit** (wrong function, byte count or register count, an exception):
  counted, treated as a failed poll.
- **Settings changed while connected:** a clean shutdown, then a reconnect with the new
  settings (discovery is sent again, under the new prefix if it changed).

## Testing

**Host tests** (`tests/host.sh`, address and undefined-behaviour checks, no warnings):
- `mqtt`: every packet byte-exact against the MQTT 3.1.1 standard; remaining-length edge cases
  (0, 127, 128, 16383, 16384, the 4-byte maximum); the parser fed every split, 1 byte at a time
  included; an oversized packet skipped without losing sync; the session: connect, CONNACK
  codes, keepalive and its timeout, backoff timing, login refused, clean shutdown.
- `hsc941`: every entity's decode from known raw values; scales; signed values; the 32-bit
  counters; each "no data" sentinel gives `null`; coil bits; the JSON is valid and complete.
- `ha`: every config is valid JSON, under its size limit; unique ids are all different; the core
  set and the diagnostic set are exactly as listed above.
- `poll`: the only PDUs it ever produces are the two reads; the schedule; offline after exactly
  3 failures; online again after one success; no polling with no broker set.
- `config`: a version 1 slot reads into version 2 with MQTT defaults; round trip of version 2;
  field validation.
- `net`: the client socket's commands and events, from transcripts recorded on the board in
  task 1.

**On the board, without the user's Home Assistant:**
- **A test broker on the Mac:** `tools/mqtt_broker.py`, Python standard library only (nothing
  to install). It accepts the connection, answers CONNACK, SUBACK and PINGRESP, logs every
  packet, and can drop the connection or refuse the login on request.
- **The test controller:** `tools/rs485.py serve` gains the HSC941 map with made-up values
  (reads only, as now).
- **Checks:**
  - discovery and state arrive complete and well-formed;
  - the last will appears when the module's power is cut;
  - reconnects after the broker drops the connection, and after a module restart;
  - keepalive;
  - the controller link goes offline and online as the test controller stops and starts;
  - Modbus TCP reply times with MQTT publishing (the project 1 median, about 100 ms, should
    hold);
  - the page with the new cards.

**The user's broker comes last, only with the user's go and with them present.** The first
connect creates the "Generator" device in their Home Assistant. While the HSC941 isn't wired,
its values would be the test controller's, so the user may prefer to wait for the real
controller.

## Memory and size

About 5 KB more RAM (MQTT buffers, the snapshot, the JSON buffer) and an estimated 25 KB more
flash. Project 1's limits stand: under 256 KB of flash, under 64 KB of RAM (today 56 KB and
46 KB).
