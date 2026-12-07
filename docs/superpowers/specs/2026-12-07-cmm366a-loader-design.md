# CMM366A loader and network updates: design

Date: 2026-12-07. Stage 3, part 3 of bringing the CMM366A firmware (`cmm366a/`) up to Stopbit's
level. Part 1 (the CMM366A speaks Stopbit's protocol) is done. Part 2 (the Manager learns the
CMM366A) comes after this part.

## Goal

The CMM366A can be updated over the network, safely enough to live inside a generator set: a
failed or interrupted update never leaves it unable to start, and a new image that starts but
can't be reached over the network goes back to the old one by itself.

## Decisions already made (with the user)

- **Slot layout: two slots in place.** Each slot runs where it sits. Every version is linked
  twice, once per slot, and one update file carries both. The updater sends the half for the
  slot being written. Images can grow to 208 KB; today's is about 96 KB.
- **Who may install: a signed request,** as on a Stopbit gateway. The web password's key signs
  it, and the key never crosses the network. There is no separate image signature.
- **Scope: the command line now, the Manager next.** This part builds the loader, the install,
  confirm and rollback requests, `stopbitlib` support and `cmm366a/tools/update.py`. Part 2
  teaches the Manager the CMM366A, and its firmware panel then works through the same requests.
- **The page header** takes Stopbit's logo and look.
- **Who builds it:** this session. No board writes and no pushes without the user's go.

## Non-goals

- Replacing the loader over the network. Only USB DFU writes it.
- Image signatures, and keys other than the web password's.
- The Manager (part 2).
- The unit fetching updates by itself.
- HTTPS.
- Updating the WiFi module's own firmware.

## Flash layout

The STM32F205RE has 512 KB of flash in sectors of uneven size. Settings stay in the EEPROM, as
now.

| Sectors | Address | Size | Holds |
|---|---|---|---|
| 0 | `0x08000000` | 16 KB | the loader |
| 1 | `0x08004000` | 16 KB | slot A's record |
| 2 | `0x08008000` | 16 KB | slot B's record |
| 3 to 5 | `0x0800C000` | 208 KB | slot A (slot 0) |
| 6 and 7 | `0x08040000` | 256 KB | slot B (slot 1) |

An image must fit slot A, so the limit is 208 KB (212,992 bytes) for both of a version's builds.

## Slot records

Each slot's record sits at the start of its own sector. Words are little-endian.

| Offset | Field | |
|---|---|---|
| 0 | `magic` | `"CMSL"`, written last, so a record cut short by a power loss is no record |
| 4 | `seq` | one more than the highest `seq` of any intact slot when it was written |
| 8 | `size` | the image's length in bytes |
| 12 | `sha` | SHA-256 of the image, 32 bytes |
| 44 | `version` | the image's version, 24 bytes, NUL-padded |
| 128 | `attempt[3]` | one word for each start while unconfirmed |
| 140 | `confirmed` | the image has proved itself over the network |
| 144 | `dropped` | this slot is not to be started again (rollback, or the crash limit) |

- Each flag is a whole word, blank (`0xFFFFFFFF`) until it is written once to zero. A word that
  isn't blank counts as written. A word cut short by a power loss is then fail-safe: an attempt
  counts as used.
- Flags never need an erase. Only a new install erases a record, and only the spare slot's.

## The loader

The loader is in sector 0. It is at most 16 KB, has no network and no USB stack, and is written
only over USB DFU. Its identity block (below) has the magic `"CMLD"`.

### At every start

1. **USB recovery.** If backup register `BKP2R` holds the DFU request, the loader clears it and
   jumps to the ROM's USB bootloader before it touches anything else. The console's `dfu` sets
   the request and restarts. It replaces today's RAM flag, which the loader would wipe.
2. **Clocks.** It runs at 120 MHz, as the app does, so that checking an image takes about
   0.15 s, not 1 s.
3. **It picks a slot** (next section) and programs any flag the choice needs.
4. **It reports the choice** in backup register `BKP4R`: the slot, and how it was chosen. The
   crash count is in `BKP3R`. `BKP0R` and `BKP1R` stay the app's boot count.
5. **It starts the watchdog** at its longest timeout, about 32 s. The app shortens it to about
   2 s once its own start-up is done, as now (`main.c` waits because a stock EEPROM erase can
   take long). An image that hangs before that still resets.
6. **The jump.** It puts the clocks back to their reset state, turns off SysTick, and clears
   pending interrupts. Then it points `VTOR` at the slot, loads its stack pointer, and jumps.

### Choosing the slot

