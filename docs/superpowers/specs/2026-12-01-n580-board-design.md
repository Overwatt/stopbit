# USR-N580: a second board for Stopbit

Approved 2026-12-01, section by section. Stopbit gains a build for the USR-N580, the 8-port
sibling of the N540, from the same source tree. It can be installed from the stock firmware's
own web page, with SWD as the fallback.

## The board

From the chip markings and a full read of the stock firmware over SWD (2026-12-01):

| Part | N580 | Compared with the N540 |
|---|---|---|
| Processor | STM32H750VBT6, LQFP100, 25 MHz crystal, read protection level 0 | Same |
| RS485 | 8 × TI SN65HVD75 | Same part, 8 instead of 4 |
| Ethernet | Micrel KSZ8863RLL 3-port switch: two jacks and an RMII port to the processor | IP101G PHY |
| External flash | 2 × GigaDevice GD25Q16E: QSPI bank 2 (PB2, PC11, PE7-10) and SPI4 (PE2/5/6, CS PE4) | Same parts, same pins |
| Supervisor | SP706RE, watchdog input on PC10 (seen toggling) | UM706SS, also PC10 |
| Reload button | PA8, low when pressed | Same |
| Console | WCH CH340C on a micro-USB, from LPUART1 (PB6/PB7) | 3-pin TTL header |
| Other | USB-A host port, SLVU2.8-4 surge protection on each jack | — |
| Internal flash | Stock boot code, byte-identical to the N540's | Same |

Serial ports, from stock's GPIO setup and its own port table in RAM:

| Port | UART | TX / RX | Transmit enable |
|---|---|---|---|
| 1 | USART1 | PA9 / PA10 | PA12 (hardware) |
| 2 | USART2 | PD5 / PD6 | PD4 (hardware) |
| 3 | USART3 | PD8 / PD9 | PD12 (hardware) |
| 4 | UART4 | PD1 / PD0 | PA15 (hardware) |
| 5 | UART5 | PC12 / PD2 | PC8 (hardware) |
| 6 | USART6 | PC6 / PC7 | PE12 (GPIO only: USART6_DE is on PG8/PG12, not in this package) |
| 7 | UART7 | PB4 / PB3 | PE14 (GPIO only: UART7_DE is on PE9, taken by QSPI, or PF8) |
| 8 | UART8 | PE1 / PE0 | PD15 (hardware) |

Ports 1-4 match the N540. The order is stock's table order; on the N540 that matched the
physical ports, and on the N580 it is checked at bring-up.

As executed (2026-12-01): measured with an adapter on each terminal, terminal 6 is UART8 and
terminal 8 is USART6 (terminals 1-5 and 7 are as in the table). The board file therefore
orders ports by terminal: port 6 = UART8 (PE1 / PE0, PD15 hardware DE), port 8 = USART6
(PC6 / PC7, PE12 software DE); port 7 is unchanged. Software DE is on ports 7 and 8, not 6 and
7 as written in this design.

Stock's other outputs and their idle levels: PA3 low (the N540's work light), PA4 and PA5 high,
PA6 low, PB10 low, PD13 high, PE15 low; their functions are not known. One of them is likely
the switch's reset. Stock drives MDIO/MDC (PA2/PC1) as plain GPIO and runs the processor's
Ethernet at 100 Mbit/s full duplex. Stock does not enable the USB controllers.

## Decisions

