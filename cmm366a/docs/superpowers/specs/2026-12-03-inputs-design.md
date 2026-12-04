# CMM366A open firmware: the two inputs

Status: designed by Claude on 2026-12-03. The user asked for the inputs in Home Assistant, on
the page and in `status`, with a close/open-to-activate setting and debouncing, and said "Yup
go for it, you can work through it on your own": the design calls below are Claude's rulings,
not approved section by section.

## Goal

The CMM's two dry-contact inputs (terminals 3 INPUT1 and 4 INPUT2, active when connected to B-,
terminal 1) show their state in Home Assistant over MQTT, on the settings page and in the
console's `status`. Each input is off (not used, the default), active while its contact is
closed, or active while it is open. Until someone turns an input on, Home Assistant gets nothing
new; the page and `status` show the raw contacts either way, for checking the wiring.

### Not in this project

- An action delay (stock had 0 to 20 s): Home Assistant automations wait with `for:`.
- Stock's input functions (lamp test, "remote control inhibited", alarms to the cloud) and the
  relay following an input: Home Assistant automations do that.
- A device class per input: Home Assistant lets the user pick how a binary sensor shows.
- Counting or timing pulses.

## Hardware (NOTES, pin map)

| Signal | Pin | Fact |
|---|---|---|
| INPUT1 (terminal 3) | PA6 | held high by a pull-up on the board, low while connected to B- |
| INPUT2 (terminal 4) | PA7 | as INPUT1; its contact bounced once for about 50 ms in the test |

Found with the bring-up console's `watch` on a B+/B- supply. Not checked on USB power alone.

## Safety

- The inputs are read only. PA6 and PA7 are inputs with no internal pull (the board's pull-ups
  hold them). Nothing drives them: `tests/host.sh` gains a rule that `src/hw/board.c` never
  makes PA6 or PA7 an output.
- The inputs change nothing but what is reported: not the relay, not the controller's line,
  not MQTT's subscriptions. Nothing from MQTT reaches them.

## The board (`src/hw/board.c`, `board.h`)

```c
bool board_input(int n);   /* n 0 (INPUT1, PA6) or 1 (INPUT2, PA7): true while the contact is
                              closed (the pin low); false for any other n */
```

`gpio_init` sets PA6 and PA7 to inputs with no pull, explicitly (the ROM bootloader may run
before us).

## The input logic (`src/app/inputs.c`, `inputs.h`, pure C)

```c
#define INPUTS            2
#define INPUT_DEBOUNCE_MS 100
enum { INPUT_OFF, INPUT_CLOSED, INPUT_OPEN };   /* use; the same numbers as config's */
typedef struct {
    uint8_t  use;                /* INPUT_OFF (not used), INPUT_CLOSED or INPUT_OPEN */
    bool     closed;             /* the debounced contact */
    bool     raw;                /* the last sample */
    uint32_t since;              /* when raw last changed */
} input_t;
typedef struct { input_t in[INPUTS]; bool started; } inputs_t;

void inputs_use(inputs_t *s, int i, uint8_t use);
void inputs_sample(inputs_t *s, const bool closed[INPUTS], uint32_t now);
bool inputs_active(const inputs_t *s, int i);  /* CLOSED: closed; OPEN: !closed; OFF: false */
```

- **Debounce:** a contact's new level is taken once the samples have shown it for
  `INPUT_DEBOUNCE_MS` without a break; a shorter blip changes nothing. The first sample after
  start is taken as is (no wait).
- `main` samples both pins every pass of the main loop, and once at start, before anything
  reports them. A zeroed `inputs_t` is both inputs off.

## Settings (`config` v5)

- **New settings `input1` and `input2`:** `off` (default), `closed` or `open`. Two bytes
  appended to the version 4 payload: `PAYLOAD_V5 = PAYLOAD_V4 + 2`; `CFG_VERSION` becomes 5.
  Values 0 to 2 (`CFG_INPUT_OFF`, `CFG_INPUT_CLOSED`, `CFG_INPUT_OPEN`); a slot with another
  value is invalid.
- **Reading:** versions 1 to 4 as now, with both inputs off. Version 5 and later, at least
  `PAYLOAD_V5` long: as version 4 plus the two bytes.
- **Writing:** always version 5.
- **Going back:** the relay firmware (version 4) and the RS232 firmware (version 3) read a
  version 5 slot and ignore the new bytes, so they keep the settings.

