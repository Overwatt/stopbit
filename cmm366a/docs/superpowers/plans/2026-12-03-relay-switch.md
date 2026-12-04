# CMM366A: the relay as a switch, implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development
> (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use
> checkbox (`- [ ]`) syntax for tracking.

**Goal:** the CMM's relay (PC0; terminals 5 NO, 6 COM, 7 NC) becomes a switch on the settings
page, in Home Assistant over MQTT and on the USB console, once the new setting `relay_control`
is on. Until then, nothing changes: the relay is never driven.

**Architecture:** a pure-C `relay` module holds the rules (control off refuses everything, only
exactly `ON`/`OFF` from MQTT, never a retained one). `config` gains `relay_control` (settings
version 4). `mqtt` subscribes to a command topic while one is set and hands each command to
`main`. `ha` announces a "CMM relay" switch and publishes its state. `main` is the only caller
of the board's relay functions. `web` gains `POST /api/relay`, and the page a Relay station.

**Tech stack:**
- C11, Arm GNU toolchain 15.3, CMake + Ninja;
- host tests: `tests/host.sh` (cc with ASan and UBSan, `-Wall -Wextra`);
- the page: one HTML file (`web/index.html`), gzipped into the firmware at build time;
- the end-to-end MQTT test: `tests/e2e_mqtt.c` against `tools/mqtt_broker.py` (Python 3,
  standard library only).

**Spec:** `docs/superpowers/specs/2026-12-03-relay-switch-design.md`. Read it first. The pin map
is in `NOTES.md` ("Pin map (bring-up firmware, 2026-12-02)": PC0, the relay, active high, held
low).

## Global constraints

- **Safety (from the spec):**
  - "`relay_control` off (the default): PC0 stays an input, held low by its pull-down, as in
    every project so far. No switch is announced, no command is accepted from any path."
  - "Off at every start. The relay starts released after every power-up and restart; its state
    is never saved."
  - "Turning `relay_control` off releases the relay, then puts PC0 back to an input."
  - "Retained commands are ignored." (An MQTT PUBLISH that arrives with the RETAIN flag set.)
  - "Nothing else changes it: MQTT or WiFi dropping, or the controller going offline, leaves the
    relay as it is."
  - "Unchanged: the relay never touches the controller's line. The firmware's own requests to
    the controller stay the two reads; writes reach it only from listed addresses."
  - "`tests/host.sh`'s safety check gains one rule: only `src/app/main.c` calls the board's
    relay functions." Comments must not write `board_relay` or `board_relay_enable` followed by
    `(` anywhere but `board.c`, `board.h` and `main.c` (the check is a grep).
  - Never command the generator. PC8 (USB host 5 V) stays high (off).
- **Settings:** "`relay_control`: `off` (default) or `on`. One byte appended to the version 3
  payload: `PAYLOAD_V4 = PAYLOAD_V3 + 1`; `CFG_VERSION` becomes 4." "Versions 1 to 3 as now,
  with `relay_control` = off. Version 4 and later, at least `PAYLOAD_V4` long: read as for
  version 3, plus the new byte." "Valid values 0 and 1; a slot with another value is invalid."
- **MQTT and Home Assistant:** the command topic `cmm366a/<node>/relay/set` (`ON` or `OFF`),
  the state topic `cmm366a/<node>/relay` (retained, `ON` or `OFF`), the discovery config
  `<prefix>/switch/<node>/relay/config`, name "CMM relay", available on `~/status` alone, on the
  Generator device. While `relay_control` is off: one empty retained message to that config
  topic after each connect; no subscription, no state.
- **The board** (Task 9 only; the controller runs it in the main session with the user, never a
  subagent):
  - Every flash of `build/cmm366a.bin` needs the user's go and presence, each time. Every EEPROM
    write (`save`, a save on the page) and every restart (`reset`) needs a go too.
  - Before any flash or restart, run `tools/console.py status` and look for
    `, unsaved changes`. If present, stop and ask the user.
  - **The real HSC941 is on the CMM's RS485** (on the user's desk, no engine). Never run
    `tools/rs485.py serve` on that bus (a second unit 1 would collide). Nothing but the
    firmware's two reads goes to the controller; the Modbus TCP write list stays empty.
  - Never touch the option bytes or RDP. Leave `/dev/ttyUSB0` and `/dev/ttyACM2` alone. Don't
    drive PA9.
  - The board is connected to the user's own broker: don't print `show`'s `mqtt_host` or
    `mqtt_user` lines, or `/api/status` and `/api/settings` whole. Filter what you print.
- **Secrets and privacy:**
  - Never print, log or commit the WiFi, web or MQTT passwords, the board's address, the Mac's
    address, MACs, the SSID or the board's node id. (`cmm366a_509959`, `cmm366a_abcdef` and
    `cmm366a_c48855` are the tests' made-up node ids; they may appear.)
  - Run `tools/privacy_grep.sh` after `git add`, before every commit. Docs use 192.0.2.x and
    names under `.example`.
