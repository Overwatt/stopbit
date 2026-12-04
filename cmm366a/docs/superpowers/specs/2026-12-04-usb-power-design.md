# CMM366A open firmware: the USB port's power as a switch

Status: designed by Claude on 2026-12-04 and approved by the user ("Go, work through it"). The
calls below not in the approved outline are Claude's rulings.

## Goal

The CMM's type-A USB port (the host port, on OTG HS) gets its 5 V from a switch on PC8, active
low; the green LED in a corner of the board shows it. The stock firmware kept it on; ours keeps
it off. The user wants it as a power outlet, switchable: a saved setting that also sets the
port at every start, switched from the page, the console and Home Assistant. No USB data: the
port stays unused as a host.

### Not in this project

- USB host (enumeration, talking to a device). Only the 5 V.
- Measuring or limiting the port's current.
- A timer or an automatic off.

## Safety

- The type-A port is not the type-B port the console and DFU use (PA11/PA12, OTG FS). PC8
  switches the type-A port's 5 V only, so it can't feed the computer on the type-B port.
- The port's current limit is unknown. The stock firmware powered the controller's USB from
  it, which draws little. README: a small device, about 500 mA at most, until measured.
- The port is off from reset until `main` applies the setting (`board_init` drives PC8 high,
  as now). Only `main.c` drives PC8 after `board_init`: `tests/host.sh` checks that nothing
  outside `main.c` and `board.[ch]` names `board_usb_power`, as it does for the relay.
- The relay, its rules and the Modbus TCP write list are unchanged. MQTT can now command two
  things: the relay (while `relay_control` is on) and the USB power.

## The setting (`config` v7)

- **`usb_power`:** `off` (default) or `on`. One byte appended to the version 6 payload:
  `PAYLOAD_V7 = PAYLOAD_V6 + 1`; `CFG_VERSION` becomes 7. `CFG_USB_OFF` 0, `CFG_USB_ON` 1; a
  slot with another value is invalid.
- **Reading:** versions 1 to 6 as now, with `usb_power` off. Version 7 and later, at least
  `PAYLOAD_V7` long: as version 6 plus the byte.
- **Writing:** always version 7.
- **Going back:** firmware of versions 3 to 6 reads a version 7 slot and ignores the byte; its
  `board_init` keeps the port off.
- `cfg_set`/`cfg_show`: `usb_power` (`on`, `off`; error "usb_power: on or off"), shown right
  after `input2`.

## The board (`src/hw/board.c`, `board.h`)

- `void board_usb_power(bool on);` drives PC8: low while on, high while off.
- `board_init` is unchanged: PC8 an output, high (off).

## `main`

- The setting is the port's state; there is no separate live state. At start (straight after
  the settings are read) and after every settings change, `main` calls
  `board_usb_power(cfg.usb_power == CFG_USB_ON)`, so a saved `on` turns the port on at start,
  before WiFi. (Changed after planning: this tree doesn't run `apply()` at start.)
- A USB command from MQTT (below) that changes the setting: `cfg.usb_power` set, `dirty` set
  (as `set` does), the pin driven. It is not saved; `save` keeps it. A command that repeats
  the current value changes nothing.
- `status`: a line `usb: power on` or `usb: power off`, after the `relay:` line.

## MQTT (`src/app/mqtt.c`, `mqtt.h`)

- Two command topics, `MQTT_CMDS` 2: index 0 the relay's (`~/relay/set`, "" while
  `relay_control` is off, as now), index 1 the USB power's (`~/usb/set`, always set while MQTT
  is on). `mqtt_configure` takes `const char *const cmd[MQTT_CMDS]`; a change of either one
  reconnects, as a change of the command topic does now.
- SUBSCRIBE: Home Assistant's status topic (packet id 1), then each command topic that is set,
  QoS 0: the relay's with packet id 2, the USB power's with packet id 3 (fixed, whichever are
  set).
- Each command topic keeps its own last command (payload, length, RETAIN), so a relay command
  and a USB command arriving together don't replace each other.
  `bool mqtt_take_command(mqtt_t *m, int i, uint8_t out[MQTT_CMD_MAX], size_t *n,
  bool *retained)` takes topic i's.

## The rules for a command (shared with the relay)

