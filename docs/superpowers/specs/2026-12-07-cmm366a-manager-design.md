# The Manager learns the CMM366A: design

Date: 2026-12-07. Stage 3, part 2 of bringing the CMM366A firmware (`cmm366a/`) up to Stopbit's
level. Part 1 (the CMM366A speaks Stopbit's protocol) and part 3 (its loader and signed network
updates) are done and pushed. This part teaches the Stopbit Manager (`manager/`) the CMM366A, so
that one place configures, backs up and updates it, as it does the N540 and the N580.

## Rulings made without the user

The user said "Go for 3.2" and is away until morning. These choices would normally be asked; each
is cheap to change.

1. **Where the CMM366A shows.** Units, Backups and Firmware list it like any unit. A new tab,
   **CMM366A**, holds one card per CMM366A unit: its live status and its settings. Ports and
   Devices leave it out: its one controller line is not a Stopbit port, and it has no devices.
   The tab button shows only while a CMM366A unit is known.
2. **Settings.** The card edits the 17 settings the unit takes over the network (`GET
   /api/settings`), in five groups, with the Manager's usual before/after review and Apply. WiFi,
   the module's baud rate and the HTTP and Modbus TCP ports stay USB-only, as the unit has them.
3. **The MQTT password** can be changed from the card. The browser sends it to the Manager
   encrypted under the app key; the Manager re-encrypts it for the unit (`mqtt_pass_enc`) and
   never stores or logs it.
4. **The relay is shown, never switched.** It may be wired to the genset; switching it stays on
   the unit's own page, where the person is looking at the unit.
5. **Copy is a board swap.** A CMM366A backup can be restored to another CMM366A (a replacement
   board in the genset). Gateway backups stay same-unit only, and the port copy stays for
   gateways.
6. **Firmware: the update file only.** The library takes a CMM366A file only if it is the update
   file (both slots' images); a one-slot image or the factory file is refused, naming the right
   file.
7. **No CMM366A simulator.** The tests use a Python fake modelled on `cmm366a/src/app/web.c`.
   Tonight the real board is only read (unsigned GETs). Adding its key, a settings change and an
   install through the Manager wait for the user.

## Non-goals

- Switching the relay.
- WiFi, `module_baud`, `http_port`, `mbtcp_port` (USB only on the unit).
- Setting or changing the CMM366A's web password (USB `webpass`, or the unit's own page).
- Loader updates (the factory file goes over USB DFU).
- The HSC941's readings as Stopbit devices (stage 4).
- Deploying: the running Manager changes only with a release, the user's call.

## Boards

`manager/stopbit_manager/units.py`:

- `BOARDS = ("n540", "n580", "cmm366a")`; `GATEWAYS = ("n540", "n580")`.
- `board_of` knows the `cmm366a-` prefix; `/api/hardware`'s `"board":"cmm366a"` maps too.
- A unit is a gateway unless its board is `cmm366a`. A unit whose board is unknown is treated as
  a gateway, as today.
- Discovery is unchanged: a CMM366A's `/status` already passes `identify` (`mode`, `version`,
  `host`, `mac`, `running_slot`).
- The record keeps `start` from `/status` when present (`normal`, `trial`, `fallback`,
  `last_resort`).
- **No web password yet:** the message depends on the board. CMM366A: "this unit has no web
  password yet: set one over USB with webpass (cmm366a/tools/console.py)". Gateways keep theirs.

## Errors from a CMM366A