- **Code:**
  - C11, 4-space indent, the existing comment style (say what a thing is for).
  - No new warnings: host tests, the release build and the debug build. Each linked image
    already prints 9 linker warnings (8 newlib stubs "is not implemented", 1 "RWX
    permissions"). `touch` the C files you changed first (a no-op ninja prints nothing), then
    `ninja -C build 2>&1 | grep warning | grep -v 'is not implemented\|RWX'` and the same for
    `build-debug`: no output.
  - `tests/host.sh`: every line ends in `OK` or `ok`.
  - Lines in Markdown at most 96 columns.
- **Commits:** on branch `relay-switch`. Every commit message ends with:

  ```
  Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
  Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR
  ```

## Where the plan departs from the spec's letter

1. **Discovery always sends 112 configs.** The 112th is the switch's config while
   `relay_control` is on, and the empty message that removes it while off. The count shown in
   `status` and on the page stays 111 while off and is 112 while on (`ha_progress`).
2. **The e2e test leaves its retained command on the broker before the first connect**, not
   before a reconnect. The broker sends stored messages on every SUBSCRIBE, so it is the same
   path in the CMM.
3. **`POST /api/relay` checks the password, then `state`** (400 `state: on or off`), then
   control (409).
4. **`http_app_t` gains `post_relay` as its last member;** a NULL handler answers 404, so
   existing initializers stay valid.
5. **The page reloads the status after every successful POST,** so a relay switch or a
   `relay_control` save shows at once.
6. **`tools/mqtt_broker.py` gains `--retain` and `--publish-after`,** and `tests/e2e_mqtt.c` a
   `relay` argument, so the e2e test can send commands.

## Files

| File | Task | Change |
|---|---|---|
| `src/app/config.h`, `src/app/config.c` | 1 | `relay_control`; settings version 4 |
| `tests/test_config.c` | 1 | `relay_control`, version 4, older and later versions |
| `src/app/relay.h`, `src/app/relay.c` | 2 | new: the relay's rules |
| `tests/test_relay.c`, `tests/host.sh` | 2 | new test; host.sh runs it |
| `src/app/mqtt.h`, `src/app/mqtt.c` | 3 | the command topic, `mqtt_take_command` |
| `tests/test_mqtt.c` | 3 | the command topic's tests; every `mqtt_configure` call |
| `tests/test_ha.c`, `tests/e2e_mqtt.c`, `src/app/main.c` | 3 | `mqtt_configure`'s new argument |
| `src/app/ha.h`, `src/app/ha.c` | 4 | the switch's config, the relay's state, `ha_progress` |
| `tests/test_ha.c`, `tests/host.sh` | 4 | the switch, the relay flow |
| `src/app/main.c`, `src/app/web.c`, `tests/e2e_mqtt.c` | 4 | `ha_tick`'s relay, `ha_progress` |
| `src/hw/board.h`, `src/hw/board.c` | 5 | `board_relay_enable`, `board_relay` |
| `src/app/main.c`, `tests/host.sh` | 5 | wiring, `relay` command, `status`; the safety rule |
| `src/app/http.h`, `src/app/http.c`, `tests/test_http.c` | 6 | `POST /api/relay` |
| `src/app/web.h`, `src/app/web.c`, `src/app/main.c` | 6 | the relay in the API |
| `web/index.html` | 6 | the Relay station |
| `tools/mqtt_broker.py`, `tests/e2e_mqtt.c` | 7 | `--retain`, `--publish-after`, the report; `relay` |
| `README.md` | 8 | safety, the relay, MQTT topics, going back |
| `NOTES.md` | 9 | the board results |

Execution order: Tasks 1 to 8 by subagents, then the final whole-branch review and its fixes,
then Task 9 on the board (the controller with the user).

---

### Task 1: `config` v4: the `relay_control` setting

**Files:**
- Modify: `src/app/config.h`, `src/app/config.c`
- Test: `tests/test_config.c`

**Interfaces:**
- Consumes: nothing new.
- Produces: `enum { CFG_RELAY_OFF, CFG_RELAY_ON };`, `cfg_t.relay_control` (`uint8_t`, the last
  member), the setting name `"relay_control"` (values `off`, `on`; error text
  `relay_control: off or on`), `show` line `relay_control off|on` right after
  `rs485_turn_ms`. `CFG_VERSION` 4, payload 450 bytes.

- [ ] **Step 1: Write the failing tests**

In `tests/test_config.c`:

In `sample()`, after `c.line = CFG_LINE_RS232;` add:

```c
    c.relay_control = CFG_RELAY_ON;
```

In `same()`, replace the last line `a->poll_s == b->poll_s && a->poll_unit == b->poll_unit && a->line == b->line;` with:

```c
        a->poll_s == b->poll_s && a->poll_unit == b->poll_unit && a->line == b->line &&
        a->relay_control == b->relay_control;
```

In `test_defaults()`, after `assert(c.line == CFG_LINE_RS485);` add:

```c
    assert(c.relay_control == CFG_RELAY_OFF);
```

In `test_v1()`, replace from `assert(c.line == CFG_LINE_RS485);` through the `cfg_encode`
check with:

```c
    assert(c.line == CFG_LINE_RS485);                        /* a version 1 slot: RS485 */
    assert(c.relay_control == CFG_RELAY_OFF);                /* ... and the relay not in use */
    /* the next save writes version 4 (payload 450 = 0x1C2), which reads back the same */
    cfg_encode(&c, 8, t);
    assert(t[4] == 4 && t[5] == 0 && t[6] == 0xC2 && t[7] == 0x01);
```

(Leave the rest of `test_v1` as it is.)

Replace the whole of `test_versions()` with:

```c
static void test_versions(void)
{
    cfg_t c = sample(), d, e3, e2; uint32_t seq;
    uint8_t s[CFG_SLOT_SIZE], t[CFG_SLOT_SIZE];
    cfg_encode(&c, 3, s);
    assert(s[4] == 4 && s[5] == 0 && s[6] == 0xC2 && s[7] == 0x01);   /* version 4, payload 450 */
    assert(cfg_decode(s, &d, &seq) && same(&c, &d) && d.line == CFG_LINE_RS232 && d.relay_control == CFG_RELAY_ON);
    memcpy(t, s, sizeof t); reseal(t, 4, 450); assert(cfg_decode(t, &d, &seq));   /* reseal itself is right */
    /* a version 3 slot (the RS232 firmware): every field but relay_control, which reads as off */
    e3 = c; e3.relay_control = CFG_RELAY_OFF;
    memcpy(t, s, sizeof t); reseal(t, 3, 449); assert(cfg_decode(t, &d, &seq) && same(&e3, &d));
    /* a version 3 slot with more bytes: still version 3, so relay_control isn't read */
    memcpy(t, s, sizeof t); reseal(t, 3, 450); assert(cfg_decode(t, &d, &seq) && same(&e3, &d));
    /* a version 2 slot (project 2): line reads as rs485 too */
    e2 = e3; e2.line = CFG_LINE_RS485;
    memcpy(t, s, sizeof t); reseal(t, 2, 448); assert(cfg_decode(t, &d, &seq) && same(&e2, &d));
    /* a later version: more bytes after relay_control, read for the fields this firmware knows */
    memcpy(t, s, sizeof t); memset(t + 12 + 450, 0x5A, 40); reseal(t, 5, 450 + 40);
    assert(cfg_decode(t, &d, &seq) && same(&c, &d));
    memcpy(t, s, sizeof t); reseal(t, 9, CFG_SLOT_SIZE - 16);                     /* the longest that fits */
    assert(cfg_decode(t, &d, &seq) && same(&c, &d));
    /* one byte longer: its CRC would lie past the end of the slot */
    memcpy(t, s, sizeof t); t[6] = (uint8_t)(CFG_SLOT_SIZE - 15); t[7] = (uint8_t)((CFG_SLOT_SIZE - 15) >> 8);
    assert(!cfg_decode(t, &d, &seq));
    memcpy(t, s, sizeof t); reseal(t, 4, 449); assert(!cfg_decode(t, &d, &seq));  /* v4 without relay_control */
    memcpy(t, s, sizeof t); reseal(t, 5, 449); assert(!cfg_decode(t, &d, &seq));  /* later, but short */
    memcpy(t, s, sizeof t); reseal(t, 3, 448); assert(!cfg_decode(t, &d, &seq));  /* v3 without line */
    memcpy(t, s, sizeof t); reseal(t, 1, 448); assert(!cfg_decode(t, &d, &seq));  /* v1 with v2's length */
    memcpy(t, s, sizeof t); reseal(t, 2, 449); assert(!cfg_decode(t, &d, &seq));  /* v2 with v3's length */
    memcpy(t, s, sizeof t); reseal(t, 2, 215); assert(!cfg_decode(t, &d, &seq));  /* v2 with v1's length */
    memcpy(t, s, sizeof t); reseal(t, 0, 450); assert(!cfg_decode(t, &d, &seq));
    /* line is at offset 12 + 448: 2 is no port */
    memcpy(t, s, sizeof t); t[12 + 448] = 2; reseal(t, 4, 450); assert(!cfg_decode(t, &d, &seq));
    /* relay_control is the payload's last byte (offset 12 + 449): 2 is neither off nor on */
    memcpy(t, s, sizeof t); t[12 + 449] = 2; reseal(t, 4, 450); assert(!cfg_decode(t, &d, &seq));
}
```

Add a new test after `test_line()`:

```c
static void test_relay_control(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[80]; struct cap k;
    assert(c.relay_control == CFG_RELAY_OFF);
    assert(cfg_set(&c, "relay_control", "on", e, sizeof e) && c.relay_control == CFG_RELAY_ON);
    cfg_t before = c;
    assert(!cfg_set(&c, "relay_control", "ON", e, sizeof e) && !strcmp(e, "relay_control: off or on") && same(&c, &before));
    assert(!cfg_set(&c, "relay_control", "", e, sizeof e) && !cfg_set(&c, "relay_control", "1", e, sizeof e));
    assert(same(&c, &before));
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "rs485_turn_ms 0\nrelay_control on\n"));   /* right after the line settings */
    assert(cfg_set(&c, "relay_control", "off", e, sizeof e) && c.relay_control == CFG_RELAY_OFF);
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "relay_control off\n"));
    c.relay_control = 2; assert(!cfg_valid(&c));
}
```

and call it at the end of `main()`'s test list: `... test_mqtt_show(); test_line(); test_relay_control();`.

- [ ] **Step 2: Run to see it fail**

Run: `tests/host.sh 2>&1 | grep -A3 '^config'`
Expected: `config: BUILD FAILED` (`CFG_RELAY_ON` undeclared, no member `relay_control`).

- [ ] **Step 3: Implement**

In `src/app/config.h`:

Replace the `CFG_VERSION` define and its comment with:

```c
#define CFG_VERSION       4                /* written; versions 1 (project 1), 2 (project 2) and
                                              3 (the RS232 option) are read too, and any later
                                              version: from 3 on, fields are only ever appended,
                                              and existing ones keep their meaning and valid
                                              values */
```

After the `enum { CFG_LINE_RS485, CFG_LINE_RS232 };` line add:

```c
enum { CFG_RELAY_OFF, CFG_RELAY_ON };      /* relay_control */
```

After the `line` member of `cfg_t` add (the struct's last member):

```c
    uint8_t  relay_control;                 /* CFG_RELAY_OFF (default): the relay is never
                                               driven; CFG_RELAY_ON: switchable (page, MQTT,
                                               console), off at every start */
```

In the `cfg_defaults` comment, change `MQTT off, 1883, homeassistant, 5 s, unit 1 */` to
`MQTT off, 1883, homeassistant, 5 s, unit 1, relay_control off */`.

In the `cfg_decode` comment, change `version 1 (project 1), 2 (project 2), 3, or a later version
with at least version 3's fields` to `version 1 (project 1), 2 (project 2), 3 (the RS232
option), 4, or a later version with at least version 4's fields`.

In the named-settings comment, after `"poll_unit"` add `, "relay_control" (off on)`.

In `src/app/config.c`:

After `#define PAYLOAD_V3  (PAYLOAD_V2 + 1)` add `#define PAYLOAD_V4  (PAYLOAD_V3 + 1)`, and
replace the version 3 fit assert with:

```c
_Static_assert(PAYLOAD_V3 == 449, "the RS232 option's slots");
_Static_assert(HDR_LEN + PAYLOAD_V4 + 4 <= CFG_SLOT_SIZE, "a version 4 slot fits");
```

After `static const char *const lines[] = { "rs485", "rs232" };` add:

```c
static const char *const relays[] = { "off", "on" };
```

In `cfg_defaults`, after `c->poll_s = 5; c->poll_unit = 1;` add `c->relay_control = CFG_RELAY_OFF;`.

In `cfg_valid`, replace `if (!b || c->rs485_format > CFG_8N2 || c->line > CFG_LINE_RS232) return false;` with:

```c
    if (!b || c->rs485_format > CFG_8N2 || c->line > CFG_LINE_RS232 || c->relay_control > CFG_RELAY_ON) return false;
```

In `cfg_encode`, `put_u16(p, PAYLOAD_V3)` becomes `put_u16(p, PAYLOAD_V4)`; the line
`p = put_u16(p, c->poll_s); p = put_u8(p, c->poll_unit); p = put_u8(p, c->line);` becomes:

```c
    p = put_u16(p, c->poll_s); p = put_u8(p, c->poll_unit); p = put_u8(p, c->line);
    p = put_u8(p, c->relay_control);
```

and the CRC line becomes `put_u32(p, cfg_crc32(out, HDR_LEN + PAYLOAD_V4));`.

In `cfg_decode`, replace the version check (the `if (!((ver == 1 ...` statement) with:

```c
    if (!((ver == 1 && len == PAYLOAD_V1) || (ver == 2 && len == PAYLOAD_V2) ||
          (ver >= 3 && len >= (ver == 3 ? PAYLOAD_V3 : PAYLOAD_V4) &&
           HDR_LEN + (size_t)len + 4 <= CFG_SLOT_SIZE))) return false;
```

and after `if (ver >= 3) t.line = get_u8(&p);` add:

```c
    if (ver >= 4) t.relay_control = get_u8(&p);
```

In `set_into`, after the `"line"` branch add:

```c
    } else if (!strcmp(name, "relay_control")) {
        int i;
        for (i = 0; i < 2 && strcmp(value, relays[i]); i++) ;
        if (i == 2) return fail(err, errlen, "relay_control: off or on");
        t->relay_control = (uint8_t)i;
```

In `cfg_show`, after the `rs485_turn_ms` line add:

```c
    snprintf(b, sizeof b, "relay_control %s", c->relay_control < 2 ? relays[c->relay_control] : "?"); line(ctx, b);
```

- [ ] **Step 4: Run the tests**

Run: `tests/host.sh`
Expected: every line ends in `OK` or `ok` (`config: OK`, `safety: ok`).

- [ ] **Step 5: Builds, no new warnings**

Run: `touch src/app/config.c && ninja -C build 2>&1 | grep warning | grep -v 'is not implemented\|RWX'; touch src/app/config.c && ninja -C build-debug 2>&1 | grep warning | grep -v 'is not implemented\|RWX'`
Expected: no output.

- [ ] **Step 6: Commit**

```bash
git add src/app/config.h src/app/config.c tests/test_config.c
tools/privacy_grep.sh && git commit -m "config: the relay_control setting (off or on); settings version 4" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

---

### Task 2: the relay's rules (`relay.c`)

**Files:**
- Create: `src/app/relay.h`, `src/app/relay.c`, `tests/test_relay.c`
- Modify: `tests/host.sh`

**Interfaces:**
- Consumes: nothing.
- Produces (`relay.h`):

  ```c
  enum { RELAY_DONE, RELAY_IGNORED, RELAY_REFUSED };
  typedef struct { bool control, on; uint32_t switches, refused; } relay_t;
  void relay_control(relay_t *r, bool control);
  int  relay_set(relay_t *r, bool on);
  int  relay_command(relay_t *r, const uint8_t *payload, size_t n, bool retained);
  const char *relay_result_text(int result);
  ```

  A zeroed `relay_t` is control off, relay off (as at every start).

- [ ] **Step 1: Write the failing test**

Create `tests/test_relay.c`:

```c
/* tests/test_relay.c — the relay's rules: off and refusing at start, ON and OFF, what is
 * ignored, control off releasing it. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "relay.h"

static int cmd(relay_t *r, const char *s, bool retained) { return relay_command(r, (const uint8_t *)s, strlen(s), retained); }

static void test_start(void)
{
    relay_t r;
    memset(&r, 0, sizeof r);                          /* as main has it at every start */
    assert(!r.control && !r.on);
    assert(relay_set(&r, true) == RELAY_REFUSED && !r.on && r.refused == 1);
    assert(cmd(&r, "ON", false) == RELAY_REFUSED && !r.on && r.refused == 2);
    assert(cmd(&r, "ON", true) == RELAY_IGNORED && cmd(&r, "on", false) == RELAY_IGNORED && r.refused == 2);
    assert(r.switches == 0);
}

static void test_switch(void)
{
    relay_t r;
    memset(&r, 0, sizeof r);
    relay_control(&r, true);
    assert(r.control && !r.on);                       /* control on: still off until told */
    assert(cmd(&r, "ON", false) == RELAY_DONE && r.on && r.switches == 1);
    assert(cmd(&r, "ON", false) == RELAY_DONE && r.on && r.switches == 1);   /* no change: not counted */
    assert(cmd(&r, "OFF", false) == RELAY_DONE && !r.on && r.switches == 2);
    assert(relay_set(&r, true) == RELAY_DONE && r.on && r.switches == 3);
    assert(relay_set(&r, false) == RELAY_DONE && !r.on && r.switches == 4 && r.refused == 0);
}

static void test_ignored(void)
{
    relay_t r;
    memset(&r, 0, sizeof r);
    relay_control(&r, true);
    relay_set(&r, true);
    static const char *const odd[] = {"on", "On", "off", "ON ", " ON", "OFF\n", "1", "0", "true", "", "OF", "OFFF", "TOGGLE"};
    for (size_t i = 0; i < sizeof odd / sizeof odd[0]; i++) assert(cmd(&r, odd[i], false) == RELAY_IGNORED && r.on);
    assert(cmd(&r, "OFF", true) == RELAY_IGNORED && r.on);        /* retained: a stored command */
    assert(relay_command(&r, NULL, 0, false) == RELAY_IGNORED && r.on);
    assert(r.switches == 1 && r.refused == 0);                    /* ignored: nothing counted */
}

static void test_control_off(void)
{
    relay_t r;
    memset(&r, 0, sizeof r);
    relay_control(&r, true);
    relay_set(&r, true);
    relay_control(&r, false);
    assert(!r.control && !r.on);                      /* released */
    assert(cmd(&r, "ON", false) == RELAY_REFUSED && !r.on);
    relay_control(&r, true);
    assert(r.control && !r.on);                       /* on again: still released */
}

static void test_text(void)
{
    assert(!strcmp(relay_result_text(RELAY_DONE), "done") && !strcmp(relay_result_text(RELAY_IGNORED), "ignored"));
    assert(!strcmp(relay_result_text(RELAY_REFUSED), "refused") && !strcmp(relay_result_text(7), "?"));
}

int main(void)
{
    test_start(); test_switch(); test_ignored(); test_control_off(); test_text();
    puts("OK");
    return 0;
}
```

In `tests/host.sh`, after the `t blink ...` line add:

```sh
t relay  -Isrc/app tests/test_relay.c src/app/relay.c
```

- [ ] **Step 2: Run to see it fail**

Run: `tests/host.sh 2>&1 | grep -A3 '^relay'`
Expected: `relay: BUILD FAILED` (`relay.h` not found).

- [ ] **Step 3: Implement**

Create `src/app/relay.h`:

```c
/* relay.h — the CMM's relay (PC0) as a switch: the rules, not the pin. With control off (the
 * relay_control setting) the relay is never on and every command is refused. With it on, the
 * page and the console set it, and MQTT sends exactly "ON" or "OFF", never a retained one (a
 * stored message would switch it on after every reconnect). main drives the pin from `on`
 * after each call; it alone does (tests/host.sh). A zeroed relay_t is control off and the relay
 * off: as at every start, the state is never saved. Pure C; tests/test_relay.c. */
#ifndef RELAY_H
#define RELAY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { RELAY_DONE, RELAY_IGNORED, RELAY_REFUSED };
typedef struct {
    bool     control, on;
    uint32_t switches;                   /* real changes of `on` */
    uint32_t refused;                    /* commands while control was off */
} relay_t;

/* The setting into effect; off also releases the relay. */
void relay_control(relay_t *r, bool control);
/* The page and the console: REFUSED while control is off, else DONE. */
int  relay_set(relay_t *r, bool on);
/* An MQTT command: retained, or anything but exactly "ON" or "OFF": IGNORED (nothing counted);
 * control off: REFUSED; else as relay_set. */
int  relay_command(relay_t *r, const uint8_t *payload, size_t n, bool retained);
const char *relay_result_text(int result);   /* "done", "ignored", "refused" */

#endif
```

Create `src/app/relay.c`:

```c
/* relay.c — see relay.h. Pure C; tests/test_relay.c. */
#include "relay.h"
#include <string.h>

void relay_control(relay_t *r, bool control)
{
    r->control = control;
    if (!control) r->on = false;
}

int relay_set(relay_t *r, bool on)
{
    if (!r->control) { r->refused++; return RELAY_REFUSED; }
    if (r->on != on) r->switches++;
    r->on = on;
    return RELAY_DONE;
}

int relay_command(relay_t *r, const uint8_t *payload, size_t n, bool retained)
{
    bool on = n == 2 && !memcmp(payload, "ON", 2), off = n == 3 && !memcmp(payload, "OFF", 3);
    if (retained || (!on && !off)) return RELAY_IGNORED;
    return relay_set(r, on);
}

const char *relay_result_text(int result)
{
    return result == RELAY_DONE ? "done" : result == RELAY_IGNORED ? "ignored" : result == RELAY_REFUSED ? "refused" : "?";
}
```

- [ ] **Step 4: Run the tests**

Run: `tests/host.sh`
Expected: `relay: OK`, every line ends in `OK` or `ok`.

- [ ] **Step 5: Builds, no new warnings**

`relay.c` is in `src/app`, so the firmware builds it (CMake globs `src/app/*.c`; re-run cmake
if ninja doesn't see the new file: `cmake -B build` and `cmake -B build-debug`).
Run: `touch src/app/relay.c && ninja -C build 2>&1 | grep warning | grep -v 'is not implemented\|RWX'; touch src/app/relay.c && ninja -C build-debug 2>&1 | grep warning | grep -v 'is not implemented\|RWX'`
Expected: no output.

- [ ] **Step 6: Commit**

```bash
git add src/app/relay.h src/app/relay.c tests/test_relay.c tests/host.sh
tools/privacy_grep.sh && git commit -m "relay: the rules for switching the relay (control, ON/OFF, retained ignored)" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

---

### Task 3: MQTT: the command topic

**Files:**
- Modify: `src/app/mqtt.h`, `src/app/mqtt.c`
- Test: `tests/test_mqtt.c`
- Modify (the new argument only): `tests/test_ha.c`, `tests/e2e_mqtt.c`, `src/app/main.c`

**Interfaces:**
- Consumes: nothing new.
- Produces:
  - `mqtt_configure(m, host, port, user, pass, id, will, sub, cmd, now)`: `cmd` (new, before
    `now`) is the command topic, `""` for none. A change reconnects, like the other arguments.
  - `#define MQTT_CMD_MAX 8`
  - `bool mqtt_take_command(mqtt_t *m, uint8_t out[MQTT_CMD_MAX], size_t *n, bool *retained);`

- [ ] **Step 1: Write the failing tests**

In `tests/test_mqtt.c`:

After `#define SUB  "homeassistant/status"` add:

```c
#define CMD  "cmm366a/cmm366a_abcdef/relay/set"
static const char *cmd = "";           /* fresh()'s command topic */
```

First, every `mqtt_configure(...)` call in the file gains `""` before `now`:
`sed -i '' 's/WILL, SUB, now);/WILL, SUB, "", now);/' tests/test_mqtt.c` (then check with
`grep -n 'mqtt_configure' tests/test_mqtt.c`: every call has 10 arguments).

Then, in `fresh()` only, that `""` becomes `cmd`:

```c
    mqtt_configure(&m, "broker.example", 1883, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, cmd, now);
```

After `connack()` add a helper:

```c
/* A PUBLISH from the broker, QoS 0, retain as given. */
static void pub(const char *topic, const char *payload, bool retain)
{
    uint8_t b[300];
    size_t tl = strlen(topic), pl = strlen(payload), k = 0;
    assert(2 + tl + pl < 128);
    b[k++] = (uint8_t)(0x30 | (retain ? 1 : 0)); b[k++] = (uint8_t)(2 + tl + pl);
    b[k++] = 0; b[k++] = (uint8_t)tl;
    memcpy(b + k, topic, tl); k += tl;
    memcpy(b + k, payload, pl); k += pl;
    feed(b, k);
}
```

Add a test before `main()`:

```c
static void test_command(void)
{
    uint8_t c[MQTT_CMD_MAX]; size_t n = 99; bool ret = true;
    /* without a command topic: one subscription; a PUBLISH on that topic is read past */
    connected();
    pub(CMD, "ON", false);
    assert(!mqtt_take_command(&m, c, &n, &ret));
    /* with one: a second SUBSCRIBE (packet id 2, QoS 0) after Home Assistant's */
    cmd = CMD;
    fresh(); run(1, true); mqtt_opened(&m, now); run(1, true); F.outn = 0;
    connack(0); run(1, true); parse_out();
    assert(P.n == 3 && is_pub(0, WILL, "online", true));
    assert(P.first[1] == 0x82 && P.body[1][1] == 1 && !memcmp(P.body[1] + 4, SUB, strlen(SUB)));
    assert(P.first[2] == 0x82 && P.body[2][0] == 0 && P.body[2][1] == 2 && P.len[2] == 2 + 2 + strlen(CMD) + 1);
    assert(!memcmp(P.body[2] + 4, CMD, strlen(CMD)) && P.body[2][4 + strlen(CMD)] == 0);
    /* a live command: taken once, with its payload and retain flag */
    pub(CMD, "ON", false);
    assert(mqtt_take_command(&m, c, &n, &ret) && n == 2 && !memcmp(c, "ON", 2) && !ret);
    assert(!mqtt_take_command(&m, c, &n, &ret));
    /* a stored one (the broker sets RETAIN on what it held): the flag says so */
    pub(CMD, "OFF", true);
    assert(mqtt_take_command(&m, c, &n, &ret) && n == 3 && !memcmp(c, "OFF", 3) && ret);
    /* two before main takes them: the newer wins */
    pub(CMD, "ON", false); pub(CMD, "OFF", false);
    assert(mqtt_take_command(&m, c, &n, &ret) && n == 3 && !memcmp(c, "OFF", 3) && !ret);
    assert(!mqtt_take_command(&m, c, &n, &ret));
    /* longer than MQTT_CMD_MAX, another topic, a longer topic: read past */
    pub(CMD, "123456789", false); pub("cmm366a/other/relay/set", "ON", false); pub(CMD "x", "ON", false);
    assert(!mqtt_take_command(&m, c, &n, &ret));
    /* MQTT_CMD_MAX bytes fit; an empty payload is a command too (relay ignores it) */
    pub(CMD, "12345678", false);
    assert(mqtt_take_command(&m, c, &n, &ret) && n == 8 && !memcmp(c, "12345678", 8));
    pub(CMD, "", false);
    assert(mqtt_take_command(&m, c, &n, &ret) && n == 0);
    /* Home Assistant's online still works alongside */
    pub(SUB, "online", false);
    assert(mqtt_take_ha_online(&m) && !mqtt_take_command(&m, c, &n, &ret));
    assert(m.state == MQTT_UP);
    /* the command topic is a setting: a change says offline and leaves, to reconnect */
    F.outn = 0;
    mqtt_configure(&m, "broker.example", 1883, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, "", now);
    run(1, true); parse_out();
    assert(P.n == 2 && is_pub(0, WILL, "offline", true) && P.first[1] == 0xE0);
    cmd = "";
}
```

and add `test_command();` to `main()` after `test_ha_online();`.

In `tests/test_ha.c`, the one `mqtt_configure` call gains `""` before `now`:
`..., "homeassistant/status", "", now);`.

In `tests/e2e_mqtt.c`, both `mqtt_configure` calls gain `""` before their last argument:
`..., will, "homeassistant/status", "", ms());` and `..., will, "homeassistant/status", "", now);`.

- [ ] **Step 2: Run to see it fail**

Run: `tests/host.sh 2>&1 | grep -A3 '^mqtt:\|^ha:'`
Expected: `mqtt: BUILD FAILED` and `ha: BUILD FAILED` (too many arguments to `mqtt_configure`,
`mqtt_take_command` undeclared).

- [ ] **Step 3: Implement**

In `src/app/mqtt.h`:

Replace the file's opening comment with:

```c
/* mqtt.h — the MQTT 3.1.1 session over one TCP connection: connect with a login and a last will
 * (`offline`, retained), announce `online`, subscribe to Home Assistant's status topic (and to
 * a command topic, while one is set), publish at QoS 0, ping every 30 s, reconnect with
 * backoff, and say `offline` and DISCONNECT before leaving. Incoming PUBLISH is read only on the
 * subscribed topics: Home Assistant's `online`, and each command (its payload and RETAIN flag,
 * for main to judge); nothing else that arrives is acted on. Pure C: the connection goes
 * through mqtt_io_t, time comes in as now. */
