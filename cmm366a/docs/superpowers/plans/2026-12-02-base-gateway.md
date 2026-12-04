# CMM366A Base + Modbus TCP Gateway + Settings Page: Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development
> (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use
> checkbox (`- [ ]`) syntax for tracking.

**Goal:** Firmware for the CMM366A-WiFi (STM32F205RET6 + MXCHIP EMC3290-S) that bridges
Modbus TCP over WiFi to Modbus RTU on its RS485 port. Writes are allowed only from listed IPs.
It has a password-protected settings page and a USB console.

**Architecture:** one bare-metal main loop, no OS, with small polled state machines.
- **Pure units** (protocol parsers, config, auth, Modbus, the module driver logic) are plain C11
  with no hardware access. They are tested on the Mac with ASan/UBSan.
- **Hardware units** (board, uart, i2c, usb) are thin and tested on the board with the Mac
  tools.
- Stopbit's `modbus`, `acl` and `sha256` are reused.

**Tech stack:**
- C11, Arm GNU toolchain 15.3, CMake + Ninja;
- CMSIS (cmsis_core v5.9.0, cmsis-device-f2 v2.2.6), TinyUSB 0.21.0 (CDC);
- Python 3 stdlib tools on the Mac.

**Spec:** `docs/superpowers/specs/2026-12-02-base-gateway-design.md`. Read it. Hardware facts
are in `NOTES.md` (sections "Pin map" and "The WiFi module on the hardware").

## Global constraints

- **Safety:**
  - The firmware never sends a Modbus request of its own in project 1.
  - It never drives PC0 (relay). It keeps PC8 high (USB host 5 V off).
  - It never touches option bytes, RDP or the ROM bootloader.
  - Tests send writes only to the Mac's fake controller (`tools/rs485.py serve --writes`).
- **Write list semantics:** a client may write only if its IP matches an entry. **An empty list
  lets nobody write.**
- **Reads** are function codes 1, 2, 3, 4 and 43/14. Everything else is a write.
- **Secrets:**
  - Never print, log or commit the WiFi password or the web password. The console never echoes them.
  - `secrets/` and `dumps/` stay gitignored.
  - No LAN addresses, host names, MACs, serials, UIDs or home-directory paths in the repo. Run
    `tools/privacy_grep.sh` before each commit (Task 1 creates it).
- **Code style:** C11, `-Wall -Wextra`, no warnings. 4-space indent. One unit per `.c`/`.h`, with
  a header comment saying what it is for. No dynamic allocation.
- **Module facts** (NOTES.md): send with `AT+CIPSEND=<server id>,<rport>,<len>\r` → `>` → raw
  bytes → `OK`, at most 1024 bytes. Data comes as `+CIPEVENT:SOCKET,0,<rport>,<len>,<bytes>\r\n`.
  Clients come as `+CIPEVENT:CLIENT,CONNECTED|CLOSED,<ip>,<rport>`; the event names no server,
  and data may come before CONNECTED. At most 8 clients. Pause (probe with `AT`) after
  `CIPSTART`/`CIPSTOP`.
- **Flash budget:** the app stays under 256 KB; RAM under 64 KB.
- **Commits:** frequent, with these trailer lines:
  ```
  Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
  Claude-Session: https://claude.ai/code/session_01Hdxzpnf6zmRYtPrhGtrXmR
  ```

## File structure

```
src/lib/      from Stopbit (Apache-2.0), pure: modbus.[ch] acl.[ch] sha256.[ch], plus ip4.[ch]
src/app/      pure logic: config.[ch] at.[ch] net.[ch] gateway.[ch] http.[ch] auth.[ch]
              glue: console.[ch] main.c web.[ch] (serves the generated page)
src/hw/       hardware: board.[ch] uart.[ch] i2c.[ch] eeprom.[ch] rng.[ch]
              usb_descriptors.c tusb_config.h
web/index.html          the settings page (one file, inline CSS + JS)
tests/host.sh           builds and runs every host test with ASan/UBSan
tests/test_*.c          host tests; tests/data/*.txt recorded module transcripts
tools/embed_web.py      web/index.html -> gzip -> C array header (build step)
tools/mbtcp.py          Modbus TCP client for on-target tests
tools/privacy_grep.sh   repo hygiene check
```
`bringup/` stays as is (separate target).

---

### Task 1: Host test harness, Stopbit libraries, privacy check

**Files:**
- Create: `src/lib/modbus.c`, `src/lib/modbus.h`, `src/lib/acl.c`, `src/lib/acl.h`, `src/lib/sha256.c`, `src/lib/sha256.h`, `src/lib/ip4.c`, `src/lib/ip4.h`
- Create: `tests/host.sh`, `tests/test_modbus.c`, `tests/test_acl.c`, `tests/test_sha256.c`
- Create: `tools/privacy_grep.sh`

**Interfaces:**
- Produces: exactly Stopbit's APIs (see Stopbit's `src/app/modbus.h`, `acl.h`,
  `src/common/sha256.h`), plus:
  ```c
  /* ip4.h — dotted IPv4 text <-> uint32_t in network byte order (as acl.c expects). */
  bool ip4_parse(const char *s, uint32_t *out);   /* "a.b.c.d", each 0-255, no extras */
  void ip4_fmt(uint32_t ip, char out[16]);
  ```