A CMM366A's error replies are JSON, `{"ok":false,"error":"…"}`. `stopbitlib`'s `GatewayError`
message uses the `error` field when the body is such JSON, so the Manager shows "POST
/api/config: 400 line 3: rs485_format: one of 8N1 8E1 8O1 8N2" rather than the raw JSON. A plain
text body (the gateways') is shown as before.

Statuses the Manager meets: 400 (bad line, named), 401 (bad signature; retried once with a fresh
nonce, then "needs password"), 409 (relay on during an install or rollback; a restart pending;
no web password), 413 (install too big), 429 (locked out for 60 s after 5 bad signatures; shown,
not marked as a bad key).

## The CMM366A tab

### API (signed POSTs, as every Manager call)

- `POST /api/cmm` → `{"units":[…]}`, one entry per CMM366A unit:
  `{"host","online","key_state","version","slot","start","status","settings","error"}`.
  - `status` is the unit's `GET /api/status` object, `settings` its `GET /api/settings` text
    parsed into a `{name: value}` object, both read at most every 5 s (the Manager's cache) and
    only while the unit is online.
  - A unit that can't be read gets `error` (its message) and no `status` or `settings`.
- `POST /api/cmm/preview {"host","set":{name: value}}` → `{"lines","diff"}`.
- `POST /api/cmm/apply {"host","set"}` → `{"job"}`. The job takes the unit's lock, reads the
  settings again, and sends the changed lines in **one** signed `POST /api/config`. The unit
  applies all of them or none, so a refused line changes nothing; the job fails with the unit's
  reason.
- Names allowed in `set`: exactly the 17 of `settings.CMM_KEYS` (`writers`, `line`, `rs485_baud`,
  `rs485_format`, `rs485_timeout_ms`, `rs485_turn_ms`, `mqtt_host`, `mqtt_port`, `mqtt_user`,
  `mqtt_prefix`, `poll`, `poll_s`, `poll_unit`, `relay_control`, `input1`, `input2`,
  `usb_power`), and only for a CMM366A unit. Values: strings or numbers with no control
  characters (as the Ports check). The unit checks the values; the Manager doesn't repeat its
  rules.
- `POST /api/cmm/mqttpass {"host","enc"}` → `{"job"}` (below).

### The card

One card per CMM366A unit, refreshed every 10 s while the tab is shown and the browser tab is
visible (as Ports).

- **Head:** host, firmware version, slot A or B, "on trial" when `status.trial`, how it started
  when not `normal`, uptime, boots.
- **Status** (from `/api/status`), in small blocks:
  - **Controller:** whether the HSC941 answers (`poll.online`, `poll.known`, the age of the last
    good read, `poll.failed`), and the gateway's counts (`gw`: requests, replies, timeouts,
    exceptions, average ms), the line in use.
  - **Modbus TCP clients:** address, may write.
  - **WiFi:** state, signal (dBm), address, module restarts.
  - **MQTT:** state and reason, broker, published, connects, discovery progress.
  - **Relay and inputs:** relay control on or off, relay on or off; each input's use, closed or
    open, active. USB power on or off.
  - Serial errors when not zero.
- **Settings**, five groups, each with the fields the unit's own page uses (labels, choices and
  limits copied from `cmm366a/web/index.html`):
  - **Controller line:** `line`, `rs485_baud`, `rs485_format`, `rs485_timeout_ms`,
    `rs485_turn_ms`.
  - **Write access:** `writers` (a text box, one address or subnet per line; sent as the unit's
    comma-separated form, `none` when empty).
  - **MQTT:** `mqtt_host`, `mqtt_port`, `mqtt_user`, `mqtt_prefix`, and the password (below).
  - **Polling:** `poll`, `poll_s`, `poll_unit`.
  - **Relay, inputs and USB:** `relay_control`, `input1`, `input2`, `usb_power`.
- **Editing:** a changed field is held as pending for its unit (as on Ports) until **Review
  changes**, which shows the lines before and after; **Apply** runs the job; **Discard** drops
  them. The card is read back after an Apply.
- Without a key, the card shows the status and the settings, and the editing controls are
  disabled with the reason ("add its password on Units").

### The MQTT password

- **In the page:** a password box in the MQTT group (1 to 63 printable characters) and its own
  **Change password** button, outside the pending changes. The review says "the MQTT password
  will be changed" and never shows it.
- **Browser to Manager:** `enc` is 128 hex digits: the password, zero-padded to 64 bytes, XORed
  with `HMAC(app key, "mqttpw0\n" ‖ nonce)` ‖ `HMAC(app key, "mqttpw1\n" ‖ nonce)`, where the
  nonce is the one signing the call. These are the labels the unit uses, under the app's key.
- **Manager:** decrypts it and checks it (1 to 63 printable, then zeros) before a job exists
  (400 otherwise). The job takes the unit's lock, gets the unit's nonce, makes
  `mqtt_pass_enc=<128 hex>` with the unit key's pads under that nonce, and signs the
  `POST /api/config` with the same nonce. On a 401 it gets a fresh nonce and makes the line
  again, once; a second 401 marks the key bad.
- The plain text lives in a `bytearray` that is zeroed once the line is made. It is never
  stored, logged, or put in a job's steps or result.

## Backups

- Taking, listing, viewing and comparing work as for a gateway (`GET /api/settings`).
- **Restore** sends the lines as for a gateway. A CMM366A's settings are under 1 KB, so they go
  in one request, all or nothing. There are no `net.` lines, so there's no trial or keep.
- **Restore to another CMM366A:** `/api/backups/diff` and `/api/backups/restore` take an
  optional `to` (a unit name). It is allowed only when both the backup's unit and `to` are
  CMM366A units; otherwise 400 ("a gateway's backup goes back to the same unit only"). The diff
  is against `to`'s current settings.