```

After `#define MQTT_ID_MAX          24` add:

```c
#define MQTT_CMD_MAX         8        /* the longest command payload kept; longer ones are read past */
```

In `mqtt_t`, the line `char     id[MQTT_ID_MAX], will[MQTT_TOPIC_MAX], sub[MQTT_TOPIC_MAX];` becomes:

```c
    char     id[MQTT_ID_MAX], will[MQTT_TOPIC_MAX], sub[MQTT_TOPIC_MAX], cmd[MQTT_TOPIC_MAX];
```

and the line `bool     ev_connected, ev_ha_online;` becomes:

```c
    bool     ev_connected, ev_ha_online, ev_cmd;
    bool     cmd_retained;                 /* the last command: RETAIN set (a stored message) */
    uint8_t  cmd_n, cmd_buf[MQTT_CMD_MAX]; /* ... and its payload */
```

Replace the `mqtt_configure` declaration and its comment with:

```c
/* The settings: host "" turns MQTT off. id is the client id; will is the status topic (the
 * last will and `online`); sub is Home Assistant's status topic; cmd is the command topic, ""
 * for none. Unchanged settings: nothing happens. Changed while connected: `offline` and
 * DISCONNECT, then a fresh connect. */
void mqtt_configure(mqtt_t *m, const char *host, uint16_t port, const char *user, const char *pass,
                    const char *id, const char *will, const char *sub, const char *cmd, uint32_t now);
```