- **Intact:** the record's magic is right, its size is between 1 KB and the slot's size, and
  its version is printable. The image's identity block has the magic `"CMAP"`, its link address
  is the slot's address, and its end minus its start equals the record's size. The image's
  SHA-256 equals the record's. The SHA is checked at every start, only for the slots the choice
  needs, newest first.
- **Usable:** intact, not dropped, and either confirmed or with an attempt left.
- **The choice** is the usable slot with the highest `seq`.
- **Trial:** if the chosen slot isn't confirmed, one attempt word is written before the jump.
  An unconfirmed image therefore gets 3 starts. After that the other slot wins.
- **The crash limit:**
  - The crash count goes up by one at every start, and starts again at 0 after a power-on or
    brown-out reset.
  - The app sets it to 0 after 30 s up, and before any restart it makes on purpose (install,
    rollback, console `reset`).
  - When a start finds the count at 5 or more (5 starts in a row that didn't reach 30 s up),
    and the chosen slot is confirmed and the other slot is usable,
    the loader writes the chosen slot's `dropped` word, starts the other slot, and sets the
    count to 0.
  - A slot on trial needs no crash limit, because its attempts run out.
- **Last resort:** with no usable slot, the loader starts the intact slot with the highest
  `seq`, dropped or out of attempts. A unit with any good image keeps running something.
- **Nothing intact:** the loader jumps to the ROM's USB bootloader. A board without an app can
  then be flashed without the BOOT0 button.

The choice is plain C (`cmm366a/src/app/slots.c`), built into both the loader and the app, and
tested on the host. The app uses it to report the slots.

## Images and builds

- **Version:** taken as Stopbit's is. It is the release tag when built from one, else the short
  commit with `-dirty` for a changed tree, 1 to 23 characters, set when CMake configures.
  Today's fixed `"0.1.0-dev"` goes: two different builds must never share a version, because
  the Manager's library and `confirm_started` go by it.
- **Identity block:** every image has one at offset `0x2A0`, past the vector table, as on
  Stopbit's images. It holds `magic`, `link_addr` and `version[24]` (the fields
  `stopbitlib.image_identity` already reads), then `end`, the address just past the image.
- **The app is linked twice,** from the same objects: once for slot A at `0x0800C000` and once
  for slot B at `0x08040000`. The app sets `VTOR` to its own vector table, and knows its slot
  from its own link address.
- **Build outputs:**
  - `cmm366a-loader.bin`: the loader.
  - `cmm366a-update.bin`: the update file, slot A's image followed by slot B's. Its first bytes
    are slot A's image, so `image_identity` reads it as a CMM366A app of that version.
  - `cmm366a-factory.bin`: for USB, from `0x08000000`. It holds the loader padded to 16 KB,
    slot A's record (sequence 1, confirmed), a blank sector for slot B's record, then slot A's
    image. `flash_dfu.sh` writes it in one go. DfuSe erases the sectors it writes, so slot B is
    left with no record.
  - `cmm366a/tools/cmm_image.py` makes the update and factory files. A host test checks that
    the record it writes is read back by `slots.c`.
- **Build checks:** the loader is at most 16 KB, and each app image at most 208 KB.
- **`flash_dfu.sh`** writes only a file that starts with the loader (`"CMLD"` at `0x2A0`), or
  any file with `--any` (for `bringup.bin`). Written at `0x08000000`, an update file or a bare
  app leaves the board unable to start without the BOOT0 button.

## Installing over the network

### Requests

| Method, path | Signed | What |
|---|---|---|
| `POST /install/begin` | yes | empty body. Erases the spare slot, then answers `ok slot=N` |
| `POST /install` | yes | the image for slot N. Writes it, checks it, writes the record, answers `ok slot=N`, restarts |
| `POST /confirm` | yes | empty body. Confirms the running slot; `{"ok":true}` |
| `POST /rollback` | yes | `sha=<64 hex>`: back to the other slot; answers `ok slot=N`, restarts |
| `GET /api/library` | no | both slots' images |
| `GET /status` | no | gains `running_slot` (0 or 1), `slots`, `crashes`, `start` and `loader` |

Replies, errors and the signature follow part 1: errors are `{"ok":false,"error":"…"}` with
400, 401, 404, 409, 413 or 429.

### `POST /install/begin`

- **Refused with 409 when:**
  - the relay is on. An update restarts the unit, which releases the relay, and that may stop
    the generator. The message says to switch it off first.
  - the running image is unconfirmed. The spare slot holds its fallback, so the message says to
    confirm it or roll back first.
  - an install is already erasing or writing.
- **The spare slot** is the slot not running. Its record sector is erased first, so a slot half
  erased is never intact, then its image sectors.
