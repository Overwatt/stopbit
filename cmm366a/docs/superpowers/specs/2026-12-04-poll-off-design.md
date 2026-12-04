# CMM366A open firmware: polling off, and the CMM366A in Home Assistant

Status: designed by Claude on 2026-12-04 and approved in outline by the user ("Go, work through
it"). The calls below not in that outline are Claude's rulings.

## Goal

The user's own screen (an ESP32-P4 project) reads the HSC941 through the CMM's Modbus TCP
gateway. The CMM's two reads of its own are then redundant. A new setting, `poll`, turns them
off while MQTT stays on. Home Assistant then gets the CMM itself rather than the controller's
values: the relay and inputs as now, the controller link judged from the gateway's traffic, and
a new device, "CMM366A", with the CMM's health, the gateway's counters and the settings (read
only). The CMM366A device is there with polling on too.

### Not in this project

- Changing settings from Home Assistant. The page and the console stay the only ways; the
  relay's `set` topic stays the only thing MQTT can command.
- `via_device` from "Generator" to "CMM366A", and moving the relay or inputs between devices.
- More settings in Home Assistant than the list below.

## Safety

- `poll off` only removes requests: the CMM then sends no Modbus request of its own. The
  gateway is unchanged. `tests/host.sh`'s existing rules (poll's two reads are the only own
  requests) stay.
- Home Assistant never gets the WiFi name, a password, the broker, the web password's state or
  any address (the write list is sent as a count). A host test checks the CMM's state JSON has
  exactly the table's keys.

## The setting (`config` v6)

- **`poll`:** `on` (default) or `off`. One byte appended to the version 5 payload:
  `PAYLOAD_V6 = PAYLOAD_V5 + 1`; `CFG_VERSION` becomes 6. `CFG_POLL_OFF` 0, `CFG_POLL_ON` 1; a
  slot with another value is invalid.
- **Reading:** versions 1 to 5 as now, with `poll` on. Version 6 and later, at least
  `PAYLOAD_V6` long: as version 5 plus the byte.
- **Writing:** always version 6.
- **Going back:** firmware of versions 3 to 5 reads a version 6 slot and ignores the byte, so
  it keeps the settings and polls again.
- **Why not `poll_s` 0:** older firmware's `cfg_valid` rejects `poll_s` 0 and would discard
  the whole slot.
- `cfg_set`/`cfg_show`: `poll` (`on`, `off`; error "poll: on or off"), shown right after
  `mqtt_prefix`, before `poll_s`.
- `main` polls while a broker is set and `poll` is on:
  `poll_configure(&pl, cfg.mqtt_host[0] && cfg.poll == CFG_POLL_ON, ...)`.

## The CMM's own entities (`src/app/cmm.c`, `cmm.h`, pure C)

A table, like `hsc941`'s, and the state they read from.

```c
#define CMM_COUNT 23
enum { CMM_NUM, CMM_TEXT, CMM_BOOL };          /* a number, a string, ON/OFF (binary_sensor) */
typedef struct {
    const char *key, *name, *unit, *dev_cla, *stat_cla;   /* NULL: none */
    uint8_t     kind;
} cmm_entity_t;
extern const cmm_entity_t cmm_entities[CMM_COUNT];

typedef struct {
    /* live: change all the time; sent at least every 60 s */
    int8_t   rssi;                  /* dBm, 0: unknown (sent as null) */
    uint32_t uptime_s;
    uint32_t requests, replies, exceptions, timeouts;
    /* slow: a change sends the state at once */
    const char *restart;            /* board_reset_cause() */
    uint8_t  clients;
    uint8_t  line, rs485_format, poll, relay_control, input1, input2, poll_unit, writers;
    uint32_t rs485_baud;
    uint16_t rs485_timeout_ms, rs485_turn_ms, mbtcp_port, http_port, poll_s;
    bool     unsaved;
    /* for ha's controller link while polling is off; not in the JSON */
    bool     gw_known, gw_online;
} cmm_state_t;

void   cmm_settings(cmm_state_t *s, const cfg_t *c);   /* the settings; writers: a count */
bool   cmm_same(const cmm_state_t *a, const cmm_state_t *b);   /* the slow fields equal */
size_t cmm_state_json(const cmm_state_t *s, char *out, size_t cap);  /* table order */
```

