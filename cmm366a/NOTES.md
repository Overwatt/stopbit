# CMM366A-WiFi: notes

Facts gathered so far, with where each came from and how sure we are.
Source "manual" = `CMM366AWIFI.pdf` (SmartGen user manual v1.1, 2022-08-22, 17 pages).
The manual is copyrighted "all rights reserved": keep it out of any public repo.

## From the manual

**Ports**
- RS485 (isolated), terminals 8 B(-), 9 A(+), 10 SCR.
- RS232, terminals 11 RX, 12 TX, 13 GND.
- LINK: SmartGen's own port. The wiring figure shows GND, VCC, RX and TX on a small
  8-way header, so it is probably a TTL UART.
- USB host (type A): talks to the controller's USB port.
- USB device (type B): to a PC running SmartGen's configuration software.
- So the MCU needs about four UARTs (RS485, RS232, LINK, WiFi module) plus two USB
  controllers. The F205 has six U(S)ARTs, OTG FS and OTG HS with an internal FS PHY,
  which fits.
- 2 dry-contact inputs (terminals 3 and 4, active to B-) and 1 relay with NO/COM/NC
  (terminals 5 to 7, 1 A at 30 V DC).
- Power 8 to 35 V DC from the starter battery (terminals 1 B-, 2 B+). Draws 2 W idle and up to 5 W.
- 6 LEDs: POWER/ALARM (green or red), then RS485, USB, WIFI, LINK and RS232 (red).
- One button in a hole: hold 1 s for a lamp test, 10 s for a factory reset (then it has to be
  configured again with the PC software).

**How stock works**
- The module logs in to the SmartGen cloud, by default `www.monitoryun.com` port 91 with
  security code `123456`. It uploads JSON with "a compression algorithm".
- The cloud tells the module which controller protocol to use. The controller model, port, baud
  rate and Modbus ID are set **on the cloud platform**, not on the module, and the module must
  reboot after a change.
- **The cloud can start and stop the generator.** Input function 2, "Remote Control Inhibited",
  blocks cloud start and stop while it is active. Relay function 8 is "Remote Control Output",
  driven from the cloud with a fixed 20 s delay.
- Settings over USB: DHCP or static IP, a MAC address, SSID and password, site name, server
  URL and port, security code, a manual location (the "GPS"), and the input and relay functions.
  The software also shows the hardware version, the firmware version and date, the module time,
  and the Module ID with its login password.
- The manual's sample unit: hardware V1.2, software V1.0, issued 2017-12-20.

**Clues**
- **The default MAC is `00.08.DC.01.02.03`, and the screenshot shows `00-08-DC-…`.
  `00:08:DC` is WIZnet's OUI.** The WiFi part may be a WIZnet WizFi module, or the code may be
  shared with the Ethernet model (CMM366A-ET), which probably uses a WIZnet W5500 chip. The
  troubleshooting table even says "Ethernet parameters" and "cable". The photos will settle it.
  Confidence: medium.
- **The Module ID is the STM32 96-bit UID.** The sample ID `3830…0037` is 12 bytes. Read
  backwards, it gives wafer X/Y 0x37/0x56, wafer 9 and an ASCII lot number, which is ST's UID
  layout. So the cloud identity comes from the chip UID. Confidence: high. A real unit's ID is
  private: keep it out of the repo.

## From the board photos (2026-12-02)

- **MCU: STM32F205RET6** (ST logo, LQFP64), as the user said. Confidence: high.
- **WiFi: MXCHIP EMC3290-S**, label "ZJ6", date code X2408, CMIIT ID 2023AP9061(M). The FCC
  datasheet (FCC ID P53-EMC3290, v0.5) says it is a **Realtek RTL8720DF** (AmebaD: two Arm
  cores, dual-band 2.4/5 GHz WiFi, BLE 5.0, flash inside the module). It has an IPEX antenna
  connector. MXCHIP modules usually ship with MXCHIP's AT firmware over UART, so stock probably
  drives it with AT commands; the dump will show which. So the `00:08:DC` MAC clue was a red
  herring, or is left over from the Ethernet model's code. The label also carries a 12-hex-digit
  number, probably the module's MAC: private, never in the repo. Confidence: high on the part,
  medium on AT over UART.
- This unit was built in 2024 or later, so it is newer hardware than the manual's 2017 sample.
- **J5**: a 2×4 SMD box header, pin 1 marked, next to the power supply (10 µH inductor, R41
  and R43 10 k). The manual's LINK figure shows a 2×4 header, so J5 is probably the **LINK
  port**, not SWD. Confidence: medium.