After the `mqtt_take_ha_online` declaration add:

```c
/* True once per command that arrived on the command topic: its payload (at most MQTT_CMD_MAX
 * bytes, *n of them) and whether it came with RETAIN set (a stored message, sent because we
 * subscribed). A newer command replaces one not yet taken. */
bool     mqtt_take_command(mqtt_t *m, uint8_t out[MQTT_CMD_MAX], size_t *n, bool *retained);
```

In `src/app/mqtt.c`:

In `up()`, after `if (n) append(m, b, n);` add:

```c
    if (m->cmd[0] && (n = mqtt_subscribe(b, sizeof b, 2, m->cmd)) != 0) append(m, b, n);
```

and change its comment to `/* Connected: `online` (retained) on our status topic, and the subscriptions. */`.

In `mqtt_configure`: the signature gains `const char *cmd` before `uint32_t now` (as in the
header); the unchanged check's last clause `!strcmp(sub, m->sub)) return;` becomes
`!strcmp(sub, m->sub) && !strcmp(cmd, m->cmd)) return;`; and after
`snprintf(m->sub, sizeof m->sub, "%s", sub);` add
`snprintf(m->cmd, sizeof m->cmd, "%s", cmd);`.

In `on_packet`, replace the `case MQTT_PUBLISH:` block with:

```c
    case MQTT_PUBLISH: {
        if (n < 2) { m->fail_why = MQTT_WHY_PROTOCOL; return; }
        size_t tl = (size_t)b[0] << 8 | b[1], off = 2 + tl + ((first >> 1 & 3) ? 2 : 0);
        if (off > n) { m->fail_why = MQTT_WHY_PROTOCOL; return; }
        if (m->state != MQTT_UP) return;
        if (tl == strlen(m->sub) && !memcmp(b + 2, m->sub, tl) && n - off == 6 && !memcmp(b + off, "online", 6))
            m->ev_ha_online = true;
        else if (m->cmd[0] && tl == strlen(m->cmd) && !memcmp(b + 2, m->cmd, tl) && n - off <= MQTT_CMD_MAX) {
            memcpy(m->cmd_buf, b + off, n - off);
            m->cmd_n = (uint8_t)(n - off);
            m->cmd_retained = first & 1;
            m->ev_cmd = true;
        }
        return;                                          /* QoS 0 only (subscribed at 0): no PUBACK */
    }
```

After `mqtt_take_ha_online` add:

```c
bool mqtt_take_command(mqtt_t *m, uint8_t out[MQTT_CMD_MAX], size_t *n, bool *retained)
{
    if (!m->ev_cmd) return false;
    m->ev_cmd = false;
    memcpy(out, m->cmd_buf, m->cmd_n);
    *n = m->cmd_n;
    *retained = m->cmd_retained;
    return true;
}
```

In `src/app/main.c`, `mqtt_apply`'s call gains `""` before `board_ms()` (Task 5 sets the real
topic):

```c
    mqtt_configure(&mq, cfg.mqtt_host, cfg.mqtt_port, cfg.mqtt_user, cfg.mqtt_pass, node, will, sub, "", board_ms());
```

- [ ] **Step 4: Run the tests**

Run: `tests/host.sh`
Expected: `mqtt: OK`, `ha: ...; OK`, every line ends in `OK` or `ok`.
Run: `cc -fsyntax-only -Wall -Wextra -Isrc/lib -Isrc/app tests/e2e_mqtt.c`
Expected: no output.

- [ ] **Step 5: Builds, no new warnings**

Run: `touch src/app/mqtt.c src/app/main.c && ninja -C build 2>&1 | grep warning | grep -v 'is not implemented\|RWX'; touch src/app/mqtt.c src/app/main.c && ninja -C build-debug 2>&1 | grep warning | grep -v 'is not implemented\|RWX'`
Expected: no output.

- [ ] **Step 6: Commit**

```bash
git add src/app/mqtt.h src/app/mqtt.c tests/test_mqtt.c tests/test_ha.c tests/e2e_mqtt.c src/app/main.c
tools/privacy_grep.sh && git commit -m "mqtt: a command topic (subscribed while set); commands handed over with their RETAIN flag" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

---

### Task 4: Home Assistant: the "CMM relay" switch

**Files:**
- Modify: `src/app/ha.h`, `src/app/ha.c`
- Test: `tests/test_ha.c`, `tests/host.sh` (the `ha` line links `relay.c`)
- Modify (callers): `src/app/main.c`, `src/app/web.c`, `tests/e2e_mqtt.c`

**Interfaces:**
- Consumes: `relay_t` (Task 2: `control`, `on`), `mqtt_configure`'s `cmd` argument (Task 3).
- Produces:
  - `HA_ENTITIES` = `HSC_COUNT + 2`; `HA_LINK` (= `HSC_COUNT`), `HA_RELAY` (= `HSC_COUNT + 1`).
  - `void ha_tick(ha_t *h, mqtt_t *m, const poll_t *p, const relay_t *r, uint32_t now);`
  - `void ha_progress(const ha_t *h, unsigned *sent, unsigned *total);` (total 111 while the
    relay's control is off, 112 while on).
  - `main.c` has `static relay_t rl;` (zeroed: control off) passed to `ha_tick`.

- [ ] **Step 1: Write the failing tests**

In `tests/host.sh`, the `t ha` line gains `src/app/relay.c` at its end.

In `tests/test_ha.c`:

In `test_topics()`, after the `controller_link` assert add:

```c
    assert(ha_config_topic(&h, HA_RELAY, t, sizeof t) && !strcmp(t, "homeassistant/switch/cmm366a_509959/relay/config"));
```

In `test_configs()`: the `snprintf(u, ...)` line becomes:

```c
        snprintf(u, sizeof u, "\"uniq_id\":\"cmm366a_509959_%s\"",
                 i < HSC_COUNT ? hsc_entities[i].key : i == HA_LINK ? "controller_link" : "relay");
```

`if (i == HSC_COUNT) continue;` becomes `if (i >= HSC_COUNT) continue;`, and after the
`c[HSC_COUNT]` exact-string assert add:

```c
    assert(!strcmp(c[HA_RELAY],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"CMM relay\",\"uniq_id\":\"cmm366a_509959_relay\","
        "\"cmd_t\":\"~/relay/set\",\"stat_t\":\"~/relay\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"avty_t\":\"~/status\","
        "\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
```

The line `static mqtt_t m; static ha_t h; static poll_t p; static uint32_t now = 0xFFFFFF00u;` becomes:

```c
static mqtt_t m; static ha_t h; static poll_t p; static relay_t rl; static uint32_t now = 0xFFFFFF00u;
```

In `tick()`, `ha_tick(&h, &m, &p, now);` becomes `ha_tick(&h, &m, &p, &rl, now);`.

In `test_flow()`, the comment `/* online, then 111 configs (retained), ...` becomes
`/* online, then every config (retained; the relay's empty: control off), nothing else yet: the controller isn't known */`,
and the config loop becomes:

```c
    for (int i = 0; i < HA_ENTITIES; i++) {
        char t[MQTT_TOPIC_MAX];
        ha_config_topic(&h, i, t, sizeof t);
        assert(!strcmp(Q.topic[1 + i], t) && Q.retain[1 + i]);
        if (i == HA_RELAY) assert(Q.payload[1 + i][0] == 0);     /* removes the switch, if ever announced */
        else assert(json_ok(Q.payload[1 + i], strlen(Q.payload[1 + i])));
    }
    assert(h.next == HA_ENTITIES);
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HA_ENTITIES - 1 && total == HA_ENTITIES - 1);  /* 111: no switch */
```

(replacing the old loop and its `assert(h.next == HA_ENTITIES);`).

Add a test after `test_flow()`:

```c
static void test_relay_flow(void)
{
    memset(&rl, 0, sizeof rl);
    relay_control(&rl, true);
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", "cmm366a/cmm366a_509959/relay/set", now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    memset(&p, 0, sizeof p);
    p.on = true;
    outn = 0;
    connect();
    tick(400);
    collect();
    /* online, every config with the switch's, then the relay's state; the controller isn't known */
    assert(Q.n == 1 + HA_ENTITIES + 1);
    char t[MQTT_TOPIC_MAX];
    ha_config_topic(&h, HA_RELAY, t, sizeof t);
    assert(!strcmp(Q.topic[1 + HA_RELAY], t) && Q.retain[1 + HA_RELAY] && strstr(Q.payload[1 + HA_RELAY], "\"name\":\"CMM relay\""));
    assert(!strcmp(Q.topic[1 + HA_ENTITIES], "cmm366a/cmm366a_509959/relay") && !strcmp(Q.payload[1 + HA_ENTITIES], "OFF"));
    assert(Q.retain[1 + HA_ENTITIES]);
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HA_ENTITIES && total == HA_ENTITIES);         /* 112 */
    /* a change: at once; none: nothing */
    relay_set(&rl, true);
    tick(3); collect();
    assert(Q.n == 1 && !strcmp(Q.payload[0], "ON") && Q.retain[0]);
    tick(1000); collect(); assert(Q.n == 0);
    /* Home Assistant restarts: every config, then the state again */
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 1 && !strcmp(Q.payload[HA_ENTITIES], "ON"));
    /* the controller comes online: its link and state; the relay's isn't sent again */
    p.have = true; p.online = true; p.snap.regs[0] = 231;
    tick(5); collect();
    assert(Q.n == 2 && !strcmp(Q.payload[0], "online") && !strncmp(Q.payload[1], "{\"gen_voltage_a\":231,", 21));
    /* control off (main reconnects MQTT then; here only ha sees it): no relay state any more */
    relay_control(&rl, false);
    tick(1000); collect(); assert(Q.n == 0);
    ha_progress(&h, &sent, &total);
    assert(sent == HA_ENTITIES - 1 && total == HA_ENTITIES - 1);
}
```

and call it in `main()` after `test_flow();`.

- [ ] **Step 2: Run to see it fail**

Run: `tests/host.sh 2>&1 | grep -A3 '^ha'`
Expected: `ha: BUILD FAILED` (`HA_RELAY` undeclared, `ha_tick` arguments, `ha_progress`).

- [ ] **Step 3: Implement**

In `src/app/ha.h`:

Replace the file's opening comment with:

```c
/* ha.h — Home Assistant over MQTT: the node id, the topics, one retained discovery config per
 * entity (from the hsc941 table) plus "Controller link" and the "CMM relay" switch, and what to
 * publish when: every config after each connect and each `online` from Home Assistant, then the
 * relay's state (while its control is on), the controller link, then the state (on change, and
 * at least every 60 s). One message per call. Pure C. */
```

After `#include "poll.h"` add `#include "relay.h"`. Replace the `HA_ENTITIES` define with:

```c
#define HA_ENTITIES    (HSC_COUNT + 2)   /* the hsc941 table's, "Controller link" and "CMM relay" */
#define HA_LINK        HSC_COUNT         /* "Controller link" */
#define HA_RELAY       (HSC_COUNT + 1)   /* "CMM relay": its config while relay_control is on, an
                                            empty one (which removes it) while off */
```

In `ha_t`, after `bool     link_sent, link_online;     /* what was last sent for it */` add:

```c
    bool     relay_due;                  /* send the relay's state (after a connect) */
    bool     relay_sent, relay_sent_on;  /* what was last sent for it */
    bool     relay_control;              /* as ha_tick last saw it: the switch is announced */
```

Change the `ha_config_topic` comment to
`/* "<prefix>/sensor|binary_sensor|switch/<node>/<key>/config"; i in 0..HA_ENTITIES-1. */`.

Replace the `ha_tick` declaration and its comment with:

```c
/* Call every pass: publishes at most one message through m. r: the relay (its state goes out
 * while its control is on). */
void   ha_tick(ha_t *h, mqtt_t *m, const poll_t *p, const relay_t *r, uint32_t now);
/* Discovery's progress, for display: configs sent and the entities Home Assistant gets (111,
 * or 112 with the relay's switch). */
void   ha_progress(const ha_t *h, unsigned *sent, unsigned *total);
```