- A pure helper, `bool onoff_parse(const uint8_t *p, size_t n, bool retained, bool *on)`
  (`src/app/onoff.c`, `onoff.h`): true and `*on` set for exactly `ON` or `OFF` without RETAIN;
  false for anything else (a stored message is never acted on, so a reconnect never switches
  anything).
- `relay_command` uses it, with no change in behaviour (its tests stay as they are).

## Home Assistant (`src/app/ha.c`, `ha.h`)

- A new entity, `HA_USB = HSC_COUNT + 4`, after the inputs; `HA_CMM` becomes
  `HSC_COUNT + 5`; `HA_ENTITIES = HSC_COUNT + 5 + CMM_COUNT`.
- **Its config:** `<prefix>/switch/<node>/usb/config`:
  `{"~":"<base>","name":"USB power","uniq_id":"<node>_usb","cmd_t":"~/usb/set",
  "stat_t":"~/usb","pl_on":"ON","pl_off":"OFF","avty_t":"~/status",` then the CMM366A
  device (`{"ids":["<node>_cmm"],"name":"CMM366A","mf":"SmartGen","mdl":"CMM366A-WiFi",
  "sw":"<FW_VERSION>"}`). Sent in both polling modes, whatever the setting.
- **Its state:** `cmm366a/<node>/usb`, `ON` or `OFF`, retained. Sent after each connect, each
  `online` from Home Assistant, each change of `poll`, and at once when the setting changes.
  `cmm_state_t` gains `bool usb_power` (for ha; not in the CMM's JSON, like `gw_known`), which
  `main` fills every pass.
- **Order in `ha_tick`:** the relay's state, then the USB power's state, then as now.
- `ha_progress`'s total gains 1: 135 with polling on, 25 with polling off (plus the relay's
  switch and each input on).

## The page and its API (`src/app/web.c`, `web/index.html`)

- `/api/settings` gains `"usb_power":"on"|"off"`; POST accepts it (through `cfg_set`).
- `/api/status` gains `"usb":{"on":true|false}`.
- The page: a "USB power" select in the settings form beside the relay's, and in the status
  sheet a "USB power" row with Switch on / Switch off, which POST `usb_power` to
  `/api/settings`. Every POST there saves (the page has no unsaved state), so a switch from the
  page is saved at once, as every page setting is; the console's `set` and Home Assistant's
  switch stay unsaved. (Changed after planning.)

## Testing

**Host tests** (`tests/host.sh`):

- config: a v7 round trip with `usb_power` on; v1 to v6 slots read with it off; a "version 8"
  slot with a longer payload read; a v7 slot with `usb_power` 2 rejected; `cfg_set`/`cfg_show`.
- onoff: `ON`, `OFF`, retained, lower case, extra bytes, empty.
- mqtt: two command topics subscribed (packet ids 2 and 3), the relay's left out while ""; a
  command on each taken separately; both arriving before either is taken; a configure change
  of either topic reconnects.
- ha: the USB switch's config (exact string), its state after a connect, on a change, and in
  the order (after the relay's); `ha_progress` both ways; every config under `HA_CONFIG_MAX`.
- relay: unchanged tests pass.
- The safety rule for `board_usb_power`; `tests/e2e_mqtt.c` with the new counts.
- `node --check` on the page's scripts; both builds with no new warnings.

**On the board** (each flash, save and restart with the user's go; `status` checked for
unsaved changes before any flash or restart):

1. Flash: the version 6 settings read with `usb_power off`; the port and its LED off.
2. `set usb_power on` (in RAM): the green LED and a small USB device (the user's choice) come
   on; `status` says `usb: power on`. `set usb_power off`: both go off.
3. With the broker: the CMM366A device shows "USB power"; switching it in Home Assistant
   turns the port on and off; the CMM366A's "Unsaved settings" turns on.
4. The page (each press is a save: a go each): Switch on / Switch off work; the settings
   select follows.
5. With the user's go, `save` with `usb_power on`, then `reset`: the port comes back on at
   start. Then the user's choice of what to leave saved.

## Docs

- README: the `usb_power` setting (the `set` list, the page, the MQTT section), the switch
  and its topics, the current caution, settings version 7 and going back.
- NOTES: the board results; PC8 measured facts if any.
