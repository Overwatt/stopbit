# CMM366A open firmware: RS232 as the controller line

Status: design approved in chat on 2026-12-03, section by section. This written spec gets the
user's review before the implementation plan.

## Goal

A setting chooses which of the CMM's two serial ports carries the Modbus RTU line to the
controller: RS485 (as now, the default) or RS232. The Modbus TCP gateway and the MQTT polling
use whichever port is chosen. Nothing changes until someone chooses RS232.

This is future-proofing: the HSC941 has no RS232 port (NOTES), and no RS232 device is on hand.
The board test proves the port carries the frames (a jumper loops them back); a full test waits
for a real RS232 Modbus device.

### Not in this project

- Both ports live at once (a second Modbus line). Ruled out: one line, switchable.
- The LINK port, and RS232 for anything but Modbus RTU (a console, a pass-through).
- Renaming the `rs485_*` settings.

## Safety

Unchanged, and checked the same way:

- Writes reach the controller only from listed addresses, on whichever port.
- The firmware's own requests stay the two reads, only while a broker is set.
- While RS232 is chosen, the RS485 transceiver is held in receive (PB12 high) and USART6's pins
  are inputs: the RS485 bus is never driven. While RS485 is chosen, the RS232 pins are left as
  they are today (untouched since reset).
- `tests/host.sh`'s safety check gains one rule: only `src/app/gateway.c` calls `line_write`.

## Hardware (NOTES, pin map)

| Port | USART | Pins | Transmit enable | Terminals | LED |
|---|---|---|---|---|---|
| RS485 | USART6 | PC6 TX, PC7 RX | PB12, low while sending | 8 B(-), 9 A(+), 10 SCR (isolated) | RS485 (PC11) |
| RS232 | USART3 | PB10 TX, PB11 RX | none | 11 RX, 12 TX, 13 GND | RS232 (PB5) |

USART3 was loopback-tested on 2026-12-03 (jumper 11-12, 9600 and 115200 baud). Both USARTs sit
on APB clocks the driver already handles (USART6 on APB2, USART3 on APB1).

## The driver (`src/hw/uart.c`, `uart.h`)

`rs485_*` becomes `line_*`, the same calls:

```c
enum { LINE_RS485, LINE_RS232 };
void     line_init(int port, uint32_t baud, int format);  /* format: config.h's CFG_8N1.. */
size_t   line_read(uint8_t *d, size_t max);
size_t   line_write(const uint8_t *d, size_t n);           /* all or 0 */
bool     line_tx_idle(void);                                /* nothing queued, the line released */
uint32_t line_quiet_us(void);                               /* since the last byte heard or sent */
uint32_t line_errors(void);                                 /* overrun, framing, noise, parity */
int      line_port(void);                                   /* the port in use */
```

- One pair of rings (the RS485 driver's 1 KB in, 512 B out) serves whichever USART is in use;
  both interrupt handlers feed the same code.
- RS485: as now (PB12 low from the first byte to TC after the last, from the interrupt).
- RS232: no transmit enable; `line_tx_idle` is true once the ring is empty and TC is set.
- **Switching** (`line_init` with another port): turn off the old USART (UE, its interrupt in
  the NVIC), put its TX and RX pins back to inputs, hold PB12 high, empty both rings, then set
  up the new USART and its pins. A reply in flight is lost: the gateway times the request out
  and answers its client with exception 0B, as for any missing reply. A call with the same port
  and new speed or format changes only those, as `rs485_init` does now.
- The error counter counts for the port in use; switching doesn't reset it.

## Settings (`config` v3)

- **New setting `line`:** `rs485` (default) or `rs232`. Stored as one byte, appended to the
  version 2 payload: `PAYLOAD_V3 = PAYLOAD_V2 + 1`. `CFG_VERSION` becomes 3.
- **The four `rs485_*` settings keep their names** and apply to whichever port `line` picks
  (README and `show` say so).
- **Reading:** version 1 and 2 slots as now, with `line` = `rs485`. Version 3 and **any later
  version** whose payload is at least `PAYLOAD_V3` (and fits the slot): read the fields this
  firmware knows, ignore the rest. Later versions may only append fields, never change existing
  ones or widen their valid values (a slot this firmware finds invalid is skipped, and its
  settings lost here). So a future setting never again locks out older firmware.
- **Validity:** `line` must be 0 or 1 (a slot with another value is invalid, like a bad format).
- **Writing:** always version 3.
- **Going back** to project 2's firmware after a v3 save: it reads only versions 1 and 2, so it
  falls back to the other (older) slot; after two v3 saves it starts from defaults. README says
  so.

## Gateway, polling, LEDs, status

- `gateway.c` calls `line_*` instead of `rs485_*`; it reinitialises the line when `line`, the
  baud or the format changes (it does so now for baud and format).
- Polling goes through the gateway, so it follows the port; nothing in `poll`, `mqtt` or `ha`
  changes.
- **LEDs:** the chosen port's LED does what the RS485 LED does now (a flash per reply, lit steady
  during the controller alarm); the other port's LED stays off.
- **Status** names the port: `serial errors: module 1, RS232 0` (or `RS485 0`).

## Console

- `set line rs485` / `set line rs232`; the error text `line: rs485 or rs232`. Takes effect at
  once, like the other line settings; `save` keeps it.
- `show` prints `line rs485` just before the `rs485_*` settings.
- `help` lists `line` among the `set` names.

## The page and its API

- The line settings gain a **Port** choice (RS485, RS232), saved with the web password like the
  rest of that section.
- `/api/settings` gains `"line":"rs485"`; POST `/api/settings` accepts `line` (through
  `cfg_set`, the console's checks and error texts).
- `/api/status` names the port next to the line's counters (`"line":"rs232"`), and the page's
  line card shows it.

## Testing

**Host tests** (`tests/host.sh`):

- config: a v3 round trip with `line` = `rs232`; project 1's v1 fixture and a v2 slot read with
  `line` = `rs485`; a "version 4" slot with a longer payload read (its extra bytes ignored); a v3
  slot with `line` = 2, a short payload, or a bad CRC rejected; `cfg_set` and `cfg_show` for
  `line`.
- The safety check with the new `line_write` rule.
- The page's scripts pass `node --check`; both builds, no new warnings.
- The driver is hardware: the board is its test.

**On the board** (each flash with the user's go; status checked for unsaved changes before any
flash or restart):

1. Flash; `show` has `line rs485` and every setting from save 5 (the v2 slot read).
2. RS485 regression with `tools/rs485.py serve --hsc941`: the two polls every `poll_s`, a Modbus
   TCP read answers, MQTT connected with the controller online.
3. `set line rs232` with a jumper on terminals 11-12: the CMM hears its own requests (they come
   back as bad replies or timeouts: record which), the RS485 test controller sees nothing, the
   RS232 LED flashes or lights with the alarm and the RS485 LED stays off, status says `RS232`.
4. `set line rs485`: normal again (polls answered, controller online).
5. `save`, `reset`: still `line rs485`, settings at v3, MQTT back.

The board stays on RS485 at the end. A full RS232 test waits for a real device.

## Docs

- README: the `line` setting (console, page), the RS232 terminals, the LED table (RS232's row),
  the going-back note for v3.
- NOTES: the board results.
