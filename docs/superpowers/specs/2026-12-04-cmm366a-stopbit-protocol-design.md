# CMM366A speaks Stopbit's protocol: design

Date: 2026-12-04. Stage 3, part 1 of bringing the CMM366A firmware (`cmm366a/`) up to Stopbit's
level. Stage 1 moved the CMM366A into this repository; stage 2 made `src/lib` the one copy of
the plain C both firmwares share.

Stage 3 has three parts, each with its own spec, plan and go-ahead:

1. **This one:** the CMM366A speaks Stopbit's protocol. It uses keys and signed requests, it
   answers the endpoints the Manager needs, and settings are lines.
2. The Manager learns the CMM366A: discovery, sign-in, a CMM366A card, and settings backup,
   restore and copy.
3. A CMM366A loader with signed network updates, and the Manager's firmware panel for it.

## Goal

The web password never crosses the network, and the CMM366A answers the same protocol as a
Stopbit gateway, so that `tools/stopbitlib.py`, which the Manager is built on, can sign in to
it, read it and change its settings. Part 2 should need no further firmware change.

## Decisions already made (with the user)

- **Approach: option 1.** The protocol's plain-C parts go in `src/lib`, used by the CMM366A only
  for now. The gateway firmware keeps its own code in `src/http/http.c` and `src/app/api.c`,
  so nothing changes on the live N540. Moving the gateway onto the shared module is a later,
  separate change.
- **The password after the update: option A.** The CMM366A forgets its current web password,
  and the user sets it again once over USB with `webpass`. The first password stays USB-only.
  There is no first-password window over the network.
- **Who builds it:** one Claude session builds all of stage 3. The session that wrote the
  CMM366A firmware answers questions about it and does not edit `cmm366a/` meanwhile.

## Non-goals

- Firmware updates over the network (part 3). `running_slot` is always 0 until then.
- Manager changes (part 2).
- Changing the gateway firmware's request handling.
- HTTPS. The protocol protects the password and the integrity of changes; it does not hide
  what is read or written, as on a Stopbit gateway without TLS.
- Setting WiFi, the module's baud rate, or the HTTP and Modbus TCP ports over the network.

## The protocol

This is exactly what `tools/stopbitlib.py` implements; the tests check against it.

- **Key:** PBKDF2-HMAC-SHA256(password, salt, 30000 rounds), 32 bytes. The salt is the unit's
  16 random bytes, made when the password is set. The unit stores the salt and the key, never the
  password.
- **Nonce:** `GET /nonce` returns 32 hex characters and a newline. There is one nonce at a time.
  It is handed out until a signed request succeeds, then replaced. A refused request does not
  use it up.
- **Signed request:**
  - `X-Body-SHA256` = hex SHA-256 of the body.
  - `X-Auth` = hex HMAC-SHA256(key, nonce `"\n"` METHOD `" "` path `"\n"` X-Body-SHA256).
  - Both headers are required. The body hash is checked against the body before the request is
    acted on.
- **Secrets in a body** are XORed with pads, each pad being HMAC-SHA256(key, label ‖ nonce):
  - A new key, in `POST /api/password` (`salt=<32 hex>\nkey=<64 hex>`): label `"newkey\n"`.
  - The MQTT password, as a `mqtt_pass_enc=<128 hex>` line in `POST /api/config`: 64 bytes,
    zero-padded, with labels `"mqttpw0\n"` (bytes 0 to 31) and `"mqttpw1\n"` (bytes 32 to 63).
    This matches Stopbit's `mqtt.password_enc`. The plain text must be printable, 1 to 63
    bytes, and zero-padded. The page's MQTT password box takes at most 63 characters; the
    console still takes 64.

## The shared module, in `src/lib`

It is plain C with no chip, board or network code, like the rest of `src/lib`.

**`signreq.[ch]`: checking requests, and pads.**

```c
typedef enum { SIGNREQ_OK, SIGNREQ_MALFORMED, SIGNREQ_BODY_MISMATCH, SIGNREQ_BAD_MAC } signreq_t;
/* x_auth and x_body_sha256 are the header values (NULL if absent). Constant-time compare. */
signreq_t signreq_check(const uint8_t key[32], const char *nonce, const char *method,
                        const char *path, const char *x_auth, const char *x_body_sha256,
                        const uint8_t *body, size_t body_len);
/* out = HMAC-SHA256(key, label || nonce). */
void signreq_pad(const uint8_t key[32], const char *label, const char *nonce, uint8_t out[32]);
```

