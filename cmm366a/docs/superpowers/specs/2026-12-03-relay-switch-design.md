# CMM366A open firmware: the relay as a switch

Status: design approved in chat on 2026-12-03, section by section. This written spec gets the
user's review before the implementation plan.

## Goal

The CMM's relay (terminals 5 NO, 6 COM, 7 NC) becomes a switch: on the settings page and in Home
Assistant over MQTT. The user means to switch a battery charger with it. Until someone turns the
new setting `relay_control` on, nothing changes: the relay is never driven, as today.

### Not in this project

- The two dry-contact inputs (terminals 3 and 4).
- The relay through the Modbus TCP gateway (a virtual coil): ruled out, the relay is the CMM's
  own output and stays off the controller's line.
- Timers, pulses, automations or a saved relay state: Home Assistant does the automations.
- An inverted relay setting: the wiring chooses (NO or NC).

## Safety

- **`relay_control` off (the default):** PC0 stays an input, held low by its pull-down, as in
  every project so far. No switch is announced, no command is accepted from any path.
- **Off at every start.** The relay starts released after every power-up and restart; its state
  is never saved. It is also released while the firmware isn't running (reset, the ROM
  bootloader during a flash), because nothing drives PC0 then.
- **Turning `relay_control` off** releases the relay, then puts PC0 back to an input.
- **Retained commands are ignored.** An MQTT PUBLISH that arrives with the RETAIN flag set (a
  stored message, delivered because we subscribed) never switches the relay; so a retained `ON`
  left on the broker can't switch it on after a restart or reconnect.
- **Nothing else changes it:** MQTT or WiFi dropping, or the controller going offline, leaves
  the relay as it is.
- **Who can switch it:** the page (with the web password, its lockout shared with the settings),
  anyone allowed to publish to the command topic on the broker, and the USB console.
- Unchanged: the relay never touches the controller's line. The firmware's own requests to the
  controller stay the two reads; writes reach it only from listed addresses.
- `tests/host.sh`'s safety check gains one rule: only `src/app/main.c` calls the board's relay
  functions.

## Hardware (NOTES, pin map)

| Signal | Pin | Fact |
|---|---|---|
| Relay | PC0 | active high, held low by a pull-down; clicks with PC0 (confirmed by the user) |

The contacts are rated 1 A at 30 V DC (manual): for a charger, switch a contactor's coil or the
charger's enable input, not mains. To keep charging through restarts and flashes, wire the
charger through NC (terminals 6 and 7), so a released relay means charging; the switch then
reads "on" while charging is stopped.

## The board (`src/hw/board.c`, `board.h`)

```c
void board_relay_enable(bool on);   /* true: PC0 an output, low; false: low, then an input */
void board_relay(bool on);          /* drive PC0; does nothing unless enabled */
```

The board.h comment "Never driven here: PC0 (the relay) stays an input" becomes "PC0 (the relay)
is an input until board_relay_enable; main enables it only while relay_control is on".

## The relay logic (`src/app/relay.c`, `relay.h`, pure C)

```c
enum { RELAY_DONE, RELAY_IGNORED, RELAY_REFUSED };
typedef struct { bool control, on; uint32_t switches, refused; } relay_t;

void relay_control(relay_t *r, bool control);                /* off also releases */
int  relay_set(relay_t *r, bool on);                         /* REFUSED while control is off */
int  relay_command(relay_t *r, const uint8_t *payload, size_t n, bool retained);
```

`relay_command` checks in this order: retained, or a payload other than exactly `ON` or `OFF`:
IGNORED (nothing counted); control off: REFUSED (`refused` counts it); else it switches, DONE
(`switches` counts a real change). `relay_set` is the same without the first step.

`main` owns one `relay_t`, applies `r.on` to `board_relay` after each change, and calls
`relay_control` when the setting changes (at start, from the console, after a page save).

## Settings (`config` v4)

- **New setting `relay_control`:** `off` (default) or `on`. One byte appended to the version 3
  payload: `PAYLOAD_V4 = PAYLOAD_V3 + 1`; `CFG_VERSION` becomes 4.
- **Reading:** versions 1 to 3 as now, with `relay_control` = off. Version 4 and later, at least
  `PAYLOAD_V4` long: read as for version 3, plus the new byte (the version 3 rule: later
  versions only append). Valid values 0 and 1; a slot with another value is invalid.
- **Writing:** always version 4.
- **Going back:** the RS232 firmware (version 3) reads a version 4 slot and ignores the new
  byte, so it keeps the settings (and never drives the relay). Project 2's firmware reads only
  versions 1 and 2 and falls back to its older slot (README, "Going back to older firmware").

## MQTT (`src/app/mqtt.c`, `mqtt.h`)