- **The page:** a CMM366A backup's **Restore** asks which unit to restore to: this one (the
  default) or another CMM366A with a key. The review notes that the MQTT password is not in a
  backup and stays the target unit's own.
- Device fields (`dev1..16`) are added to a unit's settings only for gateways.

## Firmware

- **The library** keeps `firmware/cmm366a/<version>.bin`.
- **A CMM366A file** is accepted only if `stopbitlib.cmm_split` takes it (the update file, both
  slots' images, the same version in each). Refused with 400:
  - a one-slot image (`cmm366a-a.bin` or `-b.bin`): "a CMM366A file must be the update file,
    cmm366a-update.bin";
  - the factory or loader file (magic `CMLD`): "the CMM366A factory file goes over USB with
    tools/flash_dfu.sh".
- **Install and rollback** run as for a gateway: `stopbitlib.install_app` (which already does
  `/install/begin`, then the slot's half), then `confirm_started`; rollback is
  `POST /rollback sha=…`, then `confirm_started`. The unit's refusals (relay on, a restart
  pending) end the job with its reason.
- A file of one board is never offered to a unit of another (as now).
- **The page:** a "CMM366A files" list; the units table shows the slot as A or B for a CMM366A,
  and how it started when not `normal`.

## Ports and Devices

- `POST /api/ports` leaves CMM366A units out. `/api/devices`, its preview, apply and find refuse
  a CMM366A unit with 400 ("a CMM366A has no devices").
- The page's Ports, Devices and port-copy lists leave CMM366A units out.

## Units tab

- The board column says `CMM366A`; the firmware column says slot A or B for it.
- No web password: "Set one over USB with webpass." for a CMM366A.

## Load on the unit

- The poll (`/status` every 30 s, `/api/login` hourly) is unchanged. A CMM366A's `/status` is
  cheap.
- The card costs two reads per 10 s while it is shown (`/api/status`, `/api/settings`, each
  cached 5 s). The unit's own page reads every 5 s.
- A CMM366A sometimes takes more than 4 s to answer (cmm366a/NOTES.md). Reads keep the
  Manager's 10 s timeout; the poll keeps 3 s (a missed poll is tried again in 30 s, and a unit
  counts as online for 90 s).

## Testing

- **`manager/tests/fakecmm.py`:** a fake CMM366A with its real wire behaviour, taken from
  `web.c`, `proto.c` and `config.c`:
  - `/status` (with `slots`, `crashes`, `start`, `loader`), `/api/status` (the full shape),
    `/api/settings` (the 17 lines in the unit's order, its defaults), `/api/login`,
    `/api/hardware`, `/nonce`, `/api/library`;
  - signed `/api/check`, `/api/config` (all or nothing; USB-only names, unknown names and a name
    twice refused with 400 naming the line; `mqtt_pass_enc` decrypted with the unit's pads and
    checked), `/install/begin` and `/install` (the half linked for the spare slot), `/confirm`,
    `/rollback`;
  - one nonce, used up by a good signed request; 5 bad signatures lock signed requests for 60 s
    (429); JSON error bodies; a relay that can be set on, so installs and rollbacks get 409.
- **Python tests** (`manager/tests/`, run by `tests/host.sh` and CI): boards and discovery;
  adding the key; the no-password message; the card's read; preview and apply (one request; a
  refused line changes nothing and the job reports the unit's reason; names outside
  `CMM_KEYS` and gateway units refused); the MQTT password (the fake receives the plain text;
  a lost nonce is retried; nothing in `keys.json`, `units.json`, the job's steps or the result
  holds it); Ports and Devices leaving CMM366A units out; backup, restore, restore to another
  CMM366A, a cross-board restore refused; firmware upload (the update file taken, a one-slot
  image and the factory file refused), install and confirm, rollback, relay-on refusal.
- **Page crypto:** `crypto_kat.mjs` gains the MQTT password encryption under the app key,
  checked against Python.
- **`manager/tests/devserver.py`** gains a fake CMM366A, so the page can be looked at in a
  browser. The page is checked in a browser at desktop and phone widths, light and dark.
- **The real board, tonight, reads only:** a Manager run locally with a scratch data folder adds
  the board by address and reads its `/status`, `/api/login`, `/api/settings`, `/api/status`
  and `/api/library`; a backup is taken; the CMM366A card renders from the real replies. No key,
  no signed request, no install.
- **With the user, later:** add the key (the user types the password), change one setting and
  back, install the same build through the Manager and confirm it, each with the user's go.

## Docs

- `manager/README.md`: the CMM366A (what the Manager does with it, what stays on its own page or
  USB).
- The CMM366A README's Manager line.
