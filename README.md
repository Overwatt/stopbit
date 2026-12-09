<img src="docs/images/logo.svg" width="96" alt="">

# Stopbit

Open firmware for the **USR-N540**, a 4-port RS485-to-Ethernet gateway, that replaces
the vendor's closed one. It also runs on the 8-port **USR-N580** (see [Build](#build)
and [hardware notes](docs/HARDWARE.md)). Bare-metal C on an STM32H750, with lwIP. A for-fun project: open,
hackable and observable, not a copy of the vendor's whole feature list.

The same repository holds open firmware for the **SmartGen CMM366A-WiFi**, a module that
links a generator controller to WiFi: see [cmm366a/](cmm366a/README.md) and
[below](#smartgen-cmm366a-wifi).

Not made or endorsed by the vendor.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/status-dark.png">
  <img src="docs/images/status.png" alt="The Status page: a verdict, the ports and settings with their states, and one port's report">
</picture>

*Example data.*

## What it does

- **RS485 to network.** Each port is a TCP server, TCP client, UDP endpoint or Modbus TCP
  gateway, with its own line settings, 300 to 2,000,000 baud.
- **Devices.** The gateway polls Modbus RTU devices itself and publishes their readings to
  MQTT, with Home Assistant discovery. Two profiles so far: the EG4
  LifePower4 / LL battery, and the EG4 18kPV and FlexBOSS inverters, whose settings Home Assistant can change. A Modbus port can serve its devices without listening on the network.
- **Status page.** A verdict that names the fault, every part's state, and each port's last
  ten minutes of traffic. Works on a phone and with no internet. Light or dark follows the
  system, or is chosen in the header for that browser.
- **Listen only.** A port's transmitter can be turned off in hardware setup, so watching a
  live bus cannot disturb it.
- **Access lists.** Per port, by address: read, or read and write.
- **Alert if quiet.** Per port: silence, or no client, for a chosen time.
- **MQTT,** optionally over TLS, with Home Assistant discovery that can be turned off.
- **Prometheus** figures at `/metrics`, an **event log**, and a **settings file** to
  download and restore.
- **Updates over the network,** from the web page or the command line, into two slots, with
  up to seven images kept to go back to. An update that does not start is undone by
  the loader.
- **Console** (`tools/n540.py HOST`): the same settings, plus send, watch and traffic logs.
- **Reload button:** hold 3 to 15 seconds to get back to DHCP with no web password.

## How far it has been tested

On one gateway:

- All four ports with a USB-RS485 adapter, 9600 to 1,000,000 baud, both ways and
  request/reply, with no errors.
- A real bus at 38,400 baud: every packet checksum valid in each 30-second capture. It has
  carried that bus, listen only, since 25 November 2026.
- Measured on that bus: a packet goes out 1.76 ms after its last byte, 1.75 ms of that the
  silence that ends a packet; a restart takes the network away for 0.8 s; a client that
  stops reading has 17 KB held for it before it misses anything (a port in loopback).
- A real EG4 battery, polled over Modbus RTU at 9600 baud beside that bus.
- MQTT over TLS to Mosquitto with a Let's Encrypt certificate, and HTTPS renewing its own
  certificate.
- Update, rollback and refusal of bad images.

Every push also runs the host tests, a simulator of the web server and installs, MQTT over
TLS against Mosquitto, and a short fuzz of the parsers (GitHub Actions).

Not tested: all four ports busy at once, long or terminated buses, more than 1,000,000 baud,
power loss during an update, silence on the wire in listen only (checked by counters,
not measured), a real device since profiles were packed on 27 November 2026 (only a port
that does not answer, since), and an image built with `-DAPP_LTO=ON`. [GATEWAY.md](docs/GATEWAY.md) and [NETWORK-UPDATE.md](docs/NETWORK-UPDATE.md)
have the details.

## Security, plainly

- Use it on a network you trust. Pages are HTTP unless HTTPS is on, and **the ports' data
  sockets have no login**. A port can be limited to listed addresses, to read or to read
  and write; that goes by IP address, so it is not proof against someone who takes one
  over.
- Anyone on the network can view the pages. Changes need the web password, which is unset
  at first, or the update key. Neither crosses the network in clear.
- **The web password can install firmware**, which is full control. Replacing the loader and
  reading flash need the update key.
- HTTPS can be turned on, and renew its Let's Encrypt certificate through Route 53
  ([HTTPS.md](docs/HTTPS.md)); plain HTTP stays available beside it.
- MQTT can be encrypted, with the broker's certificate checked against the Let's Encrypt
  and Amazon roots. Without TLS, the broker's login crosses the network in clear. With
  changes allowed over MQTT, anyone who can publish to the broker can make them.

## Build

Needs CMake 3.20+, Ninja, Python 3, git and Arm's GCC toolchain **with newlib**. Homebrew's
`arm-none-eabi-gcc` lacks it; unpack [Arm's](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads)
into `toolchain/` and CMake finds it. ST's HAL and CMSIS, and lwIP, are fetched at pinned
versions on the first configure.

```sh
cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake
cmake --build build
```

| Output | |
|---|---|
| `build/app.bin` | the gateway |
| `build/loader_flash.bin` | the loader, for internal flash |
| `build/loader_ram.bin` | the same loader, run from RAM over SWD |

The first configure creates `secrets/n540.key`, the update key, and compiles it into both.
**Back it up:** without it, only SWD can replace the loader.

The version is the release tag when built from one (`2026.48.0`), else the short commit. It
is set when CMake configures, so run the first command again after committing.

The 8-port USR-N580 builds in a directory of its own:

```sh
cmake -B build-n580 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake -DBOARD=n580
cmake --build build-n580
```

Its outputs are the same files under `build-n580/`. Each board's images carry their own
magic numbers, so the N540 refuses the N580's images and the N580 the N540's, at the loader,
in `selfupdate` and on the Firmware page. The update key is shared.

`-DAPP_LTO=ON` makes `app.bin` about 16 KB smaller. It is off unless asked for.

The CMM366A firmware builds on its own, inside `cmm366a/`: see its
[README](cmm366a/README.md#build).

## Releases

Tagged `YEAR.WEEK.N`, by ISO week. They carry no firmware images: an ordinary build holds the
update key it was made with, so build your own, and its key is yours. The one binary a
release carries is `stopbit-n580-install-<tag>.bin`, the N580 installer for the stock web
page (below). It carries no update key at all, because a key in a public file can be read out
of it. It is encrypted with the stock page's constant, which is already in every stock unit's
firmware.

## Install

**Already running this firmware:** choose `app.bin` on the Firmware page, or

```sh
tools/n540.py n540-xxxxxx.local update build/app.bin
```

The name comes from the gateway's MAC address. Then set the web password with
`tools/n540.py HOST passwd`.

**From the vendor's firmware** needs an ST-Link once. Read these first:

- It has been done on one unit. It erases the vendor's bootloader, and kept firmware later
  overwrites the rest. **Going back is unproven** and there is no tool for it: our backup of
  that bootloader is a single unverified read. Take your own
  backups and check them ([DUMPS.md](docs/DUMPS.md)).
- **An external watchdog resets the chip about every 1.6 s** unless PC10 toggles, even while
  halted, so long SWD flash writes get cut off and can leave the unit unbootable. Do not
  flash it over SWD directly.

Instead, start the loader from RAM, which writes nothing, and let it install itself:

```sh
tools/ramrun.sh HOST_WITH_STLINK          # OpenOCD over ssh; read the script first
tools/n540.py n540-xxxxxx.local selfupdate build/loader_flash.bin
tools/n540.py n540-xxxxxx.local update build/app.bin
```

**On an N580, from its stock web page** (no ST-Link needed): download
`stopbit-n580-install-<tag>.bin` from the release, log in to the stock page, choose the firmware
upgrade, pick the file and wait. The unit restarts into Stopbit and comes back by DHCP as
`n580-xxxxxx`. Open its page **within 10 minutes of the unit starting** and set a web
password there. The file has no update key, so until a password exists nothing can be
changed, and the page offers the password form only for those first 10 minutes, so that
nobody else can set one later. If the time passes, restart the unit (power it off and on, or
hold the reload button for 3 to 15 seconds, which also puts the network back to DHCP) and
set the password within 10 minutes of that start. If someone else sets a password first, the
window closes at once and the page says so; only the reload button clears it. Do it on a
network you trust: the first password travels unencrypted, as the page is plain HTTP. Later
updates come from the Firmware page, signed in with that password.

- `tools/n540.py update` needs an update key, which this file does not have. Update from the
  Firmware page.
- A unit whose app no longer starts stays in its loader, which accepts no network update
  without a key: recovery is by SWD. The loader of a unit installed from this file cannot be
  replaced except by SWD.
- It is for the N580 only. On an N540 it refuses, and the stock firmware is already gone by
  then, so SWD is needed.
- **While it installs**, STATUS is lit steadily (from the install program's start, and again
  while the new loader starts); Stopbit's slow heartbeat blink means it is done. Do not cut the
  power: the write into the internal flash near the end takes a couple of seconds, and an
  interrupted one needs SWD. Allow up to 5 minutes before deciding it failed (no time has been
  measured). Success is the unit appearing on the network.
- **A refused install** is shown by STATUS: N short blinks, a pause of 1.5 seconds, again. N is
  1 the hand-over (mailbox) was damaged, 2 the board did not identify as an N580 (its switch
  did not answer), 3 the app image is bad, 4 the loader image is bad, 5 the flash chips are not
  the expected ones, 6 the app could not be written to its slot, 7 it was written but could not
  be confirmed. The network does not come up, and the stock firmware is already gone, so
  recovery is over SWD (the SWD header is in [HARDWARE.md](docs/HARDWARE.md#swd-header)).
  Stock's own recovery is not reached either: the stopped program keeps feeding the watchdog.

To keep `tools/n540.py update` and recovery through the loader, build your own, with your own
key (made in `secrets/` on the first build): install it once over SWD
(`tools/ramrun.sh HOST_WITH_STLINK build-n580`), or from the stock page with a file built
with the stock page's key, which is not in this repository. Add
`-DUSR_UPLOAD_KEY_FILE=path/to/keyfile` (32 hex characters) to the N580 configure command
(`cmake -B build-n580 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake -DBOARD=n580`)
and `build-n580/stopbit-n580-install-usr.bin` is written too, by
[`tools/usrcrypt.py`](tools/usrcrypt.py). The release build adds `-DUPDATE_KEY=none`, which
leaves the update key out.

## Hardware

| | |
|---|---|
| Processor | STM32H750VBT6, Cortex-M7 at 400 MHz |
| Flash | 128 KB internal (the loader), 2 × 2 MB GD25Q16 (firmware slots, kept firmware, settings) |
| Ethernet | IC Plus IP101G, 10/100 |
| RS485 | 4 × TI SN65HVD75 |
| Watchdog | UM706SS, external |

The table is the N540. The N580 has 8 ports, a KSZ8863 switch behind its two jacks and an
SP706RE watchdog; see [HARDWARE.md](docs/HARDWARE.md).

The app runs from RAM: internal flash is one 128 KB erase block, so it holds only the
loader. Pins, and how sure we are of each, are in [HARDWARE.md](docs/HARDWARE.md).

## SmartGen CMM366A-WiFi

[cmm366a/](cmm366a/README.md) is open firmware for the SmartGen CMM366A-WiFi, a DIN-rail
module that links a generator controller to WiFi. In place of the vendor's cloud it offers a
Modbus TCP gateway to the controller, MQTT with Home Assistant discovery, a settings page and
a USB console. Its own requests to the controller are reads; a write from the network
reaches the controller only from addresses you list.

It is a separate firmware for a different chip, an STM32F205 whose WiFi module does the
networking, with its own build, tests and [hardware notes](cmm366a/NOTES.md). It came from a
repository of its own, history included. It shares the plain C in `src/lib` with the gateway
firmware.

## Managing several gateways

[manager/](manager/README.md) is a small web app, run as a container (Portainer stack
included), that finds your gateways, backs their settings up every night, copies settings
between them and updates their firmware. It changes nothing without showing you first.

## Layout

```
src/loader/   boot, network update, slot choice
src/app/      ports, Modbus, devices, settings, MQTT, console, API
src/http/     web server shared by both
src/net/      Ethernet driver, lwIP glue
src/common/   flash, slots, watchdog
src/lib/      plain C shared with cmm366a/: Modbus, address lists, IPv4 text, SHA-256
src/board/    the pin map
web/          the gateways' page, built into the firmware; web/shared holds what every
              device's page pulls in (styles, header parts, signing code)
profiles/     device profiles, built into the firmware
tools/        n540.py (updates, console), embed.py (builds a page), SWD scripts
manager/      the multi-gateway web app (Docker image, stack, docs)
cmm366a/      the SmartGen CMM366A-WiFi firmware (its own build, tests and docs)
tests/        host, simulator, fuzz and on-device tests
docs/         GATEWAY, HARDWARE, NETWORK-UPDATE, DUMPS, HTTPS, ROADMAP
```

[PRODUCT.md](PRODUCT.md) and [DESIGN.md](DESIGN.md) record what the pages are for and how
they look. Each device's page is one file that pulls the shared parts in with `/*@include NAME*/`
or `<!--@include NAME-->`; `tools/embed.py --page web/index.html build/page.html` writes the
page as a browser gets it. Plans are in [ROADMAP.md](docs/ROADMAP.md).

## License

[Apache 2.0](LICENSE)
