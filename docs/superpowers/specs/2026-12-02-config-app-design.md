# Stopbit Manager: one place to configure every gateway

Date: 2026-12-02. Status: approved in conversation (parts 1 and 2 by the user; part 3 decided by
the controller under the user's "run with it overnight"). Branch `manager`.

## Why

The user runs two Stopbit gateways (an N540 and an N580) and wants to configure ports and
devices on both from one place. Building that into the gateways would open them to requests
from other sites (today refused on purpose, which also protects the first-password window),
grow a 108 KB page, and take memory the N580 does not have (5 KB free in D2). A separate app
in Docker talks to each gateway the way `tools/n540.py` does, needs no firmware change, and
can do what a page on one unit cannot: one table of all ports, copying between units, backups,
and firmware for both.

## Decisions (from the user)

- A separate app in Docker, deployed as a Portainer stack.
- The app keeps each unit's key (so it can sign changes and run scheduled backups); the app
  has its own sign-in.
- Version 1 covers ports, devices, backup and copy, and firmware.
- Approach A: Python standard library only, one plain HTML/JS page, the protocol code shared
  with `tools/n540.py`.

## Part 1: structure and security

### Layout
- `tools/stopbitlib.py`: the gateway protocol, moved out of `tools/n540.py` and used by both
  the CLI and the app: a `Device` (resolve, GET, signed request over a nonce), key derivation
  (PBKDF2-HMAC-SHA256, 30000 rounds, the unit's salt), settings batching (other lines, whole
  devices, `net.` lines last, batches under 4000 bytes), install/rollback/wait-back/confirm,
  firmware image identity (magic at 0x2A0, version at 0x2A8). `tools/n540.py` keeps its
  commands and output; its tests and the simulator steps keep passing.
- `manager/`: the app.
  - `manager/stopbit_manager/`: the Python package (stdlib only; Python 3.12 or later).
  - `manager/web/index.html`: one plain page (HTML, CSS and JS in one file, no build step).
  - `manager/Dockerfile` (python:3.12-slim, non-root user, `/data` volume, one port).
  - `manager/compose.yml`: the stack to paste into Portainer.
  - `manager/README.md`: install, settings, recovery.
  - `manager/tests/`: unit and integration tests (stdlib `unittest`).

### The app's own sign-in
Works like a gateway's: on first visit the page offers to set the app password (at least 8
characters; only while none is set). The browser derives a key from it (PBKDF2-HMAC-SHA256,
30000 rounds, a random salt the app keeps) and signs every request that reads keys, changes a
unit or changes the app with an HMAC over a single-use nonce, the method, the path and the
body's SHA-256 (the gateways' scheme). The password never crosses the network; there are no
cookies, so other sites cannot ride on a session. Requests that only read public facts (the
page itself, `/nonce`, `/api/login`) are unsigned. A wrong signature costs a 1-second delay
and is counted; at most one check runs at a time. Forgotten password: delete `app.json` in
the volume and restart (documented); unit keys stay.

Every call to the app's API (`/api/...`) is a signed POST, reads included, so the unit list,
settings, backups and readings need the password too; a visitor without it sees only the
sign-in. Unsigned: the page and its script, `/nonce`, and `/api/app` (whether an app password
is set and its salt).