- **One sector per main-loop pass,** each started only when the WiFi module has no command and
  no send in flight (`net_idle`). The module then expects no reply during the stall, and net's
  timeouts don't fire.
- **The reply waits** until the last sector is erased: about 2 s, at most about 5 s. Other
  requests are served between sectors. The slot then stays ready for `/install` for 5 minutes.

### `POST /install`

- **Before any of the body is taken:**
  - There must be a ready slot (else 409, "call /install/begin first").
  - `Content-Length` is required and at most the slot's size (else 413).
  - The signature is checked from the headers alone: the MAC covers the nonce, the method, the
    path and `X-Body-SHA256`. The nonce is used up, and the lockout counts as for any signed
    request. `src/lib/signreq` gains `signreq_check_mac`, the MAC part of `signreq_check`.
- **As the body arrives,** it is written into the slot and hashed. The HTTP parser hands a
  `POST /install` over after its headers, instead of holding the whole request in its 4 KB.
- **Its first 708 bytes (`0x2C4`)** must carry the magic `"CMAP"`, the slot's link address, and
  an `end` that matches `Content-Length`. If not: 400, and the connection is closed.
- **At the end:**
  - The body's SHA-256 must equal `X-Body-SHA256` (else 400).
  - The slot is read back and its hash must match (else 500).
  - Then the record is written: `seq` one higher than any intact slot's, unconfirmed, magic last.
  - The reply is `ok slot=N`. The crash count is set to 0, and the unit restarts once the reply
    has gone.
- **Stalls:** if the body stops for 30 s, the install is dropped. The slot keeps no record, and
  the running image carries on.

### `POST /confirm`, `POST /rollback`

- **`/confirm`** writes the running slot's `confirmed` word. If it's already confirmed, the reply
  is the same.
- **`/rollback`:**
  - The `sha` must be the other slot's, and that slot must be intact and confirmed: 404 for
    another SHA, 409 if the slot can't be started.
  - It is refused with 409 while the relay is on.
  - It writes the running slot's `dropped` word. That is a program, not an erase, so there's no
    power-loss window. Then it restarts, and the loader starts the other slot.
- **The Manager's flows** run unchanged: `install_app`, then `confirm_started`; for a rollback,
  `/rollback`, then `confirm_started`.

### What the unit reports

- **`/status`:**
  - `running_slot`: 0 for A, 1 for B.
  - `slots`: two of `{"valid","seq","version","confirmed","tries","dropped"}`, as on a Stopbit
    gateway plus `dropped`.
  - `crashes`: the crash count.
  - `start`: how the loader chose the slot: `normal`, `trial`, `fallback` or `last_resort`.
  - `loader`: the loader's version, read from its identity block.
  - Slot details are worked out at start and after each change, not on every request.
- **`/api/library`:** `{"spaces":2,"job":"idle|erase|ready|install","percent":N,"images":[…]}`,
  one entry per intact slot. Each entry is
  `{"version","size","seq","kept","tried","running","slot","sha","dropped"}`, where `kept` is
  confirmed and `tried` means an attempt was used. These are the N540's fields, without `added`.