| key | name | kind | unit | dev_cla | stat_cla |
|---|---|---|---|---|---|
| `rssi` | WiFi signal | num | dBm | signal_strength | measurement |
| `uptime` | Uptime | num | s | duration | |
| `restart` | Last restart cause | text | | | |
| `clients` | Modbus TCP clients | num | | | measurement |
| `requests` | Gateway requests | num | | | total_increasing |
| `replies` | Gateway replies | num | | | total_increasing |
| `exceptions` | Gateway exceptions | num | | | total_increasing |
| `timeouts` | Gateway timeouts | num | | | total_increasing |
| `line` | Controller line | text (`rs485`, `rs232`) | | | |
| `rs485_baud` | Line speed | num | Bd | | |
| `rs485_format` | Line format | text (`8N1` ...) | | | |
| `rs485_timeout_ms` | Line timeout | num | ms | duration | |
| `rs485_turn_ms` | Line turn-around | num | ms | duration | |
| `mbtcp_port` | Modbus TCP port | num | | | |
| `http_port` | Web port | num | | | |
| `poll` | Polling | text (`on`, `off`) | | | |
| `poll_s` | Poll period | num | s | duration | |
| `poll_unit` | Controller address | num | | | |
| `relay_control` | Relay control | text (`on`, `off`) | | | |
| `input1` | Input 1 use | text (`off`, `closed`, `open`) | | | |
| `input2` | Input 2 use | text | | | |
| `writers` | Modbus writers | num | | | |
| `unsaved` | Unsaved settings | bool | | | |

- `main` fills the whole state every pass, before `ha_tick` (cheap: a few copies): the live
  fields (`net` status, `board_ms() / 1000`, `gateway_stats`), `restart`, `cmm_settings` and
  `unsaved` (its `dirty`). `gw_known`/`gw_online` come from a new
  `gateway_link(uint32_t now_ms, bool *known, bool *online)`: known while the controller has
  replied or the alarm is on, and a reply or a timeout came within the last 5 minutes
  (`GATEWAY_QUIET_MS`, 300000: nobody asking for that long makes it not known); online while
  known and the alarm is off (the alarm: the last 3 requests timed out). Added after the spec's
  approval, at the user's choice ("Unknown after 5 min").
- Uptime counts from start and wraps after 49 days, like `board_ms`.

## Home Assistant (`src/app/ha.c`, `ha.h`)

- `HA_ENTITIES = HSC_COUNT + 4 + CMM_COUNT`; `HA_CMM = HSC_COUNT + 4`, entity `HA_CMM + k` is
  `cmm_entities[k]`.
- **A CMM entity's config:** `<prefix>/sensor/<node>/cmm_<key>/config` (`binary_sensor` for
  `unsaved`), name from the table, `uniq_id` `<node>_cmm_<key>`, `stat_t` `~/cmm`, `val_tpl`
  `{{value_json.<key>}}`, unit and classes from the table, `ent_cat` `diagnostic`, enabled,
  `exp_aft` 180, available on `~/status` alone, on the device `{"ids":["<node>_cmm"],
  "name":"CMM366A","mf":"SmartGen","mdl":"CMM366A-WiFi","sw":"<FW_VERSION>"}` (one JSON
  object; wrapped here).
  `exp_aft` turns them unavailable 3 minutes after the last state: what keeps them from showing
  frozen values after going back to older firmware, which still says `online`.
- **The CMM's state:** `cmm366a/<node>/cmm`, retained, the JSON from `cmm_state_json`. Sent
  after each connect and each `online` from Home Assistant, at once when `cmm_same` says a slow
  field changed, and at least every 60 s (`HA_STATE_MS`).
- **Polling off** (`p->on` false while MQTT is up):
  - Discovery sends the controller's 110 configs empty (removing them) and then one empty
    retained `~/state` (clearing the last values).
  - The controller link (`~/controller`, the same entity) follows `gw_known`/`gw_online`
    instead of the polls. While it is not known the link is `None` (retained), which Home
    Assistant shows as unknown: sent after each connect, each `online` from Home Assistant and
    each change of `poll` while not known (so a retained `online` from before a restart doesn't
    outlive it), and when it stops being known (5 quiet minutes); the next reply sends `online`
    again. Changed after the final review (ruling).
  - No controller state.
