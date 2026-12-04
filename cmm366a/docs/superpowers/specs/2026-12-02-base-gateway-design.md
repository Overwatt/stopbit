# CMM366A open firmware, project 1: base, Modbus TCP gateway, settings page

Status: design approved in chat on 2026-12-02. The written spec gets the user's review afterwards
(they chose to let the build start overnight and review in the morning).

## Goal

Replace the erased SmartGen firmware on the CMM366A-WiFi with our own, local-first firmware.
Project 1 delivers:

- a **Modbus TCP gateway** on port 502, over the board's WiFi, to the RS485 port where the
  SmartGen HSC941 controller will sit (Modbus RTU, 9600 8N1, unit 1);
- **writes only from listed IP addresses**, reads from anyone on the LAN;
- a **settings page** on port 80, and a **USB console**, for setting it up;
- settings kept safely in the board's EEPROM.

The CMM366A is the only Modbus master on the HSC941's single RS485 port ("option A"). Later
projects poll it for MQTT (project 2), update over WiFi (project 3), and teach the ESPHome HSC941
component to reach the controller through this gateway (project 4, in that repo).

### Not in this project

MQTT and polling; updates over WiFi; the ESPHome change; the RS232 and LINK ports; the two
digital inputs; the relay (never driven); the USB host port (its 5 V stays off).

## Hardware this relies on (see NOTES.md for how each was found)

| What | Where |
|---|---|
| MCU | STM32F205RET6, 8 MHz HSE, run at 120 MHz; USB device (CDC console, ROM DFU) on PA11/PA12 |
| WiFi module | MXCHIP EMC3290-S, AT firmware `at_basic_A247`, USART2 (PA2 TX, PA3 RX), 115200 8N1 |
| Module power | PB0 high = on (pull-down holds it off) |
| RS485 | USART6 (PC6 TX, PC7 RX); PB12 low = transmit (pull-up = receive; no echo while sending) |
| EEPROM | 24C32 (4 KB, 32-byte pages, 2-byte addresses) at 0x50 on I2C1, PB8 SCL / PB9 SDA |
| LEDs (low = on) | PC10 POWER/ALARM green, PA15 POWER/ALARM red, PC11 RS485, PC12 USB, PB3 WIFI, PB4 LINK, PB5 RS232 |
| Leave alone | PC0 relay (never driven), PC8 USB host 5 V (low = on; keep high/off), PD2 button (input) |

## Architecture

One main loop, no operating system. Every unit is a small state machine that is polled with the
time and never blocks. Interrupts only move bytes into ring buffers and count milliseconds.
This is how the bring-up firmware and Stopbit's Modbus code already work.

Rejected: FreeRTOS (memory and locking for three byte streams, nothing gained); the module's
transparent mode (one connection only); replacing the module's firmware (soldered module, own
download UART, no gain for project 1).

### Units

Each unit has one job and a small header. Units marked *pure* have no hardware access and are
tested on the Mac.

