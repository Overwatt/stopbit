# Gateway: web UI, RS485 bridge, configuration

Open `http://n540-a1b2c3.local/`. Anyone can view it; changing settings needs the
web password, which is unset at first:

```sh
tools/n540.py n540-a1b2c3.local passwd
```

(The public N580 installer file has no update key: there the page sets the first password
itself, in the first 10 minutes after the unit starts; see the README.)

The same settings from the command line (signed with the update key):

```sh
tools/n540.py $H config
tools/n540.py $H set port1.enabled=1 port1.baud=19200 port1.parity=even
tools/n540.py $H state
```

## Console

```sh
tools/n540.py $H                     # interactive: history, tab completion
tools/n540.py $H ports               # or one command at a time
```

Set `N540_HOST` to leave the host out. `help` lists the commands. The console runs on
the gateway and is reached through signed requests, so there is no telnet port.

On the N580 the micro-USB socket ("USB TO TTL", a CH340 serial chip; older systems need its
driver) is a console as well: 115200 baud, 8N1, no flow control, any terminal program. It
prompts `stopbit> `, takes the same commands (the table below), and needs no password:
whoever holds the cable has the unit, as with the reload button. Backspace edits, Ctrl-C
drops the line, lines are at most 200 characters, and pressing Enter after 30 seconds of
quiet shows the version, host name and address again. `watch`, `connect`, `save` and `load`
are `tools/n540.py` features, not commands of the gateway, so they are not there.

| Command | |
|---|---|
| `status`, `ports`, `port 1`, `resets` | look |
| `get port1`, `set port1.baud=19200 port1.parity=even` | settings; a `set` is all or nothing |
| `enable 1`, `disable 1`, `keep` | |
| `send 1 "AT\r"`, `send 1 hex 01 03 00 00` | send on the line |
| `log 1` | last 16 packets on a port, first 24 bytes of each |
| `wiretest yes` | send on each port, report who hears it (disconnect equipment first) |
| `watch 1`, `connect 1` | follow traffic live; talk to a TCP-server port |
| `save FILE`, `load FILE` | all settings except passwords |

`watch` polls twice a second and can miss packets on a busy line. `get` shows every setting
but the devices' (`devN.*`): those are in `save FILE` (`tools/n540.py $H save FILE`), on the
Devices page, and in `GET /api/settings`.

## Web pages

| Page | |
|---|---|
| Status | a verdict, then every part with its state; a port opens beside it as a sentence, ten minutes of traffic and its readings, with its settings one press away |
| Network | address |
| MQTT | Home Assistant and the broker |
| Hardware | chips found, processor temperature and supply, pin map, memory and shared buffers; device name, restart, password |
| Firmware | upload an `app.bin`, slots, starts |

`GET /api/history/1` to `/4` is that port's last ten minutes in 5 s steps (bytes heard and
sent, errors), kept in memory and lost on restart. Noise is not counted as an error.

The Hardware page reads `GET /api/hardware`, which like `/api/state` needs no password. The
temperature is the processor's own sensor, so it reads above room temperature. `loop` is the
main loop's longest pause, recently (10 to 20 s) and since the start: which step of the pass
took longest and how much of that was AES-GCM, and which API reply took longest to make.
`avg_us` is what a pass took on average over the last 10 s. `eth.link_ms` and `eth.ip_ms`
are how long after its start the application had a link and an address. `flash_spi` says
whether the second flash chip is clocked by the SPI peripheral (checked against reading it
by hand at each start; if not, `flash_spi_why` says why and it is read by hand, slower). `mem` lists each memory's use;
ITCM holds the web server's buffers, so that AXI SRAM beyond the program is all TLS heap.
`aes` says whether the crypto engine encrypts TLS records ([HTTPS.md](HTTPS.md)).

## Updating from the web page

Choose `app.bin` on the Firmware page. The page checks the file, uploads it signed with
the web password's key, waits for the restart, and keeps the new firmware once it answers.
If it does not start, the loader goes back to the previous one. An image that starts but is
never kept is given up after three 3-minute trials. The upload is checked in the library
before a slot is touched, and never replaces the running one.

**Kept firmware** lists up to seven images, and starts any of them the same way. Older
firmware ignores settings it does not know. See [NETWORK-UPDATE.md](NETWORK-UPDATE.md).

**So the web password can install firmware, which is full control of the gateway.** Loader
updates and flash dumps still need the update key. The endpoints are `POST /install`,
`/rollback` and `/confirm`; `tests/test_install.py HOST` checks the refusals.

### Without Home Assistant