- `mqtt_configure` gains a command topic (empty: none). A change reconnects, like the other
  arguments.
- On connect: the SUBSCRIBE to Home Assistant's status topic as now, then a second SUBSCRIBE to
  the command topic when there is one (QoS 0).
- An incoming PUBLISH on the command topic, at most 8 bytes of payload, raises an event that
  carries the payload and the RETAIN flag (the first byte's bit 0). Anything else is read past,
  as now.

## Home Assistant (`src/app/ha.c`, `ha.h`)

While `relay_control` is on:

- The topics: `cmm366a/<node>/relay/set` (command) and `cmm366a/<node>/relay` (state, retained,
  `ON` or `OFF`).
- One more retained discovery config, `<prefix>/switch/<node>/relay/config`: name "CMM relay"
  (so it isn't mistaken for the controller's "Start relay" or "Fuel relay"), `uniq_id`
  `<node>_relay`, `cmd_t` `~/relay/set`, `stat_t` `~/relay`, available on `~/status` alone (not
  the controller link: it works without the controller), on the existing Generator device. Not
  optimistic: Home Assistant shows the state the CMM reports, so a refused command flips back.
- The state is published after each connect, after each `online` from Home Assistant, and on
  every change.
- Discovery counts 112 entities.

While `relay_control` is off: after each connect, one empty retained message to the switch's
config topic (it removes the switch if it was ever announced); no subscription, no state.

## The page and its API

- `/api/status` gains `"relay":{"control":true|false,"on":true|false}`.
- `/api/settings` gains `"relay_control":"off"|"on"`; POST `/api/settings` accepts it (through
  `cfg_set`, the console's checks and error texts).
- **POST `/api/relay`**, form `state=on|off` and `password`: the password check every POST
  starts with (403 wrong, 409 no web password, the lockout); then 409 "Relay control is off."
  while it is, else 200 with the new state.
- The page gets a **Relay** station: its line in the list says "On", "Off" or "Not in use". Its
  sheet shows the state and, while control is on, Switch on and Switch off buttons with a web
  password box; a separate small form saves `relay_control` (with the web password, like the
  other settings). The state follows the page's status refresh, so a switch from Home Assistant
  shows.

## Console

- `relay on|off`: switches (refused, with a reason, while `relay_control` is off).
- `set relay_control on|off`: takes effect at once, like the other settings; `save` keeps it.
- `show` prints `relay_control off` after the line settings.
- `status` adds `relay: on|off (control on)` or `relay: not in use (control off)`.
- `help` lists `relay` and the new `set` name.

## Testing

**Host tests** (`tests/host.sh`):

- config: a v4 round trip with `relay_control` on; v1, v2 and v3 slots read with it off; a
  "version 5" slot with a longer payload read; a v4 slot with `relay_control` = 2 rejected;
  `cfg_set` and `cfg_show` for it.
- relay: `ON` and `OFF` switch; anything else, and a retained command, ignored; every command
  refused while control is off; control off releases.
- mqtt: the second SUBSCRIBE only with a command topic; a PUBLISH on it raises the event with
  its payload and RETAIN flag; one on another topic doesn't.
- ha: the switch config (its topics, availability, device); the empty config while off; the
  state after a connect, after `online` and on a change.
- e2e (`tests/e2e_mqtt.c` with `tools/mqtt_broker.py`): a command through the broker switches
  the relay and the state comes back; a retained command left on the broker is ignored after a
  reconnect.
- The safety check with the new relay rule; the page's scripts pass `node --check`; both builds,
  no new warnings.

**On the board** (each flash, save and restart with the user's go; `status` checked for unsaved
changes before any flash or restart). The real HSC941 is now on RS485 (on the desk, no engine):
the test controller (`tools/rs485.py serve`) must not run on that bus, and nothing but the two
reads goes to the controller.

1. Flash; `relay_control off`: no click, no switch in Home Assistant, `status` says not in use;
   the version 3 settings read.
2. The user saves `relay_control on` on the page: the switch appears in Home Assistant.
3. Switch from Home Assistant, from the page and from the console: the user hears the click or
   checks NO/COM with a meter; every path's state shows in the others.
4. Restart: the relay is off; Home Assistant shows off.
5. The user saves `relay_control off`: the relay releases, the switch disappears.

The retained-command rule is tested in e2e, not on the user's broker.

## Docs

- README: the Safety bullet becomes "The relay (PC0) is driven only while `relay_control` is on,
  and it starts off"; a section "The relay" (the setting, the paths, wiring: NC for a charger,
  the 1 A at 30 V DC rating); the MQTT section's topics; `status` and the console commands.
- NOTES: the board results.