It builds on `sha256.c`'s `hmac_sha256`, `sha256_*` and `ct_equal`. `sha256.c` does not change,
so the N540 loader's bytes don't move.

**`pbkdf2.[ch]`: PBKDF2-HMAC-SHA256 run in slices**, one 32-byte block:

```c
typedef struct { ... } pbkdf2_t;          /* the precomputed inner and outer HMAC states, U, T, rounds left */
void pbkdf2_start(pbkdf2_t *p, const uint8_t *pw, size_t pw_len,
                  const uint8_t *salt, size_t salt_len, uint32_t rounds);
bool pbkdf2_step(pbkdf2_t *p, uint32_t max_rounds);   /* true once all rounds are done */
void pbkdf2_finish(pbkdf2_t *p, uint8_t out[32]);     /* the key; wipes *p */
```

- The HMAC key (the password) may be any length; one longer than 64 bytes is hashed first.
- Each round costs two SHA-256 compressions, because the HMAC states are computed once in
  `pbkdf2_start`.

**Tests** (`tests/test_signreq.c`, `tests/test_pbkdf2.c`, run by the root `tests/host.sh`):

- Known answers computed with `tools/stopbitlib.py` (`derive`, `sign_headers`) and its pad
  formula. Each test file's header gives the command that recomputed them.
- PBKDF2: the RFC 7914 test vector (`passwd`/`salt`, 1 round) and a 30000-round case from
  `stopbitlib.derive`. The result is the same in 1 slice, in slices of 1 round, and in uneven
  slices.
- `signreq_check` refuses: a missing header, a header that isn't 64 hex characters, a body that
  doesn't match its hash, a wrong nonce, a wrong method or path, and each single-bit change of
  the MAC.

## The CMM366A firmware

### Routes