Turn off **Announce to Home Assistant** (`mqtt.announce=0`) to publish only the data. The
discovery entries are withdrawn once; everything else stays the same, retained:
`HOST/port1` to `HOST/port4` (`port8` on the N580) and `HOST/device` (JSON), and `HOST/status` (`online`, or
`offline` from the last will). With changes allowed, `HOST/port1/set/KEY` takes any port
setting except `listen_only` and `access`. Firmware older than this ignores the setting and announces.

`HOST` is the host name unless **Base topic** (`mqtt.topic`) says otherwise, for example
`solar/gateway`. Changing it while connected clears what is retained under the old topic,
then reconnects, so the last will moves too; Home Assistant keeps the same entities, which
follow. Firmware older than this uses the host name again.

### Being told when a bus goes quiet

Each port has an alert sensor in Home Assistant (`binary_sensor`, on = problem). The gateway
cannot report its own loss of power, network or broker: then the sensor becomes
**unavailable**, not on. A notification should watch for both. The wait skips restarts,
which take about ten seconds.

```yaml
triggers:
  - trigger: state
    entity_id: binary_sensor.n540_gateway_port_1_alert   # yours may differ
    to: "on"
  - trigger: state
    entity_id: binary_sensor.n540_gateway_port_1_alert
    to: "unavailable"
    for: "00:05:00"
actions:
  - action: notify.notify
    data:
      message: "Port 1: {{ 'problem' if trigger.to_state.state == 'on' else 'gateway unreachable' }}"
```

With announcing off there are no such sensors, and the automation above would silently stop
working. Define one by hand in `configuration.yaml` and use its name in the automation. (A
plain MQTT trigger would fire on every update.)

```yaml
mqtt:
  binary_sensor:
    - name: Port 1 alert
      state_topic: HOST/port1
      value_template: "{{ 'ON' if value_json.alert else 'OFF' }}"
      availability_topic: HOST/status
      device_class: problem
```

If Home Assistant or the broker loses power in the same outage, nothing can be sent until
it is back.

## Reload button

Hold 3 to 15 seconds and release: the network goes back to DHCP, the web password is
cleared, and the gateway restarts. Ports, names and MQTT stay. The work light blinks fast
while releasing would act; holding past 15 seconds cancels. Set a new password with
`tools/n540.py HOST passwd`. On a build without an update key (the public N580 installer
file) there is no `passwd`: set the new password from the web page within 10 minutes of the
restart.

## Lights

The N540 has one light, the work light: it blinks slowly while the firmware runs and fast
while the reload button is held long enough to act. The N580 has two case lights:

| Light | Shows |
|---|---|
| STATUS | slow blink while the firmware runs; fast while the reload button would act; steady on in the loader (the update program), so loader and firmware can be told apart |
| LINK | on while either network jack has a link, off without one; it goes dark for about 30 ms when frames pass, at most four times a second |

## Ports

All ports ship disabled (four on the N540, eight on the N580). Each one is a TCP server (default 4001 upward, 4001-4004 on the N540, up to 4
connections), a TCP client that reconnects, UDP, or a Modbus TCP gateway (below).
**Data ports have no password.** To use a server-mode port from a Linux program that only
talks to serial devices, [proxy/](../proxy/README.md) makes it one (`/dev/ttyN540-1`).

| Setting | Values |
|---|---|
| baud | 300 to 2000000 |
| data_bits, parity, stop_bits | 7/8, none/even/odd, 1/2 (not 7N1) |
| gap_ms | silence that ends a packet; 0 = 3.5 characters, at least 1.75 ms |
| packet_len | 1 to 1400 bytes |
| echo_cancel | drop bytes received while sending |
| loopback | transmit to receive inside the chip (still drives the bus) |
| quiet_min | alert when nothing is heard, or no client is connected (TCP), for this many minutes: 0 (never), 1, 2, 3, 5, 10, 15, 20, 30, 60, 120, 180, 240, 360, 720 or 1440. Shown on the page, in `port N`, and as a problem sensor in Home Assistant. Firmware older than this ignores it |
| access | who may use the network side, up to 8: `10.0.0.5 read, 10.0.0.0/24 write`. Empty: anyone |
| listen_only | never transmits: the transmitter is off and the direction pin stays low; data from the network is discarded, `send` and `wiretest` are refused. Not settable over MQTT |
| modbus_timeout | Modbus gateway: ms to wait for a device's reply, 50 to 10000 (1000) |
| modbus_broadcast | Modbus gateway: what unit 0 is. 0 (the default) refuses it; 1 sends it to every device, and none replies; `answer` passes it on and waits for the reply, as EG4 inverters answer unit 0 |
| modbus_framing | Modbus gateway: what clients send. `tcp` (the default): Modbus TCP; `rtu`: RTU frames over TCP, answered in RTU frames, as a program on a serial device sends them through [proxy/](../proxy/README.md). Firmware older than this reads such a port as Modbus TCP, and drops those clients |
| modbus_tcp | Modbus gateway: 1 (the default) listens on the local port for Modbus TCP clients; 0 opens no listener, and only the port's [devices](#devices) use the line |
| ip | the port's own address. Blank (the default): it listens on every address the gateway has. An address: it listens only there, and if that is not the main address, the gateway takes it on as well ([Extra addresses](#extra-addresses)). Not in client mode. Firmware older than this sees such a port as off |