## Home Assistant (`src/app/ha.c`, `ha.h`)

Two more entities after the relay: `HA_ENTITIES = HSC_COUNT + 4`, `HA_INPUT1 = HSC_COUNT + 2`,
`HA_INPUT2 = HSC_COUNT + 3`. For input N (1 or 2), while it is on (`closed` or `open`):

- A retained discovery config, `<prefix>/binary_sensor/<node>/inputN/config`: name "CMM input
  N", `uniq_id` `<node>_inputN`, `stat_t` `~/inputN`, `pl_on` `ON`, `pl_off` `OFF`, available on
  `~/status` alone (it works without the controller), on the Generator device, no device class.
- Its state on `cmm366a/<node>/inputN`, retained: `ON` while active, `OFF` while not. Sent after
  each connect and each `online` from Home Assistant, and on every change.

While it is off: discovery sends one empty retained message to its config topic (which removes
the sensor if it was ever announced); no state.

**Order in `ha_tick`** (one message per call): the relay's state, then each input's state, then
discovery (every config, `HA_ENTITIES` of them), then an input's config after its setting
changed, then the controller link, then the controller's state.

**A setting change** (an input turned on, off, or between closed and open) needs no reconnect:
`ha_tick` sees the input's `use` differ from what it last saw, and sends that input's config (or
the empty one) and, while on, its state.

`ha_tick` gains the inputs: `ha_tick(h, m, p, r, in, now)`. `ha_progress` reports the entities
Home Assistant gets: 111, plus 1 with the relay's switch, plus 1 for each input on.

## The page and its API

- `/api/status` gains `"inputs":[{"use":"off","closed":false,"active":false},{...}]` (input 1
  first). `closed` is the debounced contact, shown whether or not the input is on.
- `/api/settings` gains `"input1"` and `"input2"` (`"off"`, `"closed"` or `"open"`); POST
  `/api/settings` accepts them (through `cfg_set`, the console's checks and error texts).
- The page gets an **Inputs** station after Relay. Its line in the list says "not in use" while
  both are off, else the inputs on: "1 active", "1 inactive, 2 active". Its sheet shows each
  input's contact (closed or open) and its state (active, inactive or not used), the terminals,
  and a form with two selects (Not used / Active when closed / Active when open) and the web
  password.

## Console

- `show` prints `input1 off` and `input2 off` after `relay_control`.
- `set input1 off|closed|open` (and `input2`): takes effect at once; `save` keeps it.
- `status` adds `inputs: 1 open, not used; 2 closed, active` (each: the contact, then `not
  used`, `active` or `inactive`).
- `help`'s `set` line names them, through the existing list.

## Testing

**Host tests** (`tests/host.sh`):

- config: a v5 round trip with both inputs on; v1 to v4 slots read with them off; a "version 6"
  slot with a longer payload read; a v5 slot with `input2` = 3 rejected; `cfg_set` and
  `cfg_show` for both.
- inputs: the first sample taken at once; a change taken after 100 ms, not before; a 50 ms blip
  ignored; a bounce (low 52 ms, high 5 ms, low) taken once; `inputs_active` for each use; a
  zeroed `inputs_t` is both off.
- ha: each input's config (topics, availability, device); the empty config while off; the
  states after a connect, after `online` and on a change; a setting change sends the config and
  state without a reconnect; `ha_progress` with inputs on.
- The safety check with the new rule; the page's scripts pass `node --check`; both builds, no
  new warnings; `tests/e2e_mqtt.c` still builds and passes with the new `ha_tick` (inputs off).

**On the board** (each flash, save and restart with the user's go; `status` checked for unsaved
changes before any flash or restart; the real HSC941 on RS485 gets only the two reads; the
user cleared the broker host on purpose, so the Home Assistant steps run only if they set it
again):

1. Flash; both inputs off: `status` shows both contacts; the version 4 settings read.
2. The user bridges terminal 3, then 4, to terminal 1: `status` and the page follow, even while
   off.
3. The user turns the inputs on (page, saved): with MQTT on, "CMM input 1" and "CMM input 2"
   appear; bridging switches them; `open` inverts.
4. Restart: the states come back right after the reconnect.
5. Back to off: the sensors disappear.

## Docs

- README: a section "The inputs" (the settings, the wiring to B-, the debounce); the MQTT
  section's topics; `status` and `set`; settings version 5 and going back.
- NOTES: the board results.