- The two jacks are a plain switch: one network, one address, the second jack can chain
  another device. Separate networks per jack (the switch's tail-tag mode) are out of scope.
- The N580 runs alongside the N540; until it carries a live bus it can be tested freely, but
  every write to its flash waits for the user's go.
- Stopbit replaces stock on the N580, as on the N540. Stock can be put back over SWD from the
  backup in `dumps/n580/`. The preferred install is from the stock web page (below).

## Build and identity

- One source tree. CMake takes `-DBOARD=n540` (the default) or `-DBOARD=n580`; the N580 is built
  in a directory of its own (`build-n580/`). The N540 build is unchanged: its loader stays
  byte-identical (the usual `cmp` rule: only offsets 680-703, the version, may differ).
- Board files: `src/board/n540/board.h` and `src/board/n580/board.h`, chosen by CMake. Each holds
  its serial port table (UART, IRQ, pins and AF, transmit-enable pin, and whether that pin is
  the UART's hardware DE), its idle output table, its kind of Ethernet (PHY or switch), its
  model name and its host name prefix.
- `PORTS` is a compile definition: 4 unless the build sets it; the N580 build sets 8, and each
  board file asserts that its table has `PORTS` entries. `cfg.h` stays free of hardware.
- Image identity: N580 images carry their own magic numbers, loader `"N8LD"` (0x444C384E) and
  app `"N8AP"` (0x5041384E). The loader, `selfupdate` and the Firmware page refuse an image for
  the other board. The N540's magics (`"N5LD"`, `"N5AP"`) do not change.
- Same update key scheme, same slot and firmware library layouts (same flash chips).

## Settings

- On the N580, `PORTS` is 8 from its first release. The checks that pin the N540's stored
  layout (`SIZE1`, `SIZE2`, the `quiet` offset) apply to the 4-port build only; the 8-port build
  gets its own fixed values, asserted the same way, and the same rule from then on: stored
  records never shrink and nothing in them moves.
- `quiet` (4 bits per port) is a `uint16_t` on 4 ports and a `uint32_t` on 8.
- `more_cfg_t` stays 256 bytes: `modbus_timeout[PORTS]` and `ip[PORTS][4]` grow with `PORTS`, and
  `spare` shrinks to fit (127 bytes on 4 ports, 103 on 8). Its per-port bit fields are 8 bits,
  so `PORTS` may not exceed 8 (asserted).
- Access lists (`acl_t`, 68 bytes per port) keep their own sectors; 8 fit.
- Devices may be on ports 1-8; `DEVS` stays 16. `EXTRA_IPS` stays 3.
- N580 defaults: device name `N580 gateway`, host name `n580-xxxxxx` (from the MAC, as now), and
  everything else as on the N540: DHCP, no web password, ports off.

## Serial ports

- Ports with a hardware DE pin work as now (DE one bit before the first start bit, a quarter
  bit after the last stop bit).
- Ports 6 and 7 drive transmit enable as a GPIO:
  - When a send starts from idle, DE goes high, then the transmitter enable is pulsed off and
    on, which makes the UART send one idle character before the first byte, so the driver is
    on before the first start bit. No busy-wait.
  - When the transmit-complete interrupt finds nothing left to send, DE goes low.
  - The time from DE high to DE low counts as transmitting, as for the other ports (echo
    cancelling uses it). Listen-only and muted ports never raise DE.
  - A reply on these two ports starts one character time later than on the others.
- The USART6, UART5, UART7 and UART8 interrupt handlers are added.

## Ethernet

- The processor's Ethernet is fixed at 100 Mbit/s full duplex (the switch's RMII port); nothing
  is negotiated on the processor side.
- Each jack's link, speed and duplex are read over MDIO from the switch's two built-in PHYs
  (found by scanning for Micrel's ID, expected at addresses 1 and 2; the IDs and addresses are
  recorded at bring-up). The network is up when either jack has a link. If no PHY answers on
  MDIO, the network counts as up and the jacks as unknown.
- The switch keeps its power-on settings. If bring-up shows that stock changes switch
  registers that matter, they are read from a board running stock and set the same way.
- The same code serves the N580 loader. All of it is behind board conditionals, so the N540
  loader is unchanged.
- `/api/hardware` reports `"board":"n580"`, and for the switch its name and a `jacks` array
  (link, speed, duplex for each).

## Outputs at start

The N580's idle table is stock's: PA4, PA5, PD13, PE4 high; PA3, PA6, PA12, PA15, PB10, PC8,
PD4, PD12, PD15, PE12, PE14, PE15 low. Copying stock keeps the switch out of reset, whichever
pin that is. The status light is PA4 and the link light PA5, both active-low (bring-up showed
this; PA3 is not a light).

## Memory

Four more ports add about 50 KB in D2 (serial rings, Modbus state, history, traffic: 12.4 KB
per port), which has 48 KB free on the N540 build. On the N580:

- History and traffic (2.9 KB per port, used only by the processor) move to DTCM for all 8
  ports: 23 KB there, which has 39 KB free; D2 then grows by about 26 KB.
- If D2 is still short, the serial receive ring halves from 4 KB to 2 KB per port.
- The 6 shared line buffers stay; the Hardware page's "data waited" counter shows if they are
  short.
- The linker fails the build if a region overflows; the final numbers are recorded.

## Web, API, MQTT

- Web: the port list, pages and navigation follow the port count; the fixed "4" texts ("to
  port4", "4 × TI SN65HVD75") use it too. The Hardware page shows the switch and each jack's
  link instead of the PHY.
- MQTT and Home Assistant: topics `port1` to `port8`, devices on ports 1-8, HA model `N580` (as the N540's is `N540`).
  Topic structure, `n540.py` and metric prefixes stay as they are.

## Installing from the stock web page

Stock's firmware image starts with a text header, padded with zeros to 4096 bytes:
`{"len":N,"crc":S,"offset":4096,"flag":"ST-7","spareoffset":R,"backup":0,"Image_Addr":"0x90000000"}`.
`crc` is the 16-bit sum of the N payload bytes (checked against the stock image: 21604), and
`spareoffset` is 4096 + N rounded up to 4 KB. The N540's stock image has the same flag. No
signature check has been found in the stock code.

- A build target makes `stopbit-n580-install.bin` in that format. Its payload is the installer:
  a small start-up part that runs from the QSPI flash where stock's boot code starts it, and
  copies the rest, with the N580 loader and app inside, into RAM.
- Before the first upload, the stock code is read to confirm two things: how the boot code
  starts an image (vector table at `Image_Addr` + `offset`, stack, QSPI left memory-mapped),
  and what the stock web page's upload checks beyond the header.
- From RAM, the installer feeds the watchdog throughout and:
  1. Identifies the board by its Ethernet chip over MDIO: KSZ8863 is an N580, IP101G an N540.
     On a mismatch it writes nothing and blinks the status light.
  2. Writes the app into slot A through the same slot code as `selfupdate`, marked kept, and
     verifies it.
  3. Erases internal flash and writes the N580 loader, and verifies it.
  4. Restarts into Stopbit.
- Internal flash is written last, so a failure before step 3 leaves the board in no worse
  state. A power cut during step 3 (about 2 s) needs SWD.
- Stock's settings are not converted; Stopbit starts from its defaults.
- Known limit: stock copies an upload over its own app before starting it, so after a refused
  (wrong-board) install, stock is gone. Stock's TFTP recovery is never reached: the install
  program's stop loop keeps feeding the watchdog, so stock does not restart. Recovery is over
  SWD. The file name and the README make the board explicit.

## Bring-up

Each step that writes flash waits for the user's go.

1. No flash writes: run the N580 loader from RAM over SWD (`ramrun`). Checks: network through
   the switch, the MDIO scan of the jack PHYs, the watchdog, the status light.
2. If the app can be started from RAM the same way, run it there and test the ports; otherwise
   this waits for step 3. Checks: all 8 ports with the console's `wiretest`, `send` and `log`
   against a USB-RS485 adapter on the SWD host; the physical port order; ports 6 and 7 at
   9600, 115200 and 1000000 baud.
3. Install: upload `stopbit-n580-install.bin` on the stock web page. Fallback: SWD and
   `selfupdate`, as on the N540.
4. Then the port tests of step 2 if they waited, both jacks linking, and a device chained on
   the second jack.

## Testing

- Host tests built for 4 and for 8 ports, including the N580's settings layout and defaults.
- The installer's header (`len`, sum, `spareoffset`) is checked against the stock images' own
  headers, re-created from their payloads.
- The N540 loader compares byte-identical; the N540 app passes its tests and is installed
  later through the normal flow, with the user's go.

## Docs

- `docs/HARDWARE.md`: an N580 section (parts, pin map, how it was read). The factory MAC
  address stays out of the repo.
- README: building for the N580, and installing from the stock page or over SWD.
- `docs/GATEWAY.md`: where the port count shows (ports, topics, devices).

## Out of scope

Separate networks on the two jacks; the USB console and the USB-A port; converting stock
settings; an installer for the N540 (the method carries over: same flag); more than 3 extra
addresses.

## As executed (2026-12-01)

The design above stays as approved. Where the work went otherwise:

- Extra addresses: every N580 port may have an address of its own, so up to 7 extra
  addresses (`EXTRA_IPS` is `PORTS - 1`, `IPALIAS_MAX` 7). The user's decision of
  2026-12-01; the N540 keeps 3.
- Memory: history and traffic stay in D2, and the N580's serial receive ring is 2 KB a port
  instead (the fallback above). On the N580 DTCM was already 84.6% full: the 23 KB move
  would have overflowed it by about 3.7 KB, and moving history alone would have cut the
  stack's room from about 32 KB to 22 KB. Halving the rings freed 16 KB of D2. The cost: at
  460800 baud or more a long main-loop pause can lose received bytes, counted in `rx_lost`
  (`docs/GATEWAY.md`).
- Reply and export sizes are defined once, per board, in `src/app/bufsizes.h`: replies
  8,192 bytes on the N580 (5,632 on the N540), the export's text 7,168 (3,456). Each keeps
  512 bytes beyond its worst case, except `/api/state` on the N580, which keeps 384: a
  larger reply buffer does not fit in ITCM.
- lwIP's pools are per board (`src/net/lwipopts.h`): on the N580 48 connections, 12
  listeners, 16 UDP and 256 segments, checked against what the firmware opens.
- The final memory figures are in `docs/HARDWARE.md`.
- Bring-up's app run from RAM and the port tests wait for the install: the app writes its
  event log to flash when it starts.
- The USB console moved into scope (the micro-USB through the CH340C, on an LPUART), with
  the case lights; the "out of scope" line above is superseded.
- Lights: STATUS is PA4 and LINK PA5, both active-low (the design said PA3).
- The stock page accepts only an encrypted upload: `tools/usrcrypt.py` encrypts the installer
  file with a key that sits in the stock firmware. The key is never in the repository (a
  repository secret in CI).
- Public builds (`-DUPDATE_KEY=none`, which the release installer is) carry no update key.
  The first web password is set from the page, unsigned, in a 10-minute window after the unit
  starts, and only while none is set.
- The switch's reset is on PD13 (active low). It is pulsed only when no PHY answers, so a
  restart does not drop the link of devices chained through the second jack.