| Method, path | Signed | What |
|---|---|---|
| `GET /` | no | the page (gzip), as now |
| `GET /api/status` | no | the page's live status, as now |
| `GET /status` | no | `{"mode":"app","board":"cmm366a","version":…,"host":…,"mac":…,"ip":…,"uptime_ms":…,"boots":…,"running_slot":0}` |
| `GET /nonce` | no | the nonce |
| `GET /api/login` | no | `{"password_set":…,"salt":"<32 hex or empty>","update_key":false}` |
| `GET /api/hardware` | no | `{"board":"cmm366a","mcu":"STM32F205RE","wifi":"EMC3290"}` |
| `GET /api/config` | no | the settings as a JSON object, for the page (today's `GET /api/settings` reply) |
| `GET /api/settings` | no | `{"text":"name=value\n…"}`: every setting the network may change, never a secret |
| `POST /api/check` | yes | `{}`: the key is right |
| `POST /api/config` | yes | `name=value` lines (see below); `{"ok":true}`. Nothing is saved if nothing changes. |
| `POST /api/password` | yes | `salt=…\nkey=…` (see above); `{}` |
| `POST /api/relay` | yes | body `on` or `off`; `{"on":…}`, or 409 while `relay_control` is off |

- **Errors:** 400 (bad lines; the body names the line and why), 401 (a missing or bad
  signature), 404, 405, 409, 413 (too big), 429 (locked out).
- **Error bodies** are `{"ok":false,"error":"…"}`, as the page expects today.
- **Gone:** the form posts that carry the password (`POST /api/settings`, and today's
  `/api/password` and `/api/relay` forms).

### Settings lines

- **Names:** the CMM366A's own, as `cfg_set` and the console use them.
- **Settable over the network:** `writers`, `line`, `rs485_baud`, `rs485_format`,
  `rs485_timeout_ms`, `rs485_turn_ms`, `mqtt_host`, `mqtt_port`, `mqtt_user`, `mqtt_prefix`,
  `poll`, `poll_s`, `poll_unit`, `relay_control`, `input1`, `input2`, `usb_power`. The MQTT
  password goes only as `mqtt_pass_enc`.
- **USB only:** `wifi_ssid`, `wifi_pass`, `module_baud`, `http_port` and `mbtcp_port` are
  refused with 400, naming the line. A change to one of these would cut the connection it came
  in on, and its reply would be lost.
- **All or nothing:** every line is checked against a copy of the settings, and the copy is
  saved and applied once, only if every line is good.
- **Format:** an empty line or one starting with `#` is skipped. A name that appears twice
  counts as a bad line.
- **`GET /api/settings`** lists the settable names in the order above, one line each, values
  as the console shows them, so that its text posted back changes nothing.
- **Size:** the longest possible `/api/settings` reply (a full `writers` list and the longest
  MQTT host, user and prefix) must fit the existing reply limits: `http_respond`'s 1536-byte
  JSON scratch and `REPLY_MAX` 1600. A test checks this. Raising those limits would also mean
  revisiting `NET_BROKER_KEEP` (net.h).

### HTTP

- The parser keeps `X-Auth` and `X-Body-SHA256`, each 64 hex characters, besides
  `Content-Length`. Any other header is still skipped.
- `HTTP_REQ_MAX` goes from 2048 to 4096. That is about 8 KB more RAM over the four web slots,
  with about 70 KB free.
- **Nonce:** 16 bytes from the hardware RNG, as hex. A nonce is made on the first
  `GET /nonce` after the last one was used. If the RNG fails, the reply is 503.
- **Lockout, kept as now:**
  - 5 bad signatures in a row lock signed requests for 60 s.
  - While locked, a signed request gets 429 without any HMAC being computed.
  - A good signature resets the count.
  - The nonce is not used up by a refused request.
  - When a lock ends, the nonce is dropped, so a request refused during the lock can't be
    replayed after it; the next `GET /nonce` makes a new one.
- **Wipes, kept:** request buffers are wiped after use and on close, because a config body may
  hold the encrypted MQTT password and a password body the encrypted key. The settings copy,
  the pads and the decrypted values are wiped once used.

### Identity and boots

- **`host`:** `cmm366a-` followed by 6 hex digits, from the same FNV-1a hash of the chip's
  96-bit ID that makes the Home Assistant node id (`cmm366a_` followed by the same digits).
- **`mac`:** a locally administered unicast address: `02:` followed by the first 5 bytes of
  SHA-256 of the chip's 96-bit ID. The firmware cannot ask the WiFi module for its
  MAC: `AT+WMAC`'s reply has never been seen. This address is stable across reflashes and module
  swaps, and the Manager only uses it as an identity.
- **`boots`:**
  - RTC backup registers BKP0R (count) and BKP1R (its complement), written at start once
    PWREN and DBP are set.
  - A mismatch means the backup domain was lost; the count then restarts at 1, and
    `/api/status` shows `"boots_lost":true` until the next restart. This includes the very
    first start of this firmware, when nothing has been counted yet.
  - `/api/status` also gains `"boots"`.
  - Nonces never depend on it.
- **Privacy:** the real board's host, MAC and node id never go in the repository. Tests and docs
  use made-up ones.

### Storage

- `CFG_VERSION` goes from 7 to 8, and the payload grows by 32 bytes: the PBKDF2 key, `web_key`,
  is appended after `usb_power`. All zero means no web password is set.
- Version 7's 32 hash bytes are kept in place and written as zeros. Fields are only ever
  appended (config.h), so version 7 firmware still reads a version 8 slot; it then sees no web
  password, rather than a key it would misread.
- A slot of version 7 or older loads with the salt and key cleared, and so no web password.
  Everything else in the EEPROM layout is unchanged.

### Console

- `webpass`, `webpass new` and `webpass off` keep their meaning and output.
- **Slices:**
  - `webpass` starts a job that the main loop advances by about 120 rounds per pass (about 5 ms;
    to be tuned with `board_us()`), between the other pollers.
  - It prints "deriving the key…", then "web password set" with the time taken and the
    longest slice.
  - The console holds its prompt, and reads no input, until the key is done. So
    `tools/console.py --webpass-from FILE save` saves only after the key exists.
  - A second `webpass` while one runs is refused.
- **Wipes:** the typed password is copied into the job, because `console.c` wipes its line
  buffer after the callback. The copy is wiped once the HMAC states are made, and the job state
  is wiped when it finishes.
- **Why slices:**
  - The watchdog can fire after 1.4 s.
  - The WiFi module's 2 KB receive ring overflows within about 44 ms at 460800 baud.
  - The gateway's clients expect replies in time.

  PBKDF2 at 30000 rounds is expected to take 1.2 to 2.5 s in all, measured on the board.

## The page (`cmm366a/web/index.html`)

- **Crypto:** SHA-256, HMAC and PBKDF2 in plain JavaScript, the same functions as Stopbit's page.
  Browsers offer no `crypto.subtle` on plain HTTP. Salts come from `crypto.getRandomValues`.
- **Signing in:**
  - The page reads `/api/login`, derives the key from the typed password, confirms it with a
    signed `POST /api/check`, then keeps it in `sessionStorage` until **Sign out** or the tab
    closes.
  - With no password set, the page says to use `webpass` over USB, as now.
- **Reading needs no sign-in.** Status and the current settings show without it. A Save while
  signed out asks for the password first.
- **Saving:**
  - Each Save sends its section's settings as lines to `POST /api/config`.
  - A typed MQTT password goes as `mqtt_pass_enc`; an empty box keeps it.
  - The relay buttons use `POST /api/relay`.
- **Changing the password:** a new password, typed twice. The browser makes a new salt and key,
  and sends the key XORed with the old key's pad. The page then keeps the new key.
- **Messages:**
  - 401: the sign-in is no longer valid, and the page asks again.
  - 429: too many tries, wait a minute.
  - 400: the unit's reason.
- **Retry:** a request is signed with a fresh nonce each time. On a 401 the page fetches
  `/nonce` again. If the nonce changed, another client took it, and the request is retried once
  with the new one. If it is the same, the key is wrong, and the page asks for the password
  again: one bad signature per wrong password, not two.
- **Size:** the page grows by about 3 KB (gzip). That is not a problem for flash; a bigger page
  holds a web slot a little longer.

## Testing

- **Host tests in C** (`cmm366a/tests/host.sh` for the CMM366A parts; root `tests/host.sh` for
  `src/lib`):
  - the HTTP parser with the new headers;
  - routing: open versus signed, a reused nonce, a wrong body hash, a bad MAC, the lockout and
    its end, 429 without HMAC work;
  - settings lines: all or nothing, the USB-only names, a duplicate name, comments,
    `mqtt_pass_enc`, and `GET /api/settings` text posted back changing nothing;
  - `/api/password`;
  - a version-7 slot loading with no password;
  - the shape of the `/status`, `/api/login` and `/api/hardware` replies;
  - the longest `/api/settings` reply fitting;
  - the console's sliced `webpass` giving the same key as `stopbitlib.derive`.
- **Page crypto:** a Node known-answer test against `stopbitlib` values, run against the
  page's own script. It goes in the `cmm366a` CI job.
- **On the board:** a script, `cmm366a/tools/protocol_check.py`, using `tools/stopbitlib.py`.
  - It reads `/status`, `/api/login`, `/api/hardware` and `/api/settings`, and gets a 401 for an
    unsigned or wrongly signed POST.
  - With the key, it posts `/api/check`, posts `/api/settings`' text back unchanged, and changes
    `poll_s` and restores it.
  - It reads the password from a file named on the command line, which it never prints.

## Rollout (each step with the user's go)

1. Every test passes locally and in CI.
2. Flash over USB DFU, as today. The settings stay; the web password is cleared by the version
   change.
3. The user sets the web password with `webpass` over USB, or with `tools/console.py
   --webpass-from FILE` and a mode-0600 file the user writes. Claude never sees it.
4. Sign in on the page and save one setting.
5. Run `protocol_check.py` with the user's password file.
6. Update the CMM366A README (the page, the API, the safety notes) and NOTES. Then part 2.

## Risks

- **PBKDF2 time on the board** is an estimate. If slices of about 5 ms prove too long, use
  smaller ones; the total time doesn't matter.
- **A `/api/settings` reply too big** for the reply limits. The size test catches it. If it
  happens, the reply goes out in parts rather than the limits being raised, because of
  `NET_BROKER_KEEP`.
- **The page and the Manager sharing one nonce:** one of them gets a 401 and retries, as on a
  gateway.