A slow serial line pushes back on TCP senders. Each packet heard goes to every client as a
TCP segment of its own, at once. A client with 16 of them unacknowledged is behind: later
packets are merged into one segment that goes when it catches up, up to 17.5 KB waiting.
Beyond that it loses packets, counted as "not delivered" for the port and against that
client (`peer_lost` in `/api/state`, beside `peers`), without affecting the others. Bytes on their
way to a line wait in one of 6 buffers of 5.7 KB, shared by all ports, held only until
the line has taken them; readers and listen-only ports need none. If all 6 are in use,
another sender's data is offered again every quarter of a second until one is free:
nothing is lost. The
Hardware page shows how many have been in use at once.

Bytes heard on a line wait for the main loop in a receive buffer of the port's own: 4 KB on
the N540, 2 KB on the N580, where eight of 4 KB do not fit beside everything else. A busy
line fills 2 KB in 178 ms at 115200 baud and in 44 ms at 460800, and the main loop
usually comes round in a few milliseconds (its longest pause is on the Hardware page). So
on the N580, at 460800 baud or more, a long pause of the main loop can lose bytes from the
line; they are counted in `rx_lost` and in the port's errors.

### Extra addresses

A port with an address of its own (`portN.ip`) listens only there, so two ports can both
be on 502, each at its own address: two inverters, each found by a program that looks for
one device per address on 502. An address that is not the gateway's main one is taken on
beside it, one per port: up to 3 on the N540, up to 7 on the N580:

- It is static and in the main address's subnet, with the same mask and router; with DHCP
  it is checked when the main address is known. One outside the subnet, or its network or broadcast address, is not used.
- Before it is used, the gateway checks that nothing else on the LAN has it (ARP probes,
  about 6 to 9 s). If something has, it is not used, and the event names that device's MAC
  address. If another device claims it later, the gateway answers once, and gives it up at
  a second claim within 10 s. It is tried again at a restart, at the next settings save,
  or when the cable is back; one in use is announced again then, and kept.
- A UDP port at an address that is not in use (being checked, held by another device, or
  outside the subnet) sends nothing from it; what it hears is counted as not delivered.
- The web page, and ports left blank, answer on every address. What the gateway starts
  itself (MQTT, NTP, DNS, renewals, client-mode ports) keeps the main address.
- Two ports may share a local port only if each has an address of its own, and the two
  differ.
- `/api/state` lists them (`addresses`: `checking`, `live`, `conflict`, `outside`), and so
  does the Network section of the page.
- Older firmware knows nothing of them: after a rollback, a port with an address is off
  until it is set again there. The addresses stay stored meanwhile: on this firmware
  again, a port turned on again under the older one listens at its address again.
- Ports left blank answer on every address; a blank UDP port replies from the main address.
- A port set to the main address itself follows a change of the main address only after a
  restart (lwIP moves its listener meanwhile). Blank already includes the main address, so
  setting it is rarely needed.

```sh
tools/n540.py $H set port3.mode=modbus port3.local_port=502 port3.ip=10.20.0.211
```

### Modbus TCP gateway

`portN.mode=modbus` (502 is the usual port): Modbus TCP clients on the network, Modbus
RTU devices on the line. Each request goes out as an RTU frame (the unit, the request,
its CRC) and the device's reply goes back to the client that asked, with its transaction
ID. Up to 4 clients share the line: one request on it at a time, the rest waiting in
turn (up to 8). The gateway answers for itself only when the device cannot:

| | Answer |
|---|---|
| No valid reply within `modbus_timeout` | exception 0x0B (target device failed to respond) |
| 8 already waiting | 0x06 (busy) |
| A write from an address that may only read | 0x01 (illegal function); reads (1-4) and device identification (43/14) go through |
| Unit 0 without `modbus_broadcast`, or 248 to 255 | 0x0A (gateway path unavailable); nothing is sent |
| Not Modbus TCP (`modbus_framing=tcp`) | the connection is closed |
| With `modbus_framing=rtu`: a function whose length cannot be told | 0x01 (illegal function) |