In `src/app/ha.c`:

Replace `ha_config_topic` with:

```c
size_t ha_config_topic(const ha_t *h, int i, char *out, size_t cap)
{
    if (i < 0 || i >= HA_ENTITIES) return 0;
    const char *kind, *key;
    if (i == HA_RELAY) { kind = "switch"; key = "relay"; }
    else if (i == HA_LINK) { kind = "binary_sensor"; key = "controller_link"; }
    else { kind = hsc_entities[i].type == HSC_COIL ? "binary_sensor" : "sensor"; key = hsc_entities[i].key; }
    size_t at = 0;
    return add(out, cap, &at, "%s/%s/%s/%s/config", h->prefix, kind, h->node, key) ? at : 0;
}
```

In `ha_config`, replace `if (i == HSC_COUNT) {                  /* Controller link: available while the CMM is */`
with:

```c
    if (i == HA_RELAY) {                   /* CMM relay: a switch, available while the CMM is */
        ok = add(out, cap, &at, "{\"~\":\"%s\",\"name\":\"CMM relay\",\"uniq_id\":\"%s_relay\",\"cmd_t\":\"~/relay/set\","
                 "\"stat_t\":\"~/relay\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"avty_t\":\"~/status\",", h->base, h->node);
    } else if (i == HA_LINK) {             /* Controller link: available while the CMM is */
```

Replace `ha_tick` with:

```c
void ha_tick(ha_t *h, mqtt_t *m, const poll_t *p, const relay_t *r, uint32_t now)
{
    bool connected = mqtt_take_connected(m), ha_online = mqtt_take_ha_online(m);   /* take both */
    h->relay_control = r->control;
    if (connected || ha_online) {          /* (re)send everything */
        h->next = 0;
        h->link_due = true;
        h->state_due = true;
        h->relay_due = true;
    }
    if (!mqtt_ready(m)) return;
    char topic[MQTT_TOPIC_MAX];
    size_t cap;
    uint8_t *b;
    if (h->next < HA_ENTITIES) {           /* discovery, one config a call */
        if (ha_config_topic(h, h->next, topic, sizeof topic)) {
            if (h->next == HA_RELAY && !r->control) mqtt_publish(m, topic, "", 0, true);   /* removes the switch */
            else if ((b = mqtt_payload_begin(m, topic, &cap))) {
                size_t n = ha_config(h, h->next, (char *)b, cap);
                if (n) mqtt_payload_end(m, topic, n, true);
            }
        }
        h->next++;
        return;
    }
    if (r->control && (h->relay_due || !h->relay_sent || r->on != h->relay_sent_on)) {   /* before the controller's */
        const char *v = r->on ? "ON" : "OFF";
        if (ha_topic(h, "relay", topic, sizeof topic) && mqtt_publish(m, topic, v, strlen(v), true)) {
            h->relay_sent_on = r->on;
            h->relay_sent = true;
            h->relay_due = false;
        }
        return;
    }
    bool known = p->on && (p->online || p->fails >= POLL_OFFLINE_AFTER);    /* ruling 2 */
```

(the rest of the old `ha_tick`, from `if (known && (h->link_due ...` to its end, stays as it
is.)

After `ha_tick` add:

```c
void ha_progress(const ha_t *h, unsigned *sent, unsigned *total)
{
    *total = h->relay_control ? HA_ENTITIES : HA_ENTITIES - 1;
    *sent = h->next < *total ? h->next : *total;
}
```

In `src/app/main.c`:

After `static char node[HA_NODE_MAX];        /* cmm366a_xxxxxx, from the chip's unique ID */` add:

```c
static relay_t rl;                    /* the relay's rules (relay.c): control off, off, at start */
```

In the main loop, `ha_tick(&ha, &mq, &pl, board_ms());  /* at most one message, sent by mqtt_poll */`
becomes `ha_tick(&ha, &mq, &pl, &rl, board_ms());  /* at most one message, sent by mqtt_poll */`.

In `mqtt_line()`, replace the `else if (s.state == MQTT_UP) snprintf(...);` statement (two
lines) with:

```c
    else if (s.state == MQTT_UP) {
        unsigned sent, total;
        ha_progress(&ha, &sent, &total);
        snprintf(what, sizeof what, "connected, discovery %u/%u", sent, total);
    }
```

In `src/app/web.c`, in `mqtt_json()`, before the `at = put(out, cap, at, ",\"published\":...`
statement add:

```c
    unsigned sent, total;
    ha_progress(w_ha, &sent, &total);
```

and in that statement replace the arguments
`up ? (w_ha->next < HA_ENTITIES ? w_ha->next : HA_ENTITIES) : 0, HA_ENTITIES,` with
`up ? sent : 0, total,`.

In `tests/e2e_mqtt.c`: after `static ha_t h;` add `static relay_t rl;`, and
`ha_tick(&h, &m, &p, now);` becomes `ha_tick(&h, &m, &p, &rl, now);`.

- [ ] **Step 4: Run the tests**

Run: `tests/host.sh`
Expected: `ha: longest config ... bytes; OK`, every line ends in `OK` or `ok`.
Run: `cc -fsyntax-only -Wall -Wextra -Isrc/lib -Isrc/app tests/e2e_mqtt.c`
Expected: no output.

- [ ] **Step 5: Builds, no new warnings**

Run: `touch src/app/ha.c src/app/main.c src/app/web.c && ninja -C build 2>&1 | grep warning | grep -v 'is not implemented\|RWX'; touch src/app/ha.c src/app/main.c src/app/web.c && ninja -C build-debug 2>&1 | grep warning | grep -v 'is not implemented\|RWX'`
Expected: no output.

- [ ] **Step 6: Commit**

```bash
git add src/app/ha.h src/app/ha.c tests/test_ha.c tests/host.sh src/app/main.c src/app/web.c tests/e2e_mqtt.c
tools/privacy_grep.sh && git commit -m "ha: the CMM relay switch (config, state; removed while control is off)" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

---

### Task 5: the pin, `main`'s wiring, the console, the safety rule

**Files:**
- Modify: `src/hw/board.h`, `src/hw/board.c`, `src/app/main.c`, `tests/host.sh`

**Interfaces:**
- Consumes: `relay_t`, `relay_control`, `relay_set`, `relay_command`, `RELAY_DONE` (Task 2);
  `cfg.relay_control`, `CFG_RELAY_ON` (Task 1); `mqtt_take_command`, `MQTT_CMD_MAX`,
  `mqtt_configure`'s `cmd` (Task 3); `ha_topic` (existing), `rl` in `main.c` (Task 4).
- Produces:
  - `void board_relay_enable(bool on);` and `void board_relay(bool on);` (`board.h`).
  - In `main.c`: `static int relay_switch(bool on);` (returns `RELAY_DONE` or
    `RELAY_REFUSED`), used by the console here and by the page in Task 6.
  - Console: `relay on|off`; `status` line `relay: on (control on)`, `relay: off (control on)`
    or `relay: not in use (control off)`.

- [ ] **Step 1: The safety rule first (it must still pass, then bite)**

In `tests/host.sh`, replace the safety block's comment, the `if` and its messages (from
`# Safety (the spec)` to the closing `fi`) with:

```sh
# Safety (the spec): the CMM's own Modbus requests are poll's two reads. Only gateway.c calls
# modbus_local, once; only main.c calls gateway_local, once (passing poll's requests). Only
# gateway.c sends on the controller's line (uart.c defines line_write; uart.h declares it).
# Only main.c drives the relay (board.c defines board_relay and board_relay_enable; board.h
# declares them). Comments must not use any of these names followed by "(".
own=$(grep -rn 'modbus_local(' src/app src/hw | grep -v '^src/app/gateway\.c:')
k=$(grep -c 'modbus_local(' src/app/gateway.c)
via=$(grep -rn 'gateway_local(' src/app src/hw | grep -v -e '^src/app/gateway\.[ch]:' -e '^src/app/main\.c:')
m=$(grep -c 'gateway_local(' src/app/main.c)
lw=$(grep -rn 'line_write(' src/app src/hw | grep -v -e '^src/app/gateway\.c:' -e '^src/hw/uart\.[ch]:')
rel=$(grep -rnE 'board_relay(_enable)?\(' src/app src/hw | grep -v -e '^src/app/main\.c:' -e '^src/hw/board\.[ch]:')
if [ -n "$own$via$lw$rel" ] || [ "$k" -ne 1 ] || [ "$m" -ne 1 ]; then
  echo "safety: FAILED (modbus_local outside gateway.c, gateway_local outside main.c, line_write outside gateway.c,"
  echo "  or the relay driven outside main.c)"
  echo "$own$via$lw$rel"; fail=1
else echo "safety: ok"; fi
```

Run: `tests/host.sh | tail -1`
Expected: `safety: ok`.

Prove it bites, then undo:
`printf 'void x(void);\nvoid x(void) { board_relay(true); }\n' >> src/app/relay.c && tests/host.sh | grep -A2 '^safety'; git checkout src/app/relay.c`
Expected: `safety: FAILED (...)` and the line `src/app/relay.c:...: board_relay(true);`; then
`git status --short src/app/relay.c` prints nothing.

- [ ] **Step 2: The board's relay functions**

In `src/hw/board.h`, the opening comment's last sentence
` * Never driven here: PC0 (the relay) stays an input. PC8 (USB host 5 V, low = on) is driven
 * high, off. */` becomes:

```c
 * PC0 (the relay, active high, held low by a pull-down) is an input from reset until main
 * enables it, only while relay_control is on. PC8 (USB host 5 V, low = on) is driven high, off. */
```

After `void board_rs485_transmit(bool on);       /* PB12: low = transmit (used by uart.c) */` add:

```c
/* PC0, the relay. Only main.c calls these (tests/host.sh checks). */
void board_relay_enable(bool on);         /* true: PC0 an output, low (off); false: low, then an input */
void board_relay(bool on);                /* drives PC0 while enabled; does nothing otherwise */
```

In `src/hw/board.c`, after `void board_rs485_transmit(bool on) { pin_write(1, 12, !on); }` add:

```c
static bool relay_enabled;               /* PC0 is an output (relay_control on) */
void board_relay_enable(bool on) {
    if (on) { pin_out(2, 0, 0); relay_enabled = true; return; }
    relay_enabled = false;
    pin_write(2, 0, 0);                  /* released first */
    GPIOC->MODER &= ~(3u << (2 * 0));    /* then an input: the pull-down holds it off */
}
void board_relay(bool on) {
    if (relay_enabled) pin_write(2, 0, on);
}
```

- [ ] **Step 3: `main.c`: the setting, the commands, the console**

Add `#include "relay.h"` after `#include "ha.h"`.

Before the comment `/* MQTT and polling from the settings. ...` add:

```c
/* The relay (PC0). relay.c holds the rules; these three are the only code that drives the pin
 * (tests/host.sh checks). With relay_control off, PC0 stays an input, as in every build before
 * relay_control existed. */
static void relay_follow(void) {      /* the setting into effect (at start and on each change) */
    bool want = cfg.relay_control == CFG_RELAY_ON;
    if (want == rl.control) return;
    relay_control(&rl, want);         /* off also releases */
    board_relay_enable(want);         /* on: an output, low; off: low, then an input */
}
static int relay_switch(bool on) {    /* the page and the console: RELAY_DONE or RELAY_REFUSED */
    int r = relay_set(&rl, on);
    board_relay(rl.on);
    return r;
}
static void relay_mqtt(void) {        /* a command from the broker, if one came */
    uint8_t p[MQTT_CMD_MAX];
    size_t n;
    bool retained;
    if (!mqtt_take_command(&mq, p, &n, &retained)) return;
    relay_command(&rl, p, n, retained);
    board_relay(rl.on);
}
```