- **A change of `poll`** (`p->on` differs from what `ha_tick` last saw) needs no reconnect: it
  starts everything afresh, as a connect does.
- **Order in `ha_tick`** (one message per call): the relay's state, each input's state,
  discovery (then the `~/state` clear while polling is off), an input's config after its
  setting changed, the controller link, the controller's state, the CMM's state (last, so the
  controller's values are never held back by it).
- `ha_tick(h, m, p, r, in, cs, now)` gains `const cmm_state_t *cs`. `ha_progress`'s total:
  110 with polling on, plus 1 (the link), plus the relay's switch, plus each input on, plus 23.
  Configs sent empty don't count.

## The page and its API

- `/api/settings` gains `"poll":"on"|"off"`; POST accepts it (through `cfg_set`).
- `/api/status`'s `poll` block gains `"from"`: `"gateway"` while the `poll` setting is off
  (then `online`/`known` come from `gateway_link`, `on` is false and `age` null), else
  `"poll"` (as now).
- The MQTT form gets a select, "Read the controller": "Yes, every poll period" (on) / "No: other
  clients read it through the gateway" (off). The MQTT sheet's Controller row says "online (from
  the gateway)" or "offline (from the gateway)" or "not heard lately" while polling is off.
- The hint under the form says what `off` does.

## Console

- `show`: `poll on` after `mqtt_prefix`. `set poll on|off`: takes effect at once; `save`
  keeps it. `help`'s `set` line names it through the existing list.
- `status`'s mqtt line while polling is off: `...; polling off; controller online (from the
  gateway)` (or `offline (3 timeouts in a row)`, `not heard lately`), in place
  of the poll counts.

## Testing

**Host tests** (`tests/host.sh`):

- config: a v6 round trip with `poll` off; v1 to v5 slots read with it on; a "version 7" slot
  with a longer payload read; a v6 slot with `poll` 2 rejected; `cfg_set`/`cfg_show`.
- cmm: `cmm_state_json` keys are exactly the table's, in order; values for each kind (rssi 0
  is `null`, texts quoted, `unsaved` `"ON"`/`"OFF"`); `cmm_settings` from a config (writers is
  the count); `cmm_same` ignores the live fields and catches each slow one; too small a
  buffer gives 0.
- ha: a CMM config (topic, unique id, device, `exp_aft`, availability, `ent_cat`); the CMM
  state after a connect, on a slow change, after 60 s and not sooner; with polling off the
  controller's configs empty, the `~/state` clear, the link from `gw_*` (`None` while not known:
  after a connect, and when it stops being known), no controller state;
  a change of `poll` re-runs discovery without a reconnect; `ha_progress` both ways; every
  config under `HA_CONFIG_MAX`.
- `tests/e2e_mqtt.c` passes with the new `ha_tick` and counts (polling on).
- The safety check, `node --check` on the page's scripts, both builds with no new warnings.

**On the board** (each flash, save and restart with the user's go; `status` checked for
unsaved changes before any flash or restart; only the user's screen and the CMM's two reads go
to the controller; the user cleared the broker host before, so the Home Assistant steps run
only with a broker set):

1. Flash: the version 5 settings read with `poll on`; polling as before.
2. `set poll off` (in RAM): `status` shows polling off and the link from the gateway; the
   line's sent bytes grow only with the screen's requests. If the user stops the screen for
   5 minutes: `not heard lately`, and back to `online` once it asks again.
3. With a broker: Home Assistant drops the controller's entities, keeps the link, and shows
   the CMM366A device with 23 entities.
4. `set poll on`: the controller's entities come back without a reconnect.

## Docs

- README: the `poll` setting (MQTT section, `set` list, the page), the CMM366A device and its
  entities, the `~/cmm` topic, the link with polling off (unknown after 5 quiet minutes),
  settings version 6 and going back (the CMM entities turn
  unavailable after 3 minutes; delete the CMM366A device in Home Assistant to remove them).
- NOTES: the board results.