- [ ] **Step 1:** Copy these files from Stopbit's source: `src/app/modbus.[ch]`,
  `src/app/acl.[ch]`, `src/common/sha256.[ch]`, `tests/test_modbus.c`, `tests/test_acl.c`.
  - Add to the top of each copied file: `/* From Overwatt/stopbit (Apache-2.0). */`
  - In `acl.c`, replace `#include "cfg.h"` with `#include "ip4.h"`.
  - Copy `ip4_parse` and `ip4_fmt` from Stopbit's `src/app/cfg.c` into `src/lib/ip4.c`
    (find them with `grep -n 'ip4_'` in Stopbit's `src/app/cfg.c`).
  - If `test_acl.c` uses other `cfg` functions, drop those test cases. Keep every
    `acl_parse`/`acl_role`/`acl_text`/`acl_valid` case.
- [ ] **Step 2:** Write `tests/test_sha256.c`:
  - SHA-256 of `""` must be `e3b0c442...b855`, and of `"abc"` must be `ba7816bf...15ad`.
  - HMAC-SHA256 per RFC 4231 test case 2: key `"Jefe"`, padded to 32 bytes with zeros because
    the API takes a 32-byte key. The data is `"what do ya want for nothing?"`; the expected
    value is computed with Python's `hmac` using the same zero-padded key.
  - `ct_equal` for equal and unequal buffers.
- [ ] **Step 3:** Write `tests/host.sh`, modelled on Stopbit's `tests/host.sh`:
  - `CC=${CC:-cc}`, sanitizer flags `-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra`;
  - output dir `${TMPDIR:-/tmp}/cmmhost`;
  - a `t name flags... sources...` function. Add lines:
    ```sh
    t modbus -Isrc/lib tests/test_modbus.c src/lib/modbus.c
    t acl    -Isrc/lib tests/test_acl.c src/lib/acl.c src/lib/ip4.c
    t sha256 -Isrc/lib tests/test_sha256.c src/lib/sha256.c
    ```
  - It exits non-zero if any test fails.
- [ ] **Step 4:** Run `tests/host.sh`. Expected: three lines ending in OK or PASS, and exit 0.
  Fix only build issues (missing includes); never change Modbus behaviour.
- [ ] **Step 5:** Write `tools/privacy_grep.sh`.
  - It greps the files staged for commit for:
    - LAN addresses (`10\.[0-9]+\.[0-9]+\.[0-9]+`, `192\.168\.`, `172\.(1[6-9]|2[0-9]|3[01])\.`);
    - absolute home-directory paths;
    - the private names listed in `secrets/private-names` (host names);
    - 12-hex-digit MACs;
    - the strings in `secrets/wifi` (values only, read at run time, never printed).
  - Documentation addresses `192.0.2.x`, `198.51.100.x` and `203.0.113.x` are allowed.
  - It prints `file:line` for a hit, without printing the matched secret, and exits non-zero.
- [ ] **Step 6:** Commit: `git add src/lib tests tools/privacy_grep.sh && tools/privacy_grep.sh && git commit`.

---

### Task 2: `config`: settings, defaults, validation, slot encoding

**Files:**
- Create: `src/app/config.h`, `src/app/config.c`, `tests/test_config.c`
- Modify: `tests/host.sh`, adding `t config -Isrc/lib -Isrc/app tests/test_config.c src/app/config.c src/lib/acl.c src/lib/ip4.c`

**Interfaces:**
- Consumes: `acl_t`, `acl_parse`, `acl_text`, `acl_valid` (Task 1).
- Produces:
```c
/* config.h — the settings: defaults, checks, the EEPROM slot format, and named access for the
 * console and the web page. Pure C. */
#define CFG_SSID_MAX   32
#define CFG_PASS_MAX   64
#define CFG_SLOT_SIZE  1024
#define CFG_MAGIC      0x434D4D31u      /* "CMM1" */
#define CFG_VERSION    1
enum { CFG_8N1, CFG_8E1, CFG_8O1, CFG_8N2 };
typedef struct {
    char     wifi_ssid[CFG_SSID_MAX + 1];
    char     wifi_pass[CFG_PASS_MAX + 1];
    uint8_t  web_salt[16];
    uint8_t  web_hash[32];          /* all zero: no web password set */
    acl_t    writers;               /* entries all have write=1; n == 0: nobody may write */
    uint32_t rs485_baud;            /* 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200 */
    uint8_t  rs485_format;          /* CFG_8N1 .. CFG_8N2 */
    uint16_t rs485_timeout_ms;      /* 50..5000 */
    uint16_t rs485_turn_ms;         /* 0..1000: quiet on the line before each request */
    uint16_t mbtcp_port;            /* 1..65535, default 502 */
    uint16_t http_port;             /* 1..65535, default 80, != mbtcp_port */
    uint32_t module_baud;           /* 115200 or 460800 */
} cfg_t;
void     cfg_defaults(cfg_t *c);    /* empty WiFi, no web password, empty writers, 9600 8N1,
                                       1000 ms, 0 ms, 502, 80, 115200 */
bool     cfg_valid(const cfg_t *c);
uint32_t cfg_crc32(const void *d, size_t n);   /* IEEE 802.3 (zlib's crc32) */
/* Slot: magic u32, version u16, length u16, seq u32, payload, crc32 u32 over everything before
 * it. Little-endian, field by field (never memcpy of the struct). Unused bytes 0xFF. */
void     cfg_encode(const cfg_t *c, uint32_t seq, uint8_t out[CFG_SLOT_SIZE]);
bool     cfg_decode(const uint8_t in[CFG_SLOT_SIZE], cfg_t *c, uint32_t *seq); /* also cfg_valid */
/* Both slots as read: 0 or 1 for the one used (higher seq wins; a seq wrap is fine with
 * serial-number arithmetic), -1 if neither is valid (then *c = defaults, *seq = 0). */
int      cfg_pick(const uint8_t a[CFG_SLOT_SIZE], const uint8_t b[CFG_SLOT_SIZE], cfg_t *c, uint32_t *seq);
/* Named settings for console and web: "writers", "rs485_baud", "rs485_format" (8N1 8E1 8O1
 * 8N2), "rs485_timeout_ms", "rs485_turn_ms", "mbtcp_port", "http_port", "module_baud",
 * "wifi_ssid", "wifi_pass". writers text: comma-separated addresses or a.b.c.d/nn subnets,
 * e.g. "192.0.2.10, 192.0.2.0/24"; "" or "none" clears. On error *c is unchanged and err
 * says why. */
bool     cfg_set(cfg_t *c, const char *name, const char *value, char *err, size_t errlen);
/* One "name value" line per setting for display, never wifi_pass or the web hash
 * (wifi_pass shows as "set" or "not set"; the web password likewise as "web_password"). */
void     cfg_show(const cfg_t *c, void (*line)(void *ctx, const char *text), void *ctx);
/* writers as text: "192.0.2.10, 192.0.2.0/24" (no role words), or "" when empty. */
void     cfg_writers_text(const cfg_t *c, char out[ACL_TEXT]);
```

- [ ] **Step 1: Write the failing tests.** `tests/test_config.c` with `assert`, covering:
  1. defaults are valid and match the comment above;
  2. encode → decode round-trips every field, and the seq;
  3. flipping any single byte of the encoded slot (loop over all 1024) makes decode fail or
     yields identical settings. Only bytes inside magic..crc matter; the 0xFF tail is ignored
     only after the length;
  4. cfg_pick:
     - both valid → higher seq;
     - seq 0xFFFFFFFF vs 0 → the 0 one (wrap);
     - one corrupt → the other;
     - both corrupt → -1 and defaults;
     - all-0xFF (erased) → -1;
  5. cfg_set:
     - `writers "192.0.2.10, 192.0.2.0/24"` → n=2, both write=1;
     - `writers "none"` → n=0;
     - `writers "192.0.2.300"` → false and unchanged;
     - `rs485_baud 9601` → false;
     - `rs485_format 8E1` → CFG_8E1;
     - `http_port 502` (equal to mbtcp) → false;
     - `wifi_ssid` of 33 chars → false;
     - `wifi_pass` of 64 chars → true;
  6. cfg_show output contains no `wifi_pass` value and no hash bytes.
- [ ] **Step 2:** Run `tests/host.sh`. Expected: `config: BUILD FAILED` (no config.c yet).
- [ ] **Step 3: Implement `config.c`.**
  - Serialise with `put_u8/u16/u32/bytes` helpers into the slot.
  - The payload order is the struct order. Strings take fixed widths (33 and 65). writers
    takes a u32 n, then 8 × (u32 ip, u8 bits, u8 write).
  - `cfg_set` for writers builds the text "<addr> write, <addr> write" and calls `acl_parse`.
- [ ] **Step 4:** Run `tests/host.sh`. Expected: `config: OK`, with the others still OK.
- [ ] **Step 5:** Commit.

---

### Task 3: `at`: the module byte-stream parser

**Files:**
- Create: `src/app/at.h`, `src/app/at.c`, `tests/test_at.c`, `tests/data/at_session.txt`
- Modify: `tests/host.sh`, adding `t at -Isrc/lib -Isrc/app tests/test_at.c src/app/at.c src/lib/ip4.c`

**Interfaces:**
- Produces:
```c
/* at.h — the MXCHIP AT byte stream from the module, split into events. Pure C.
 * Lines end in \r or \n (empty lines ignored). A '>' at the start of a line is the send prompt
 * (no line end follows it). "+CIPEVENT:SOCKET,..." carries raw bytes, counted by length. */
#define AT_LINE_MAX 256
#define AT_DATA_MAX 1100
typedef enum {
    AT_OK, AT_ERROR, AT_PROMPT, AT_LINE,           /* LINE: any other line, text in data/len */
    AT_DATA,                                       /* rport, data, len */
    AT_CONNECTED, AT_CLOSED,                       /* ip, rport */
    AT_STATION_UP, AT_STATION_DOWN,
    AT_OVERFLOW                                    /* a line or data too long: dropped */
} at_kind_t;
typedef struct {
    at_kind_t kind;
    uint8_t   id;        /* DATA: the socket id the module gave (0 for server clients) */
    uint16_t  rport;
    uint32_t  ip;        /* network order */
    const uint8_t *data; /* LINE: text without the line end, NUL-terminated; DATA: bytes */
    uint16_t  len;
} at_event_t;
typedef void (*at_cb_t)(void *ctx, const at_event_t *ev);
typedef struct {
    uint8_t  buf[AT_DATA_MAX + 1];
    uint16_t n;
    uint16_t want;          /* DATA bytes still to read */
    uint16_t rport;
    uint8_t  id;
    uint8_t  mode;          /* internal */
    uint8_t  client_ids;    /* bit i: socket id i is a tcp_client (SOCKET,<id>,<len>, form).
                               Project 1 uses none: every SOCKET event is the server form
                               SOCKET,<id>,<rport>,<len>, */
    uint32_t overflows;
} at_rx_t;
void at_rx_init(at_rx_t *r);
void at_rx_feed(at_rx_t *r, const uint8_t *d, size_t n, at_cb_t cb, void *ctx);
```
Events:
- `OK` lines give AT_OK, and `ERROR` lines give AT_ERROR.
- `+WEVENT:STATION_UP` and `STATION_DOWN` give their own kinds.
- `+CIPEVENT:CLIENT,CONNECTED,a.b.c.d,p` and `+CIPEVENT:CLIENT,CLOSED,a.b.c.d,p` give
  AT_CONNECTED and AT_CLOSED.
- Echo lines and query replies come out as AT_LINE.
- A line that is too long gives AT_OVERFLOW once, and is skipped up to its line end.
- A DATA event longer than AT_DATA_MAX is delivered in pieces (several AT_DATA events,
  same rport), so nothing is lost.

- [ ] **Step 1:** Create `tests/data/at_session.txt` from the hardware log
  `dumps/module-spike/spike.log`. Each line in the log is `<time> <python bytes repr>`.
  - Write a 20-line Python one-off (not committed) that evaluates each repr with
    `ast.literal_eval` and concatenates the bytes.
  - Replace every LAN IP with `192.0.2.<same last octet>`, and every `<ssid>`, `<key>` or
    `<mac>` with fixed fake text (`TESTNET`, `TESTKEY`, a MAC of all zeros).
  - Write the result as hex, 32 bytes a line.
  - Commit only the sanitised file. Run `tools/privacy_grep.sh` before committing.
- [ ] **Step 2: Write failing tests** in `tests/test_at.c`:
  1. `"AT\r\r\nOK\r\n"` → LINE "AT", then OK;
  2. `"AT+CIPSEND=1,59493,4\r>"` → LINE then PROMPT, with no line end needed after `>`;
  3. `"\r\n+CIPEVENT:SOCKET,0,59485,12,\r\n\x00\x00\x00\x06\x01\x03\r\n\x00\x02\r\n"` → one
     DATA: id 0, rport 59485, 12 bytes equal to `0d 0a 00 00 00 06 01 03 0d 0a 00 02`;
  4. the same stream fed one byte at a time gives identical events;
  5. split at every possible point into two chunks gives identical events;
  6. CONNECTED → ip == ip4_parse("192.0.2.19"), rport;
  7. CLOSED likewise;
  8. STATION_UP and STATION_DOWN;
  9. a 300-character line → one OVERFLOW, and the next `OK` still parses;
  10. a DATA event with len 2000 → AT_DATA pieces whose lengths sum to 2000, with the bytes in
      order;
  11. the recorded `tests/data/at_session.txt` replays without OVERFLOW. Its count of DATA
      events equals the count of `+CIPEVENT:SOCKET` in it, and its count of CONNECTED events
      equals the count of `CLIENT,CONNECTED`;
  12. a SOCKET header with a non-number (`SOCKET,0,x,5,`) is treated as a LINE (no data mode).
- [ ] **Step 3:** Run; expect a build failure.
- [ ] **Step 4: Implement `at.c`.**
  - Accumulate the line. On each byte in line mode, if the line so far is exactly
    `+CIPEVENT:SOCKET,` followed by three comma-terminated decimal numbers (or two, if the id's
    bit is set in client_ids), switch to data mode with `want = len`.
  - In data mode, copy up to `want` bytes, delivering a piece when the buffer is full or
    `want` reaches 0. Then return to line mode; the trailing `\r\n` is an empty line.
  - `>` with `n == 0` gives PROMPT.
- [ ] **Step 5:** Run; all pass. **Step 6:** Commit.

---

### Task 4: `net`: the module's life, clients and sending

**Files:**
- Create: `src/app/net.h`, `src/app/net.c`, `tests/test_net.c`
- Modify: `tests/host.sh`, adding `t net -Isrc/lib -Isrc/app tests/test_net.c src/app/net.c src/app/at.c src/lib/ip4.c`

**Interfaces:**
- Consumes: `at_rx_t`, `at_rx_feed`, `at_event_t` (Task 3).
- Produces:
```c
/* net.h — drives the WiFi module: power, setup, joining, two TCP servers, the client table, and
 * a send queue. Pure C: bytes and power go through net_io_t, time comes in as now_ms. */
#define NET_CLIENTS   8          /* the module's limit */
#define NET_EARLY     260        /* bytes kept for a client whose CONNECTED hasn't come */
#define NET_TXBUF     6144       /* queued outgoing data, all clients */
enum { NET_OFF, NET_POWERING, NET_PROBING, NET_SETUP, NET_JOINING, NET_SERVERS, NET_UP, NET_RESTART };
enum { NET_KIND_UNKNOWN, NET_KIND_MODBUS, NET_KIND_HTTP };
typedef struct {
    size_t (*write)(void *ctx, const uint8_t *d, size_t n);   /* to the module: all or 0 */
    void   (*power)(void *ctx, bool on);                       /* PB0 */
    void   (*baud)(void *ctx, uint32_t baud);                  /* USART2 speed */
    void   (*data)(void *ctx, int kind, uint16_t rport, uint32_t ip, const uint8_t *d, size_t n);
    void   (*closed)(void *ctx, int kind, uint16_t rport);     /* gone, whoever closed it */
    void   *ctx;
} net_io_t;
typedef struct {
    int      state;
    int8_t   rssi;           /* dBm, 0 = unknown */
    uint32_t ip;             /* network order, 0 = none */
    uint8_t  clients;        /* connected now */
    uint32_t restarts, cmd_errors, send_errors, dropped;
} net_status_t;
typedef struct net net_t;    /* defined in net.h so callers can allocate it statically */
void net_init(net_t *n, const net_io_t *io);
/* Settings: WiFi, ports, wanted module baud. Takes effect at the next (re)start; ports and WiFi
 * changes trigger one. ssid "" = don't join (module stays up, servers not opened). */
void net_configure(net_t *n, const char *ssid, const char *pass, uint16_t mb_port,
                   uint16_t http_port, uint32_t module_baud);
void net_start(net_t *n, uint32_t now_ms);           /* power on and go */
void net_rx(net_t *n, const uint8_t *d, size_t len, uint32_t now_ms);
void net_poll(net_t *n, uint32_t now_ms);
/* Queue data for a client (any length; sent in <=1024-byte pieces). False: unknown client or
 * not enough room for all of it (nothing queued). */
bool   net_send(net_t *n, uint16_t rport, const uint8_t *d, size_t len);
size_t net_room(const net_t *n);                      /* bytes net_send would take now */
void   net_close(net_t *n, uint16_t rport);           /* after its queued data has gone */
void   net_status(const net_t *n, net_status_t *s);
int    net_kind(const net_t *n, uint16_t rport);
```

**Behaviour (the tests check each):**
1. **Start:** `power(true)`, wait 1500 ms (POWERING). Then send `AT\r` every 300 ms until OK
   (PROBING). After 10 failures at the current baud, try the other baud (115200 ↔ 460800);
   after 20 failures in total, go to RESTART.
2. **Restart:** `power(false)` for 1000 ms, then start over. Increment `restarts`. Back off
   1 s, 2 s, 4 s, ... up to 60 s between restarts; reset the backoff after 10 min UP.
3. **One command at a time** with a 5 s timeout. A timeout or ERROR counts in `cmd_errors`;
   3 in a row → RESTART.
   - After `CIPSTART`, `CIPSTOP`, `CIPAUTOCONN`, `WJAP` and `UART`, send `AT\r` until OK (300 ms
     apart, up to 5 s) before the next command.
4. **SETUP, in order:**
   1. `AT+UART=460800,8,1,NONE,NONE` then `baud(460800)`, if module_baud is 460800 and the
      current speed is 115200;
   2. `AT+WEVENT=ON`, `AT+CIPEVENT=ON`, `AT+CIPRECVCFG=1`;
   3. `AT+CIPAUTOCONN=0` and if the reply isn't `+CIPAUTOCONN:0`, `AT+CIPAUTOCONN=0,0`;
   4. `AT+CIPSTOP=0`, where an ERROR is fine;
   5. `AT+MQTTAUTOSTART=0`.
5. **JOINING:**
   1. If ssid is "", stay in JOINING without sending anything (state reports "no WiFi
      settings").
   2. Otherwise send `AT+WJAP=<ssid>,<pass>`.
   3. Poll `AT+WJAPS` every 2 s until `+WJAPS:STATION_UP`.
   4. Then `AT+WJAPIP?` (parse ip) and `AT+WJAP?` (parse rssi, the last field).
   5. 60 s without UP → RESTART.
6. **SERVERS:** `AT+CIPSTART=1,tcp_server,<mb_port>`, then `AT+CIPSTART=2,tcp_server,<http_port>`
   (with the probe pause). An ERROR on CIPSTART → `AT+CIPSTOP=<id>` then retry once, then RESTART.
7. **UP:**
   - `AT+WJAP?` every 60 s for rssi.
   - `AT\r` after 30 s with no module traffic.
   - `STATION_DOWN` → clear all clients (calling `closed` for each), state JOINING (poll WJAPS).
     On UP again, reopen the servers.
8. **Clients:**
   - A table of NET_CLIENTS entries {rport, ip, kind, connected, early[NET_EARLY], early_n}.
   - CONNECTED fills the ip, then flushes early data through `data`.
   - DATA for an unknown rport creates an entry with ip 0 and keeps the bytes in early.
     - If CONNECTED doesn't come within 2 s, or early overflows, the entry is dropped, counted
       in `dropped`, and the client is closed with `AT+CIPSTOP=1,<rport>`.
   - kind is decided on the first 4 bytes:
     - bytes 2 and 3 both zero → MODBUS;
     - the first byte an uppercase letter → HTTP;
     - otherwise close the client.
   - `data` is called only once both the ip and the kind are known.
   - CLOSED → `closed`, and the entry is freed. A table full on CONNECTED → `AT+CIPSTOP=1,<rport>`.
9. **Sending:**
   - Queued data per client, sent oldest first in pieces of at most 1024 bytes:
     `AT+CIPSEND=<1 for MODBUS, 2 for HTTP>,<rport>,<len>\r`, wait for PROMPT, write the bytes,
     then wait for OK.
   - ERROR or timeout → retry that piece once, then drop that client's queue (`send_errors`).
   - `net_close` sends `AT+CIPSTOP=<id>,<rport>` after the client's queue empties.
   - Commands and sends share the one-at-a-time slot. Sends are paused while setup runs.

- [ ] **Step 1: Write failing tests** in `tests/test_net.c` with a fake module:
  - It records `write` bytes, and answers each complete command line from a script table
    (command prefix → reply bytes), or stays silent.
  - It records `power` and `baud` calls, and the `data` and `closed` callbacks.
  - It advances `now_ms` by hand.

  Cases:
  1. a full start to UP: the exact command order of 1, 4, 5 and 6, then state UP;
  2. probing at 115200 fails 10 times, then a `baud(460800)` call and success;
  3. 3 timeouts in a row → `power(false)`, then `power(true)` 1000 ms later, with restarts=1;
  4. a CONNECTED, then a Modbus DATA → `data(kind MODBUS, ip, bytes)`;
  5. DATA before CONNECTED → no callback until CONNECTED, then one callback with all the bytes;
  6. DATA with no CONNECTED for 2 s → `AT+CIPSTOP=1,<rport>`, and dropped=1;
  7. HTTP data → kind HTTP;
  8. garbage first bytes `01 02 03 04` → CIPSTOP;
  9. net_send of 2500 bytes to an HTTP client → three CIPSEND headers with 1024, 1024 and 452,
     each sent only after a PROMPT and the previous OK;
  10. a send ERROR twice → the queue dropped, and send_errors=1;
  11. STATION_DOWN → `closed` for each client, then the servers reopen after STATION_UP;
  12. ssid "" → no WJAP is ever sent;
  13. a 9th CONNECTED → `AT+CIPSTOP=1,<rport>`;
  14. net_close after a send → the CIPSTOP comes only after the OK of the last piece.
- [ ] **Step 2:** Run; expect a failure. **Step 3:** Implement `net.c`. **Step 4:** Run; all pass.
  **Step 5:** Commit.

---

### Task 5: `auth` and `http`

**Files:**
- Create: `src/app/auth.[ch]`, `src/app/http.[ch]`, `tests/test_auth.c`, `tests/test_http.c`
- Modify: `tests/host.sh`

**Interfaces:**
```c
/* auth.h — the web password: salted, iterated HMAC-SHA256; lockout after wrong tries. Pure C. */
#define AUTH_ROUNDS   1000      /* about 80 ms on the board; the lockout does the real work */
#define AUTH_MIN_LEN  8
#define AUTH_MAX_LEN  64
void auth_hash(const uint8_t salt[16], const char *password, uint8_t out[32]);
bool auth_is_set(const uint8_t hash[32]);                   /* not all zero */
/* Set salt+hash from a new password; false if the length is outside 8..64. */
bool auth_make(const char *password, const uint8_t salt[16], uint8_t salt_out[16], uint8_t hash_out[32]);
typedef struct { uint8_t fails; uint32_t locked_until; } auth_guard_t;
typedef enum { AUTH_GOOD, AUTH_BAD, AUTH_LOCKED, AUTH_NOT_SET } auth_result_t;
/* 5 bad in a row → AUTH_LOCKED for 60 s (no hash computed while locked); a good one resets. */
auth_result_t auth_check(auth_guard_t *g, const uint8_t salt[16], const uint8_t hash[32],
                         const char *password, uint32_t now_ms);
```
`auth_hash`: `h = HMAC(key=SHA256(salt||password), msg=salt)`, then
`AUTH_ROUNDS - 1` times `h = HMAC(key=SHA256(salt||password), msg=h)`, XOR-accumulating every
`h` into out (a PBKDF2-style single block). Compare with `ct_equal`.

```c
/* http.h — a tiny HTTP/1.1 server core: request parsing and routing. Pure C.
 * One request per connection; the reply always says Connection: close. */
#define HTTP_REQ_MAX  2048
typedef struct {
    uint8_t  buf[HTTP_REQ_MAX];
    uint16_t n;
    uint8_t  state;              /* HTTP_MORE, HTTP_READY, HTTP_BAD, HTTP_TOO_BIG */
    char     method[8], path[64];
    uint16_t body_off, body_len;
} http_req_t;
enum { HTTP_MORE, HTTP_READY, HTTP_BAD, HTTP_TOO_BIG };
void http_req_init(http_req_t *r);
int  http_req_feed(http_req_t *r, const uint8_t *d, size_t n);   /* returns state */
/* Form body field (application/x-www-form-urlencoded), %-decoded; false if absent. */
bool http_form_get(const http_req_t *r, const char *name, char *out, size_t outlen);
/* What the app supplies for routing. */
typedef struct {
    void (*status_json)(void *ctx, char *out, size_t outlen);    /* GET /api/status */
    void (*settings_json)(void *ctx, char *out, size_t outlen);  /* GET /api/settings */
    /* POST /api/settings and /api/password: return HTTP status (200, 400, 403, 429, 409) and a
     * short JSON body {"ok":bool,"error":"..."} in out. */
    int  (*post_settings)(void *ctx, const http_req_t *r, char *out, size_t outlen);
    int  (*post_password)(void *ctx, const http_req_t *r, char *out, size_t outlen);
    const uint8_t *page; size_t page_len;                         /* gzip'd index.html */
    void *ctx;
} http_app_t;
/* Build the whole reply into out (headers + body), except for GET / where only the headers go
 * into out and *body/*body_len point at the page (sent after). Returns the header+body length. */
size_t http_respond(const http_app_t *app, const http_req_t *r, char *out, size_t outlen,
                    const uint8_t **body, size_t *body_len);
```
Routes:

| Request | Reply |
|---|---|
| `GET /` | 200, `text/html; charset=utf-8`, `Content-Encoding: gzip`, `Cache-Control: no-store` |
| `GET /api/status` | 200, JSON |
| `GET /api/settings` | 200, JSON |
| `POST /api/settings` | from the app |
| `POST /api/password` | from the app |
| any other path | 404 |
| any other method on these paths | 405 |
| HTTP_BAD | 400 |
| HTTP_TOO_BIG | 413 |

Every reply carries `Connection: close`, `Content-Length` and `X-Content-Type-Options: nosniff`.

- [ ] **Step 1: Tests.** `test_auth.c`:
  - make, then check good → GOOD;
  - wrong → BAD;
  - 5 wrong → the 6th even with the right password → LOCKED until 60 s pass, then GOOD;
  - an unset hash → NOT_SET;
  - lengths 7 and 65 are refused;
  - the same password with different salts gives different hashes.

  `test_http.c`:
  - a GET split byte by byte → READY with method and path;
  - a POST with `Content-Length: 27` and the body arriving later → READY only once all 27 arrive;
  - `http_form_get` decodes `a%2Cb+c` → `a,b c`;
  - a missing Content-Length on POST with a body → BAD;
  - a 3000-byte request → TOO_BIG;
  - routes: 404, 405, and `GET /` headers carry gzip and Content-Length = page_len;
  - `Connection: close` is always present.
- [ ] **Step 2:** Run; expect failure. **Step 3:** Implement. **Step 4:** Run; pass. **Step 5:** Commit.

---

### Task 6: Firmware platform: board, UARTs, EEPROM, RNG, USB console skeleton

**Files:**
- Create: `src/hw/board.[ch]`, `src/hw/uart.[ch]`, `src/hw/i2c.[ch]`, `src/hw/eeprom.[ch]`,
  `src/hw/rng.[ch]`, `src/hw/usb_descriptors.c`, `src/hw/tusb_config.h`,
  `src/app/console.[ch]`, `src/app/main.c`
- Modify: `CMakeLists.txt` (a new target `cmm366a.elf` → `cmm366a.bin`; bringup unchanged)

**Interfaces:**
```c
/* board.h */
void     board_init(void);            /* clocks 120 MHz from HSE (as bringup), SysTick 1 kHz,
                                         GPIO: LEDs off (high), PB0 low (module off), PB12 high,
                                         PC8 high (USB host 5 V off), PC0 untouched (input) */
uint32_t board_ms(void);
uint32_t board_us(void);              /* DWT cycle counter / 120 */
enum { LED_ALARM, LED_WIFI, LED_LINK, LED_RS232 };
void     board_led(int led, bool on);
void     board_module_power(bool on); /* PB0 */
void     board_watchdog_start(void);  /* IWDG ~2 s */
void     board_watchdog_feed(void);
void     board_dfu(void);             /* set the .noinit magic and reset into the ROM bootloader */
void     board_reset(void);

/* uart.h — USART2 (module) and USART6 (RS485). RX by interrupt into 2 KB rings. */
void   mod_uart_init(uint32_t baud);  void mod_uart_baud(uint32_t baud);
size_t mod_uart_read(uint8_t *d, size_t max);
size_t mod_uart_write(const uint8_t *d, size_t n);   /* all or 0; TX by interrupt, 2 KB ring */
void   rs485_init(uint32_t baud, int format);        /* format: CFG_8N1.. */
size_t rs485_read(uint8_t *d, size_t max);
size_t rs485_write(const uint8_t *d, size_t n);      /* PB12 low, send, PB12 high at TC (IRQ) */
bool   rs485_tx_idle(void);                          /* all sent and PB12 high */
uint32_t rs485_quiet_us(void);                       /* since the last byte heard */

/* i2c.h / eeprom.h — I2C1 hardware on PB8/PB9 (AF4), 100 kHz; the 24C32 at 0x50. */
bool eeprom_read(uint16_t addr, uint8_t *d, size_t n);
bool eeprom_write(uint16_t addr, const uint8_t *d, size_t n);  /* splits at 32-byte pages,
                                                                 polls ACK after each (max 10 ms) */
/* rng.h — the STM32F2 hardware RNG. */
void rng_bytes(uint8_t *d, size_t n);
```
- [ ] **Step 1:** Write the hardware units, reusing `bringup/main.c` for the clock, GPIO, USB
  and DFU jump.
  - The RS485 TX path uses the TC interrupt to raise PB12, so the line is released within
    microseconds of the last stop bit.
  - `rs485_init` sets the word length and parity: 8E1/8O1 use M=1 with PCE, and 8N2 uses
    STOP=2.
- [ ] **Step 2:** The console skeleton: `status` (uptime, clock, flash and RAM use), `eeprom dump <addr> <n>`,
  `dfu`, `reset`, `help`. It uses the bring-up console's line handling.
- [ ] **Step 3:** In `CMakeLists.txt`, add the `cmm366a.elf` target with sources `src/hw/*.c`,
  `src/app/*.c`, `src/lib/*.c`, TinyUSB and CMSIS, plus the same flags and linker script. Build:
  `cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake && ninja -C build`.
  Expected: no warnings; size printed.
- [ ] **Step 4:** On the board:
  1. Flash: `tools/flash_dfu.sh build/cmm366a.bin`.
  2. `tools/console.py status` shows 120 MHz.
  3. `eeprom dump 0 64` matches the first bytes of `dumps/eeprom-*/eeprom.bin`.
  4. `tools/rs485.py serve` plus a temporary console command `mbtest` (one FC3 read through
     `rs485_write`) gets a reply. Remove `mbtest` afterwards.
- [ ] **Step 5:** Commit.

---

### Task 7: Gateway glue, settings load and save, main loop; on-target gateway test

**Files:**
- Create: `src/app/gateway.[ch]`, `tools/mbtcp.py`
- Modify: `src/app/main.c`, `src/app/console.c`, `tools/rs485.py` (adds `serve --writes`)

**Interfaces:**
```c
/* gateway.h — Modbus TCP clients from net ↔ Stopbit's modbus ↔ RS485. */
void gateway_init(net_t *net, const cfg_t *cfg);           /* modbus_init with rs485 io */
void gateway_data(uint16_t rport, uint32_t ip, const uint8_t *d, size_t n, uint32_t now_ms);
void gateway_closed(uint16_t rport);
void gateway_poll(uint32_t now_ms);                        /* feeds rs485 bytes, modbus_poll */
void gateway_settings(const cfg_t *cfg);                   /* writers or line settings changed:
                                                              re-evaluate may_write per client */
void gateway_stats(mb_stats_t *s, uint8_t *clients);
bool gateway_alarm(void);                                  /* the last 3 requests timed out */
```
- At most 4 Modbus clients (`MB_CLIENTS`). A 5th gets `net_close`.
- `may_write = cfg->writers.n > 0 && acl_role(&cfg->writers, ip) == ACL_WRITE`.
- `modbus_init(timeout = rs485_timeout_ms, gap_us = 3.5 chars at the baud, min 1750)` and
  `turn_us = rs485_turn_ms * 1000`.
- **Settings in main:**
  - At boot, read both EEPROM slots with `cfg_pick`.
  - The first time the old layout is present (no valid slot and bytes 0x001-0x005 are
    `55 AA FF 55 AA`; absolute addresses, see NOTES.md), erase the whole chip to 0xFF.
  - Save = `cfg_encode` into the other slot with seq+1, `eeprom_write`, read back and compare.
- Console commands:
  - `show`;
  - `set <name> <value>` (not wifi_pass);
  - `wifi` (prompts; the password isn't echoed);
  - `save`, `factory` (asks "type yes").
- [ ] **Step 1:** Write `tools/mbtcp.py`, stdlib only:
  - `read <host> <unit> <fc> <addr> <count>`;
  - `write <host> <unit> <addr> <value>` (FC6);
  - `coil <host> <unit> <addr> <0|1>` (FC5);
  - `clients <host> <n>` (n concurrent reads);
  - `garbage <host>`.
  - It prints replies and exceptions decoded.
  - The host comes from `--host` or `CMM_HOST`; nothing is hard-coded.
- [ ] **Step 2:** `rs485.py serve --writes` echoes FC5 and FC6 requests as their normal reply,
  and logs them.
- [ ] **Step 3:** Implement `gateway.c` and main wiring.
- [ ] **Step 4: On the board.**
  1. Flash; then `wifi` (enter from `secrets/wifi` with a helper that never prints it), then `save`.
  2. Wait for UP. Get the board's IP from `status`.
  3. Run `rs485.py serve --writes` and these checks:
     - `mbtcp.py read` → values;
     - `mbtcp.py write` with the writers list empty → exception 01, and serve logs nothing;
     - `set writers <the Mac's IP>` + `save`, then the write → echoed, and serve logs it;
     - `clients 4` → all answered; `clients 6` → 4 answered and 2 closed;
     - serve stopped → exception 0B;
     - `garbage` → connection closed.
- [ ] **Step 5:** Commit.

---

### Task 8: Web page and HTTP glue

**Files:**
- Create: `web/index.html`, `tools/embed_web.py`, `src/app/web.[ch]`
- Modify: `CMakeLists.txt` (a custom command producing `build/web_page.h` from
  `web/index.html` via `tools/embed_web.py`), `src/app/main.c`

- [ ] **Step 1:** `tools/embed_web.py in.html out.h` gzips at level 9 with `mtime=0`, so the
  output is reproducible. It writes `static const uint8_t web_page[] = {...}; #define WEB_PAGE_LEN n`.
- [ ] **Step 2:** `web/index.html`, following **Stopbit's DESIGN.md**
  (Stopbit's `DESIGN.md`, section "Design System: Stopbit"): its colours, type, spacing
  and component rules, in one file with inline CSS and JS, no external assets, under 24 KB
  before gzip.
  - **Status card:** firmware, uptime, WiFi (state, signal), IP, gateway counts (requests,
    replies, exceptions, timeouts, busy, refused), clients (IP, writes yes/no). It refreshes
    every 5 s.
  - **Settings form:**
    - writers, as a textarea, one address or subnet per line;
    - RS485 baud (select), format (select), timeout ms, turnaround ms;
    - a password field and Save.
  - **Password card:** the current password, a new one twice, and Change.
  - If no web password is set, the forms are disabled with the note "Set a web password over
    USB first: `webpass`".
  - Errors from the API are shown inline. The page never shows the WiFi password.
- [ ] **Step 3:** `web.c` ties `http` to `net`. Per HTTP client it keeps an `http_req_t`. On
  READY it calls `http_respond`, then `net_send` of the header, then the page in pieces as
  `net_room()` allows, then `net_close`.
  - `post_settings` reads the form fields, runs `auth_check` (with the guard), applies them with
    `cfg_set` on a copy, saves, and applies them live (`gateway_settings`, `rs485_init`).
  - `post_password` reads `password`, `new` and `new2`.
  - Each JSON response is small and escaped.
- [ ] **Step 4:** Console `webpass` (prompt twice, no echo) and `webpass new` (16 random
  characters from `rng_bytes`, printed once).
- [ ] **Step 5: On the board.**
  - `curl` the page (gzip, and it decodes) and `/api/status`.
  - A POST with a wrong password → 403. Five times → 429.
  - The right password changes writers, and `mbtcp.py write` then behaves accordingly.
  - Open the page in a browser via Claude in Chrome if available, and take a screenshot for the
    user.
- [ ] **Step 6:** Commit.

---

### Task 9: LEDs, watchdog, recovery, module baud, fault tests, docs

- [ ] **Step 1:** LEDs from state, as the spec's table:
  - WIFI blinks 2 Hz while starting or joining;
  - LINK lights with gateway clients > 0;
  - ALARM follows `gateway_alarm()`.
- [ ] **Step 2:** The watchdog starts after init and is fed in the main loop. Check that a
  hidden console command `hang` (a test build only, `-DTEST_HANG`) resets the board, and that
  settings survive.
- [ ] **Step 3:** Module 460800:
  - `set module_baud 460800` + `save` → net restarts, sends `AT+UART`, switches, and comes UP.
  - Load the page 5 times and run 100 Modbus reads with no errors (`cmd_errors` and
    `send_errors` stay 0).
  - Then power-cycle: the module answers at 460800 and probing finds it.
  - If unreliable, keep 115200 as the default and record that in NOTES.md.
- [ ] **Step 4: Fault tests.**
  - Kill the module (console `module off` debug command) → restart within 10 s.
  - Pull USB power during `save`: the board, on the supercap, keeps running, so instead test by
    corrupting slot A in a host test (Task 2 covers it). On the board, run 20 saves in a row and
    check they alternate slots and seq increments.
- [ ] **Step 5:** `README.md`:
  - what it is;
  - build;
  - flash (DFU path);
  - first setup (`wifi`, `webpass`, `set writers`);
  - the gateway rules;
  - the page;
  - the tools;
  - its safety rules.

  Update `NOTES.md`'s status.
- [ ] **Step 6:** Run `tests/host.sh` (all pass) and `ninja -C build` (no warnings). Then
  `tools/privacy_grep.sh` and commit.

---

## Self-review notes

- **Spec coverage:**

  | Spec item | Task |
  |---|---|
  | units | 1–8 |
  | gateway rules | 7 (with `modbus` from 1) |
  | write list and empty = nobody | 2, 7 |
  | web routes and password | 5, 8 |
  | console | 6–8 |
  | settings and EEPROM, erasing stock | 2, 7 |
  | module setup, health, restart, baud | 4, 9 |
  | LEDs | 9 |
  | watchdog | 9 |
  | testing (host and target) | every task |
  | docs | 9 |

- **Iteration count:** the spec says 10,000 rounds; the plan uses 1,000 (`AUTH_ROUNDS`) to keep
  the main loop responsive (about 80 ms against about 0.8 s). The lockout limits online
  guessing, and anyone who can read the EEPROM also has the WiFi password. The spec is updated
  to match.
- **Implementation bodies:** the plan gives exact interfaces and the test cases that define
  behaviour. Bodies follow from those, and the hardware ones from `bringup/main.c`.