In `mqtt_apply()`: its comment's second sentence becomes `A new prefix or a relay_control
change starts discovery afresh (mqtt reconnects, as its subscriptions changed).`; the line
`char will[MQTT_TOPIC_MAX], sub[MQTT_TOPIC_MAX];` becomes
`char will[MQTT_TOPIC_MAX], sub[MQTT_TOPIC_MAX], cmd[MQTT_TOPIC_MAX] = "";`; after the
`snprintf(sub, ...)` line add:

```c
    if (cfg.relay_control == CFG_RELAY_ON) ha_topic(&ha, "relay/set", cmd, sizeof cmd);   /* subscribed only while on */
```

and the `mqtt_configure` call's `""` (from Task 3) becomes `cmd`.

In `apply()`: add `relay_follow();` as its first statement, and its comment's first line
`/* The settings in effect, applied live: the gateway (write list, the controller's line), the module (WiFi,`
becomes `/* The settings in effect, applied live: the relay (relay_control), the gateway (write list, the controller's line), the module (WiFi,`.

In `main()`, after `origin = settings_load(&cfg);` add:

```c
    relay_follow();                        /* off at every start; PC0 enabled (released) if relay_control is on */
```

In the main loop, before the `ha_tick(...)` line add:

```c
        relay_mqtt();                      /* a command from MQTT; ha then sends the new state */
```

In `cmd_status()`, after the `console_printf("line: %s, sent %lu bytes, heard %lu\r\n", ...);`
statement add:

```c
    console_printf("relay: %s\r\n", !rl.control ? "not in use (control off)" : rl.on ? "on (control on)" : "off (control on)");
```

After `cmd_set()` add:

```c
static void cmd_relay(int argc, char **argv) {
    bool on = argc == 2 && !strcmp(argv[1], "on");
    if (argc != 2 || (!on && strcmp(argv[1], "off"))) { console_printf("usage: relay on|off\r\n"); return; }
    if (relay_switch(on) != RELAY_DONE) {
        console_printf("relay control is off: set relay_control on first (save keeps it)\r\n");
        return;
    }
    console_printf("relay %s\r\n", on ? "on" : "off");
}
```

In `commands[]`, after the `"set"` entry add:

```c
    {"relay",  "on|off        switch the relay (needs relay_control on)", cmd_relay},
```

In `cmd_status()`'s first `console_printf` arguments nothing changes; in the `"status"` entry's
help text, `"              uptime, clock, memory, serial errors, MQTT, settings"` becomes
`"              uptime, clock, memory, serial errors, the relay, MQTT, settings"`.

- [ ] **Step 4: Run the tests and the builds**

Run: `tests/host.sh`
Expected: every line ends in `OK` or `ok`, `safety: ok`.
Run: `touch src/hw/board.c src/app/main.c && ninja -C build 2>&1 | grep warning | grep -v 'is not implemented\|RWX'; touch src/hw/board.c src/app/main.c && ninja -C build-debug 2>&1 | grep warning | grep -v 'is not implemented\|RWX'`
Expected: no output.
Run: `grep -n 'board_relay' src/app/*.c src/hw/*.c src/hw/*.h`
Expected: the definitions and declarations in `board.c`/`board.h`, and calls only in
`main.c` (`relay_follow`, `relay_switch`, `relay_mqtt`).

- [ ] **Step 5: Commit**

```bash
git add src/hw/board.h src/hw/board.c src/app/main.c tests/host.sh
tools/privacy_grep.sh && git commit -m "main: the relay from relay_control, MQTT commands and the console (relay on|off); safety rule" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

---

### Task 6: the page and its API

**Files:**
- Modify: `src/app/http.h`, `src/app/http.c`, `tests/test_http.c`, `src/app/web.h`,
  `src/app/web.c`, `src/app/main.c`, `web/index.html`

**Interfaces:**
- Consumes: `relay_t` (Task 2), `relay_switch` in `main.c` (Task 5), `cfg.relay_control`,
  setting name `relay_control` (Task 1).
- Produces:
  - `http_app_t.post_relay` (last member; NULL: `/api/relay` is 404).
  - `web_init(net, cfg, mq, pl, ha, relay, changed, relay_switch)`.
  - `/api/status`: `"relay":{"control":bool,"on":bool}` after `"clients"`.
  - `/api/settings`: `"relay_control":"off"|"on"` (last); POST accepts `relay_control`.
  - `POST /api/relay` (`state=on|off`, `password`): 200 `{"ok":true,"on":bool}`; 400 `state: on
    or off`; 403/409/429 from the password check; 409 `Relay control is off.`

- [ ] **Step 1: Write the failing test (the router)**

In `tests/test_http.c`, before `return 0;` at the end of `main()` (after the existing checks),
add:

```c
    /* /api/relay: 404 without a handler (the struct's last member); with one, POST only.
     * The stub post_password (429) stands in for the handler. */
    respond(&APP, "POST /api/relay HTTP/1.1\r\nContent-Length: 3\r\n\r\nx=1", &body, &bl);
    expect_prefix("HTTP/1.1 404 Not Found\r\n");
    http_app_t app_relay = APP; app_relay.post_relay = post_password;
    respond(&app_relay, "POST /api/relay HTTP/1.1\r\nContent-Length: 3\r\n\r\nx=1", &body, &bl);
    expect_prefix("HTTP/1.1 429 Too Many Requests\r\n");
    respond(&app_relay, "GET /api/relay HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
```

(Put these at the end of `main()`, just before `puts("http: ok");`.)

Run: `tests/host.sh 2>&1 | grep -A3 '^http'`
Expected: `http: BUILD FAILED` (no member `post_relay`).

- [ ] **Step 2: The router**

In `src/app/http.h`, in `http_app_t`, after `void *ctx;` add:

```c
    /* POST /api/relay, as post_settings (last, so initializers without it stay valid; NULL:
     * /api/relay is 404). */
    int  (*post_relay)(void *ctx, const http_req_t *r, char *out, size_t outlen);
```

In `src/app/http.c`, in `http_respond`, after the `/api/password` branch (before
`} else {` and its 404) add:

```c
    } else if (strcmp(r->path, "/api/relay") == 0 && app->post_relay) {
        if (!post) return json_reply(out, outlen, 405, "{\"ok\":false,\"error\":\"method not allowed\"}");
        code = app->post_relay(app->ctx, r, scratch, sizeof scratch);
```

Run: `tests/host.sh`
Expected: `http: ...` ends in `OK`/`ok`; every line ends in `OK` or `ok`.

- [ ] **Step 3: `web.c` and `web.h`**

In `src/app/web.h`: add `#include "relay.h"` after `#include "poll.h"`; replace the
`web_init` comment and declaration with:

```c
/* cfg: the settings in effect, changed in place after a good POST and saved; changed() then
 * applies them live (gateway, the controller's line, MQTT, the relay's control). mq, pl, ha,
 * relay: read for the status. relay_switch: POST /api/relay's switch (main's; RELAY_DONE or
 * RELAY_REFUSED). */
void web_init(net_t *net, cfg_t *cfg, const mqtt_t *mq, const poll_t *pl, const ha_t *ha, const relay_t *relay,
              void (*changed)(void), int (*relay_switch)(bool on));
```

In `src/app/web.c`:

- `REPLY_MAX`'s comment: `1230 bytes with the MQTT block` becomes `1270 bytes with the MQTT
  and relay blocks`.
- After `static const ha_t *w_ha;` add:

  ```c
  static const relay_t *w_relay;
  static int (*w_relay_switch)(bool on);
  ```

- In `status_json`, `at = put(out, cap, at, "]");` (after the clients loop) becomes:

  ```c
      at = put(out, cap, at, "],\"relay\":{\"control\":%s,\"on\":%s}", w_relay->control ? "true" : "false",
               w_relay->on ? "true" : "false");
  ```

- In `settings_json`, the last statement becomes:

  ```c
      put(out, cap, at, ",\"poll_s\":%u,\"poll_unit\":%u,\"relay_control\":\"%s\"}", w_cfg->poll_s, w_cfg->poll_unit,
          w_cfg->relay_control == CFG_RELAY_ON ? "on" : "off");
  ```

- In `post_settings`'s `names[]`, after `"poll_unit"` add `, "relay_control"`.
- After `post_password` add:

  ```c
  /* POST /api/relay: state=on|off. The password first, as every POST; then the relay's rules. */
  static int post_relay(void *ctx, const http_req_t *r, char *out, size_t cap) {
      (void)ctx;
      int c = check(r, out, cap);
      if (c) return c;
      char v[8] = "";
      http_form_get(r, "state", v, sizeof v);
      bool on = !strcmp(v, "on");
      if (!on && strcmp(v, "off")) return fail(out, cap, 400, "state: on or off");
      if (!w_relay_switch || w_relay_switch(on) != RELAY_DONE) return fail(out, cap, 409, "Relay control is off.");
      put(out, cap, 0, "{\"ok\":true,\"on\":%s}", w_relay->on ? "true" : "false");
      return 200;
  }
  ```

- `static http_app_t app = {status_json, settings_json, post_settings, post_password, web_page, WEB_PAGE_LEN, NULL};`
  becomes
  `static http_app_t app = {status_json, settings_json, post_settings, post_password, web_page, WEB_PAGE_LEN, NULL, post_relay};`.
- `web_init`'s definition takes the new signature; after `w_ha = ha;` add
  `w_relay = relay;` and after `w_changed = changed;` add `w_relay_switch = relay_switch;`.

In `src/app/main.c`, the `web_init` call becomes:

```c
    web_init(&net, &cfg, &mq, &pl, &ha, &rl, web_changed, relay_switch);
```

- [ ] **Step 4: The page (`web/index.html`)**

After the `s-mqtt` section's closing `</section>` (the line ending `use a broker on a network you trust.</p></section>`)
add:

```html
 <section id="s-relay" hidden><div class="top"><a class="back" href="#list">All stations</a><h2>Relay</h2><p class="say" id="rl-say"></p></div>
  <dl class="facts" id="rl-facts"></dl>
  <form id="f-relay" data-post="relay" hidden><h3>Switch</h3>
   <div class="grid-f"><label>Web password<input name="password" type="password" autocomplete="current-password" required></label></div>
   <div class="acts"><button class="primary" name="state" value="on">Switch on</button><button name="state" value="off">Switch off</button><p class="msg" role="status"></p></div></form>
  <h3>Relay control</h3><form id="f-relayc" data-post="settings">
   <div class="grid-f"><label>Relay control<select name="relay_control"><option value="off">Off: never driven</option><option value="on">On: switched here, in Home Assistant and over USB</option></select></label></div>
   <div class="grid-f"><label>Web password<input name="password" type="password" autocomplete="current-password" required></label></div>
   <div class="acts"><button class="primary">Save</button><p class="msg" role="status"></p></div></form>
  <p class="hint">Terminals 5 NO, 6 COM, 7 NC, rated 1 A at 30 V DC: switch a contactor's coil or a charger's enable input, not mains. The relay is off after every start and during a firmware update; wire a charger through NC to keep it charging then.</p></section>
```

In the script:

- `ORDER`'s Gateway list becomes `["modbus","rs485","wifi","mqtt","relay"]`.
- `NAMES` gains `relay:"Relay",` after `mqtt:"MQTT",`.
- In `stations()`, after the `mqtt:` entry add:

  ```js
    relay:!st.relay||!st.relay.control?["idle","not in use"]:st.relay.on?["ok","on"]:["idle","off"],
  ```

- In `draw()`, replace the whole form loop (from `for(const f of document.querySelectorAll("form[data-post]")){`
  to its closing `}` before `}` of `draw`) with:

  ```js
   /* Relay */
   const rly=st.relay||{};
   $("rl-say").textContent=!rly.control?"Not in use: the relay is never driven while relay control is off.":"The relay is "+(rly.on?"on":"off")+". It is off after every start.";
   facts("rl-facts",[["State",!rly.control?"not in use":rly.on?"on":"off",rly.control?(rly.on?"NO closed":"NC closed"):null],["Control",rly.control?"on":"off"],["Terminals","5 NO, 6 COM, 7 NC","1 A at 30 V DC"]]);
   $("f-relay").hidden=!rly.control;/* the switch only while relay control is on */
   for(const f of document.querySelectorAll("form[data-post]")){
    if(f.busy)continue;/* its POST is in flight: its buttons stay disabled */
    for(const e of f.elements)if(e.tagName!=="BUTTON")e.disabled=!st.pw;
    for(const b of f.querySelectorAll("button"))b.disabled=!st.pw;
    const m=f.querySelector(".msg");if(!st.pw){m.textContent="Set a web password over USB first: webpass";m.className="msg"}else if(m.textContent.startsWith("Set a web"))m.textContent="";
   }
  ```

- In `fill()`, before its closing `}` add:

  ```js
   const rc=$("f-relayc").relay_control;if(document.activeElement!==rc)rc.value=cfg.relay_control;
  ```

- Replace the submit handler (from `for(const f of document.querySelectorAll("form[data-post]"))f.addEventListener("submit",async ev=>{`
  to its `});`) with:

  ```js
  for(const f of document.querySelectorAll("form[data-post]"))f.addEventListener("submit",async ev=>{
   ev.preventDefault();
   if(f.busy)return;
   const act=f.dataset.post==="relay",m=f.querySelector(".msg"),bs=[...f.querySelectorAll("button")],body=new URLSearchParams();
   for(const e of f.elements)if(e.name&&e.tagName!=="BUTTON")body.append(e.name,e.name==="writers"?e.value.split(/[\s,]+/).filter(Boolean).join(", "):e.value);
   if(ev.submitter&&ev.submitter.name)body.append(ev.submitter.name,ev.submitter.value);
   if(f.new&&f.new.value!==f.new2.value){m.textContent="The new passwords differ.";m.className="msg bad";return}
   f.busy=true;for(const b of bs)b.disabled=true;m.textContent=act?"Switching…":"Saving…";m.className="msg";
   try{
    const r=await fetch("api/"+f.dataset.post,{method:"POST",body}),j=await r.json().catch(()=>({}));
    if(r.ok){pwMem=f.dataset.post==="password"?f.new.value:f.password.value;m.textContent=act?(j.on?"Switched on.":"Switched off."):"Saved.";m.className="msg ok";
     if(f.dataset.post==="password")f.reset();else f.password.value="";if(f.mqtt_pass)f.mqtt_pass.value="";
     if(!act){cfg=await get("api/settings");fill()}st=await get("api/status");route()}
    else{m.textContent=j.error||((act?"Not switched (":"Not saved (")+r.status+").");m.className="msg bad";if(r.status===403||r.status===429){f.password.value="";pwMem=""}}
   }catch(e){m.textContent="No answer from the gateway. "+(act?"Not switched.":"Not saved.");m.className="msg bad"}
   f.busy=false;for(const b of bs)b.disabled=false;draw();
  });
  ```

- After that handler add (Enter in a form "clicks" its first button, which here is Switch on:
  the relay switches only on a real click):

  ```js
  $("f-relay").addEventListener("keydown",ev=>{if(ev.key==="Enter"&&ev.target.tagName==="INPUT")ev.preventDefault()});
  ```

- [ ] **Step 5: Check the page's script, the tests and the builds**

Run: `python3 -c "import re;s=open('web/index.html').read();[open(f'build/page{i}.js','w').write(b) for i,b in enumerate(re.findall(r'<script>(.*?)</script>',s,re.S))]" && for f in build/page*.js; do node --check $f && echo "$f ok"; done`
Expected: each `build/page<N>.js ok`.
Run: `grep -c 's-relay\|f-relay\|rl-say\|rl-facts' web/index.html`
Expected: at least 6.
Run: `tests/host.sh`
Expected: every line ends in `OK` or `ok`.
Run: `touch src/app/web.c src/app/http.c src/app/main.c && ninja -C build 2>&1 | grep warning | grep -v 'is not implemented\|RWX'; touch src/app/web.c src/app/http.c src/app/main.c && ninja -C build-debug 2>&1 | grep warning | grep -v 'is not implemented\|RWX'`
Expected: no output (the release build regenerates `build/gen/web_page.h` from the page).

- [ ] **Step 6: Commit**

```bash
git add src/app/http.h src/app/http.c tests/test_http.c src/app/web.h src/app/web.c src/app/main.c web/index.html
tools/privacy_grep.sh && git commit -m "page: the Relay station (switch, relay control); POST /api/relay; the relay in /api/status" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