- **`/api/status`** (the page's) gains the slot, whether it is on trial, and the UART overrun
  counts.

## Writing flash while the app runs

On this chip, any read of flash waits while flash is being erased or programmed. An erase takes
0.25 s to 2 s per sector, and the app runs from flash. So:

- `src/hw/flash.c` erases sectors and programs words. The code that starts an operation and
  waits for it runs from RAM, and feeds the watchdog while it waits. It writes 32 bits at a time
  (the board runs at 3.3 V).
- **What runs during a write:**
  - The vector table is copied to RAM at start, and `VTOR` points at the copy.
  - The handlers that must keep running live in RAM: SysTick (priority 0), and the module's and
    the RS485 line's UARTs (priority 1), with their ring code.
  - During each operation `BASEPRI` masks every interrupt numbered 2 and up, which today is only
    the USB console. The module's bytes then keep landing in their 2 KB ring, and none are lost.
- **What may be written,** checked in one place:
  - erase: only the spare slot's record sector and image sectors;
  - program: the spare slot's record and image, and the running slot's flag words.
  - Sector 0 is never written by the app.
- **Build check:** the RAM code must call and load nothing in flash. A script scans the
  disassembly of the RAM section.
- **Overrun counters:** for both UARTs, shown by the console's `status` and on `/api/status`.
  The board test expects them to stay at 0 through an install.
- **Speed:** programming takes about 4 ms per KB (16 µs a word). That is quicker than the module
  can deliver a KB over WiFi, and the ring covers the worst case.

## Tools

- **`tools/stopbitlib.py`:**
  - `MAGIC` gains `CMAP` (`("cmm366a","app")`) and `CMLD` (`("cmm366a","loader")`).
  - `cmm_split(img)` returns the two images of an update file, and checks each one's magic,
    link address and size.
  - `install_app(d, img)` on a CMM366A file calls `/install/begin`, then sends the half for the
    slot named. It returns the slot as before. N540 and N580 installs are unchanged.
- **`cmm366a/tools/update.py`:**
  - `update.py HOST FILE --password-file F` reads the salt from `/api/login`, derives the key,
    installs, waits for the restart, checks the version and the slot, and confirms.
  - `--no-confirm` stops before the confirm, for the trial test.
  - `update.py HOST --rollback --password-file F` rolls back to the other slot and confirms it.
  - It prints each step, never the password or the key.
- **The Manager:** not changed in this part. Part 2 adds `cmm366a` to its boards.

## The page

- **Header:**
  - Stopbit's logo (the inline SVG) and its favicon.
  - **Stopbit** as the name, with `CMM366A · <host>` under it.
  - The theme button and a link to the repository grouped as on Stopbit's page.
  - Sign out stays.
  - The same sizes, colours and phone layout as Stopbit's header (`web/index.html`, DESIGN.md).
- **The title** becomes "Stopbit CMM366A".
- **Content-Security-Policy** must allow `img-src data:` for the favicon.
- **Firmware line:** where the page shows the version, it adds the slot, and "on trial" with a
  pointer to `update.py` while unconfirmed. Installing from the page is left for later.

## Console

- **`fw`** shows both slots: version, `seq`, confirmed, attempts, dropped, which runs. It also
  shows the loader's version and how this start was chosen.
- **`dfu`** keeps its meaning, now through the loader.

## Testing

- **Host tests in C** (`cmm366a/tests/host.sh`; `src/lib` in the root `tests/host.sh`):
  - **slot choice:** every rule above. That covers newest usable, the 3 attempts, dropped, the
    crash limit dropping a confirmed slot, the last resort, and nothing intact. It also covers
    records cut short, a bad SHA, a wrong link address, a wrong magic, and sizes too small or
    too big.
  - **install:**
    - begin's refusals (relay on, on trial, busy);
    - erases only while the module is idle, and the record first;
    - the deferred reply;
    - writing as the body arrives, in uneven pieces;
    - the early refusals (identity block, size);
    - a hash that doesn't match;
    - a read-back that doesn't match (a fake flash flips a bit);
    - the 30 s stall;
    - the record's `seq`, and its magic written last;
    - confirm, and rollback with its refusals;
    - the address checks.
  - **HTTP:** a `POST /install` handed over after its headers, with a `Content-Length` up to
    256 KB.
  - **`signreq_check_mac`:** known answers from `stopbitlib`.
  - **The records `cmm_image.py` writes,** read by `slots.c`.
- **Python:** `cmm_split` and `install_app` against a fake unit, and the N540 path unchanged.
- **CI:** the `cmm366a` job builds the loader, both links and both files, and runs the size and
  RAM-code checks.
- **On the board, each flash with the user's go:**
  1. The factory file over USB. Settings, the web password and the boot count are kept.
  2. `update.py` to slot B, then confirm. Record the erase and upload times, and the overrun
     counters. Run the port 502 and page probes throughout.
  3. `update.py` back to slot A.
  4. A rollback.
  5. An install with `--no-confirm` and three restarts: back to the old slot.
  6. A build that fails right after it starts (a test option, like `FW_TEST_HANG`): back to the
     old slot after its 3 attempts.
  7. The crash limit: a confirmed image made to hang 5 times in a row within 30 s of starting
     is dropped, and the other slot starts.
  8. An upload cut off part way, then a restart: the old image runs.
  9. The loader's time from reset to the app.

## Rollout (each step with the user's go)

1. Every test passes locally and in CI.
2. Flash the factory file over USB. From then on the board updates over the network.
3. The board tests above.
4. README (build outputs, flashing, updating, safety) and NOTES.
5. Push. Then part 2.

## Risks

- **A loader bug found after the board is in the generator** needs a visit with USB. Keep the
  loader small, test every rule on the host, and run every failure path on the bench first.
- **A RAM handler that touches flash** would lose module bytes during writes, without any sign
  but the overrun counters. The build check and the board test cover it.
- **The 208 KB limit** is fixed once the loader is in. Today's image is about 96 KB.
- **Programming's worst case** (100 µs a word, about 25 ms per KB) is close to the module's
  fastest delivery. The 2 KB ring absorbs it, and the overrun counters would show it.
- **Flash wear:** about 10,000 erases per sector. Updates are rare.
