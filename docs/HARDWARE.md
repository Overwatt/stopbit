# Hardware notes — USR-N540 and USR-N580

What we know about the N540 board, how to access the stock unit, and the pin map we
still have to recover. The authoritative, machine-readable pin map is
[`src/board/n540/board.h`](../src/board/n540/board.h); this doc is the human context.

## Identity

- **Product:** USR-N540 (USR-N540-H7-4 variant: 4× RS485), by Jinan USR IOT / PUSR.
- **Product page:** https://www.pusr.com/products/4-port-RS485-to-ethernet-converters-usr-n540.html
- **Manual (N580/N540/N520/N510):** https://www.pusr.com/uploads/20220830/64f5a4f2044d1fedbe711044f87bf6f1.pdf

## Silicon (from chip markings)

| Ref | Part | Role |
|---|---|---|
| MCU | **STM32H750VBT6**, LQFP100, Cortex-M7 | main processor, run @ 400 MHz |
| Flash ×2 | **2× GigaDevice GD25Q16** (25Q16ESIG), SOIC-8 | 2 MB each = **4 MB** external SPI NOR (matches datasheet "128K+4M"). Likely code (QSPI XIP) + data/web, or QUADSPI dual-flash. |
| PHY | **IC Plus IP101GRI**, QFN | 10/100 **RMII Ethernet PHY** |
| Magnetics | **OUYCORE FC1680C** | 10/100 LAN transformer (PHY ↔ RJ45) |
| RS485 ×4 | **TI SN65HVD75**, SOIC-8 | 3.3 V half-duplex RS485 transceiver (DE pin3 / RE̅ pin2) |
| Watchdog | **Union UM706SS** | supervisor and watchdog on PC10. Its datasheet says a floating WDI disables the watchdog; with PC10 set as an input that might make long SWD writes safe. Not tested here |
| Xtal ×2 | 25.000 MHz | one = MCU HSE; one = IP101GRI reference (PHY makes 50 MHz RMII clock internally) |

Internal flash is only 128 KB — the stock app lives in external flash and is
loaded by a small internal bootloader. See ROADMAP M0.

## Accessing the stock unit (for reference / config capture)

- **Web UI:** `http://<ip>/` — HTTP Basic auth, default **admin / admin**.
  Server is "webnet 2.0.0" (flaky under scripted access; use a browser).
- **Telnet (port 23):** this is a **serial DATA socket** (RS485 Port 1 default
  TCP server), *not* a shell. The N540 is bare-metal — no OS, no filesystem.
- **UDP discovery/config:** broadcast on **port 1901**, keyword `FF010102`
  (from USR EthernetTool `broadcast.json`).
- **Firmware flashing (stock):** USR tools (USR-M4.exe) push a `.bin` over a
  TFTP-style upload (`firmware.bin`/`octet`) with a hardware-match header.
  → The vendor path rejects non-USR images, so **our firmware needs SWD**.
- Flash region sizes hinted by EthernetTool `config.json`: param ≤ 52 KB,
  web ≤ 300 KB.

## Debug headers (from board photos)

- **5-pin header** (pin-1 arrow): almost certainly **SWD** —
  SWDIO/SWCLK/NRST/GND/3V3 in some order. Buzz out with a multimeter
  (SWDIO=PA13, SWCLK=PA14 on the MCU; GND to ground plane; 3V3 to a cap).
- **`T R G` 3-pin header:** **TX / RX / GND** UART console (3.3 V TTL).

## Pin map

`src/board/n540/board.h` holds the values; this is how sure we are of them.