| Unit | Job | Pure |
|---|---|---|
| `board` | clocks, GPIO, LEDs, module power, PB12 direction pin, independent watchdog, ms tick, chip UID | |
| `uart` | USART2 (module) and USART6 (RS485) drivers: IRQ RX into rings, TX from buffers, RS485 direction and line timing | |
| `i2c` and `eeprom` | the 24C32: read, page writes with write-cycle polling | |
| `config` | the settings struct, defaults, validation, encode/decode with CRC, A/B slot choice | yes |
| `at` | MXCHIP AT protocol: one command at a time, replies, unsolicited events, inline binary data | yes |
| `net` | the module's life: power, reset, setup, join WiFi, open servers, track clients by remote port and IP, send queue | yes, driven through an `at` instance |
| `modbus` | **from Stopbit, unchanged where possible**: Modbus TCP ↔ RTU, queue, per-client write permission, exceptions, stats | yes |
| `acl` | **from Stopbit**: address and subnet list parsing and matching | yes |
| `sha256` | **from Stopbit**: SHA-256, HMAC, constant-time compare | yes |
| `gateway` | glue: net clients on port 502 ↔ `modbus` ↔ RS485 | |
| `http` | tiny HTTP/1.1 server: request parser, routes, responses | yes (parser and routes) |
| `web` | the page (HTML, CSS and JS in one file, Stopbit's look), built into the firmware | |
| `auth` | web password: salted, iterated hash; check; lockout | yes |
| `console` | USB CDC console: status, settings commands, `dfu`, `reset` | |
| `main` | init, the loop, LEDs from state | |

Stopbit code is copied with its tests and a header note naming its origin (Overwatt/stopbit,
Apache-2.0).

## Data flows

**Gateway request.** The flow (the formats were confirmed on the A247 module; see NOTES.md):
1. The module pushes `+CIPEVENT:SOCKET,0,<rport>,<len>,<raw bytes>`.
2. `at` hands `(rport, bytes)` to `net`.
3. **The event doesn't name the server, and data can come before the client's
   `+CIPEVENT:CLIENT,CONNECTED,<ip>,<rport>`.** So `net` keeps one record per remote port:
   - its IP;
   - its kind (unknown, Modbus or HTTP), decided by its first bytes. A Modbus TCP header has
     protocol id 0 at offsets 2-3; HTTP starts with a method in letters;
   - and, until the IP is known, up to 260 bytes of early data.
4. Bytes for a Modbus client go to `gateway`, which gives each Modbus client a `modbus` client
   slot. `may_write` comes from the write list and the client's IP.
5. `modbus` queues the request. When the line is free, it asks `uart` to send the RTU frame:
   PB12 low, then high after the last stop bit.
6. The reply bytes go back into `modbus`, which hands the Modbus TCP reply to `gateway`.
7. `net` sends it: `AT+CIPSEND=<server id>,<rport>,<len>`, wait for `>`, then the raw bytes, at
   most 1024 per send.

Other module limits:
- **8 clients at most.** `gateway` serves 4 at once and closes a 5th Modbus client with
  `AT+CIPSTOP=1,<rport>`.
- After `CIPSTART` and `CIPSTOP`, `net` probes with `AT` until OK before its next command.

**Write permission.** Reads are function codes 1, 2, 3, 4 and 43/14 (device identification).
Everything else is a write. A client may write only if its IP matches the write list.
**An empty list lets nobody write** (the opposite of Stopbit's default, on purpose). A write
from anyone else is answered with exception 01 (illegal function) and never reaches RS485.
Unit 0 (broadcast) is refused (exception 0A). A controller that does not answer in time gives
exception 0B. A full queue gives exception 06.

**The firmware's own traffic on RS485: none in project 1.** It never sends a request of its own,
and never a write.

**Web.** One request per connection (`Connection: close`).

| Route | Who | What |
|---|---|---|
| `GET /` | anyone | the page |
| `GET /api/status` | anyone | JSON: firmware version, uptime, WiFi state, RSSI, IP, gateway counters, connected clients (IP, may write) |
| `GET /api/settings` | anyone | JSON: the settings without secrets (write list, RS485 line settings, ports) |
| `POST /api/settings` | the password | form-encoded fields plus `password`; validated, saved, applied at once |
| `POST /api/password` | the password | change the web password (old and new) |

- Settings on the page: the write list, RS485 baud, format (8N1, 8E1, 8O1, 8N2) and timeout.
- **WiFi name and password only over USB**, so a mistake on the page can't take the board off the network.
- With no web password set, `POST` routes refuse, and the page says to set one over USB.
- The password is stored as a 16-byte random salt plus an iterated HMAC-SHA256
  (1,000 rounds, about 80 ms on the board, so the main loop barely pauses). The check is
  constant-time. The lockout is what stops guessing, and anyone who can read the EEPROM also
  has the WiFi password.
- After 5 wrong passwords, every `POST` is refused for 60 s.
- Requests are at most 2 KB. Anything else gets 400 or 404.

**Console** (USB CDC, physical access = full trust).
- `status`, and `show` for the settings.
- `set <name> <value>`.
- `wifi` asks for the network name, then the password. The password isn't echoed back.
- `webpass` asks for the new password (not echoed). `webpass new` makes up a random one and
  prints it once.
- `save`, `reset`, `dfu`, and `factory` (erase settings, with a confirmation).

## Settings and storage

Settings v1:
- the WiFi name (≤ 32) and password (≤ 64);
- the web salt and hash;
- the write list (`acl_t`, at most 8 entries);
- RS485: baud, format, timeout (ms) and turnaround (ms);
- the Modbus TCP port (502) and HTTP port (80);
- the module's UART baud.

**EEPROM layout.** Two slots, A at 0x000 and B at 0x400, 1 KB each.
- **Each slot:** magic, layout version, sequence number, length, the settings, then a CRC32.
- **Reading:** load both slots and keep the valid one with the higher sequence number. With
  neither valid, use defaults (empty write list, so nobody can write; no web password; no WiFi).
- **Saving:** write the other slot with the sequence number plus one, read it back, and check it.
- **First start:** stock's data elsewhere in the chip is erased (to 0xFF). It includes the WiFi
  password in plain text. A backup is in `dumps/`, outside the repo.

## The WiFi module

- **Power-up:** PB0 high, then wait for the module's ready or `AT` → `OK`.
- **Setup, run each time it starts:**
  1. Push events on: `AT+WEVENT=ON`, `AT+CIPEVENT=ON`, `AT+CIPRECVCFG=1`.
  2. Stock's socket 0 cloud client stopped, with auto-connect off.
  3. MQTT auto-start off.
  4. If the stored network differs from the settings, join with `AT+WJAP=<ssid>,<pass>`.
- **Servers:** `AT+CIPSTART=<id>,tcp_server,502` and `AT+CIPSTART=<id>,tcp_server,80`, once the
  station is up.
- **Health:**
  - Every 30 s with no traffic, an `AT` probe.
  - Three failed commands in a row, or no reply in 5 s, powers the module off via PB0 for 1 s, then starts it again.
  - Losing WiFi (`+WEVENT:STATION_DOWN`) drops the client table. The module rejoins by itself; servers reopen on `STATION_UP`.
- **Serial speed:** start at 115200. If a test proves it reliable, the firmware sets the module to
  460800 (both ends). That's the fastest clean rate from APB1's 30 MHz: 0.2 % error, against
  1.4 % at 921600. The setting is stored in the settings, so a module reset falls back cleanly.
  If the module doesn't answer at the stored speed, the firmware tries 115200.

## LEDs

| LED | On | Blinking | Off |
|---|---|---|---|
| WIFI | joined, servers open | joining or module starting | module off or failed |
| LINK | at least one gateway client connected | | none |
| POWER/ALARM | green while running; red instead when the last 3 gateway requests in a row timed out (controller not answering) | | |
| RS485 | steady during that alarm | a short flash per reply from the controller | idle |
| USB | | | always (host port unused) |
| RS232 | | | always (port unused) |

## Errors and recovery

- **Independent watchdog: 2 s.** The main loop refreshes it. A hang resets the chip, settings
  survive, and the module is power-cycled at boot.
- **Garbled input** (corrupt AT lines, oversized events, bad Modbus TCP headers) is counted and
  dropped. A client sending something that isn't Modbus TCP is disconnected.
- **RS485:** bad CRC or wrong unit is counted and ignored until the timeout. Every request sent
  gets exactly one answer to its client: the reply, or an exception.
- **EEPROM failure** (no ACK, readback mismatch): the save reports an error, and running
  settings stay as they were.

## Testing

**On the Mac**, no board needed (`tests/`, run by `tools/host_test.sh`):
- `modbus` and `acl` with Stopbit's tests, adapted;
- the `at` parser, fed transcripts recorded from the real module in task 1, including split and
  joined chunks and binary data containing `\r\n`;
- `net` against a fake `at` peer;
- `config`: encode/decode, CRC, slot choice, damaged slots, defaults;
- the `http` parser and routes;
- `auth`, including lockout.

**On the board**, using the Mac tools:
- `tools/rs485.py serve` as the controller;
- `tools/mbtcp.py`, a new stdlib Modbus TCP client: reads, writes, concurrent clients, garbage.

Security and fault checks:
- a write from an unlisted IP is refused, and the RS485 side sees nothing;
- an empty list refuses writes from everyone;
- a wrong web password changes nothing, and lockout works;
- pulling power mid-save keeps the old settings;
- a module power-cycle recovers;
- a silent controller gives 0B, and the red LED lights.

Writes in tests go only to the Mac's fake controller, never to a real controller.

## Updates

Over USB: the console's `dfu` restarts into the ROM bootloader, then `tools/flash_dfu.sh`.
Updates over WiFi are project 3.

## Memory and size

Flash: the firmware should stay under 256 KB, so project 3 can keep two copies. RAM: under 64 KB.