---

### Task 7: end to end: the relay through a broker

**Files:**
- Modify: `tools/mqtt_broker.py`, `tests/e2e_mqtt.c`

**Interfaces:**
- Consumes: `relay_*` (Task 2), `mqtt_take_command`, `mqtt_configure`'s `cmd` (Task 3),
  `ha_tick` with the relay, `ha_topic` (Task 4).
- Produces: `tools/mqtt_broker.py --retain TOPIC=PAYLOAD` and `--publish-after S TOPIC=PAYLOAD`
  (repeatable); its report gains a `relay:` line per node. `e2e_mqtt PORT SECS [USER PASSWORD]
  [relay]`.

The e2e test's node id is `cmm366a_c48855` (the made-up UID in `e2e_mqtt.c`), so its topics are
`cmm366a/cmm366a_c48855/relay/set` and `cmm366a/cmm366a_c48855/relay`.

- [ ] **Step 1: The broker's options**

In `tools/mqtt_broker.py`:

In the docstring's usage, after `[--report FILE]` add a line
`                            [--retain TOPIC=PAYLOAD] [--publish-after S TOPIC=PAYLOAD ...]`,
and after the `--report FILE` description add:

```
  --retain TOPIC=PAYLOAD   store PAYLOAD as TOPIC's retained message at the start (a stale
                       command left on the broker, say): a client subscribing gets it with
                       RETAIN set
  --publish-after S TOPIC=PAYLOAD
                       S seconds after a client subscribes to TOPIC, send it PAYLOAD there, not
                       retained (another client's command); may be given more than once
```

After the `CONFIG = re.compile(...)` line add:

```python
SWITCH = re.compile(r"^(.+)/switch/(cmm366a_[0-9a-f]{6})/relay/config$")
```

In `Conn.on_subscribe`, after the `for f in new:` loop that starts birth timers, add:

```python
        for f in new:
            for s, t, p in self.o.get("pubs", ()):
                if f == t:
                    threading.Timer(s, self.later, (t, p)).start()
```

After `def birth(...)` add:

```python
    def later(self, topic, payload):
        log(f"PUBLISH-AFTER: {short(payload)} on {topic} (another client's command)")
        self.send(publish_packet(topic, payload, False))
```

In `report()`, inside `for n in sorted(nodes):`, after the `controller:` line add:

```python
        sw = any((mm := SWITCH.match(t)) and mm.group(2) == n for t in ret)
        out.append(f"relay: {ret.get(base + '/relay', b'none').decode(errors='replace')}, "
                   f"switch config: {'yes' if sw else 'none'}")
```

In `main()`, before `serve(opts)` add:

```python
    pubs = []
    for i, x in enumerate(a):
        if x == "--publish-after":
            if i + 2 >= len(a) or "=" not in a[i + 2]:
                sys.exit("--publish-after needs S TOPIC=PAYLOAD")
            t, p = a[i + 2].split("=", 1)
            pubs.append((float(a[i + 1]), t, p.encode()))
    opts["pubs"] = pubs
    ret = opt("--retain")
    if ret is not None:
        if "=" not in ret:
            sys.exit("--retain needs TOPIC=PAYLOAD")
        t, p = ret.split("=", 1)
        RETAINED[t] = p.encode()
```

Run: `python3 tools/mqtt_broker.py --selftest | tail -1`
Expected: `selftest ok`.

- [ ] **Step 2: `e2e_mqtt.c` switches a relay**

In `tests/e2e_mqtt.c`:

- In the opening comment, the usage line ` *   e2e_mqtt PORT SECS [USER PASSWORD]` becomes
  ` *   e2e_mqtt PORT SECS [USER PASSWORD] [relay]`, and add after the paragraph that follows it:
  ` * With relay: relay_control on (it subscribes to the command topic and prints each command).`
- Add `#include "relay.h"` after `#include "poll.h"`.
- In `main()`, replace the argument check
  `if (argc != 3 && argc != 5) { fprintf(stderr, "usage: e2e_mqtt PORT SECS [USER PASSWORD]\n"); return 1; }`
  with:

  ```c
      bool relay = argc > 3 && !strcmp(argv[argc - 1], "relay");
      if (relay) argc--;
      if (argc != 3 && argc != 5) { fprintf(stderr, "usage: e2e_mqtt PORT SECS [USER PASSWORD] [relay]\n"); return 1; }
  ```

- After `ha_topic(&h, "status", will, sizeof will);` add:

  ```c
      char cmd[MQTT_TOPIC_MAX] = "";
      if (relay) { relay_control(&rl, true); ha_topic(&h, "relay/set", cmd, sizeof cmd); }
  ```

- The first `mqtt_configure` call's `""` (from Task 3) becomes `cmd`.
- Before `ha_tick(&h, &m, &p, &rl, now);` add:

  ```c
          uint8_t c[MQTT_CMD_MAX];
          size_t cn;
          bool cr;
          if (mqtt_take_command(&m, c, &cn, &cr)) {
              int r = relay_command(&rl, c, cn, cr);
              printf("%6.1f s: relay command %.*s%s: %s; relay %s\n", (now - t0) / 1000.0, (int)cn, (const char *)c,
                     cr ? " (retained)" : "", relay_result_text(r), rl.on ? "on" : "off");
              fflush(stdout);
          }
  ```

- The final `printf` becomes:

  ```c
      printf("published %lu, connects %lu, good polls %lu, relay switches %lu\n", (unsigned long)m.published,
             (unsigned long)m.connects, (unsigned long)p.seq, (unsigned long)rl.switches);
  ```

- [ ] **Step 3: Build and run it with the relay**

```bash
cc -g -O1 -fsanitize=address,undefined -Wall -Wextra -Isrc/lib -Isrc/app tests/e2e_mqtt.c src/app/mqtt.c \
  src/app/mqtt_pkt.c src/app/ha.c src/app/hsc941.c src/app/poll.c src/app/relay.c -o build/e2e_mqtt
T=cmm366a/cmm366a_c48855/relay/set
python3 tools/mqtt_broker.py --port 18842 --secs 14 --retain $T=ON --publish-after 3 $T=ON \
  --publish-after 5 $T=OFF --publish-after 6 $T=toggle --publish-after 7 $T=ON \
  --report build/e2e_relay.txt > build/e2e_relay_broker.log &
sleep 0.5; ASAN_OPTIONS=detect_leaks=0 build/e2e_mqtt 18842 9 relay; wait
```

Expected from `e2e_mqtt` (times roughly):
- `0.0 s: relay command ON (retained): ignored; relay off`
- `3.0 s: relay command ON: done; relay on`
- `5.0 s: relay command OFF: done; relay off`
- `6.0 s: relay command toggle: ignored; relay off`
- `7.0 s: relay command ON: done; relay on`
- last line `published ..., connects 1, good polls ..., relay switches 3`; no sanitizer report.

Run: `cat build/e2e_relay.txt; grep -c 'SUBSCRIBE.*relay/set' build/e2e_relay_broker.log; grep 'PUBLISH cmm366a/cmm366a_c48855/relay ' build/e2e_relay_broker.log | cut -c1-120`
Expected: the report says `discovery configs: 111 (want 111)`, `relay: ON, switch config: yes`
and `verdict: OK`; one SUBSCRIBE to the command topic; the relay's state published, retained,
`OFF`, `ON`, `OFF`, `ON` in that order.

- [ ] **Step 4: Run it without the relay (the switch removed)**