| Function | Pins | Confidence |
|---|---|---|
| Ethernet RMII + MDIO | PA1 PA2 PA7 PB11-13 PC1 PC4 PC5 | ✅ working link, MDIO reads PHY |
| **External watchdog (WDI)** | **PC10**, UM706SS, 1.6 s (1.0 to 2.25 s) | ✅ by experiment; part from its marking |
| Ext flash 0 | CLK PB2, CS PC11, IO PE7-10 | ✅ JEDEC C84015 |
| Ext flash 1 | SCK PE2, MISO PE5, MOSI PE6, CS PE4 | ✅ JEDEC C84015 |
| RS485 ports 1-4 | USART1 PA9/PA10, USART2 PD5/PD6, USART3 PD8/PD9, UART4 PD1/PD0 (TX/RX) | ✅ tested on each port with a USB-RS485 adapter |
| RS485 DE 1-4 | **PA12, PD4, PD12, PA15** (high = transmit; the UARTs' RTS/DE pins) | ✅ same; also stock's own per-port table |
| Reload button | PA8, pull-up, low when pressed | ✅ pressed on the bench; same 3 to 15 s hold as stock |
| Work light | PA3 (N540) | ✅ seen blinking |
| `T R G` console | LPUART1 PB6/PB7 | likely: stock sets it up beside the four ports; not tested |
| N580 micro-USB console | CH340C on LPUART1, TX PB6, RX PB7 (AF8) | Stopbit's console runs on it at 115200 8N1 (see `docs/GATEWAY.md`) |
| Other stock outputs | PC8 PD13 PD15 PE12 PE14 | unknown |

### How the direction pins were found

Stock's serial transmit routine (file offset `0x6b000` in `dumps/extflash0.bin`) sets
the pin at `[port+12]/[port+16]` before sending, waits for TC, then clears it. The port
structs are in the compressed `.data` (source `0xc4614`, copied to `0x24000000`); unpacked,
they are at `0x2400079c` with a stride of `0xb0`, in port order. An earlier sweep missed
the pins because it watched only the RX lines, which idle high whether the receiver is on
or off.

Our firmware uses the UART's hardware driver enable: DE rises one bit before a burst and
falls a quarter bit after the last stop bit. With A and B swapped, received bytes come out
as `(~b << 1) | 1`.

## USR-N580

The 8-port sibling of the N540, by the same maker. Stopbit builds for it with
`-DBOARD=n580`; the pin map is [`src/board/n580/board.h`](../src/board/n580/board.h). The
facts below come from the chip markings and from a read-only look at the stock firmware
while it ran.

Installing Stopbit from the stock web page, with no ST-Link, is described in the
[README](../README.md#install).

### Parts

| Part | N580 | Compared with the N540 |
|---|---|---|
| Processor | STM32H750VBT6, LQFP100, 25 MHz crystal, read protection level 0 | Same |
| RS485 | 8 × TI SN65HVD75 | Same part, 8 instead of 4 |
| Ethernet | Micrel KSZ8863RLL 3-port switch: two jacks and an RMII port to the processor | IP101G PHY |
| External flash | 2 × GigaDevice GD25Q16E: QSPI bank 2 (PB2, PC11, PE7-10) and SPI4 (PE2, PE5, PE6, CS PE4) | Same parts, same pins |
| Supervisor | SP706RE, watchdog input on PC10 (seen toggling) | UM706SS, also PC10 |
| Reload button | PA8, low when pressed | Same |
| Console | WCH CH340C on a micro-USB, from LPUART1 (PB6/PB7) | 3-pin TTL header |
| Other | USB-A host port; SLVU2.8-4 surge protection on each jack | None |
| Internal flash | Stock boot code, the same as the N540's | Same |

### Serial ports

From stock's GPIO setup and its own port table in RAM.

| Port | UART | TX / RX | Transmit enable |
|---|---|---|---|
| 1 | USART1 | PA9 / PA10 | PA12 (hardware) |
| 2 | USART2 | PD5 / PD6 | PD4 (hardware) |
| 3 | USART3 | PD8 / PD9 | PD12 (hardware) |
| 4 | UART4 | PD1 / PD0 | PA15 (hardware) |
| 5 | UART5 | PC12 / PD2 | PC8 (hardware) |
| 6 | UART8 | PE1 / PE0 | PD15 (hardware) |
| 7 | UART7 | PB4 / PB3 | PE14 (GPIO only: UART7_DE is on PE9, taken by QSPI, or PF8) |
| 8 | USART6 | PC6 / PC7 | PE12 (GPIO only: USART6_DE is on PG8/PG12, not in this package) |

Ports 1-4 match the N540. Port N is terminal N, measured on 2026-12-01 with a USB-RS485
adapter on each terminal in turn (two-way tests). Stock's own port table lists 6 and 8 the
other way round (USART6 sixth, UART8 eighth), but terminal 6 is UART8 and terminal 8 is
USART6, so Stopbit's table differs from stock's there. Firmware drives ports 7 and 8's
transmit enable as a plain pin (see the firmware's serial code); the other six use
the UART's own driver enable.

### Other outputs

Stock's other outputs and their idle levels: PA3 low (the N540's work light; on the N580 stock
pulses it only while updating), PA4 and PA5 high (the N580's two case lights, below), PA6 low,
PB10 low, PD13 high, PE15 low (PA6, PB10 and PE15 are hardware-version straps that stock reads
once at start and then leaves low as outputs). Stopbit sets all of them to stock's idle levels
at start. Stock drives MDIO and MDC (PA2, PC1) as plain GPIO and runs the processor's Ethernet
at 100 Mbit/s full duplex. It does not enable the USB controllers.

PD13 is the switch's reset, active low (idle high). Found on 2026-12-01: after the stock
firmware's update-and-reboot the KSZ8863 answered no MDIO address (every read 0xFFFF) with
all pins at their normal levels, and a 20 ms low pulse on PD13 made it answer at addresses 1,
2 and 3 again. Stopbit pulses it (10 ms low, then 100 ms to settle) only when no PHY answers
at start, so a normal restart does not drop the link of devices chained through the second
jack.

### N580 case lights

| Light | Pin | Lit when | Stopbit shows |
|---|---|---|---|
| STATUS | PA4 | the pin is low (active low) | heartbeat blink (slow; fast while the reload button would act); steady on in the loader |
| LINK | PA5 | the pin is low (active low) | on with a link on either jack; dark for about 30 ms on traffic (at most four times a second); off in the loader |

Both idle high (off) at start, as stock leaves them. Pins and polarity from the stock
firmware's code; checked on the bench on 2026-12-01: the heartbeat blinks on STATUS, LINK is on
with a link and flickers with traffic. (The loader's steady STATUS needs a loader update, not
yet installed on the bench unit.)

The micro-USB console was checked the same day: the CH340C enumerates (USB 1a86:7523) and
Stopbit's console answers at 115200 8N1 with its banner and prompt; `status`, editing with
Backspace and Ctrl-C work. Some micro-USB cables carry power only; with one of those the
computer sees no device at all.

Still unknown: the straps' meaning (PA6, PE15, PB10), which stock only holds low.

### SWD header

Five pads, labelled VDD_3V3 (the square pad), GND, MR, SWDIO and SWCLK. MR is the SP706's
manual-reset input, not the processor's NRST. Resetting the processor through it (an ST-Link's
reset wire on MR) has not been tried: the supervisor would stretch the reset by about 200 ms,
and its watchdog output probably drives MR too, so leave it unconnected; the scripts reset the
chip over SWD. A genuine ST-LINK/V2 (20-pin CN3) takes VDD_3V3 on pin 1 (it senses the target's
voltage there and will not connect without it; about 2.7 V reported means pin 1 is not
connected and the probe is being fed through a signal line), GND on pin 4, SWDIO on pin 7 and
SWCLK on pin 9; nothing on pin 19, its own 3.3 V. Jumper wires pressed onto the bare pads
connect only now and then: solder a header. As on the N540, the watchdog on PC10 resets the chip about every 1.6 s unless
it is toggled, even while halted, so long SWD flash writes are not safe; run the loader from
RAM (`tools/ramrun.sh HOST build-n580`) and let it install itself.

### How the pin map was read

Read-only, over SWD, while stock ran: the GPIO registers of every port (mode, output type,
alternate function, output data) and stock's port table in RAM at `0x240007b8`, stride
`0xb0`, in port order. Nothing was written to the unit. The stock firmware images stay
private (`dumps/` is not in the repository).

### Stopbit's loader, run from RAM

On 2026-12-01 the N580 loader ran from RAM (`tools/ramrun.sh HOST build-n580`), with nothing
written to flash, and the board went back to stock with a reset:

- The watchdog on PC10 was fed; both flash chips answered (JEDEC `C84015`); both firmware
  slots read as empty.
- The switch's two jack PHYs answer on MDIO at addresses 1 (LAN1) and 2 (LAN2), both with
  the ID `0x00221430` (Micrel). Their standard registers (BMSR, ANAR, ANLPAR) give link,
  speed and duplex.
- With the processor's side fixed at 100 Mbit/s full duplex, the loader took an address by
  DHCP and answered `/status` and ping through LAN1, then through LAN2 when the cable was
  moved; each jack's link followed the cable. No receive errors.
- A jack without link kept reporting the speed and duplex bits of its last link; link is
  what counts. The firmware now clears them when the link goes.
- Not checked: the status light, and a second device chained through the other jack.

### Installing Stopbit on the N580

Tried on 2026-12-01, in this order:

1. **The stock page's own path.** The stock web page's firmware upload takes a file it
   decrypts (a fixed-key stream cipher, after a 4-byte prefix it ignores) and then checks
   for the stock header (`"flag":"ST-7"` and a 16-bit sum). A plain header-and-payload file
   is refused ("Firmware download failed"). Stock's own firmware, re-wrapped by
   `tools/mkstock.py` and encrypted the stock way, was accepted, installed by the stock boot
   code, and read back unchanged.
2. **The installer through the stock page.** `stopbit-n580-install.bin`, encrypted the same
   way, was accepted; the stock boot code copied it and started the stub, which copied the
   install program, app and loader into RAM and handed over. The install program then
   refused at its board check, writing nothing: the switch did not answer on MDIO. Stock's
   update and restart had left it in a state only its reset clears. That reset is PD13,
   active low: a 20 ms low pulse brought the switch back at MDIO 1, 2 and 3. The firmware now
   pulses it when no jack PHY answers, and only then, so a restart does not drop the link of
   devices chained through the second jack.
3. **The install finished over SWD.** With the stock app already replaced by the installer,
   the same install program (with the reset fix) ran from RAM over SWD
   (`tools/installrun.sh HOST build-n580 --real`): it wrote the app into a slot, confirmed
   it, wrote the loader into internal flash and restarted. Stopbit came up by DHCP: board
   `n580`, loader and app of the same build, the switch's jacks reported, 8 ports (all off),
   no receive errors, still running after a minute.

The encryption key for the stock page is a constant in the stock firmware (the same on the
N540 and N580); it is not in this repository.

### Back to stock

`tools/restorerun.py DUMPDIR --net UNIT [--real]` writes a unit's saved flash images (the two
external chips and the internal flash, as dumped over SWD, checked against their SHA256SUMS)
back over the network. Stopbit's loader runs the restore program (`restore_net.bin`) from RAM,
signed with the update key; each 256 KB piece then goes to it as a signed POST whose path
carries the chip, the address and the piece's CRC. The program checks the CRC, compares,
erases, writes and reads back, in this order: the settings chip, the program chip, then the
internal flash, which restarts the unit into what was written. Until that last step Stopbit's
loader is still in the internal flash, so a failure leaves the unit on the network. Without
`--real` it only compares. Without `--net` the same runs over SWD (`restore_ram.bin`), which
needs a reliable SWD connection.

Done on 2026-12-02: a dry run, then the real one (54 s); stock came back with its own
settings. It answered on the network only after a power cycle: like its own update path, a
soft restart into stock leaves the switch needing its reset.

### Stopbit's memory on the N580

The app for the N580, against the N540's, as built on 2026-12-01, remeasured at the end of the branch (bytes, from the linker):

| Region | N580 | N540 | What grew on the N580 |
|---|---|---|---|
| ITCM, 64,512 | 62,592 (1,920 free) | 54,912 | the 3 web reply buffers, 8,192 each (5,632 on the N540) |
| DTCM, 131,072 | 118,664: 24,696 for the stack | 103,872: 39,488 for the stack | the export's text (7,168) and the reply scratch; 8 ports' state and settings |
| D2, 294,912 | 289,888 (5,024 free) | 245,808 (49,104 free) | 8 ports' Modbus state, send buffers, traffic and history; lwIP's pools for 8 ports. The receive buffers are 2 KB, so 8 take what the N540's 4 take |
| D3, 65,536 | 58,112 | 58,112 | |
| AXI, 524,288 | 371,784 | 369,320 | the program; the TLS heap takes the rest |

The linker's DTCM figure includes a 12,288-byte guard for heap and stack; the stack's room is
131,072 less the figure without that guard. The reply sizes and their worst cases are in
[`src/app/bufsizes.h`](../src/app/bufsizes.h).