- The board looks conformally coated (glossy), so test pads may need the coating scraped off.
- **J5 may be the debug header instead** (the user's guess, 2026-12-02). It sits between the
  lamp-test button and the bottom terminal block. The LINK cut-out in the case is in about the
  same place, so a continuity check decides it: J5's 8 pins against MCU pins 46 (PA13 SWDIO),
  49 (PA14 SWCLK), 7 (NRST), 60 (BOOT0), 42/43 (PA9/PA10, the ROM bootloader's USART1), VDD
  and ground.
- **J5 tested 2026-12-02: not the STM32's programming header.**
  - Voltages with the board on USB: one pin 3.3 V (VAPP read 3.29 V), one ground, one about
    3.4 V, one 3.7 V, one 4.5 V, and three near 0 V.
  - SWD did not connect with SWDIO on the 3.4 V pin and SWCLK on two of the 0 V pins.
  - None of the three 0 V pins is BOOT0: pulled to 3.3 V through 1 kΩ, the stock firmware
    still booted.
  - Guess: J5 serves another part, perhaps the 4G model's modem, since 3.7 to 4.5 V suits a
    modem supply.
  - Next: wires straight to the STM32's legs 46 and 49 (and 7, NRST).
- **ROM bootloader reached, 2026-12-02.** The user pulled BOOT0 high on the chip, and the
  board came up as "STM32 BOOTLOADER" (0483:df11, DFU v1.1a, bcdDevice 0x2200) on its own USB
  port. So the USB port is PA11/PA12 (OTG FS) and the crystal suits the ROM DFU. That is a
  recovery path that can't be erased.
  - Alternates: 0 internal flash `0x08000000 04*016Kg,01*064Kg,07*128Kg`, which is 1 MB: the
    ROM's generic F2 string, not proof of the size; 1 option bytes `0x1FFFC000`; 2 OTP
    `0x1FFF7800`; 3 device feature.
  - The DFU serial comes from the chip UID: private, never in the repo.
- **Flash is read-protected (RDP level 1), inferred with high confidence.** Every DfuSe
  Set Address Pointer (for flash and for the option bytes) is refused with dfuERROR /
  errVENDOR, which is how the ST bootloader answers while read protection is on (AN3156). It
  is not level 2, because level 2 disables the ROM bootloader, and that ran. Not yet confirmed
  over SWD (FLASH_OPTCR).
  - **Do not send DFU "read unprotect"** (or dfu-util `:unprotect`, or an option-byte
    change): it mass-erases the flash, and stock is gone.
  - Per the project rules: stopped and told the user. The ways forward are the user's call.
- **Stock erased, 2026-12-02, with the user's go.** The user accepted losing SmartGen's
  firmware ("it's been sitting in a box for a year").
  - Sent DFU read-unprotect: `dfu-util -d 0483:df11 -a 0 -s 0x08000000:unprotect:force -D <dummy>`.
  - Checked afterwards over DFU:
    - option bytes `f3aa 0c55 f3aa 0c55 ffff 0000 ffff 0000`: RDP 0xAA (level 0);
      USER 0xF3, so BOR level 3, WDG_SW=1 (software watchdog), nRST_STOP=1, nRST_STDBY=1;
      WRP 0x0FFF (no sector write-protected);
    - flash 0x08000000 to +512 KB all 0xFF;
    - OTP 528 bytes all 0xFF (never used).
- **The supercap keeps the STM32 powered after USB is unplugged**, so a replug does not restart
  it. To enter the ROM bootloader: hold the BOOT0 button and pulse NRST (pin 7) to ground.
  Our firmware should offer a "restart into the bootloader" command, so that updates don't
  need hands on the board.
- Other parts:
  - a CR2032 holder (the RTC backup, so VBAT);
  - a VINATech VEC5R4504QG supercapacitor (5.4 V, 0.45 F), probably hold-up power for a
    power-fail alarm;
  - an isolated RS485 transceiver module marked "M485", date 240918, V201;
  - the lamp-test/reset button;
  - a 10 µH buck inductor;
  - LEDs down the right edge.
- STM32F205 LQFP64 power pins: VDD 19, 32, 48, 64; VSS 18, 63; VCAP 31, 47; VBAT 1.

## Pin map (bring-up firmware, 2026-12-02)

Pull test with the board on USB only, the WiFi module off and nothing on the ports:
- **held high:** PA6 PA7 PA9 PA10 PA15 PB3 PB4 PB5 PB6 PB8 PB9 PB10 PB11 PB12 PC4 PC6 PC7 PC8 PC10
  PC11 PC12
- **held low:** PA2 PA3 PB0 PB2 PB13 PB14 PB15 PC0 PC5 PD2
- **open:** PA0 PA1 PA4 PA5 PA8 PB1 PB7 PC1 PC2 PC3 PC9 PC13

The LED search (2026-12-03, the user watching the panel): the first sweep (2026-12-02) had missed
PC10, PC11 and PC12. No LED is on the open pins or on PA13/PA14/PC14/PC15 (all 16 driven low,
then high: nothing), nor on PB2 or PC5 driven high, nor on PA6 PA7 PB6 PC4 PB10 PB12 PC6 PB8 PB9
driven low.

| Pin | Function | How sure |
|---|---|---|
| PA11/PA12 | USB device port (type B), OTG FS | certain (ROM DFU and our CDC run on it) |
| PH0/PH1 | 8 MHz crystal (HLC 8.000) | certain (HSE starts; USB works) |
| **PB0** | **WiFi module power or enable, active high** (held low by a pull-down) | certain: AT answers only while PB0=1 |
| **PA2/PA3** | **USART2 TX/RX to the EMC3290**, 115200 8N1, echo on | certain: `AT` → `OK` |
| **PC0** | **relay**, active high (held low) | certain: clicks on and off with PC0, confirmed by the user |
| **PA6** | **INPUT1 (terminal 3), active low**: low while the terminal is connected to B- (held high by a pull-up on the board) | certain: `watch` (2026-12-03, the board on a B+/B- supply) saw PA6 low for the 5 s the user bridged terminals 3-1, first as asked, and no other pin change |
| **PA7** | **INPUT2 (terminal 4), active low**, as INPUT1 | certain: the same `watch` saw PA7 low for the 5 s the user bridged terminals 4-1, second; the contact bounced once for about 50 ms at the start |
| **PA15** | **POWER/ALARM LED, red half (alarm)**, active low | certain: the sweep, a named re-run, and the user saw red (2026-12-03) |
| **PC10** | **POWER/ALARM LED, green half (power)**, active low | certain: driven alone, the user saw green (2026-12-03) |
| **PC11** | **RS485 LED**, active low | certain: driven alone (2026-12-03) |
| **PC12** | **USB LED** (the USB host port's), active low | certain: driven alone (2026-12-03) |
| **PB3** | **WIFI LED**, active low | certain: the sweep plus a named re-run |
| **PB4** | **LINK LED**, active low | certain: the sweep plus a named re-run |
| **PB5** | **RS232 LED**, active low | certain: the sweep plus a named re-run |
| **PC8** | **green LED in a corner of the board** (not on the panel list), active low | certain: the sweep plus a named re-run |
| **PC8** | **USB host port (type A) 5 V switch, active low; the green LED in the corner shows it** (stock kept it on) | certain: with PC8=0, PB13 (OTG HS VBUS) goes high and PB14/PB15 stop being held low |
| **PD2** | **the one button (lamp test / factory reset), active high, pulled down; very likely the same net as BOOT0** | certain for PD2: `watch` shows every press; BOOT0 sharing inferred (hold it at reset → ROM bootloader) |
| **PC6/PC7** | **RS485 port: USART6 TX/RX** | certain: the Mac's USB-RS485 adapter ↔ the board both ways; Modbus RTU reads round-trip at 9600 with good CRCs, up to 255-byte replies |
| **PB12** | **RS485 direction, active low: low = transmit** (idles high on a pull-up = receive). The receiver is off while transmitting, so there is no echo | certain: the Mac gets the board's lines only while PB12 is low; PC5 and 30 other pins at either level do nothing |
| PB13-PB15 | USB host port (type A) on OTG HS with its FS PHY: VBUS, DM, DP | likely: PB13 follows the PC8 5 V switch |
| PB2 | BOOT1 (pulled down) | likely |
| **PB10/PB11** | **RS232: USART3 TX/RX** (PB10 TX to terminal 12, terminal 11 to PB11 RX) | certain: with a jumper on terminals 11-12, `loop usart3` gets its marker back at 9600 and 115200; nothing without the jumper (2026-12-03) |
| PA9/PA10? | **LINK: probably USART1 TX/RX** | likely: the only other UART pair with both pins held high (usart1b PB6/PB7 and uart4 PA0/PA1 have a floating pin, and gave no loopback with the RS232 jumper). PA10 can't be OTG ID: a type-B port has no ID pin. Not yet driven: first confirm PA9 isn't the USB 5 V sense line (about 3.3 V on pin 42, not 5 V) |
| **PB8/PB9** | **I2C (SCL/SDA) to an EEPROM at 0x50** (24Cxx); no RTC chip on the bus, so the clock is the STM32's own RTC on the CR2032 | certain for the ACK at 0x50 |
| PA5/PA6/PA7 | no SPI flash answered the JEDEC ID (CS tried: PA4, PC4, PB6, PA8, PC9); PA6 and PA7 turned out to be the inputs | tested |

The WiFi module as found, from queries only:
- `+FWVER:at_basic_A247`; `+UART:115200,8,1,NONE,NONE`; `+WDHCP:ON`;
- `+WJAPS:CONNECTING` (a stored network); `+WEVENT=ON`; `+CIPEVENT=ON`; `+CIPRECVCFG:1` (push);
- socket 0 is `tcp_client` to `www.monitoryun.com:91` (SmartGen's cloud) with `+CIPAUTOCONN:1`;
- `+MQTTAUTOSTART:0`; `+BLE:OFF`; `+UARTFOMAT:1024,100`.
Our firmware must stop socket 0 and turn off its auto-connect.

## The I2C EEPROM (stock settings), read 2026-12-02

- A 4 KB chip (24C32 type, 2-byte addresses, 32-byte pages) at 0x50 on PB8 (SCL) / PB9 (SDA).
  The size comes from the read wrapping every 4096 bytes.
- **The first backup (dumps/eeprom-20261202-*/, made by the bring-up `eedump`) is rotated by 0xBFF.**
  That command set only one address byte, so its start was arbitrary. The firmware's proper
  2-byte-address read gives absolute addresses: `absolute[a] == first_backup[(a + 0xBFF) % 4096]`,
  checked over all 4096 bytes. The absolute image is dumps/eeprom-*-abs/eeprom.bin. Both are
  outside the repo (mode 0600): they hold private data.
- Stock's layout at **absolute** addresses (offsets only; no values here):
  - 0x001: header `55 AA FF 55 AA`, then small 16-bit settings.
  - 0x038 and 0x058: two 11-character strings: the WiFi network name and its key, in plain text.
    They are the user's own network.
  - 0x0FA: the cloud host (`www.monitoryun.com`); 0x146 holds 0x5B = 91, the cloud port.
  - 0x122: a 14-character id; 0x136: a 6-character string that looks like a default password.
  - 0x668: a 10-digit number stored as UTF-16 (looks like an SMS alarm phone number).
  - 0x19A: 12 bytes, perhaps an id derived from the chip.
  - 0x82A: small numbers (1000, 6000: timeouts?).
- Our firmware replaces all of this with its own two settings slots (0x000 and 0x400). The plan
  had it erase the chip the first time stock's header is seen at 0x001.

## The WiFi module on the hardware (A247), tested 2026-12-02

Tested through the bring-up console's bridge (`tools/modat.py`), with Mac clients over WiFi.
The raw log is in the gitignored dumps/module-spike/.

- **Stock's cloud client is off:** `AT+CIPAUTOCONN=0,0` then `AT+CIPSTOP=0`. Auto-connect now
  reads 0. (Writing this was allowed by the user that night.)
- **Joining:** `AT+WJAP=<ssid>,<key>` answers OK after about 4 s. `+WEVENT:STATION_UP` can come
  with a quick `STATION_DOWN` and a second `UP` while it settles; wait for `AT+WJAPS` →
  `STATION_UP`. `AT+WJAP?` gives `<ssid>,<bssid>,<channel>,<rssi>`. `AT+WJAPIP?` gives
  `<ip>,<mask>,<gateway>,<dns>`.
- **After some commands the module stalls for a moment and keeps only 16 bytes of the next
  command.** Seen after `AT+CIPSTART` and `AT+CIPSTOP`, perhaps a flash save (`AT+CIPCFGSAVE`
  exists). The next command came back cut at 16 characters with no OK, or as ERROR. With a 1 s
  pause between such commands it never happened. A 3-byte `AT\r` fits in the 16 bytes, so
  probing with `AT` until OK is a safe way to wait.
- **Servers:** `AT+CIPSTART=<id>,tcp_server,<port>` (ids 1 and 2 used, for 502 and 80).
  `AT+CIPSTATUS=<id>` → `+CIPSTATUS:tcp_server,0`.
- **Client connects:** `\r\n+CIPEVENT:CLIENT,CONNECTED,<ip>,<rport>\r\n`; closes:
  `+CIPEVENT:CLIENT,CLOSED,<ip>,<rport>`.
  - **The event doesn't say which server.**
  - **A client's data can arrive before its CONNECTED event.**
- **Data:** `\r\n+CIPEVENT:SOCKET,0,<rport>,<len>,<len raw bytes>\r\n`. The bytes may hold
  `\r\n`, so count them; don't look for line ends. **The id is always 0** (for clients of
  server 1 and of server 2 alike), so it doesn't name the server either. (A276 differs: see
  "The servers across boots and restarts".)
  - The firmware tells Modbus TCP from HTTP by the first bytes. A Modbus TCP header has protocol
    id 0 at offsets 2-3; an HTTP request starts with a method in letters.
- **Sending:** `AT+CIPSEND=<server id>,<rport>,<len>\r`. The module answers `>`; then send exactly
  `<len>` raw bytes, and it answers `OK`.
  - **At most 1024 bytes per send** (1025 fails). That matches `+UARTFOMAT:1024,100`.
  - A wrong server id (the client belongs to the other server) gives ERROR.
  - The manual's `<len>.<data>` form fails: the module ends the line at the first `\r`.
  - Sending fewer bytes than promised gives ERROR after about 2 s.
- **Closing one client:** `AT+CIPSTOP=<server id>,<rport>`; the client sees the connection close.
  It answers OK even for a client that server doesn't have (2026-12-05, below).
- **At most 8 clients connected at once.** A 9th and 10th were accepted by TCP and then reset;
  only 8 CONNECTED events came.
- A client's remote port is its only handle, so two hosts using the same source port at once
  would be confused. It's unlikely, and can't be fixed at our end.
- Module UART speed: USART2 runs from APB1 (30 MHz). 460800 gives 0.2 % baud error; 921600
  gives 1.4 %. So 460800 is the fastest clean speed.

Seen later that night with our own firmware driving the module (`net`):

- **`AT+MQTTAUTOSTART=0` answers ERROR on this module**, every time. The firmware accepts that
  ERROR, as it does CIPSTOP's.
- **With 6 Modbus TCP clients connecting at once, the 6th's request never arrived:** its
  CONNECTED came, then nothing until it gave up and its CLOSED came (seen twice). The gateway
  takes 4; it closed the 5th as designed. So a 6th client times out rather than being refused.
- **A browser's request (about 500 bytes with its headers) comes in one SOCKET event.** curl's
  is under 100 bytes. Anything that holds a client's first bytes must take a whole event.
- The module echoes every command line, the WiFi password in `AT+WJAP=` included. The debug
  build's `modlog` hides it as it records (and keeps client data only as its length, since the
  page's requests carry the web passwords); nothing else may log the module's bytes.

### The servers across boots and restarts (A247 and A276), tested 2026-12-05

Tested by the Smartgen session from the bring-up console with Mac clients (and the user's Modbus
screen polling 502), on A247 and again on A276 after the update. The raw logs are kept outside
the repo.

- **The module remembers each server across power cycles.** `AT+CIPSTART=<id>,…` saves it as
  started, `AT+CIPSTOP=<id>` as stopped. About 1 s after `STATION_UP` (3 to 6 s after power-up)
  the module starts every server saved as started, on its saved port, and it does so again after
  a rejoin. It never restarts a stopped server by itself (502 stayed closed for 60 s).
- **`AT+CIPAUTOCONN` doesn't control this.** `AT+CIPAUTOCONN=<id>` is the query form
  (`+CIPAUTOCONN:<0|1>`); `AT+CIPAUTOCONN?` answers ERROR. Ids 1 and 2 read 1, ids 0 and 3 read 0
  (the firmware set those). `AT+CIPAUTOCONN=1,0` on a running server answers OK and changes
  nothing at runtime, and the server still started by itself after a power cycle; `AT+CIPSTART`
  doesn't set it back to 1. Id 3 (a `tcp_client`) also connected 0.1 s after `STATION_UP` while
  it read 0.
- **`AT+CIPSTART` on a running server answers ERROR**, so after a boot or a rejoin the
  firmware's own start usually fails.
- **`AT+CIPSTATUS=<id>`:** `+CIPSTATUS:tcp_server,<clients>`, then a line per client
  `<client ip>,<rport>,<local port>`, or with no clients the one line `0.0.0.0,0,<local port>`;
  `+CIPSTATUS:tcp_server,close` (no second line) once it is stopped. The same whoever started
  the server, so the local port can always be checked.
- **Id 1 addresses the clients of a server the module started itself:** `AT+CIPSEND=1,<rport>,…`
  and `AT+CIPSTOP=1,<rport>` work on them. On A276 their data comes as `SOCKET,0,<rport>`, and
  that of a server started with `AT+CIPSTART` as `SOCKET,1,<rport>`; the firmware reads only the
  rport.
- **Client stops answer OK whatever the rport.** `AT+CIPSTOP=<id>,<rport>` closes the client only
  if it is a live client of that server. A dead rport, a made-up one, or a client of the other
  server is left alone, and the answer is still OK, so it can't tell which server a client
  belongs to.
  - A stop that closes a live client also saves its server as stopped for the next boot (the
    server keeps listening until then). The firmware closes every page client this way, so
    server 2 was saved as stopped at each debug-build boot.
  - A276 only: a stop for a client the Mac had closed 1.5 s before saved the server as stopped
    too (the module may still have counted it live). On A247 the same test didn't.
  - So the firmware stops a client of unknown kind (it sent nothing, or garbage) on both
    servers. Before, server 1's OK ended it, and a silent page client was never closed.
- **Stopping and restarting a running server can leave nothing listening (the 502 drop).** The
  module accepts connections for a moment after `AT+CIPSTOP=<id>` answers OK. If a client gets
  in then and stays connected, the next `AT+CIPSTART` answers OK but nothing listens: 502 refuses
  every connection and `AT+CIPSTATUS` shows `close` by 1.5 s after the start's OK, while that
  client stays connected. On the bench: 4 of 7 restarts with a held client went dead; 5 of 5
  with clients that connected and closed at once were fine; a stop and start with no client in
  the window brought 502 back 4 of 4. On the board (debug build, A276, three resets): reset 1 had
  502 saved as stopped, so the firmware's start was a first start and worked; resets 2 and 3
  found 502 started by the module, so the firmware stopped and restarted it, and on reset 3 the
  screen reconnected in the window and 502 stayed dead with the firmware seeing nothing wrong
  (command errors 1, restarts 0). The release build's two dead boots on A247 fit this but
  weren't logged.
- **So the firmware no longer stops a server it finds running** (`net.c`, SERVERS): after each
  `AT+CIPSTART` it asks `AT+CIPSTATUS` (at once after an ERROR, 2 s after an OK) and keeps the
  server if it listens on the right port. Only a server that isn't listening, or listens on
  another port (the setting changed), is stopped and started, and the second failure restarts
  the module. While UP, both servers' status follows every `AT+WJAP?` (60 s; after any queued
  reply, but at most 10 s late); one not listening restarts the module, whose own start brings it
  back.
- **A276 now and then doesn't answer a command at all** (no echo, no answer); the next one
  works. Any other command unanswered for 5 s still restarts the module, but a status query
  unanswered for 2 s is followed by an `AT` probe and asked again, so the checks above don't
  add restarts; silence to the probe too is a restart.
- **A send answered ERROR just after a client stop** (the fix's board check, boot 5 of 6): the
  firmware stopped a page client (`AT+CIPSTOP=2,<rport>`, OK), its `AT` probe got OK, then the
  broker's `AT+CIPSEND=3,84` got `>` and the bytes, then ERROR. The retry's echo came back one
  character at a time between events, with no answer in 5 s, so the module was restarted. Likely
  cause: the stop saved server 2 as stopped (a flash write on A276), and the module runs its code
  from flash, so it stalls while writing. Not proven. Since then:
  - page replies end with `net_finish`: the browser closes its end, as `Connection: close` asks,
    and net stops the client itself only if it hasn't closed within 3 s. A client closing its
    own end changes nothing saved (502's clients did it all through the tests, and 502 still
    started by itself at every power-up);
  - after a send answered ERROR the module is probed one `AT` at a time, 2.5 s apart, for up to
    15 s, before anything else goes. A client's piece then goes once more; a broker piece doesn't
    (part of it may have reached the broker): the session is dropped and MQTT opens a new one.
- Not tried: real WiFi drops, and how soon after a dead start `close` first shows.

### Updating the module's firmware (done 2026-12-05: A247 to A276)

Done by the Smartgen session with the user. The module now runs `at_basic_A276`.

- **Wiring:** the EMC3290's debug UART. A 3.3 V USB-serial adapter (CH343): its RX on pad 21
  (PA7, LOG_TX), its TX on pad 22 (PA8, LOG_RX), GND to the board's GND. The board powers the
  module (bring-up build, `out PB0 1`). The probes need pressure to get through the coating.
- **Download mode:** PA7 held low at power-up by a 1 kΩ across the adapter's RX and GND pins,
  then `out PB0 0`, `out PB0 1`. The ROM prints `#Flash Download Start`, then 0x15 bytes, at
  115200. The adapter's TX lead can feed power into the module while it is off, so download mode
  only worked reliably with that lead re-seated; disconnect it before the module is switched off
  for good.
- **Tool:** `upload_image_tool.cpp` from xidameng/ameba_bw16_autoflash, built on macOS, with
  Realtek's `imgtool_flashloader_amebad.bin`. MXCHIP's A276 whole-flash image was split into
  0x0000-0x2000 (KM0 boot), 0x4000-0x6000 (KM4 boot) and 0x6000-0x22D000 (the application and
  the RF test firmware). Joined again, the pieces are byte-identical to the image; 0x2000-0x4000
  is blank in it and was left alone.
- **Patch:** the tool writes each 1 KB frame with one `write()` on a non-blocking port, and on
  macOS only part of it went out: it failed at the loader's first block (`error for response
  char 0x06`) at 460800 and at 115200. It now loops until the whole frame is written, then calls
  `tcdrain()`. The run then took 1 min 52 s at 460800.
- **Checked:** the tool's checksum of all three regions ("ok"); `AT+FWVER?` gives
  `at_basic_A276`; the MAC is unchanged (compared by hash); the module kept its saved WiFi,
  servers and UART speed (460800). There is no way back to A247: there is no image of it, and the
  tool can't read flash.
- **Changes seen on A276:** `AT+WMAC` answers ERROR (use `AT+WMAC?`); the debug log is short at
  boot and silent while running. The server behaviour is in the subsection above.

Tried 2026-12-03, before that:

- **The module ran `at_basic_A247`** (asked again 2026-12-03; `AT+WFVER` answers ERROR).
- **The user's update, A276** (MXCHIP's files, kept out of the repo): four images named
  `application.at_combo@emc3290[@release].{all,ota}.bin`. Inside, the version string is
  `at_basic_A276`, so it is the same family despite "combo". The `.ota.bin` files start with
  Realtek's AmebaD image header, with the first 4 bytes left blank: the updater writes the
  "valid" mark last, so a failed update should leave the old image running. The `.all.bin` files
  are whole-flash images for a factory flasher; `kv_tool` builds a `kvro.bin` with the UART
  defaults to go with them.
- **A276 updates itself with `AT+URLOTA`** (HTTP download). It has no `AT+OTACHECK` or
  `AT+OTASTART` (the manual's cloud update).
- **A247 has no update command we can find.** `AT+URLOTA=` with a URL (quoted or not, with or
  without `http://`, as host,port,path) answers ERROR at once, exactly as a made-up command does,
  and the Mac's HTTP server saw no request. The module has no config server listening while
  joined (ports 8000, 8080, 8888, 9000 closed). A276 has one (`/config-read`, `/config-write`,
  and `/OTA` taking `application/ota-stream`), apparently only in EasyLink/SoftAP setup mode.
- **The STM32's USART2 is the module's AT UART, not its boot-log UART:** nothing arrives at
  115200 when the module powers up. So the module's ROM download mode can't be reached through
  the board; it needs wires to the module's own pins (found 2026-12-05: see above) and a
  Realtek or MXCHIP flasher with the `.all.bin`.

## The broker socket (id 3), tested 2026-12-03

Tested through the bring-up console's bridge (`tools/modat.py`) with a fake broker on the Mac
(written as 192.0.2.50 here), each case from a fresh module power-up and join. The transcripts
are `tests/data/broker_open.txt`, `broker_peer_close.txt`, `broker_refused.txt` and
`broker_noname.txt` (read by `tests/test_at.c`). Everything matches the forms project 2's plan
(Task 8) assumed, except the two points marked **Differs**.

- **`AT+CIPAUTOCONN=3,0`** answers OK at once. Like `CIPSTART` and `CIPSTOP`, it can stall the
  module: on the first try the next command's echo stopped at 16 characters and no answer came
  within 5 s. (WiFi was still settling then: `STATION_UP`, `STATION_DOWN`, then `UP` again
  about 9 s after `AT+WJAP`.)
- **`AT+CIPSTART=3,tcp_client,<host>,<port>` answers `OK` within 60 to 90 ms in every case:**
  connected, refused, a name that doesn't resolve, an unreachable address. The outcome comes
  later as an event:
  - connected: `\r\n+CIPEVENT:3,SERVER,CONNECTED\r\n`, 80 to 160 ms after the OK;
  - refused: `\r\n+CIPEVENT:3,SERVER,CLOSED\r\n`, about 80 ms after the OK;
  - **Differs:** a name that doesn't resolve looks exactly like a refused connection: the same
    `CLOSED`, about 160 ms after the OK, with no line of its own. So the firmware can't tell
    "name not found" from "could not connect" (ruling 7, Task 8's case B);
  - **Differs:** an unreachable address (192.0.2.1) gives `CLOSED` only **36.5 s** after the OK
    (the module's own connect timeout).
- **`AT+CIPSTOP=3` doesn't cancel a connect in progress.** It answers OK, but a new
  `AT+CIPSTART=3` 3 s later answered `ERROR`, and the first attempt's `CLOSED` still came 36.5 s
  after its start. So the socket is busy until the module's own `CLOSED`: the firmware's open
  timeout (`BROKER_OPEN_MS` in net.c) must be longer than 36.5 s, and the MQTT session's backstop
  (`MQTT_OPEN_MS`) longer again. Otherwise each retry finds the socket busy.
- **Data:** `\r\n+CIPEVENT:SOCKET,3,<len>,<len raw bytes>\r\n`: no remote port, unlike the
  server sockets' `SOCKET,0,<rport>,<len>,`. For example the fake CONNACK:
  `+CIPEVENT:SOCKET,3,4,` then `20 02 00 00`.
- **Sending:** `AT+CIPSEND=3,<len>\r` → `>`, then the bytes → `\r\nOK\r\n` (65 to 90 ms for 16
  to 1024 bytes). **At most 1024 bytes per send**, as for the servers: with 1460 or 2048 the
  module shows `>`, then answers `ERROR` after 2 s; none of the bytes reach the peer, and the
  socket stays connected. `NET_PIECE` stays 1024.
- **`AT+CIPSTATUS=3`:** `+CIPSTATUS:tcp_client,connected\r\n<ip>,<local port>,<port>` while
  connected; `+CIPSTATUS:tcp_client,close\r\n<host>,0,<port>` after a close or a failure.
- **The peer closes:** `+CIPEVENT:3,SERVER,DISCONNECTED` and `+CIPEVENT:3,SERVER,CLOSED`
  together. The module doesn't reconnect by itself (nothing within 35 s): `CIPAUTOCONN=3,0`
  holds.
- **`AT+CIPSTOP=3`** on a connected socket answers OK, and `+CIPEVENT:3,SERVER,CLOSED` follows
  0.6 to 1 s later. On a closed socket it answers OK too.
- **After a close or a failed connect, id 3 is free at once:** the next `AT+CIPSTART=3` works
  without an `AT+CIPSTOP=3` first.
- **`BROKER_START_MS`** (the wait for `CIPSTART`'s own answer) stays at its floor, 20000: the
  slowest answer seen was 90 ms.
- In these bring-up runs `AT+CIPSTART=1,tcp_server,502` and `=2,…,80` answered `ERROR` every
  time. That wasn't looked into: the gateway firmware's own start sequence is what counts there.

## MQTT on the board, tested 2026-12-03

The release build (project 2) against `tools/mqtt_broker.py` on the Mac, with
`tools/rs485.py serve --hsc941` as the controller (9600 baud), then against the user's own
broker.

- **Settings migration:** project 1's version 1 save came through whole (WiFi, the web
  password, the write list, the RS485 settings); the MQTT settings started at their defaults.
  `save` wrote version 2 in 417 ms.
- **Discovery:** the 111 configs took 3.3 s from the first to the last, 4.5 s from the TCP
  connect. CONNECT goes about 1 s after the connection (the module's quiet after `CIPSTART`).
  The broker's report: 111 configs, a state of 110 values (2866 bytes), status and controller
  `online`.
- **Polling:** exactly `fc1 addr 0 count 88` and `fc3 addr 7 count 59`, every `poll_s`, and
  nothing else, ever; none after `mqtt off`. A `poll_s` saved on the page took effect at once.
- **The will after a restart:** `reset` left the old TCP connection open at the broker (the
  broker saw no close). The CMM was back 53 s later (boot, join, connect); the broker
  saw the same client id, closed the old connection and published the will `offline` then,
  before the 90 s keepalive would have run out. Then `online` again.
- **Broker drops** (`--drop-after 60`): `connection closed, next try in 5 s`, back 5.1 s after
  each drop, discovery sent again each time. **No ping answers** (`--no-pingresp`): the ping
  at 30 s went unanswered and the CMM closed at 60.4 s (`no answer`), back 5 s later.
- **The controller stops answering:** failed polls 1, 2, then at the 3rd (15 s) `controller`
  `offline`, the gateway's alarm (`the last 3 requests timed out`). Back: `online`, and the
  state 0.2 s later.
- **Failures:** a wrong password, `login refused, next try in 300 s`; a name that doesn't
  resolve, `could not connect` with the retries 5, 10, 20, 40 s apart; an address that never
  answers (192.0.2.1), `connecting` for 37 s (the module's own timeout) then `could not
  connect`. None of these counted a command error or restarted the module.
- **Modbus TCP times** (`tools/mbtcp.py read 1 3 7 2` in a loop from the Mac, each read a new
  Python process, so the numbers include its start-up; all the same day):

  | | reads | median | p90 | max |
  |---|---|---|---|---|
  | MQTT off | 359 | 160 ms | 203 ms | 288 ms |
  | MQTT on, steady (state every 5 s) | 342 | 161 ms | 213 ms | 868 ms |
  | connect and discovery | 156 | 166 ms | 275 ms | 1232 ms |
  | the broker dropping every 60 s | 818 | 162 ms | 233 ms | 1265 ms |

  No read failed. The one slow read per connect (1.2 to 1.27 s) comes as the CMM opens the
  connection: `AT+CIPSTART` and the second of quiet after it. During discovery replies take
  300 to 400 ms at most; in steady running one read in a poll cycle can wait behind the poll
  and the state's three pieces.
- **The module restarted once by itself** during the session (`module restarts 1`; not during
  any broker connection, and without a command error, so not a command timeout). It recovered
  on its own. The release build can't say why; a debug build's `modlog` would. Not seen again
  in the rest of the session (28 minutes from the restart in all).
- Not tried on the board: `module off` and a WiFi drop (both need the debug build), and
  `.local` broker names. The LEDs weren't looked at during the controller test (the gateway's
  alarm state was).

## RS232 as the controller line, tested 2026-12-03

The release build of branch `rs232-line` (48e60f0), flashed over the release build of project
2; `tools/rs485.py serve 7200 9600 --hsc941` on the Mac's USB-RS485 adapter as the controller,
`poll_s` 10.

- **Project 2's settings came through.** The first start read save 5 (version 2): `line rs485`,
  the line at 9600 8N1, 1000 ms, 0 ms, and every other setting unchanged (a hash of `show`'s
  output, the new `line` line left out, matched the one taken before the flash). MQTT
  connected and the controller was online about 40 s after the flash.
- **RS485 as before.** Both reads every poll, a Modbus TCP read answered. Per good poll the line
  sent 16 bytes and heard 139 (the two replies, 16 + 123): the RS485 transceiver does not hear
  its own frames. `/api/status` `gw.line` and `/api/settings` `line` both said `rs485`.
- **RS232, with a jumper on terminals 11-12** (`set line rs232`, in RAM only). Only the coils
  read goes out per poll (it fails, so the registers read is skipped): sent and heard each grew
  by 8 per poll, by 24 over 30 s, and by 8 more for one Modbus TCP read. Heard matched sent to
  the byte from the switch on: no stray byte, `serial errors ... RS232 0`. Nothing reached the
  RS485 test controller (its log didn't grow). The looped-back requests are dropped as the
  CMM's own echo, so every poll timed out: the controller went offline after 3 failed polls,
  MQTT stayed connected. The Modbus TCP read got exception 0B after about 1 s (the line
  timeout). The gateway counted 2 bad frames in 7 timeouts (an echo byte landing just after the
  send ended). The user saw the RS232 LED lit steady, RS485 off, POWER/ALARM red, and the page's
  "Controller line" saying RS232 not responding with Port RS232.
- **The jumper off:** over 30 s sent grew by 24 and heard by 0. So the heard bytes came back
  through the jumper: PB10 drives terminal 12 and terminal 11 reaches PB11, as the pin map says.
- **Back to RS485** (`set line rs485`): the next poll was answered (heard +139), the controller
  online again, the LEDs normal (RS485 flashing, RS232 off, green).
- **A version 3 save and a restart.** The user saved the Controller line form on the page
  (Port RS485, after a reload: the form doesn't follow console changes): save 6, the first
  version 3 slot. After `reset`: save 6 in use, `line rs485`, the `show` hash the same, MQTT and
  the controller back in about 35 s.
- Not tested: a real Modbus device on RS232 (none on hand), a start with `line rs232` saved, and
  a speed change while on RS232.

## The relay as a switch, tested 2026-12-03

The release build of branch `relay-switch` (69f42f4), flashed over the RS232 option's release
build (48e60f0). Nothing wired to terminals 5 to 7: the user listened for the click. The user's
broker is Mosquitto (it sets RETAIN on stored messages it delivers on subscribe, which the
retained-command rule relies on). The real HSC941 was unpowered for the whole run (it had been
powered from USB), so every poll timed out: the relay paths were tested without the controller,
as the spec intends.

- **The version 3 settings came through.** The first start read save 6: `line rs485`, the line
  settings, `relay_control off`, and every other setting unchanged (the hash of `show`, its
  `relay_control` line left out, matched the one taken before the flash).
- **Control off: nothing changes.** No click at the flash or the start. `status` said
  `relay: not in use (control off)`, discovery 111/111; `relay on` was refused ("relay control
  is off: set relay_control on first (save keeps it)"); `/api/status` `relay` was control false,
  on false; Home Assistant had no "CMM relay".
- **Control on, saved on the page** (save 7): MQTT reconnected once (connects 2), discovery
  112/112, the switch on the Generator device.
- **Every path switches it, and the others follow.** The page (Switch on, Switch off), the
  console (`relay off`, `relay on`: `status` and `/api/status` followed each) and Home
  Assistant (on, then off; the page followed within its 5 s refresh). The user heard each click.
  The gateway refused nothing throughout (the write list is empty).
- **Off at every start.** With the relay on, `reset`: it dropped out (the user heard it) and
  came back `relay: off (control on)`, save 7, discovery 112/112 in about 30 s. The user didn't
  watch Home Assistant at that moment, so the state-before-discovery order (final review fix)
  isn't confirmed by eye.
- **Control off removes the switch.** The user saved Off on the page (save 8): "CMM relay" went
  from Home Assistant. Saved On again (save 9): it came back.
- **Left as:** save 9 in use, `relay_control on`, the relay off, discovery 112/112, every other
  setting as before the flash.
- Not tested: a load on the contacts, the retained-command rule on the user's broker (tested in
  the e2e only), a broker that refuses the `relay/set` subscription, and the relay paths with
  the controller online.

## The inputs, tested 2026-12-03 and 2026-12-04

Step 1 on the release build of branch `inputs` (cc9fff9), 2026-12-03, the board on a B+/B-
supply and USB. Steps 2 to 4 on 2026-12-04, on the release build of branch `poll-off`
(e845c3e), which contains `inputs` unchanged; the power wasn't re-checked that day. The real
HSC941 was unpowered both days. The user's broker was set for steps 3 and 4.

- **The version 4 settings came through.** The first start read save 10 with both inputs off;
  `status` said `inputs: 1 open, not used; 2 open, not used`; the hash of `show`, its `input`
  lines left out, matched the one taken before the flash; `/api/status` `inputs` were both use
  off, closed false.
- **Not in use, the contacts still show.** The user bridged terminal 3 to terminal 1, then
  terminal 4 to terminal 1, a few seconds each: `status` (read every 0.3 s) showed that input
  `closed, not used` while bridged and `open` once released, and `/api/status` followed each
  change. Input 1 closed twice in one bridge (the contact was re-made).
- **In use** (`set input1 closed`, `set input2 open`, not saved): discovery went from 25 to 27
  (polling was off). Bridging terminal 3 made input 1 `closed, active`, then `open, inactive`;
  bridging terminal 4 made input 2 `closed, inactive`, then `open, active`. Bridges of 1 to 2 s
  were caught cleanly. The user saw the page's Inputs station and Home Assistant's "CMM input 1"
  and "CMM input 2" follow.
- **Off again** (`set input1 off`, `set input2 off`, not saved): discovery back to 25, the two
  sensors gone from Home Assistant.
- **Left as:** both inputs off, as saved.
- Not tested: a restart with the inputs saved on (the state right after the reconnect), the
  inputs on USB power alone (no pull on PA6/PA7 inside the chip), and a real contact's bounce
  beyond the one seen on 2026-12-03.

## Polling off, tested 2026-12-04

The release build of branch `poll-off` (e845c3e), flashed over the inputs' release build
(cc9fff9). The real HSC941 was unpowered; the user's own screen (an ESP32-P4) polled it through
the gateway the whole time, as one Modbus TCP client, so every request timed out and the
gateway's alarm was on. No broker was set at the flash; the user set one for the Home Assistant
steps (and saved: save 12, which kept `poll off` too).

- **The version 5 settings came through.** The first start read save 11: `show` matched the
  one taken before the flash, plus `poll on`.
- **No requests of the CMM's own with polling off.** After `set poll off`, the line's sent
  bytes stayed 8 times the gateway's request count throughout (each one the screen's).
  `/api/status`'s `poll` said `"from":"gateway"`, known, not online (the alarm: 3 timeouts in a
  row); `/api/settings` said `poll` off.
- **Home Assistant, polling off:** discovery 25/25 (24, plus the relay's switch); `status`
  said `polling off; controller offline (3 timeouts in a row)`. The user saw the Generator
  device lose the controller's 110 values and keep "Controller link" (disconnected) and the
  relay's switch, and the new CMM366A device with its 23 diagnostic entities. The CMM published
  once a minute (its state); the screen kept one connection, so no client-count churn.
- **The link turns unknown when nobody asks.** The user stopped the screen: about 5 minutes
  after its last request `status` said `controller not heard lately`, `/api/status` known
  false, and the user saw "Controller link" unknown. Started again: `offline (3 timeouts in a
  row)` at once. The gateway counted 2 clients for a while (the old connection not yet closed).
- **Polling back on needs no reconnect.** `set poll on`: discovery 135/135 with connects still
  1, and the link `offline (no answer)` after 3 failed polls. `set poll off`: 25/25, still one
  connect. While polling was on with the controller silent, the publish count rose by about 2
  every poll cycle; not explained (a guess: the screen reconnecting while its requests waited
  behind the CMM's 1 s timeouts, each client-count change sending the CMM's state).
- **Left as:** `poll off` (saved, save 12), the user's broker set, both inputs off. `status`
  says `unsaved changes` after the sets even though the settings equal the saved ones.
- Not tested: the link `online` (the HSC941 answering), a restart with polling off (the link
  `None` at the connect: host tests only), and Home Assistant customisations across off and on.

## USB power, tested 2026-12-04

The release build of branch `usb-power` (76aa4c2), flashed over the polling-off build. The
controller was unpowered, the user's screen polled it through the gateway, and the user's
broker was set (relay control on, polling off, both inputs off). A small USB device of the
user's was on the type-A port.

- **The version 6 settings came through.** The first start read save 12 with
  `usb_power off`: `show` matched the one taken before the flash, plus that line. `status`
  said `usb: power off`; discovery 26/26 (25, plus the relay's switch).
- **The console:** `set usb_power on` turned the green corner LED and the device on, and
  `status` said `usb: power on` with unsaved changes; `set usb_power off` turned both off.
- **Home Assistant:** the CMM366A device showed "USB power". ON from Home Assistant turned the
  port, the LED and the device on (`show`: `usb_power on`, unsaved), and the CMM366A's "Unsaved
  settings" came on. After the user's OFF, `status` still said `usb: power on` twice, about
  15 s apart; a minute later the user reported it working as expected and the board said off.
  Most likely the checks came before the OFF was pressed; a lost command isn't ruled out.
- **The page:** the user pressed Switch on, off and on: each said "Saved", and the board ended
  at `usb: power on`, no unsaved changes, save 16 (four saves for the three presses the user
  named; `show` otherwise unchanged).
- **At start:** with `usb_power on` saved, `reset`: 4 s after the restart `status` said
  `usb: power on` while MQTT was still waiting for WiFi. The user saw the LED and the device
  stay on throughout (the off from reset to `main`'s first pass is too short to see).
- **Left as:** `usb_power on` (saved, save 16), the rest as before.
- Not seen: the LED during the flash (PC8 floats while the ROM bootloader runs). Not measured:
  the port's current or its limit.

## MXCHIP AT command set (user's PDF, "Command Detail | Documentation- MXCHIP", 56 pages)

The PDF was saved from docs.mxchip.com (WiFi/BLE AT → Command Detail). It is MXCHIP's: keep it out
of a public repo. Which firmware the module actually runs is unknown until we ask it
(`AT+FWVER?`).

- **Format:** `AT+<CMD>[=|?|=?][params]\r`. Replies are `\r\n+CMD:params\r\n` then `OK` or
  `ERROR`. Events arrive as `\r\n+<TYPE>:params\r\n`, where TYPE is WEVENT, CIPEVENT or
  MQTTEVENT; they are switched on and off with `AT+WEVENT=ON|OFF`, `AT+CIPEVENT=ON|OFF` and
  `AT+MQTTEVENT=ON|OFF`.
  - **The event payload formats are not in this PDF.** The manual points to a separate "EVENT
    Event Message" page.
- **Settings persist** unless `AT+FLASHLOCK=ON`.
- **UART:** `AT+UART=<baud>,<bits>,<stop>,<NONE|ODD|EVEN>,<NONE|CTS|RTS|CTSRTS>` takes effect
  after a restart; 4800 to 921600 baud. `AT+UARTE=ON|OFF` sets echo. `AT+UARTFOMAT=<len>,<ms>`
  sets transparent-mode framing (default 1024 bytes / 100 ms).
- **System:** `AT+FWVER?`, `AT+WFVER`, `AT+WMAC`, `AT+REBOOT`, `AT+FACTORY`, `AT+SYSTIME?`,
  `AT+MEMFREE?`, `AT+HOSTNAME=` (from firmware A270), `AT+WIFILED=<io>` and
  `AT+TCPIPLED=<io>` (the module's own LED pins).
- **WiFi station:** `AT+WJAP=<ssid>,<key>` (effective at once), `AT+WJAP?` (ssid, bssid,
  channel, rssi), `AT+WJAPS` (STATION_UP / STATION_DOWN / CONNECTING, plus error codes),
  `AT+WJAPQ`, `AT+WDHCP=ON|OFF`, `AT+WJAPIP=<ip>,<mask>,<gw>[,<dns>]` (after a restart),
  `AT+WSCAN`. There is also a SoftAP: `AT+WSAP=<ssid>,<key>`, `AT+WSAPIP`.
- **Sockets: 5 ids (0 to 4).**
  `AT+CIPSTART=<id>,tcp_server,<local_port>` | `tcp_client,<host>,<rport>[,<lport>]` |
  `ssl_client,...` | `udp_unicast,...` | `udp_broadcast,...`.
  - `AT+CIPSTOP=<id>[,<remote_port>]`, `AT+CIPSTATUS=<id>`,
    `AT+CIPAUTOCONN=<id>,0|1` (defaults to 1, so connections persist across restarts).
  - **A tcp_server is one id, and its clients are told apart by remote port only.**
    - Send: `AT+CIPSEND=<id>[,<remote_port>],<len>.<data>`, length-prefixed, so binary-safe;
      the reply is `+OK`.
    - Receive: `AT+CIPRECVCFG=0` means poll with `AT+CIPRECV=<id>,<port>,<len>`, answered by
      `+CIPRECV=<len>,<data>`. `AT+CIPRECVCFG=1` pushes data automatically, in a format not
      shown here.
    - `AT+CIPSENDRAW` enters transparent mode.
  - **It doesn't say how a client's IP address is reported.** The IP write limit depends on
    that, so we need the event page (or a test).
- **TLS:** `AT+SSLCERTSET=<0 root|1 client|2 key|3 CRL>` then the PEM and Ctrl-Z, and
  `AT+CIPSSLOPT=<id>,<verify root>,<verify client>`.
- **MQTT, in the module:**
  - setup: `AT+MQTTSOCK=<host>,<port>`, `AT+MQTTAUTH=<user>,<pass>`, `AT+MQTTCID=<id>`,
    `AT+MQTTKEEPALIVE=<s>`, `AT+MQTTRECONN=ON`, `AT+MQTTAUTOSTART=ON|OFF`,
    `AT+MQTTSSL=ON|OFF`, `AT+MQTTCAVERIFY=<root>,<client>`, `AT+MQTTEVENT=ON`;
  - connection: `AT+MQTTSTART`, `AT+MQTTCLOSE`, `AT+MQTTSTATUS=connect|subscribe,<id>|publish`;
  - subscribe: `AT+MQTTSUB=<id 0-5>,<topic>,<qos>` (6 subscriptions), `AT+MQTTUNSUB=<id>`;
  - publish: `AT+MQTTPUB=<topic>,<qos>` then `AT+MQTTSEND=<len>`, `>`, the data. **There is
    no retain flag and no will message**, which matters for Home Assistant discovery (retained
    config) and availability (LWT).
  - How received messages are reported is not in this PDF.
- **Other:** SNTP (`AT+SNTPCFG`, `AT+SNTPTIME`), an HTTP client and file download, BLE, and
  Easylink/Airkiss provisioning.

## The genset controller (from RAR/esphome-smartgen-hsc941)

- **SmartGen HSC941**, Modbus RTU over RS485, **9600 8N1, slave address 1** (the
  component's defaults). The source is `docs/HSC941_Protocol_en.pdf` in that repo.
- Reads it uses: FC01 coils 0 to 87 (44 status and alarm flags), and FC03 holding registers
  0x0007 to 0x0041 (59 values: voltages, currents, temperatures, power, run time).
  Configuration parameters are 0x0042 to 0x00E9 (168 registers), read on demand.
- **Writes: FC05 coils 0 Start, 1 Stop, 3 Auto, 4 Manual, 5 Gen switch off, 6 Gen switch
  on, 7 Fault reset.** Our firmware must not send these unless the user decides it should.
- Polled every 5 s; reported disconnected after 5 failures in a row.
- The protocol doc states 9600 baud, no parity, 1 stop bit; it also mentions a 2-stop-bit frame.
- From the GenSet Wiring session (2026-12-02):
  - the HSC941 is for a Kohler 10RY being converted (12 V system). It is **not installed and
    not in service**;
  - its RS485 is on terminals 27 (B-), 28 (A+) and 29 (COM/screen). It is **unwired: nothing is
    on the bus yet**;
  - the controller address (parameter 49) defaults to 1; the unit's own setting hasn't been
    checked;
  - the HSC941 has no RS232 or LINK port, and its USB is for PC configuration;
  - remote start is wired from the ATS contact to DI1, not done over Modbus;
  - no power or fuse has been allocated for a CMM366A yet.
- The HSC941 has **one RS485 port**, so only one Modbus master can use it. How the ESPHome
  board and the CMM366A share it is up to the user.

## Stopbit (Overwatt/stopbit) parts that map here

- Stopbit already has Modbus TCP gateway ports, devices it polls itself with MQTT and Home
  Assistant discovery ("profiles"), and access lists by address (read, or read and write).
  An HSC941 profile would fit the same shape.
- The difference: Stopbit runs lwIP on an Ethernet MAC. Here there is no MAC, so TCP/IP lives
  in the EMC3290's AT firmware, unless we replace that too, which is hard: it is a soldered
  module with its own download UART.

## Stopbit's protocol (stage 3, part 1)

- The web password is a PBKDF2-HMAC-SHA256 key (30000 rounds), kept with its salt in settings
  version 8. Every change is a signed POST; see the README's "The API".
- `webpass` derives the key in slices of 30 rounds per main-loop pass and prints the time it
  took and the longest slice. Slices must stay under about 5 ms (the module's 2 KB receive
  ring, at 460800 baud, holds about 44 ms; the watchdog can fire after 1.4 s). Measured on the
  board with 120-round slices: 4,612 ms in all, longest slice 18,464 us, so about 154 us a
  round (two SHA-256 blocks, about 9,000 cycles each: src/lib/sha256.c is plain C at -Os). Hence
  30 rounds a slice: 4,640 ms in all, longest slice 4,635 us.
- The boot count lives in RTC backup registers BKP0R (count) and BKP1R (its complement). On the
  board: the first boot after flashing says "count restarted" (the old firmware never wrote
  them); then it counts across `reset` and across a USB DFU flash (the ROM bootloader leaves
  them alone), and the flag clears. Not yet tried: a power cycle with the CR2032.
- tools/protocol_check.py against the board: all ok (reads, the three refusals, a signed save
  of poll_s and back). The page: sign-in and a signed save work.
- `/status`'s `mac` is made from the chip's unique ID; the module's own MAC was never read.

## The loader and the slots (2026-12-07)

The design is in `docs/superpowers/specs/2026-12-07-cmm366a-loader-design.md` (in the
repository's top `docs/`). Built and tested on the host; the board tests below are not done yet.

**Flash layout** (STM32F205RE, 512 KB, sectors of uneven size)

| Sectors | Address | Size | Holds |
|---|---|---|---|
| 0 | `0x08000000` | 16 KB | the loader (about 3.8 KB used) |
| 1 | `0x08004000` | 16 KB | slot A's record |
| 2 | `0x08008000` | 16 KB | slot B's record |
| 3 to 5 | `0x0800C000` | 208 KB | slot A |
| 6 and 7 | `0x08040000` | 256 KB | slot B |

- An image must fit slot A, so 208 KB (212,992 bytes) is the limit for both links. Today's app
  is about 105 KB.
- Every image has an identity block at `0x2A0`: `magic`, `link_addr`, `version[24]`, `end`
  (36 bytes). Magics: app `"CMAP"`, loader `"CMLD"`, slot record `"CMSL"`.

**The record** (at the start of the slot's record sector, little-endian)

| Offset | Field |
|---|---|
| 0 | `magic` `"CMSL"`, written last, so a record cut short is no record |
| 4 | `seq`: one more than the highest `seq` of any recorded slot |
| 8 | `size` of the image |
| 12 | `sha`: SHA-256 of the image (32 bytes) |
| 44 | `version` (24 bytes, NUL-padded) |
| 128, 132, 136 | `attempt[3]`: one word for each start while unconfirmed |
| 140 | `confirmed` |
| 144 | `dropped` |

- Each flag is a whole word: blank (`0xFFFFFFFF`) until it is written once to 0. Any other value
  counts as written, so a word cut short by a power loss is fail-safe (an attempt counts as
  used). Flags are only programmed, never erased. Only a new install erases a record, and only
  the spare slot's.

**Backup registers** (RTC, kept through resets; `src/app/slots.h`)

| Register | Holds |
|---|---|
| 0 and 1 | the app's boot count and its complement (unchanged) |
| 2 | the loader request: `0xB007D0F0` means go to the ROM's USB bootloader. The console's `dfu` sets it and restarts |
| 3 | the crash count: starts in a row that didn't reach 30 s up |
| 4 | the loader's choice: `0xB0070000 \| how << 8 \| slot` |
| 5 | `RCC->CSR` at this start (the loader clears the flags) |

**The loader's rules**

- At every start: a DFU request in register 2 is cleared and the ROM bootloader started first.
  Then it sets the clocks to 120 MHz (so checking both slots is quick: 81 ms from reset to the
  app's clock, measured 2026-12-07), picks a slot, writes the
  flag the choice needs, writes register 4, starts the watchdog at its longest timeout (about
  32 s), resets the clocks, turns off SysTick, points `VTOR` at the slot and jumps.
- Intact: the record is sound, the identity block matches (magic, link address, size), and the
  SHA-256 equals the record's. Usable: intact, not dropped, and confirmed or with an attempt
  left. The choice is the usable slot with the highest `seq`.
- An unconfirmed slot gets 3 starts (one attempt word each). After that the other slot wins.
  Each start writes the first attempt word that reads blank, whichever it is, and reads it
  back. If it still reads blank, the slot isn't started on trial this time: the choice is made
  again without it (the other slot, else the last resort).
- The app restarts an image on trial 3 minutes after it starts if it isn't confirmed by then,
  so a new image that runs but can't be reached goes back to the old one by itself. Only when
  the loader started it on trial or as a fallback onto it; never as the last resort. The
  restart waits while the relay is on, as an install's does.
- The crash count goes up at every start and starts again at 0 after a power-on or brown-out
  reset. The app sets it to 0 after 30 s up, and before any restart on purpose. At 5 or more,
  a confirmed chosen slot is dropped if the other slot is usable and intact, and the other
  starts. A slot on trial needs no crash limit.
- Last resort: with no usable slot, the newest intact one starts, even if dropped.
- Nothing intact: the loader resets the clocks and checks again on the internal RC (16 MHz, no
  wait states), in case 120 MHz misread the flash. Still nothing: the ROM's USB bootloader, so
  no BOOT0 button is needed.
- Only USB DFU writes the loader.

**Why flash is written from RAM**

- On this chip any read of flash waits while flash is erased or programmed, and the app runs
  from flash. An erase stalls the whole CPU, including the interrupt handlers, for as long as
  it takes. The WiFi module keeps sending, so its bytes would be lost.
- So the code that starts an operation and waits for it runs from RAM and feeds the watchdog.
  The vector table is copied to RAM (`VTOR` points at the copy), and the handlers that must run
  during a write are in RAM too: SysTick, and the UARTs of the module and of the RS485 line,
  with their ring code.
- `BASEPRI` holds off every interrupt with priority number 2 and above during each operation.
  Today that is only the USB console. The UART bytes land in their 2 KB rings meanwhile. The
  ART caches are reset after an operation, so no stale flash line is read.
- Erases are started only while the WiFi module has no command and no send in flight, one
  sector per main-loop pass, so the module expects no reply during the stall.
- `tools/check_ramfunc.py` runs after each slot's link. It scans the disassembly of the RAM code
  and fails the build if it branches out of RAM or loads a flash address.
- Programming is 32 bits at a time (the board runs at 3.3 V): about 16 us a word, 4 ms per KB.
  The worst case in the datasheet is 100 us a word, about 25 ms per KB. Both are close to or
  quicker than the module's fastest delivery, and the ring covers them.

**Erase times** (datasheet, at x32 parallelism)

| Sector | Typical to maximum |
|---|---|
| 16 KB | 0.25 to 0.5 s |
| 64 KB | 0.55 to 1.1 s |
| 128 KB | 1 to 2 s |

Slot B's erase (two of the 128 KB sectors, plus the 16 KB record sector) should take about 2 to
4.5 s at the worst, hence "about 2 s, at most about 5 s" for `/install/begin`. Measured on the
board (2026-12-07, the whole `/install/begin` request): slot B 2.4 s, slot A 2.0 to 2.1 s.

**The board tests** (2026-12-07, build 27d58f8, every flash with the user's go; port 502, the
page and `/status` probed every 2 s throughout). All passed.

1. The factory file over USB, over the pre-loader firmware: written in 17 s. The settings (the
   hash of `show`), the web password (a signed request was accepted) and the boot count (37,
   then 38) were kept. Slot A confirmed, start normal. Register 3 still held a value from the
   old firmware, so that first start reported 1063 crashes. That did no harm, as slot B was
   empty, and the count went to 0 after 30 s up. Option bytes, read over DFU: RDP level 0, no
   sector write-protected, software watchdog, brown-out reset at level 3 (about 2.7 V).
2. `update.py` to slot B, then confirm. `/install/begin` (erase) 2.4 s; `/install` (105 KB) 3.4
   s; 23 s in all, with the restart and the confirm. The page, `/status` and port 502 answered
   during the erase and the upload.
3. `update.py` back to slot A: erase 2.1 s, upload 2.9 s. The console's `status`, read every
   0.7 s over USB, showed no new module serial error and no command or send error from the erase
   to the restart (the console itself paused about 2.5 s during the erase, as USB is held off).
   The app was up 1 s after the console went away; WiFi and both servers were back 9 to 13 s
   after the restart.
4. A rollback: slot A dropped, slot B started normally.
5. `--no-confirm`: the unit restarted itself every 181 s, one attempt per start, and the fourth
   start ran slot B (9 min 22 s, no one touching it).
6. The `-hang` build installed with `--no-confirm` and hung by `hang` at each of its 3 starts:
   slot B started normally after the third.
7. The crash limit: the `-hang` build installed and confirmed, then hung 5 starts in a row each
   within 30 s of starting. The next start dropped it and ran slot B (start: fallback). A hang
   after 30 s up doesn't count, as the app has set the count to 0 by then.
8. An upload cut off after 48 KB: slot A empty, slot B still running; after a restart slot B
   started normally.
9. Reset to the app's clock: 81 ms, three times, both slots intact (`reset` on the console,
   then `/status`'s `uptime_ms` with a 30 ms round trip).

Seen during the tests, not explained then (both are the module's failed sends: see "Sends the
module cannot make", 2026-12-09):

- Two installs in a row, 2 to 4 minutes after test 6's watchdog restarts, failed. Each time
  `/install/begin` had erased the spare slot and then `/install` was reset 0.12 s in (`dropped`
  went up by one). Between them, a signed `/api/check` got no answer for 60 s (`send errors`
  went up by one). Both failures were safe: the spare slot was left empty and the running image
  ran on. Running `update.py` again then worked, and 12 more 105 KB POSTs and 2 installs after
  that were fine. If it happens again, the debug build's `modlog` should show the module's
  events.
- About 1 probe round in 30 while the unit was simply running: `/status` took more than 4 s.
  Earlier builds showed the same (a few `/api/status` replies of about 100 over 2 s, the module
  slow to send during MQTT traffic). Port 502 sometimes took more than 3 s, as there is no
  controller on RS485 (each request waits out the 1 s timeout) and another client polls 502.

## Gateway client slots held by gone clients (2026-12-08)

- An ESPHome panel polling 502 every 3 s held one connection, yet `/api/status` listed 4 clients,
  all from its address, and its new connections were closed at once (the 5th-client rule) for
  about 15 minutes, twice. The panel had been closing its connection after a 1.5 s reply timeout,
  often while its request was still on the line, and restarting for new firmware.
- The firmware frees a slot only on the module's `+CIPEVENT:CLIENT,CLOSED`, and frees it correctly
  then, a close during a request included. So the module didn't report some of those closes. A
  clean close of an idle connection was reported. The stale slots went by themselves after about
  15 minutes, with no module restart: the module seems to drop dead connections eventually.
- `refused` didn't show it: it counts Modbus requests refused, not clients turned away.
- Since then a new client may take the slot of one quiet for 10 s with nothing waiting (README),
  and `/api/status` counts `turned_away` and `replaced`. The panel now waits 5 s for a reply and
  closes cleanly.
- On the board (release build of 3f2c723, installed over the network): with the panel polling
  and 3 clients from one computer (one read each), a 5th client at once was closed
  (`turned_away` 1); 11 s later another took the slot of the computer's first client, which was
  closed, and got its reply (`replaced` 1); the panel kept its slot. Closing the computer's
  clients cleanly freed their slots at once.
- Then a client silent for 5 minutes with nothing waiting is closed too (`idle_closed`): the
  module passes on only about 5 clients per port, so gone clients it still counts could keep a
  new one from ever reaching the gateway, and the slot rule above needs that client's bytes.
- On the board (release build of a7906fa, installed over the network): with the panel polling, a
  client from a computer asked once and stayed silent. It was still open and listed at 4 min
  55 s; by 5 min 10 s the CMM had closed it (`idle_closed` 1) and only the panel was listed.

## Sends the module cannot make, and a stop it loses (2026-12-09)

Network installs failed now and then: two of two one morning (a connection reset, then
`/nonce` unanswered for 10 s right after `/install/begin`), later about one in five. It was
the same as the two "not explained yet" items above (2026-12-07). The debug build's `modlog`
gained times and a stop at the first trouble for this (above all so the lead-up is kept: the
4 KB roll past a fault in about 10 s).

What the module does (A276, three captures with times):

- **A send it cannot make.** A client connects, its request arrives, the reply's
  `AT+CIPSEND=<id>,<rport>,<n>` gets its `>` and its bytes, and then nothing for 2.0 s, then
  `ERROR`. The client is still listed, `AT` is answered at once, other clients' sends work
  straight after. The same send again: 2.0 s, `ERROR`. A `CIPSTOP` for it is answered `OK`, but
  the peer sees no close: it waits out its own timeout (60 s for a signed POST), and only then
  does the module say `CLOSED`. So that one connection is dead from the start, while its
  request got through. Seen for the Manager's second request of a poll (`/status`, then
  `/api/hardware`, back to back), for `/install/begin`'s answer after the erase, and for
  `/api/check` (the third connection of a sign-in, back to back).
- **What brings it on is not known.** Not connections that overlap (100 rounds with a second
  client arriving 3 to 40 ms into a reply: none). Not one host's connections following each
  other at once (40 sign-ins of 3 back to back: none), though every capture was such a
  connection. Not the erase by itself (`/install/begin`, then a request every 0.4 s: clean).
  With one client asking `/status` every 0.4 s and a Manager polling every 28 s, about one
  reply in 300 to 600 stalled; several came within a minute of a restart.
- **A stop it loses.** Two clients that wait for the unit to close (they read to the end, as
  `curl` does without a Content-Length): 3 s later net stops both. `CIPSTOP=2,<a>` `OK`, `AT`
  `OK`, `CIPSTOP=2,<b>`, and the module's `+CIPEVENT:CLIENT,CLOSED,...,<a>` lands in the middle
  of that command's echo (`AT+CIPSTOP=2,587` then the event): no answer to it, ever. 5 s later
  net restarted the module (all clients dropped, MQTT opened again). Two runs of three.

What the firmware did with them: after the `ERROR` it probed, sent the same piece again
(another 2 s), then closed the client: 4 to 5 s in which no client got anything, Modbus
replies included. And any command with no answer was a module restart.

Since then:

- A send answered `ERROR` a second or more after its bytes does not go again (`SEND_DEAD_MS`).
  An `ERROR` that comes at once still gets its second try (the module busy, as before).
- After a client's stop, the next command waits for that client's `CLOSED`, 300 ms at most
  (`STOP_QUIET_MS`). It usually comes within some tens of ms.
- A client's stop with no answer in 2 s is probed and sent once more; unanswered again, or the
  probe unanswered, the module restarts as before.
- net counts every refused send (`send_fails`; the console's "sends refused"); `send errors`
  still counts the clients given up on.
- `tools/stopbitlib.py` (so `update.py` and the Manager) asks a signed request that may be
  repeated again, with a new nonce, when no answer comes (3 tries). When the image gets no
  answer, `/status` says whether the unit took it and restarted; if not, it is sent once more.

On the board (debug build of 781e682): the two waiting clients, 8 rounds, both closed at 3 s,
no command lost, no module restart. `update.py`, 10 installs in a row: 10 confirmed; one took
19.5 s to write where the others took 5, a try without an answer ridden out. Before, with the
old tool, 3 of 13 installs that day had failed.

Two more things the traces showed:

- After the module starts its servers by itself (its saved state, as after its own restart),
  its data events carry socket id 0 for every client (`+CIPEVENT:SOCKET,0,<rport>,...`), not 1
  or 2. net goes by the remote port and the first bytes, so it doesn't matter.
- A new client's data event can come before its `CONNECTED` (a close and a connect back to
  back). net holds the bytes until then (`EARLY_MS`).

## Still unknown

- Whether the module keeps its TCP servers across a WiFi drop (`STATION_DOWN` then `UP`). After
  the firmware's own `AT+WJAP=` rejoin, it closes them and starts the saved ones again by itself
  (2026-12-05); a real drop wasn't tried.
- Whether `AT+WJAP=<ssid>,` (empty key) joins an open network.
- What the LINK port carries; whether a real Modbus device works on the RS232 port (none on
  hand).
- How stock's PC software talks over USB, and the cloud protocol on port 91 (not needed now).
- What makes the module unable to send on a connection it has just taken (2026-12-09).