```bash
python3 tools/mqtt_broker.py --port 18843 --secs 8 \
  --retain 'homeassistant/switch/cmm366a_c48855/relay/config={"name":"CMM relay"}' \
  --publish-after 2 cmm366a/cmm366a_c48855/relay/set=ON --report build/e2e_norelay.txt > build/e2e_norelay_broker.log &
sleep 0.5; ASAN_OPTIONS=detect_leaks=0 build/e2e_mqtt 18843 4 > build/e2e_norelay_cmm.log; wait
grep -c 'relay command' build/e2e_norelay_cmm.log; tail -1 build/e2e_norelay_cmm.log
grep -c 'relay/set' build/e2e_norelay_broker.log
cat build/e2e_norelay.txt
```

Expected: `0` (`e2e_mqtt` printed no `relay command` line) and its last line ends
`relay switches 0`; `0` for the broker log (no SUBSCRIBE to `relay/set`, so no
`PUBLISH-AFTER`); the report says `relay: none, switch config: none`, `published: 112 configs`
(111 and the removal) and `verdict: OK`.

- [ ] **Step 5: Host tests still pass**

Run: `tests/host.sh`
Expected: every line ends in `OK` or `ok`.

- [ ] **Step 6: Commit**

```bash
git add tools/mqtt_broker.py tests/e2e_mqtt.c
tools/privacy_grep.sh && git commit -m "e2e: the relay through the test broker (retained command ignored, switch removed when off)" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

(The `build/` files are git-ignored; don't add them.)

---

### Task 8: README

**Files:**
- Modify: `README.md`

**Interfaces:**
- Consumes: the names from Tasks 1 to 7 (exact as below).
- Produces: nothing for code.

- [ ] **Step 1: Safety**

Replace the sentence `Nothing from MQTT can make it
  send anything else: it subscribes only to Home Assistant's status topic.` (in the "two reads"
bullet) with:

```
  Nothing from MQTT can make it send anything else: it subscribes only to Home Assistant's
  status topic and, while `relay_control` is on, the relay's command topic, which reaches only
  the relay.
```

Replace the bullet `- The relay output (PC0) is never driven. The USB host port's 5 V (PC8) stays off.` with:

```
- **The relay (PC0) is driven only while `relay_control` is on,** and it is off after every
  start. With `relay_control off` (the default) the firmware never drives it. The USB host
  port's 5 V (PC8) stays off.
```

- [ ] **Step 2: First setup's command list**

In the paragraph starting `Other commands:`, `(`writers`, `line`, ...,
`poll_s`, `poll_unit`)` gains `, `relay_control`` after `poll_unit`, and after `mqtt off`, add
`` `relay on`, `relay off` (see [The relay](#the-relay)),`` so it reads
`..., `mqtt`, `mqtt off`, `relay on`, `relay off` (see [The relay](#the-relay)), `save`, ...`.
Keep lines at most 96 columns (rewrap the paragraph).

- [ ] **Step 3: The page**

In "## The page", the first sentence's list `the WiFi signal.` becomes `the WiFi signal, the
relay.`, and the second sentence's `Saving the line settings, the write list or the MQTT
settings, or changing the password,` becomes `Saving settings, switching the relay or changing
the password`. Rewrap to 96 columns.

- [ ] **Step 4: MQTT**

In the topic table, after the `…/state` row add:

```
| `…/relay` | yes | `ON` or `OFF`, while `relay_control` is on: the relay's state |
| `…/relay/set` | (subscribed) | `ON` or `OFF`, while `relay_control` is on: switches the relay |
```

In the paragraph `Discovery configs go to `<prefix>/sensor/<node>/<key>/config` (or
`binary_sensor`), retained,`, after `(or `binary_sensor`)` add `, and the relay's switch to
`<prefix>/switch/<node>/relay/config` while `relay_control` is on`; and `with 111 entities.`
becomes `with 111 entities (112 with the relay's switch).` Rewrap to 96 columns.

- [ ] **Step 5: A section "The relay"**

Before `## Going back to older firmware` add:

```markdown
## The relay

The relay (terminals 5 NO, 6 COM, 7 NC; contacts rated 1 A at 30 V DC) can be switched from the
page, from Home Assistant and over USB once `relay_control` is on: `set relay_control on` (then
`save`), or the Relay station on the page. With it off (the default) the firmware never drives
the relay and refuses every command.

- **Off at every start.** The relay is released after every power-up and restart, and while the
  firmware is being updated or restarting (nothing drives it then). Its state is never saved. To
  keep something powered through those moments, wire it through NC (6 and 7): a released relay
  closes NC.
- **For a battery charger,** switch a contactor's coil or the charger's enable input, not the
  mains. Wired through NC, the switch reads "on" while charging is stopped.
- **The page:** the Relay station shows the state and has Switch on and Switch off, with the web
  password (and the same lockout after wrong passwords as saving settings).
- **USB:** `relay on`, `relay off`. `status` shows `relay: on (control on)`, `relay: off
  (control on)` or `relay: not in use (control off)`.
- **Home Assistant:** while a broker is set, a switch, "CMM relay", on the Generator device. It
  stays usable while the controller is offline (it depends only on the CMM's own status).
  Commands go to `cmm366a/<node>/relay/set` (exactly `ON` or `OFF`); the state comes back,
  retained, on `cmm366a/<node>/relay`. A retained command is ignored, so a stale `ON` left on
  the broker never switches the relay on after a restart. Anyone who may publish to that topic
  on your broker can switch the relay. Turning `relay_control` off removes the switch.
- A lost broker or WiFi, or the controller going offline, leaves the relay as it is.
```

- [ ] **Step 6: Going back**

In "## Going back to older firmware":
- `This firmware saves settings version 3.` becomes `This firmware saves settings version 4.`
- `can bring back an older version 3
save` becomes `can bring back an older version 3 or 4 save`.
- The last paragraph becomes:

```
From version 3 on, firmware also reads later versions' saves (new settings are only ever added
at the end), so going back from a later firmware keeps the settings this one knows. The RS232
firmware (settings version 3) is one: going back to it keeps the settings, and it ignores
`relay_control` (it never drives the relay).
```

Rewrap the section to 96 columns.

- [ ] **Step 7: Check and commit**

Run: `awk 'length > 96 {print FILENAME": "FNR": "length}' README.md`
Expected: at most the one line that was already long before this branch (line 24 area,
`function codes 1, 2, 3, 4 and 43/14`); nothing new.
Run: `grep -n 'relay_control\|CMM relay\|relay/set' README.md | head -20`
Expected: the Safety bullet, the command list, the MQTT table, the new section and going back.

```bash
git add README.md
tools/privacy_grep.sh && git commit -m "README: the relay (relay_control, page, MQTT, console), settings version 4" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

---

### Task 9: on the board (controller, main session, with the user)

**The controller runs this task itself, with the user present,** after the final whole-branch
review and its fixes. Each flash, EEPROM write and restart needs the user's go. Before any flash
or restart, `tools/console.py status` must not show `, unsaved changes` (stop and ask if it
does). Print only filtered lines: the board talks to the user's own broker.

**State before:** the board runs the RS232 option's release build (48e60f0), on the user's
broker, settings saved by the user (save 6, version 3). The real HSC941 is on RS485 (on the
desk); the write list is empty. `tools/rs485.py serve` must not run. `CMM_HOST` (the board's
address, never printed) is taken from `status` for `curl`.

**Files:**
- Modify: `NOTES.md` (a new section, "The relay as a switch, tested <date>")

- [ ] **Step 1: Flash** (the user's go)

`show` indents every line by two spaces, so filters over `show` start with `^ *`. Never print
`wifi_ssid`, `mqtt_host` or `mqtt_user`.

Run: `tools/console.py status | grep -E '^firmware|^settings|unsaved'`
Expected: `settings: save 6 in use` with no `, unsaved changes`.
Run: `tools/console.py show | grep -v '^ *relay_control ' | shasum > build/show-before.sha`

With the user's go: `ninja -C build && tools/flash_dfu.sh build/cmm366a.bin`
Expected: dfu-util succeeds. Ask the user whether they heard the relay click during the flash
or the start (expected: no).

- [ ] **Step 2: Control off: nothing changes**

Run: `tools/console.py status show | grep -E '^settings|^line:|^relay:|^mqtt:|^ *(line|relay_control|rs485_)|unsaved'`
Expected: `settings: save 6 in use` (the version 3 slot read), `line rs485`, `relay_control off`,
`relay: not in use (control off)`, and within a minute `mqtt: connected, discovery 111/111;
...; controller online`.
Run: `tools/console.py show | grep -v '^ *relay_control ' | shasum | diff - build/show-before.sha && echo same`
Expected: `same`.
Run: `tools/console.py "relay on" | tail -1`
Expected: `relay control is off: set relay_control on first (save keeps it)`.
Run: `curl -s "http://$CMM_HOST/api/status" | python3 -c "import json,sys; print(json.load(sys.stdin)['relay'])"`
Expected: `{'control': False, 'on': False}`.
The user checks Home Assistant: no "CMM relay" entity; the controller's values are live.

- [ ] **Step 3: Control on, saved on the page** (the user's go: an EEPROM write)

Ask the user what is wired to terminals 5 to 7 now. If anything is, ask whether switching it in
the next steps is all right.

The user reloads the page, opens the Relay station, sets Relay control to "On", types the web
password and saves. Expected: "Saved."; the station says "The relay is off."
Run: `tools/console.py status | grep -E '^settings|^relay:|^mqtt:|unsaved'`
Expected: `settings: save 7 in use` (no unsaved changes), `relay: off (control on)`, and after
the reconnect (a few seconds) `mqtt: connected, discovery 112/112`.
The user checks Home Assistant: "CMM relay" on the Generator device, off.

- [ ] **Step 4: Switch from every path**

For each, the user listens for the click (or checks NO-COM with a meter):
1. Home Assistant: the user turns "CMM relay" on, then off. After each, run
   `tools/console.py status | grep '^relay:'` (expected `on (control on)`, then
   `off (control on)`); the page's Relay station follows within 5 s.
2. The page: Switch on, then Switch off (web password). Home Assistant follows at once.
3. The console (the user's go for each): `tools/console.py "relay on"`, then
   `tools/console.py "relay off"`. Expected: `relay on`, `relay off`; Home Assistant follows.

Run: `tools/console.py status | grep -E '^gateway:|^mqtt:'`
Expected: the controller still online; `refused 0` (nothing tried to write to it).

- [ ] **Step 5: A restart: off at start** (the user's go)

Switch the relay on first (from Home Assistant). Then run
`tools/console.py status | grep -E '^settings|unsaved'` (no unsaved changes), and with the
user's go `tools/console.py reset`. Within a minute:
Run: `tools/console.py status | grep -E '^settings|^relay:|^mqtt:'`
Expected: `settings: save 7 in use`, `relay: off (control on)`, `mqtt: connected, discovery
112/112`. The user: the relay dropped out at the restart and stayed off; Home Assistant shows
it off.

- [ ] **Step 6: Control off removes the switch** (the user's go: an EEPROM write)

The user saves Relay control "Off" on the page. Expected: `status` shows `settings: save 8 in
use`, `relay: not in use (control off)`, `discovery 111/111`; Home Assistant no longer lists
"CMM relay" (it may show it as removed until a refresh).
Run: `tools/console.py show | grep -v '^ *relay_control ' | shasum | diff - build/show-before.sha && echo same`
Expected: `same`.

Then ask the user whether to turn relay control back on for the charger. If yes (another go):
they save "On" again on the page (save 9), and the switch comes back in Home Assistant.

- [ ] **Step 7: NOTES, commit**

Add a section to `NOTES.md` after "RS232 as the controller line, tested 2026-12-03": "## The
relay as a switch, tested <date>", with: the build tested (commit), the version 3 slot read,
control off (no click, no entity, the console refusing), control on and the switch appearing,
each path switching it (what the user heard or measured), the restart (off at start), control
off removing the switch, and the state the board was left in. Say what wasn't tested: a load on
the contacts (unless the user had one), the retained-command rule on a real broker (tested in
e2e only).

```bash
git add NOTES.md
tools/privacy_grep.sh
git commit -m "NOTES: the relay as a switch on the board" \
  -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR"
```

At the end: `tools/console.py status | grep -E '^settings|^relay:|unsaved'` shows no `, unsaved
changes` and the relay as the user chose to leave it.