### Unit keys
To add a unit's key the user types that unit's web password once in the page. The browser
gets the unit's salt through the app (the app reads it from the unit's `/api/login`),
derives the unit key itself (PBKDF2, as the unit's own page does), and sends the key to the
app XORed with an HMAC pad over the nonce (as the gateways take new keys), so the password
never leaves the browser. The app checks the key with a signed `POST /api/check` to the unit
and stores only the derived key. The app never takes an update key (that would hand it
loader-level control too); a unit with no web password yet is shown as such, with the way to
set one (its own page's first-password form on a build without an update key, or
`tools/n540.py HOST passwd`). Keys live in `/data/keys.json`, mode 0600, written atomically. A unit that answers 401 to a
signed request is marked "needs password" and nothing further is sent to it. (A gateway has one
nonce for every client, so a request signed at the same moment as another's can lose it: a 401 is
first tried once more with a fresh nonce, and only a second 401 marks the unit.)

### Finding units
- Address ranges come from the stack (`STOPBIT_SCAN`, comma-separated CIDRs, e.g.
  `10.20.0.0/24,10.20.1.0/24`; at most 4096 addresses in all). The app scans at start and
  then hourly: `GET /status` on port 80 with a 1-second timeout, 32 at a time.
- A unit is a Stopbit gateway when `/status` is JSON with `mode`, `version`, `host`, `mac` and
  `running_slot`. It is tracked by `host` (and `mac`), so a DHCP address change is followed.
- Units can be added by hand (name or address, optional `:port`) and removed.
- The board comes from the host-name prefix (`n540-`, `n580-`) or, when the name was changed,
  from `/api/hardware`; the port count comes from the unit's own settings.
- `/data/units.json` keeps the known units.

### Safety rules
- On its own the app only reads: `/status` of each known unit every 30 s, and the scheduled
  backups. Readings (`/api/state`, `/api/devices`) are fetched when the page asks, at most
  every 5 s per unit (cached), so an open page costs each unit one read every 10 s.
- Every change shows the settings lines before and after and waits for Apply.
- Find devices transmits on a port: it asks for that port to be confirmed each time and is
  refused by the app on a `listen_only` port.
- One change at a time per unit (a lock); a second waits or is refused with "busy".
- Plain HTTP on one port (default 8080); behind the user's reverse proxy for HTTPS.

## Part 2: what it does

### Units
A list of units: host, address, board, firmware version and slot, uptime, whether it has an
update key (`/api/login` without `"update_key":false`), key state (none, ok, needs
password), last seen, last backup.

### Ports
- One table of every port on every unit (4 + 8 = 12 rows here): unit, port, mode, baud and
  format, local TCP port, `ip`, `listen_only`, `quiet_min`, `access`, and live counts
  (bytes each way, clients) refreshed every 10 s.
- Edits collect as pending changes per unit. Apply shows the `portN.…=` lines before and
  after, then sends them signed in batches (as `tools/n540.py load`).
- Port lines, including a port's extra address (`ip`), take effect at once (each batch is
  all-or-nothing; a refused batch shows the unit's message). Only the unit's own `net.` lines
  go on its two-minute trial (they come up in a restore): the app then waits for the unit to
  answer (by host name if its address changed), sends `POST /api/keep`, and if it cannot
  reach it in 100 s reports that the network settings will go back by themselves.

### Devices
- Per unit: its devices (profile, port, address, interval), latest readings and miss counts
  from `/api/devices`.
- Add, edit, remove with the same before/after and Apply.
- Find devices: one port at a time, confirmed each time, refused on `listen_only` ports;
  progress from `GET /api/devices` ("find").

### Backup and copy
- Backups: each unit's settings file (`GET /api/settings`) daily at `STOPBIT_BACKUP_AT`
  (default 03:30, the container's time zone, `TZ`), and on "Back up now". Stored as
  `/data/backups/<host>/<YYYY-MM-DDTHHMMSS>.txt`; the last `STOPBIT_KEEP` (default 30) per
  unit kept; a backup identical to the previous one is not stored again.
- View any backup; compare it with the unit's current settings (line diff).
- Restore to the same unit only: shows what would change, then applies it in the gateway's
  order (other lines, devices, network lines last), then trial and keep.
- Copy one port's setup from unit A port i to unit B port j: `porti.` lines rewritten as
  `portj.`; never `ip` (an address belongs to its unit); the local TCP port only if no other
  port on B uses it, else B's own is kept; optionally the port's devices too, renumbered
  into free device slots on B with their port changed to j. Shown as before/after, Apply.
  No whole-unit clone.

### Firmware
- A library of `app.bin` files uploaded to the app (`/data/firmware/<board>/<version>.bin`).
  A file is accepted only if it is an app image: magic `N5AP` (N540) or `N8AP` (N580) at
  0x2A0, a version string at 0x2A8; its board is taken from the magic. A file of one board is
  never offered to a unit of the other.
- Per unit: running version and slot, and its kept firmware (`/api/library`).
- Install: as the Firmware page and `tools/n540.py update`: `POST /install`, wait for the
  restart (boot count), check the version and slot, `POST /confirm`. "Both" installs one
  unit at a time and stops at the first failure. Rollback starts a kept image.
- A unit that has an update key gets a warning before an install: the file must come from a
  build with the owner's key, or `tools/n540.py update` stops working for that unit.
- Loader updates stay with the CLI (they need the update key, which the app never holds).

## Part 3: packaging, tests, delivery (decided by the controller)

### Settings (environment, in the stack)
`STOPBIT_SCAN` (ranges; empty: no scan, units by hand only), `STOPBIT_BACKUP_AT` (HH:MM, empty
to turn scheduled backups off), `STOPBIT_KEEP` (30), `STOPBIT_PORT` (8080), `STOPBIT_HOSTS`
(names the app answers to besides its IP addresses and localhost; any other Host is refused with
421, against DNS rebinding; added after review), `TZ`. Everything else is in `/data`.

### Container
- `python:3.12-slim`, the app copied in with `tools/stopbitlib.py`, runs as an unprivileged
  user, `HEALTHCHECK` on `/nonce`. No packages installed beyond the base image.
- `compose.yml`: the image, the port, a named volume for `/data`, the environment above,
  `restart: unless-stopped`. Default (bridge) networking: the scan reaches the LAN by its
  ranges; no host networking needed.

### Tests
- Unit tests (`manager/tests/`, run by `tests/host.sh`): signing and key derivation against
  known answers shared with the page's JS; settings batching; the port copy rewrite (`ip`
  dropped, TCP port conflict, devices renumbered); backup rotation and de-duplication;
  firmware image identity; the app sign-in (wrong signature, reused nonce, first-password
  only while none is set); request routing.
- Integration (`manager/tests/test_sim.py`, run in `tests.yml` after the simulator step):
  the app against the simulator: find it by scanning 127.0.0.1, add its key, read ports,
  change a port setting and see it on the unit, back up, restore, copy a port, install a
  firmware image and confirm it (if the simulator supports install; otherwise said so and
  left to the bench). The simulator gains an environment variable for its HTTP port so two
  can run (two units) if the plan needs it.
- The page: kept thin (it renders what the API returns). Its crypto (SHA-256, HMAC, PBKDF2,
  taken from the gateway page) is a separate file, `manager/web/crypto.js`, that the page
  loads; `manager/tests/crypto_kat.mjs` runs it under Node and checks the same known-answer
  vectors the Python tests use (sign-in key, request signature, password encryption). Run
  in CI (Node is on the runner) and by `tests/host.sh` when `node` is installed, skipped
  with a message otherwise.
- Docker: a `docker build` job in `tests.yml` (build only).

### Delivery
- `.github/workflows/manager.yml`: on a published release (and workflow_dispatch), build the
  image and push it to the repository's GitHub container registry as
  `ghcr.io/<owner>/stopbit-manager:<tag>` and `:latest` (permissions `packages: write` on
  that job only; actions pinned by SHA). Nothing runs until the branch is pushed and a release
  is published, both the user's decision.
- `manager/README.md` and a short section in the main README.

## Out of scope
HTTPS in the app itself; HA add-on packaging; MQTT discovery of units; loader updates; flash
dumps; TLS/ACME/MQTT settings pages (the units' own pages keep those); multi-user accounts.

## Risks
- The volume holds keys that give full control of every unit (the user's choice): Portainer
  admins and anyone with the host can read them. Documented.
- Plain HTTP: the app password never crosses the wire, but unit data does (as the gateways'
  own pages). Documented.
- The settings format is the gateways'; a firmware change to it needs the app to follow.
  Both live in one repo and CI tests the app against the simulator built from the same tree.