With `modbus_framing=rtu` a client is never closed for what it sends. A frame's length
comes from its function: 8 bytes for 1 to 6; for 15 and 16, 9 and the byte count. A bad
CRC, or a function whose length cannot be told, drops what that client sent, with the rest
of that piece (the frame's end cannot be found in it); only the unknown function is
answered, with exception 1. An RTU reply carries no transaction ID, and an RTU master has
one request outstanding, so a new frame from a client replaces its waiting request: one
already on the line finishes and its reply is not passed on, as the client would take it
for the new request's. Two frames sent together: only the second is answered.

Unit 0 is a broadcast: every device on the line acts on it and none replies, so many
programs' default of 0 would write to all of them; hence it is off unless turned on. A
reply with a bad CRC, from another unit, or that does not fit the request is ignored and
the wait goes on. Fitting: a read (functions 1 to 4) returns as many bytes as the
quantity asked for; a write (5, 6, 15, 16) repeats the address and value, or the address
and quantity. So a device that answers after `modbus_timeout`, heard during the next
request, is not taken for its reply unless that request was the very same one (then the
values are one request late, not another register's). Set `modbus_timeout` above the
device's slowest answer. The port's counts include the gateway's own polls of its
[devices](#devices), which wait for their profile's `timeout` instead: unanswered requests
mean `modbus_timeout` is too short only if they are not those polls (a device's show as
misses on the Devices page). A Modbus port never listens only, and drops what it hears
while sending (its own echo).
`/api/state` gives each Modbus port `modbus`: requests, replies, exceptions (from
devices), timeouts, bad frames, busy, refused, broadcasts, waiting, and reply time last,
average and longest, the devices' polls included; the port page shows them. After going
back to firmware older than this, the port is taken as UDP, which Modbus clients do not
use: nothing reaches the line.

## Devices

A device is a profile, a port and an address (1 to 247). The gateway polls it over RS485
and publishes its values to MQTT with Home Assistant discovery, which replaces one ESP32
per device. Three profiles are built in: `eg4-bms` (an EG4 LifePower4 / LL battery on its
own RS485 port), `eg4-bms-parallel` (the same packs on their parallel bus, the gateway as
master) and `eg4-hybrid` (EG4 18kPV and FlexBOSS inverters). A profile's controls can be written (see
[Controls](#controls)). The profile format is in [profiles/README.md](../profiles/README.md).

The port should be a Modbus gateway (`portN.mode=modbus`) with its usual local port. It
still takes Modbus TCP clients: their requests and the gateway's own polls share the
port's queue, one on the line at a time. To let only some clients in, give the port an
access list ([Access lists](#access-lists)): anyone not on it is turned away (an empty
list allows anyone). To have none, set `portN.modbus_tcp=0`. Nothing then listens on the
network for the port, and its state is "ready", not "listening". There is no "no client"
alert; "nothing heard" still applies. The change opens or closes the listener alone: the
line and the devices' polls carry on, and connected clients are closed and their waiting
requests dropped. The local port is still required and must still be unique, because
firmware older than this would otherwise refuse the whole settings record. Such firmware
ignores the setting, so after going back to it the port listens again (and has no
devices).

Settings accept a device on a port that is not a Modbus gateway, so a port change or a
restore never locks the settings; the Devices page then shows "Its port is off, or not a
Modbus gateway", and the device is not polled. A profile's `line` (baud and frame) is
checked against the port: on a mismatch the page shows "The profile wants 9600 8N1; the
port is ..." and polling continues.

```sh
tools/n540.py $H set port2.enabled=1 port2.mode=modbus port2.local_port=502 \
  dev1.profile=eg4-bms dev1.name=pack1 dev1.port=2 dev1.address=16
```

### Finding devices

**Find devices** on the Devices page searches one Modbus gateway port for devices of one
profile: each address of the range is asked for the profile's first read (a read only), again
if it does not answer, and counts as found if its reply is one the profile accepts. Addresses
of the port's devices are not asked; its polls and writes wait meanwhile. Up to 32 addresses
at once; the range starts as the profile's own (`scan`, else 1 to 16). What answered is
listed, and **Add the ticked devices** adds them as the prefix and the address (`pack2`,
shown as "Pack 2"), on, with controls off: ordinary `devN.` settings, so nothing is searched
at start-up.

`POST /api/devices/find` starts one (`port=N`, `profile=ID`, and `from=A`, `to=B` if not the
profile's range, one a line; signed as other changes). `GET /api/devices` gives each profile's
range (`"scan"`) and the last search (`"find"`: port, profile, from, to, the address being
asked, done, found, the addresses already in use, and why it stopped, if it did).

On a bus with a master of its own (an EG4 pack at DIP address 1), the gateway's requests
collide with it: find and poll only where the gateway is the only master.

| Setting | Values |
|---|---|
| devN.profile | a built-in profile id (`eg4-bms` or `eg4-hybrid`); N is 1 to 16. Empty removes the device |
| devN.name | a to z, 0 to 9, `_` and `-`, up to 24; unique. In topics and Home Assistant ids |
| devN.label | Home Assistant's name for the device, up to 32; empty: the name |
| devN.port | 1 to 4 (1 to 8 on the N580) |
| devN.address | 1 to 247; unique on its port |
| devN.ids | `own` (the default) or `esphome` (below) |
| devN.prefix | the ESP32's name, a to z, 0 to 9 and `_`; needed for `ids=esphome` |
| devN.enabled | 1 (the default) or 0: off, below |
| devN.controls | 0 or 1: announce the profile's controls to Home Assistant and accept commands for them (below). On the page: **Let Home Assistant change its settings** in the device's form |

A device without a profile, name, port or address is refused, e.g. "Device 1: choose its
profile". `ids=esphome` without a prefix is refused too.

A device turned off (`devN.enabled=0`, or **Turn off** on its page) keeps its settings, but
is not read, its commands are refused, and it is removed from Home Assistant as if deleted;
turned on, it is announced again under the same IDs. It is left out of the port's device
count, the line use and `/metrics`. Removing a device clears it, so a new one in its place
starts on. The setting is kept with the later settings, which older firmware does not read:
after a rollback, such a device is read again.

### Topics

| Topic | Content |
|---|---|
| `BASE/dev/<name>/state` | one JSON object of the device's values, retained. After a change at most once a second, and at least once a minute |
| `BASE/dev/<name>/status` | `online` or `offline`, retained |
| `BASE/dev/<name>/set/<control>` | a command: a number, a choice's name, ON or OFF, or HH:MM. Not retained |
| `homeassistant/<sensor, binary_sensor, number, select, switch or text>/HOST_<name>/<field>/config` | discovery, retained. Emptied when the device is removed, turned off or changed |

An entity is available only while the gateway, the device and its value are all present.
Each device is a Home Assistant device (the profile's maker and model), shown via the
gateway.

### Home Assistant names

With own ids an entity is `n540_<name>_<field>`, e.g. `sensor.n540_pack1_total_voltage`,
and its unique_id is `HOST_<name>_<field>`.

To take over from an ESP32 running ESPHome, set `ids=esphome` and `prefix` to the ESP32's
name, e.g. `eg4_bms`. The entities then get the ESP32's ids (`sensor.eg4_bms_total_voltage`)
and a unique_id of `HOST_<name>_<prefix>_<field>`, so they are new entities, and Home
Assistant's history for those ids carries on. Two entities cannot hold one id: remove the
ESPHome device from Home Assistant first, then set `ids` and `prefix`.

```sh
tools/n540.py $H set dev1.ids=esphome dev1.prefix=eg4_bms
```

Known differences from the ESPHome EG4 component (also in the header of
`profiles/eg4-bms.txt`):

- Set bits in warnings, protection and error are joined by "; " (the component uses ";").
- Status has no "Heating+" prefix; heating is its own binary sensor.
- An unknown status reads "Unknown (N)", not "Unknown".
- Not carried over: the state_of_charge icon, the component's online status, bitmask and
  rejected-frame sensors (the gateway has its own online state).

### Timing

The profile sets `turnaround` (quiet time before each request on that port), `timeout`
(wait for a reply) and `stale` (misses in a row before a block's values become
unavailable). A device is offline while none of its blocks, other than `info` ones, has
values: before its first reply, or once each has missed `stale` times.

The Devices page lists each device with its values, `why` it last missed, and a form to
add, edit or remove one. `GET /api/devices` gives the same as JSON. In the port list, a
port with devices is green while all of them are online, and amber, listed as a problem,
while any are offline. `/api/state` has `devices`, giving each port's devices as
[online, configured]. Line use is the share
of the last full minute a port's line was busy with the gateway's own reads: a percentage
on the page, permille (0 to 1000) in `/api/devices` (`line_use`), and a ratio (0 to 1) in
`/metrics`:

| Metric | |
|---|---|
| `n540_device_up{device}` | 1 while online |
| `n540_device_polls_total{device}` | requests sent |
| `n540_device_misses_total{device}` | requests without a valid reply |
| `n540_port_line_use_ratio{port}` | line use |

### Controls

A profile's controls (number, select, switch, time) are settings the device keeps. With
`devN.controls=1` they are announced to Home Assistant and commands for them are obeyed;
with 0 they are still read, and shown as values, but not announced. A command is checked
against the control (its range, its choices), then waits its turn on the port ahead of the
polls, at most 2 a second per device. The gateway reads the control's block first (the
same request as its poll) and writes the register only if that changes it, then reads the
block back, so Home Assistant shows what the device holds. Each command is in the event
log: written, already so, refused and why, failed (no reply, the device's error), written
but reading back otherwise, or written but not read back. After a failed write the block
is read at once, in case the write was made.

Device commands do not depend on `mqtt.control`, which is for the gateway's own settings:
anyone who can publish to `BASE/dev/<name>/set/...` can change a `controls=1` device's
settings, hidden ones included. Secure the broker (a dedicated user, TLS, its access
lists). In a parallel pair, set each inverter itself: the gateway does not copy a setting
from one to the other. A change made at the inverter (its app, SolarAssistant) between the
gateway's read and its write is overwritten for the control's bits.

Do not send settings on a timer. A device may keep them in memory that wears with writing;
the gateway skips a write that changes nothing, but a value that alternates on a schedule
is written each time.

### Limits

- Built-in profiles only; no uploads yet.
- A device has up to about 110 values: its state is one MQTT message of up to 7.5 KB.
- Changing the base topic leaves a device's retained topics under the old base.
- Turning MQTT off leaves the devices' entities in Home Assistant.

## Prometheus

`GET /metrics` gives the gateway's figures in Prometheus's text format. Like
`/api/state`, it needs no password and shows nothing that does not. Scrape it as usual:

```yaml
scrape_configs:
  - job_name: n540
    static_configs:
      - targets: ["10.20.1.210"]      # or the gateway's HTTPS name, with scheme: https
```

| Family | What |
|---|---|
| `n540_build_info{version}`, `n540_uptime_seconds`, `n540_starts_total`, `n540_failed_starts_total` | the firmware, and how it has run |
| `n540_loop_pause_seconds{window="recent"\|"since_start"}` | the main loop's longest pause |
| `n540_temperature_celsius`, `n540_ethernet_*`, `n540_clock_synced`, `n540_mqtt_connected` | the board, the link, time, MQTT (when on) |
| `n540_https_handshakes_total{result}`, `n540_aes_records_total{engine}` | HTTPS, and records done by the crypto engine or in software |
| `n540_port_info{port,name,mode}` | each port's name and mode; the rest are labelled by `port` alone |
| `n540_port_up`, `n540_port_clients`, `n540_port_heard_age_seconds` | open and ready, clients, quiet for |
| `n540_port_line_bytes_total{dir="heard"\|"sent"}`, `n540_port_network_bytes_total{dir="in"\|"out"}` | traffic: Prometheus's `rate()` gives bytes a second |
| `n540_port_errors_total{kind}` | parity, framing, noise, overrun, buffer_full, not_delivered, refused |
| `n540_port_turned_away_total` | by the access list |
| `n540_port_forward_seconds` (histogram) | from a packet's last byte on the line to its sending on the network, the silence that ends it included |
| `n540_modbus_*_total`, `n540_modbus_waiting`, `n540_modbus_reply_seconds` (histogram) | Modbus gateway ports: requests, replies, device errors, timeouts, bad frames, busy, refused, broadcasts; reply time. The gateway's own device polls included |

It is about 10 KB, more than one reply buffer, so it goes out a part at a time as the
connection has room: in chunks over HTTP/1.1 (the connection then serves the next
request over HTTPS), or ended by closing the connection for HTTP/1.0. `/api/state` gives
each port that has forwarded anything `fwd_us`: the last, average and longest
forwarding delay in microseconds; the port page shows them.

## Home Assistant (MQTT)

Off by default. In the web UI enter the broker and tick **Connect to an MQTT broker**
(`.local` names work). The gateway then appears in Home Assistant as one device.
Tick **Let Home Assistant change settings** for controls as well as sensors.

```sh
tools/n540.py $H set mqtt.enabled=1 mqtt.host=homeassistant.local mqtt.user=n540 mqtt.control=1
tools/n540.py $H mqtt-passwd
```

- With controls: 88 entities, 68 enabled by default. Less common ones (packet timing,
  echo, loopback, port name) are there but disabled.
- A refused change shows under "Last rejected change" and the control goes back.
  Order matters: 7 data bits needs parity or 2 stop bits first.
- Commands reach port settings, the device name and restart. Network, MQTT and
  password settings are not reachable. Retained commands are ignored.
- **Anyone who can publish to the broker can use the controls.** Use a dedicated broker
  user. Without TLS the connection, broker password included, is not encrypted.
- Settings are written to flash (about 100k cycles per sector): don't automate
  settings changes every few seconds.
- Turning MQTT off removes the entities from HA.

Serial data does not go over MQTT; use the TCP/UDP ports for that.

### Over TLS

Tick **Encrypt the connection (TLS)** (`mqtt.tls=1`); the port moves to 8883. The broker
needs a certificate for the name the gateway is given (not an address) from Let's Encrypt
(either hierarchy: X1/X2 or the newer YE/YR) or Amazon, the roots the gateway carries
(`src/app/roots.c`). It is checked: name, chain
and dates. A failed check is a failed connection, with the reason on the MQTT page and in
the log; there is no falling back to plain MQTT.

- The handshake runs in slices beside the ports, as HTTPS does; reconnecting resumes the
  TLS session, so it costs milliseconds.
- About 23 KB of the TLS memory while connected (55 KB during the handshake).
- The clock must be known to check dates. After a restart it carries on; after a power
  cut MQTT waits for network time, a few seconds.
- A Mosquitto listener for it, with a certificate from certbot (Route 53 plugin):
  `listener 8883`, `certfile /etc/letsencrypt/live/NAME/fullchain.pem`,
  `keyfile /etc/letsencrypt/live/NAME/privkey.pem`. Restart Mosquitto after each renewal
  (certbot's `--deploy-hook`).
- Mosquitto 2.1 does not reload a certificate on SIGHUP: it must restart to serve a renewed one.
- Tested against Mosquitto with ECDSA and RSA certificates: `tests/mqtt_tls/run.sh`.
- **On the gateway (2026-11-26):** Mosquitto in Docker with certbot beside it; a Let's
  Encrypt certificate from the newer chain (YE1, Root YE, cross-signed by ISRG Root X2);
  TLS 1.2. The main loop's longest pause stayed 3.8 ms; TLS memory 44 KB at most.


New network settings run on trial for 2 minutes and revert unless kept (button in
the UI, or `n540.py $H keep`). The loader always uses DHCP.

## Security

Requests are signed with an HMAC over a single-use nonce, the path and the body.
The browser derives its key from the password (PBKDF2, 30000 rounds). The password
never crosses the wire, but on port 80 pages and data are not encrypted, so a listener could
attempt to guess a weak password offline. The web password can change settings, restart and
install firmware; it cannot read flash, replace the loader, or enter it.

## Access lists

A port's list names addresses or subnets and what each may do: `read`, or `write` (which
includes reading). The most specific entry decides; anyone else is turned away and counted.
An empty list allows anyone.

- A reader hears the bus; what it sends is accepted and dropped. Listen only still overrides
  everything.
- The list covers whoever is at the other end, in every mode: clients of a TCP server, the
  far end of a TCP client, senders and receivers of UDP.
- Whoever is turned away is shown for ten minutes in the station list (amber, "All normal"
  stays), and the last 8 addresses are on the port's report and in `GET /api/access/N`, in
  memory only. Home Assistant gets a count per port, with the last address as an attribute.
- **No client, and one unlisted address has tried 3 times or more in the last ten minutes:**
  the port alerts at once, whatever its Alert if quiet. Most likely the usual client has a
  new address. One or two tries, as from a scan, do not count.
- Changing a list drops only those no longer on it. The port is not restarted.
- It cannot be changed over MQTT, or bypassed by pointing a port elsewhere over MQTT.
- **It goes by IP address.** It stops mistakes and casual access, not someone on the network
  who takes over an address, and nothing is encrypted. Give listed clients fixed addresses.
- The console's `send` and the web page are governed by the web password, not by lists.
- The reload button does not clear lists. Firmware from before lists ignores them.
- If both stored copies are damaged, nobody is let in until a list is saved again.

Tested on the host: `tests/test_{acl,bridge,store}.c`. On hardware (2026-11-25): a listed
reader on a TCP server kept every byte while an unlisted address was turned away. Writers,
subnets, UDP and client mode are host-tested only.

## Storage

Saving erases flash, some 50 ms a sector. Data already on its way between ports and open
connections keeps moving meanwhile; new connections and replies wait.

Access lists have their own two copies at `0x0F2000` / `0x0F3000`, so older firmware still
reads the rest. Devices have their own two copies at `0x0EE000` / `0x0EF000`.


Settings: two alternating checksummed copies at `0x0F0000` / `0x0F1000` of external
flash 1 (blank on the stock unit). Schema 2 (MQTT) reads schema 1. Firmware from before
MQTT cannot read schema 2 and would start with defaults.

## Tests

```sh
cc -Isrc/app -Isrc/lib tests/test_cfg.c src/app/cfg.c src/lib/{acl,ip4}.c -o /tmp/t && /tmp/t   # host
cc -Isrc/app tests/test_knock.c src/app/knock.c -o /tmp/k && /tmp/k
cc -Isrc/lib tests/test_acl.c src/lib/{acl,ip4}.c -o /tmp/a && /tmp/a
cc -w -DD2= -DD2_BSS= -Itests/stub_net -Itests/stub -Isrc/app -Isrc/lib tests/test_bridge.c src/app/{bridge,cfg,knock,traffic,history}.c src/lib/{acl,ip4}.c -o /tmp/br && /tmp/br
cc -w -Itests/stub -Isrc/app -Isrc/lib -Isrc/common -DWDT_H '-Dwdt_feed()=(void)0' tests/test_store.c src/app/{cfg_store,cfg}.c src/lib/{acl,ip4,sha256}.c -o /tmp/s && /tmp/s
cc -w -Itests/stub -Isrc/app -Isrc/lib -Isrc/common -DWDT_H '-Dwdt_feed()=(void)0' -DAXI_BSS= tests/test_fwlib.c src/app/fwlib.c src/common/{slots,image}.c src/lib/sha256.c -o /tmp/fl && /tmp/fl
tests/sim/run.sh                            # then, beside it:
python3 tests/test_install.py 127.0.0.1:8541
cc -DD2_BSS= -Isrc/app -Isrc/lib tests/test_cli.c src/app/{cli,cfg,traffic}.c src/lib/{acl,ip4}.c -o /tmp/c && /tmp/c
python3 tests/test_cli_device.py HOST       # nothing attached to the RS485 ports
python3 tests/test_device.py HOST           # nothing attached to the RS485 ports
cc -DD2_BSS= -Isrc/app -Isrc/lib tests/test_history.c src/app/history.c -o /tmp/h && /tmp/h
cc -Isrc/app tests/test_quiet.c -o /tmp/q && /tmp/q
cc -Isrc/app -Isrc/lib tests/test_button.c src/app/{button,cfg}.c src/lib/{acl,ip4}.c -o /tmp/b && /tmp/b
python3 tests/test_http.py HOST
python3 tests/test_net_trial.py HOST GATEWAY
uv run --with paho-mqtt tests/test_mqtt.py HOST SSH_HOST BROKER_IP MOSQ_DIR out.json
uv run --python 3.14 --with homeassistant --with paho-mqtt tests/check_ha.py out.json
```

`tests/ipalias/run.sh` runs the extra-address module and `addrs.c` against real lwIP on the host, with lwIP's source from the configured firmware build; CI runs it in the firmware job.

The device tests use on-chip loopback. On the real transceivers, each port was tested
with an FTDI USB-RS485 adapter through its TCP server: random data both ways and 50
request/reply rounds at 9600 8N1, 19200 8E1, 38400 8O1, 115200 8N1 and 8N2, 460800 and
1000000 8N1, with no errors. Not tested: several ports busy at once, long or terminated
buses, and how fast the gateway turns the bus around (the adapter's 16 ms latency hides it).

Device controls on hardware (2026-11-27): two EG4 FlexBOSS on ports 2 and 3, each port a
Modbus gateway with `modbus_framing=rtu` and `modbus_broadcast=answer` that SolarAssistant
reads through `proxy/` (40 requests a minute, replies matching, the inverters answering unit
0 with unit 0). Both added as `eg4-hybrid` devices at unit 1: online, all values known, no
misses. With controls on for one, a number (AC charge SOC limit) set from Home Assistant six
times, 99 and 100 in turn: each written, read back and logged as set. Not yet tried: the
other controls, a select, a switch or a time written, and the gateway's polls sharing the
port with SolarAssistant (it was stopped during the write test).

## Events

The Events page lists what happened, newest first, each with its time in your own time
zone: starts (and why: power-on, a restart, the watchdog), faults, firmware kept, settings
saved (and what: the ports, their addresses and Modbus options included, the devices, the
network, MQTT), network trials kept or reverted, MQTT connecting and dropping, port
alerts raised and cleared, addresses turned away (once per address per ten minutes),
extra addresses taken on, refused or given up,
renewals, certificates installed, the clock being set, failed sign-ins (counted, at most
one entry a minute), restarts and who asked, and the reload button.

The log is kept in external flash (chip 1, from `0x0FC000`) through restarts and power cuts:
the last 200 or so, each record checked, so one cut short is skipped. Writing is rationed,
40 at once and then one every 90 seconds, so a flood cannot wipe it; what is not kept is
counted, and the count is kept. `GET /api/events` gives the newest 30,
`/api/events?before=SEQ` the 30 before that: `[seq, unix time or 0, seconds since that
start, start number, kind, port, number, note]`.

## Settings file

Hardware → Settings file: **Download settings** saves every setting as text, the same
`key=value` lines the console and `POST /api/config` take, with a note at the top of which
gateway, firmware and when. Passwords and keys are not in it. **Restore** sends a file's
lines back, signed like any change, so restored network settings go on trial for two
minutes. Lines starting `#` are notes. `GET /api/settings` gives the file as `{"text": …}`.

The file includes the devices (`devN.` lines). `tools/n540.py HOST save FILE` saves the same
text. `load` and **Restore** send it in batches under 4000 bytes: other lines first, whole
devices next, network lines last. A failed batch says which batches were applied.

