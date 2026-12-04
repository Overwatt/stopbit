# CMM366A speaks Stopbit's protocol: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The CMM366A takes Stopbit's signed requests, so its web password never crosses the
network. It also answers the endpoints `tools/stopbitlib.py` (the Manager's client) needs, and
its settings move as `name=value` lines.

**Architecture:**
- The protocol's plain C goes in the repository's `src/lib`: `signreq` (checking requests,
  making pads) and `pbkdf2` (key derivation run in slices). Only the CMM366A uses it; the
  gateway firmware is untouched.
- The CMM366A gains three pure modules, each host-tested:
  - `gate` (the one nonce and the lockout);
  - `proto` (identity, boot count, reply bodies, decrypting secrets);
  - settings lines (in `config.c`).
- Hardware glue: `web.c`, `main.c`, `board.c`, `console.c`.
- The page signs in once and signs every change.

**Tech stack:** C11 (arm-none-eabi-gcc for the STM32F205; cc or clang with ASan and UBSan for
host tests); plain JavaScript in `cmm366a/web/index.html`; Python 3 (stdlib) for the board
check; Node for the page's crypto test.

**Spec:** `docs/superpowers/specs/2026-12-04-cmm366a-stopbit-protocol-design.md`. Read it
first: this plan argues from it.

## Global constraints

- No `git push`, no flashing, and no console commands on the board without the user's go in
  chat. Every task ends in a local commit.
- **The gateway (N540/N580) is untouched:**
  - `build/loader_flash.bin` still differs from `.superpowers/n580/loader_flash.base.bin` only
    at offsets 680 to 703.
  - The N540's `build/app.bin` keeps its size and differs from the baseline (Task 1, step 1)
    only in the version string.
- **`src/lib` is plain C:** no chip, board, network or console code. Only `<stdint.h>`,
  `<stddef.h>`, `<stdbool.h>`, `<string.h>`, `<stdio.h>` and `src/lib` headers.
- **Protocol values** are copied exactly from `tools/stopbitlib.py`:
  - PBKDF2-HMAC-SHA256, **30000** rounds, 16-byte salt, 32-byte key;
  - `X-Auth` = hex HMAC-SHA256(key, nonce `"\n"` METHOD `" "` path `"\n"` sha256hex(body));
  - `X-Body-SHA256` = sha256hex(body);
  - pad labels `"newkey\n"`, `"mqttpw0\n"` and `"mqttpw1\n"`, each followed by the nonce;
  - a nonce is 32 lower-case hex characters.
- **No stalls:** nothing in the CMM366A's main loop may block for more than about 5 ms. The
  watchdog can fire after 1.4 s, and the WiFi module's 2 KB receive ring overflows in about
  44 ms.
- **Privacy:**
  - Never print, log or commit a password or a key.
  - Test data uses made-up ids only: chip ID bytes `01..0c` (host `cmm366a-1d7a95`, MAC
    `02:20:64:02:ca:b3`), addresses from 192.0.2.0/24.
  - Never use the real board's host, MAC, node id or address.
- **The CMM366A's safety rules stay:** `cmm366a/tests/host.sh`'s "safety" check must keep
  passing. The firmware never sends the generator anything but its two reads.
- **Code style:** C11, the files' existing comment style, `-Wall -Wextra` clean in the CMM366A
  build. The CMM366A's host tests end by printing a line ending in `ok` or `OK`.
- **Commits** end with:

  ```
  Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
  Claude-Session: https://claude.ai/code/session_01Hdxzpr89WqZMTi7gea33YK
  ```
- **Intermediate commits are never flashed.** Between Task 3 and Task 8, `webpass` still writes
  the old hash into `web_key`, so only the end state goes on the board (Task 11).

**Test commands:**
- Root host tests: `CC=clang tests/host.sh`. The last lines are `manager: ok` and
  `manager page crypto: ok`; the exit status is 0.
- CMM366A host tests: `cd cmm366a && CC=clang tests/host.sh`. The last line is `safety: ok`;
  the exit status is 0.
- CMM366A firmware: from `cmm366a/`, run `cmake -S . -B build -G Ninja
  -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake && ninja -C build`. The debug build is
  the same with `-B build-debug -DFW_DEBUG=ON`.
- Gateway firmware: from the root, `cmake -B build -G Ninja
  -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake && cmake --build build`.

---

### Task 1: `src/lib/signreq`, checking signed requests

**Files:**
- Create: `src/lib/signreq.h`, `src/lib/signreq.c`, `tests/test_signreq.c`
- Modify: `tests/host.sh` (one `t` line), `CMakeLists.txt` (the `LIB_SRC` lines)

**Interfaces:**
- Consumes: `src/lib/sha256.h`: `sha256_init/update/final`, `hmac_sha256(key[32], a, alen, b, blen, out)`, `ct_equal`.
- Produces:
  - `typedef enum { SIGNREQ_OK, SIGNREQ_MALFORMED, SIGNREQ_BODY_MISMATCH, SIGNREQ_BAD_MAC } signreq_t;`
  - `signreq_t signreq_check(const uint8_t key[32], const char *nonce, const char *method, const char *path, const char *x_auth, const char *x_body_sha256, const uint8_t *body, size_t body_len);`
  - `void signreq_pad(const uint8_t key[32], const char *label, const char *nonce, uint8_t out[32]);`
  - `bool signreq_unhex(const char *s, uint8_t *out, size_t n);`

- [ ] **Step 1: Record the gateway's baseline**

Run from the root:
```bash
cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake >/dev/null && cmake --build build >/dev/null
mkdir -p .superpowers/sdd && cp build/app.bin .superpowers/sdd/n540-app-before-signreq.bin
```
`.superpowers/` is gitignored. The copy is the baseline for Step 7.

- [ ] **Step 2: Write the failing test**

Create `tests/test_signreq.c`:

```c
/* test_signreq.c — src/lib/signreq.c against tools/stopbitlib.py. The values came from:
 *   k = stopbitlib.derive("correct horse", bytes.fromhex("00112233445566778899aabbccddeeff"))
 *   stopbitlib.sign_headers(k, "0123456789abcdef0123456789abcdef", "POST", "/api/config",
 *                           b"mqtt_host=192.0.2.7\npoll_s=10")
 *   hmac.new(k, b"newkey\n" + nonce, hashlib.sha256).hexdigest()    (and "mqttpw0\n", "mqttpw1\n") */
#include "signreq.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char KEY[]   = "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195";
static const char NONCE[] = "0123456789abcdef0123456789abcdef";
static const char BODY[]  = "mqtt_host=192.0.2.7\npoll_s=10";
static const char SHA[]   = "0df647d4afef9e8c8734ee1ee2db035ff55fd5c339aa6f48f1e7778aead76712";
static const char MAC[]   = "4a86f4bda931e836c70572fde683ab0493c1e6e37b5358f6e468a2e7c686d8ea";

static void hex(const uint8_t *d, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static signreq_t check(const uint8_t *key, const char *nonce, const char *method, const char *path,
                       const char *mac, const char *sha, const char *body)
{
    return signreq_check(key, nonce, method, path, mac, sha, (const uint8_t *)body, strlen(body));
}

static void pad_is(const uint8_t *key, const char *label, const char *want)
{
    uint8_t p[32]; char h[65];
    signreq_pad(key, label, NONCE, p);
    hex(p, 32, h);
    assert(!strcmp(h, want));
}

int main(void)
{
    uint8_t key[32], b[2];
    assert(signreq_unhex(KEY, key, 32));

    /* hex: exactly 2n digits, either case, then the end */
    assert(signreq_unhex("00fF", b, 2) && b[0] == 0x00 && b[1] == 0xff);
    assert(!signreq_unhex("00f", b, 2) && !signreq_unhex("00ff0", b, 2));
    assert(!signreq_unhex("0g00", b, 2) && !signreq_unhex("", b, 1));

    /* good requests, the empty body too (POST /api/check) */
    assert(check(key, NONCE, "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_OK);
    assert(check(key, NONCE, "POST", "/api/check",
                 "8cc56c205cab171b39d76c2c2c3b6a1c9936cf577b7d55c8f2586f9e8ccd2260",
                 "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "") == SIGNREQ_OK);
    char um[65], us[65];                                   /* upper-case hex is the same */
    strcpy(um, MAC); strcpy(us, SHA);
    for (int i = 0; i < 64; i++) { if (um[i] >= 'a') um[i] -= 32; if (us[i] >= 'a') us[i] -= 32; }
    assert(check(key, NONCE, "POST", "/api/config", um, us, BODY) == SIGNREQ_OK);

    /* the body must match its hash */
    assert(check(key, NONCE, "POST", "/api/config", MAC, SHA, "mqtt_host=192.0.2.7\npoll_s=11") == SIGNREQ_BODY_MISMATCH);

    /* the MAC covers the nonce, the method, the path and the key */
    assert(check(key, "0123456789abcdef0123456789abcdee", "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_BAD_MAC);
    assert(check(key, NONCE, "GET", "/api/config", MAC, SHA, BODY) == SIGNREQ_BAD_MAC);
    assert(check(key, NONCE, "POST", "/api/check", MAC, SHA, BODY) == SIGNREQ_BAD_MAC);
    uint8_t other[32];
    memcpy(other, key, 32); other[31] ^= 1;
    assert(check(other, NONCE, "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_BAD_MAC);

    /* every single-bit change of the MAC is refused */
    uint8_t mac[32];
    assert(signreq_unhex(MAC, mac, 32));
    for (int bit = 0; bit < 256; bit++) {
        uint8_t m2[32]; char h[65];
        memcpy(m2, mac, 32);
        m2[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        hex(m2, 32, h);
        assert(check(key, NONCE, "POST", "/api/config", h, SHA, BODY) == SIGNREQ_BAD_MAC);
    }

    /* malformed: a missing header, wrong lengths, not hex, no nonce, too long a nonce or path */
    char s63[64], s65[66], bad[65], n65[66], longp[201];
    memcpy(s63, MAC, 63); s63[63] = 0;
    strcpy(s65, MAC); strcat(s65, "0");
    strcpy(bad, MAC); bad[10] = 'x';
    memset(n65, 'a', 65); n65[65] = 0;
    memset(longp, 'p', 200); longp[0] = '/'; longp[200] = 0;
    assert(check(key, NONCE, "POST", "/api/config", NULL, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", "/api/config", MAC, NULL, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", "/api/config", s63, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", "/api/config", s65, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", "/api/config", bad, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, "", "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NULL, "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, n65, "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", longp, MAC, SHA, BODY) == SIGNREQ_MALFORMED);

    /* the pads secrets travel under */
    pad_is(key, "newkey\n", "2fce80aa12b32de052a32857e77f988c7371ef400acef1707ec764dd5952de17");
    pad_is(key, "mqttpw0\n", "300f460946f8b560b88987e9f5625732e7a59e698a59b956c4184da3a5841dca");
    pad_is(key, "mqttpw1\n", "34de07d6c4fbf45a09df5a16a3718f765a99ff65bc72b2733941acfe17fecc87");
    puts("ok");
    return 0;
}
```

Add to `tests/host.sh`, after the line `t sha256  tests/test_sha256.c src/lib/sha256.c`:
```sh
t signreq tests/test_signreq.c src/lib/signreq.c src/lib/sha256.c
```

- [ ] **Step 3: Run it and watch it fail**

Run: `CC=clang tests/host.sh 2>&1 | grep -A3 '^signreq'`
Expected: `signreq: BUILD FAILED` (`signreq.h` not found).

- [ ] **Step 4: Write `src/lib/signreq.h`**

```c
/* signreq.h — Stopbit's signed requests (tools/stopbitlib.py): checking a request's X-Auth and
 * X-Body-SHA256, and the pads secrets travel under. Plain C, no hardware.
 *   X-Body-SHA256 = hex SHA-256(body)
 *   X-Auth        = hex HMAC-SHA256(key, nonce "\n" METHOD " " path "\n" X-Body-SHA256)
 * The key is PBKDF2-HMAC-SHA256(password, salt, 30000 rounds) (pbkdf2.h). */
#ifndef SIGNREQ_H
#define SIGNREQ_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SIGNREQ_NONCE_MAX 64    /* the longest nonce accepted */

typedef enum { SIGNREQ_OK, SIGNREQ_MALFORMED, SIGNREQ_BODY_MISMATCH, SIGNREQ_BAD_MAC } signreq_t;

/* x_auth and x_body_sha256 are the headers' values (NULL if absent): 64 hex digits each. The
 * body is checked against X-Body-SHA256 first, then the MAC, in constant time. */
signreq_t signreq_check(const uint8_t key[32], const char *nonce, const char *method,
                        const char *path, const char *x_auth, const char *x_body_sha256,
                        const uint8_t *body, size_t body_len);
/* out = HMAC-SHA256(key, label || nonce): the pad a secret is XORed with. */
void signreq_pad(const uint8_t key[32], const char *label, const char *nonce, uint8_t out[32]);
/* Exactly 2n hex digits (either case), then the end of s. */
bool signreq_unhex(const char *s, uint8_t *out, size_t n);
#endif
```

- [ ] **Step 5: Write `src/lib/signreq.c`**

```c
/* signreq.c — see signreq.h. */
#include "signreq.h"
#include "sha256.h"
#include <stdio.h>
#include <string.h>

#define MSG_MAX 256             /* nonce, method, path and the body's hash, with room to spare */

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool signreq_unhex(const char *s, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int h = hexval(s[2 * i]);
        if (h < 0) return false;            /* stops at the end of s: '\0' is not hex */
        int l = hexval(s[2 * i + 1]);
        if (l < 0) return false;
        out[i] = (uint8_t)(h << 4 | l);
    }
    return s[2 * n] == 0;
}

signreq_t signreq_check(const uint8_t key[32], const char *nonce, const char *method,
                        const char *path, const char *x_auth, const char *x_body_sha256,
                        const uint8_t *body, size_t body_len)
{
    static const char hx[] = "0123456789abcdef";
    uint8_t got[32], sent[32], sha[32], want[32];
    char msg[MSG_MAX];
    if (!key || !nonce || !method || !path || !x_auth || !x_body_sha256) return SIGNREQ_MALFORMED;
    size_t nl = strlen(nonce);
    if (nl == 0 || nl > SIGNREQ_NONCE_MAX) return SIGNREQ_MALFORMED;
    if (!signreq_unhex(x_auth, got, 32) || !signreq_unhex(x_body_sha256, sent, 32)) return SIGNREQ_MALFORMED;
    int n = snprintf(msg, sizeof msg, "%s\n%s %s\n", nonce, method, path);
    if (n < 0 || (size_t)n + 64 > sizeof msg) return SIGNREQ_MALFORMED;
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, body, body_len);
    sha256_final(&s, sha);
    if (!ct_equal(sha, sent, 32)) return SIGNREQ_BODY_MISMATCH;
    for (int i = 0; i < 32; i++) {          /* the signed text carries the hash in lower case */
        msg[n + 2 * i] = hx[sha[i] >> 4];
        msg[n + 2 * i + 1] = hx[sha[i] & 15];
    }
    hmac_sha256(key, msg, (size_t)n + 64, NULL, 0, want);
    return ct_equal(got, want, 32) ? SIGNREQ_OK : SIGNREQ_BAD_MAC;
}

void signreq_pad(const uint8_t key[32], const char *label, const char *nonce, uint8_t out[32])
{
    hmac_sha256(key, label, strlen(label), nonce, strlen(nonce), out);
}
```

- [ ] **Step 6: Run the tests and watch them pass**

Run: `CC=clang tests/host.sh 2>&1 | grep -E '^(signreq|sha256)|FAILED'`
Expected: `signreq: ok` and `sha256: ok`, and no `FAILED`.

- [ ] **Step 7: Keep the gateway's build to its own share of `src/lib`**

The gateway build compiles every `src/lib/*.c` and keeps unused functions, so `signreq.c` would
grow the N540 image. In `CMakeLists.txt`, replace:

```cmake
file(GLOB LIB_SRC    "${CMAKE_SOURCE_DIR}/src/lib/*.c")
list(REMOVE_ITEM LIB_SRC "${CMAKE_SOURCE_DIR}/src/lib/sha256.c")   # in COMMON_SRC already
```
with:
```cmake
# The gateway's share of src/lib, named one by one: src/lib also holds code only the CMM366A uses
# (signreq.c, pbkdf2.c), and this build keeps unused functions. sha256.c is in COMMON_SRC.
set(LIB_SRC ${CMAKE_SOURCE_DIR}/src/lib/acl.c ${CMAKE_SOURCE_DIR}/src/lib/ip4.c
            ${CMAKE_SOURCE_DIR}/src/lib/modbus.c)
```
- [ ] **Step 8: Commit**

```bash
git add src/lib/signreq.h src/lib/signreq.c tests/test_signreq.c tests/host.sh CMakeLists.txt
git commit -m "src/lib: signreq, checking Stopbit's signed requests

<trailers from Global constraints>"
```

- [ ] **Step 9: Check that the gateway's images are unchanged**

The version string comes from `git describe` and can't be set by hand. A dirty tree adds
`-dirty`, which moves everything after it, so compare after the commit: both versions are then
7-character hashes, and only their characters differ.
```bash
cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake >/dev/null && cmake --build build >/dev/null
wc -c < build/app.bin; wc -c < .superpowers/sdd/n540-app-before-signreq.bin
cmp -l build/app.bin .superpowers/sdd/n540-app-before-signreq.bin | wc -l
cmp -l build/loader_flash.bin .superpowers/n580/loader_flash.base.bin | awk '{print $1}' | tr '\n' ' '
```
Expected:
- the two app sizes are equal;
- at most 32 bytes differ (the hash, wherever the version string appears);
- every loader offset printed is between 680 and 703.

If not, the gateway build picked up `signreq.c`. Fix `LIB_SRC` and amend the commit.

---

### Task 2: `src/lib/pbkdf2`, key derivation in slices

**Files:**
- Create: `src/lib/pbkdf2.h`, `src/lib/pbkdf2.c`, `tests/test_pbkdf2.c`
- Modify: `tests/host.sh` (one `t` line)

**Interfaces:**
- Consumes: `sha256_t` and `sha256_init/update/final` (`src/lib/sha256.h`). `sha256_t` is a
  plain struct and may be copied by assignment.
- Produces:
  - `typedef struct { sha256_t inner, outer; uint8_t u[32], t[32]; uint32_t left; } pbkdf2_t;`
  - `void pbkdf2_start(pbkdf2_t *p, const uint8_t *pw, size_t pw_len, const uint8_t *salt, size_t salt_len, uint32_t rounds);` (rounds ≥ 1)
  - `bool pbkdf2_step(pbkdf2_t *p, uint32_t max_rounds);` (true once all rounds are done)
  - `void pbkdf2_finish(pbkdf2_t *p, uint8_t out[32]);` (wipes `*p`)

- [ ] **Step 1: Write the failing test**

Create `tests/test_pbkdf2.c`:

```c
/* test_pbkdf2.c — src/lib/pbkdf2.c: RFC 7914's PBKDF2-HMAC-SHA256 vector, tools/stopbitlib.py's
 * key (30000 rounds), passwords longer than and exactly the HMAC block, and the same key
 * whatever the slices. Values from Python's hashlib.pbkdf2_hmac("sha256", ...). */
#include "pbkdf2.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void hex(const uint8_t *d, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

/* slices: NULL = all at once; else the slice sizes in turn, the last one repeated */
static void derive(const char *pw, size_t pwl, const char *salt, size_t sl, uint32_t rounds,
                   const uint32_t *slices, size_t ns, const char *want)
{
    pbkdf2_t p;
    uint8_t out[32]; char h[65];
    pbkdf2_start(&p, (const uint8_t *)pw, pwl, (const uint8_t *)salt, sl, rounds);
    if (!slices) assert(pbkdf2_step(&p, rounds));
    else for (size_t i = 0; !pbkdf2_step(&p, slices[i < ns ? i : ns - 1]); i++) {}
    pbkdf2_finish(&p, out);
    static const pbkdf2_t zero;
    assert(!memcmp(&p, &zero, sizeof p));                  /* wiped */
    hex(out, 32, h);
    assert(!strcmp(h, want));
}

int main(void)
{
    static const uint32_t one[] = {1}, uneven[] = {1, 7, 1000, 3, 9999};
    derive("passwd", 6, "salt", 4, 1, NULL, 0,
           "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc");
    const char salt[] = "\x00\x11\x22\x33\x44\x55\x66\x77\x88\x99\xaa\xbb\xcc\xdd\xee\xff";
    const char *key = "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195";
    derive("correct horse", 13, salt, 16, 30000, NULL, 0, key);
    derive("correct horse", 13, salt, 16, 30000, one, 1, key);
    derive("correct horse", 13, salt, 16, 30000, uneven, 5, key);
    char a70[70], b64[64];
    memset(a70, 'a', sizeof a70); memset(b64, 'b', sizeof b64);
    derive(a70, 70, "salt", 4, 2, NULL, 0,                 /* longer than 64: hashed first */
           "6d61a3360fc32217dc6d26ee94638e62c7c8e8f2a60f9457b3a2ed77b90f8d97");
    derive(b64, 64, "NaCl", 4, 3, one, 1,                  /* exactly 64: used as it is */
           "d1350380a4287bd67254c880c64d8898209854cd42d275fcd73685ad96d27b5f");

    /* step(0) does nothing; one round is done at start */
    pbkdf2_t p;
    pbkdf2_start(&p, (const uint8_t *)"passwd", 6, (const uint8_t *)"salt", 4, 2);
    assert(!pbkdf2_step(&p, 0) && pbkdf2_step(&p, 1) && pbkdf2_step(&p, 5));
    pbkdf2_start(&p, (const uint8_t *)"passwd", 6, (const uint8_t *)"salt", 4, 1);
    assert(pbkdf2_step(&p, 0));
    uint8_t out[32];
    pbkdf2_finish(&p, out);
    puts("ok");
    return 0;
}
```

Add to `tests/host.sh`, after the `t signreq` line:
```sh
t pbkdf2  tests/test_pbkdf2.c src/lib/pbkdf2.c src/lib/sha256.c
```

- [ ] **Step 2: Run it and watch it fail**

Run: `CC=clang tests/host.sh 2>&1 | grep -A3 '^pbkdf2'`
Expected: `pbkdf2: BUILD FAILED`.

- [ ] **Step 3: Write `src/lib/pbkdf2.h`**

```c
/* pbkdf2.h — PBKDF2-HMAC-SHA256, one 32-byte block, run in slices so a slow derivation (30000
 * rounds take a second or two on a Cortex-M3) never stalls a main loop: start, step as often as
 * it takes, finish. The password (the HMAC key) may be any length. Plain C, no hardware. */
#ifndef PBKDF2_H
#define PBKDF2_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sha256.h"

typedef struct {
    sha256_t inner, outer;      /* SHA-256 after the key's ipad block / opad block */
    uint8_t  u[32], t[32];      /* the last U, and the XOR of every U so far */
    uint32_t left;              /* rounds still to do */
} pbkdf2_t;

/* Does the first round. rounds >= 1. The password and salt need not outlive the call. */
void pbkdf2_start(pbkdf2_t *p, const uint8_t *pw, size_t pw_len,
                  const uint8_t *salt, size_t salt_len, uint32_t rounds);
/* At most max_rounds more rounds (two SHA-256 compressions each). True once all are done. */
bool pbkdf2_step(pbkdf2_t *p, uint32_t max_rounds);
/* The key, once pbkdf2_step has returned true; *p is wiped. */
void pbkdf2_finish(pbkdf2_t *p, uint8_t out[32]);
#endif
```

- [ ] **Step 4: Write `src/lib/pbkdf2.c`**

```c
/* pbkdf2.c — see pbkdf2.h. HMAC's two key blocks are hashed once, in pbkdf2_start; each round
 * then copies those states and adds 32 bytes. */
#include "pbkdf2.h"
#include <string.h>

static void zero(void *d, size_t n)            /* a wipe the compiler keeps */
{
    volatile uint8_t *p = d;
    while (n--) *p++ = 0;
}

static void mac(const pbkdf2_t *p, const uint8_t *m, size_t n, uint8_t out[32])
{
    sha256_t s = p->inner;
    uint8_t h[32];
    sha256_update(&s, m, n);
    sha256_final(&s, h);                        /* m is read before out is written: they may alias */
    s = p->outer;
    sha256_update(&s, h, 32);
    sha256_final(&s, out);
    zero(&s, sizeof s);
    zero(h, sizeof h);
}

void pbkdf2_start(pbkdf2_t *p, const uint8_t *pw, size_t pw_len,
                  const uint8_t *salt, size_t salt_len, uint32_t rounds)
{
    uint8_t k[64], pad[64];
    memset(k, 0, sizeof k);
    if (pw_len > 64) {
        sha256_t s;
        sha256_init(&s);
        sha256_update(&s, pw, pw_len);
        sha256_final(&s, k);
        zero(&s, sizeof s);
    } else if (pw_len) {
        memcpy(k, pw, pw_len);
    }
    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
    sha256_init(&p->inner);
    sha256_update(&p->inner, pad, 64);
    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
    sha256_init(&p->outer);
    sha256_update(&p->outer, pad, 64);
    zero(k, sizeof k);
    zero(pad, sizeof pad);

    static const uint8_t block1[4] = {0, 0, 0, 1};   /* U1 = HMAC(pw, salt || INT(1)) */
    sha256_t s = p->inner;
    uint8_t h[32];
    sha256_update(&s, salt, salt_len);
    sha256_update(&s, block1, 4);
    sha256_final(&s, h);
    s = p->outer;
    sha256_update(&s, h, 32);
    sha256_final(&s, p->u);
    memcpy(p->t, p->u, 32);
    p->left = rounds ? rounds - 1 : 0;
    zero(&s, sizeof s);
    zero(h, sizeof h);
}

bool pbkdf2_step(pbkdf2_t *p, uint32_t max_rounds)
{
    while (p->left && max_rounds) {
        mac(p, p->u, 32, p->u);
        for (int j = 0; j < 32; j++) p->t[j] ^= p->u[j];
        p->left--;
        max_rounds--;
    }
    return p->left == 0;
}

void pbkdf2_finish(pbkdf2_t *p, uint8_t out[32])
{
    memcpy(out, p->t, 32);
    zero(p, sizeof *p);
}
```

- [ ] **Step 5: Run the tests and watch them pass**

Run: `CC=clang tests/host.sh 2>&1 | grep -E '^(pbkdf2|signreq)|FAILED'`
Expected: `pbkdf2: ok`, `signreq: ok`, and no `FAILED`.

- [ ] **Step 6: Commit**

```bash
git add src/lib/pbkdf2.h src/lib/pbkdf2.c tests/test_pbkdf2.c tests/host.sh
git commit -m "src/lib: pbkdf2, PBKDF2-HMAC-SHA256 run in slices

<trailers>"
```

---

### Task 3: CMM366A settings version 8 (the key) and settings as lines

**Files:**
- Modify: `cmm366a/src/app/config.h`, `cmm366a/src/app/config.c`, `cmm366a/tests/test_config.c`
- Modify (rename only): `cmm366a/src/app/main.c`, `cmm366a/src/app/web.c` (`web_hash` → `web_key`)

**Interfaces:**
- Produces:
  - `cfg_t.web_key[32]`, which replaces `web_hash` (`web_salt[16]` stays).
  - `CFG_VERSION 8`.
  - `extern const char *const CFG_NET_NAMES[];` (NULL-terminated, in the spec's order).
  - `size_t cfg_lines(const cfg_t *c, char *out, size_t cap);` (0 if it doesn't fit).
  - `bool cfg_apply_lines(cfg_t *c, const char *body, size_t len, char *err, size_t errlen);`

- [ ] **Step 1: Write the failing tests**

In `cmm366a/tests/test_config.c`:

1. Rename every `web_hash` to `web_key`: `sed -i '' 's/web_hash/web_key/g' cmm366a/tests/test_config.c`.
   On Linux, `sed -i` takes no `''`.
2. In `test_v1`, the v1 slot's password is forgotten. Replace
   ```c
       for (int i = 0; i < 32; i++) assert(c.web_key[i] == i + 1);
       for (int i = 0; i < 16; i++) assert(c.web_salt[i] == 0xA0 + i);
   ```
   with
   ```c
       for (int i = 0; i < 32; i++) assert(c.web_key[i] == 0);   /* version 7 and older: no web password */
       for (int i = 0; i < 16; i++) assert(c.web_salt[i] == 0);
   ```
   and replace
   ```c
       /* the next save writes version 7 (payload 454 = 0x1C6), which reads back the same */
       cfg_encode(&c, 8, t);
       assert(t[4] == 7 && t[5] == 0 && t[6] == 0xC6 && t[7] == 0x01);
   ```
   with
   ```c
       /* the next save writes version 8 (payload 486 = 0x1E6), which reads back the same */
       cfg_encode(&c, 8, t);
       assert(t[4] == 8 && t[5] == 0 && t[6] == 0xE6 && t[7] == 0x01);
   ```
3. In `test_versions`:
   - change `cfg_t c = sample(), d, e6, e5, e4, e3, e2;` to `cfg_t c = sample(), d, e7, e6, e5, e4, e3, e2;`;
   - replace the version-7 header assert with
     `assert(s[4] == 8 && s[5] == 0 && s[6] == 0xE6 && s[7] == 0x01);   /* version 8, payload 486 */`;
   - replace the line `memcpy(t, s, sizeof t); reseal(t, 7, 454); assert(cfg_decode(t, &d, &seq));   /* reseal itself is right */` with:
     ```c
         memcpy(t, s, sizeof t); reseal(t, 8, 486); assert(cfg_decode(t, &d, &seq) && same(&c, &d));   /* reseal itself is right */
         /* a version 7 slot: every field, but no web password (the key came with version 8) */
         e7 = c; memset(e7.web_salt, 0, 16); memset(e7.web_key, 0, 32);
         memcpy(t, s, sizeof t); reseal(t, 7, 454); assert(cfg_decode(t, &d, &seq) && same(&e7, &d));
         memcpy(t, s, sizeof t); reseal(t, 7, 486); assert(cfg_decode(t, &d, &seq) && same(&e7, &d));
     ```
   - change `e6 = c; e6.usb_power = CFG_USB_OFF;` to `e6 = e7; e6.usb_power = CFG_USB_OFF;`;
   - replace the "later version" pair
     ```c
         memcpy(t, s, sizeof t); memset(t + 12 + 454, 0x5A, 40); reseal(t, 8, 454 + 40);
         assert(cfg_decode(t, &d, &seq) && same(&c, &d));
     ```
     with
     ```c
         memcpy(t, s, sizeof t); memset(t + 12 + 486, 0x5A, 40); reseal(t, 9, 486 + 40);
         assert(cfg_decode(t, &d, &seq) && same(&c, &d));
     ```
   - replace `memcpy(t, s, sizeof t); reseal(t, 8, 453); assert(!cfg_decode(t, &d, &seq));  /* later, but short */` with
     ```c
         memcpy(t, s, sizeof t); reseal(t, 8, 485); assert(!cfg_decode(t, &d, &seq));  /* v8 without the whole key */
         memcpy(t, s, sizeof t); reseal(t, 9, 485); assert(!cfg_decode(t, &d, &seq));  /* later, but short */
     ```
4. Add these tests before `int main`, and call `test_v8_key(); test_lines();` from `main`, after
   `test_usb_power();`:

```c
/* Version 8 keeps version 7's hash bytes (offset 12 + 33 + 65 + 16 = 126) at zero, so older
 * firmware sees no web password; the key itself comes after usb_power. */
static void test_v8_key(void)
{
    cfg_t c = sample(), d; uint32_t seq;
    uint8_t s[CFG_SLOT_SIZE];
    cfg_encode(&c, 1, s);
    for (int i = 0; i < 32; i++) assert(s[126 + i] == 0);
    for (int i = 0; i < 32; i++) assert(s[12 + 454 + i] == 0xA0 + i);
    assert(cfg_decode(s, &d, &seq) && !memcmp(d.web_key, c.web_key, 32) && !memcmp(d.web_salt, c.web_salt, 16));
}

static void test_lines(void)
{
    static char out[1024];
    char err[160];
    cfg_t c; cfg_defaults(&c);
    size_t n = cfg_lines(&c, out, sizeof out);
    assert(n == strlen(out));
    assert(!strcmp(out, "writers=none\nline=rs485\nrs485_baud=9600\nrs485_format=8N1\nrs485_timeout_ms=1000\n"
                        "rs485_turn_ms=0\nmqtt_host=\nmqtt_port=1883\nmqtt_user=\nmqtt_prefix=homeassistant\n"
                        "poll=on\npoll_s=5\npoll_unit=1\nrelay_control=off\ninput1=off\ninput2=off\nusb_power=off\n"));
    assert(cfg_lines(&c, out, 20) == 0);                    /* too small: 0, never cut */

    /* the network names, in order */
    static const char *const want[] = {"writers", "line", "rs485_baud", "rs485_format", "rs485_timeout_ms",
        "rs485_turn_ms", "mqtt_host", "mqtt_port", "mqtt_user", "mqtt_prefix", "poll", "poll_s", "poll_unit",
        "relay_control", "input1", "input2", "usb_power"};
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) assert(!strcmp(CFG_NET_NAMES[i], want[i]));
    assert(CFG_NET_NAMES[sizeof want / sizeof want[0]] == NULL);

    /* a sample's lines, applied to the defaults, give the sample's network settings; applied to
     * the sample itself they change nothing */
    cfg_t s = sample(), d; cfg_defaults(&d);
    static char a[1024], b[1024];
    n = cfg_lines(&s, a, sizeof a);
    assert(n && cfg_apply_lines(&d, a, n, err, sizeof err));
    cfg_lines(&d, b, sizeof b);
    assert(!strcmp(a, b));
    cfg_t s2 = s;
    assert(cfg_apply_lines(&s2, a, n, err, sizeof err) && same(&s, &s2));

    /* blank lines, comments and CRLF are fine */
    const char *ok = "# a comment\r\n\r\npoll_s=30\r\nusb_power=on";
    cfg_defaults(&d);
    assert(cfg_apply_lines(&d, ok, strlen(ok), err, sizeof err) && d.poll_s == 30 && d.usb_power == CFG_USB_ON);

    /* all or nothing: a bad line anywhere changes nothing */
    static const char *const bad[] = {
        "poll_s=30\nrs485_baud=1234",                       /* a bad value */
        "poll_s=30\nwifi_ssid=x",                           /* USB only */
        "poll_s=30\nwifi_pass=x", "poll_s=30\nmodule_baud=115200", "poll_s=30\nhttp_port=81",
        "poll_s=30\nmbtcp_port=503", "poll_s=30\nmqtt_pass=x", "poll_s=30\nmqtt_pass_enc=00",
        "poll_s=30\nweb_key=00",
        "poll_s=30\npoll_s=31",                             /* given twice */
        "poll_s=30\nnonsense",                              /* not name=value */
        "poll_s=30\n=5",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        cfg_defaults(&d); cfg_t before = d;
        err[0] = 0;
        assert(!cfg_apply_lines(&d, bad[i], strlen(bad[i]), err, sizeof err));
        assert(same(&before, &d) && !strncmp(err, "line 2", 6));
    }
    /* a value longer than any setting's */
    static char lng[400];
    memset(lng, 'x', sizeof lng - 1);
    memcpy(lng, "mqtt_host=", 10);
    cfg_defaults(&d);
    assert(!cfg_apply_lines(&d, lng, strlen(lng), err, sizeof err) && !strncmp(err, "line 1", 6));
    /* the body need not end in a NUL: only len counts */
    const char *two = "poll_s=40\npoll_s=41";
    cfg_defaults(&d);
    assert(cfg_apply_lines(&d, two, 9, err, sizeof err) && d.poll_s == 40);
}
```

- [ ] **Step 2: Run them and watch them fail**

Run: `cd cmm366a && CC=clang tests/host.sh 2>&1 | grep -A5 '^config'`
Expected: `config: BUILD FAILED` (`web_key` has no member yet, and `cfg_lines` is undeclared).

- [ ] **Step 3: `config.h`**

- Replace the `CFG_VERSION` define and its comment with:
  ```c
  #define CFG_VERSION       8                /* written; versions 1 (project 1), 2 (project 2),
                                                3 (the RS232 option), 4 (the relay), 5 (the
                                                inputs), 6 (polling off) and 7 (the USB power)
                                                are read too, and any later version: from 3 on,
                                                fields are only ever appended, and existing ones
                                                keep their meaning and valid values. 8: the web
                                                key (PBKDF2), after usb_power; version 7's hash
                                                bytes stay, written as zero */
  ```
- Replace `uint8_t  web_hash[32];          /* all zero: no web password set */` with:
  ```c
      uint8_t  web_key[32];           /* PBKDF2-HMAC-SHA256(web password, web_salt, 30000 rounds):
                                         signed requests are checked with it (src/lib/signreq);
                                         all zero: no web password set */
  ```
- Add after the `cfg_show` declaration:
  ```c
  /* The settings the network may change (POST /api/config), in GET /api/settings' order;
   * NULL-terminated. Never wifi_*, module_baud, http_port, mbtcp_port or a password. */
  extern const char *const CFG_NET_NAMES[];
  /* Those settings as "name=value\n" lines, values as cfg_set takes them, so cfg_apply_lines
   * takes the text back unchanged. Never a secret. The length, or 0 if out (cap, with its NUL)
   * is too small. */
  size_t   cfg_lines(const cfg_t *c, char *out, size_t cap);
  /* "name=value" lines from the network (body need not end in a NUL; len counts). Every line is
   * checked against a copy of *c, and *c changes only if all are good and the result is valid.
   * Blank lines, CR before LF, and lines starting with '#' are fine. A name not in
   * CFG_NET_NAMES, or given twice, is an error. On error err says "line N: ..." and *c is
   * unchanged. */
  bool     cfg_apply_lines(cfg_t *c, const char *body, size_t len, char *err, size_t errlen);
  ```

- [ ] **Step 4: `config.c`**

- After `#define PAYLOAD_V7  (PAYLOAD_V6 + 1)`, add `#define PAYLOAD_V8  (PAYLOAD_V7 + 32)`.
  Replace `_Static_assert(HDR_LEN + PAYLOAD_V7 + 4 <= CFG_SLOT_SIZE, "a version 7 slot fits");` with:
  ```c
  _Static_assert(PAYLOAD_V7 == 454, "the USB power's slots");
  _Static_assert(HDR_LEN + PAYLOAD_V8 + 4 <= CFG_SLOT_SIZE, "a version 8 slot fits");
  static const uint8_t ZERO32[32];    /* version 7's web hash, as version 8 writes it */
  ```
- In `cfg_encode`:
  - change `p = put_u16(p, PAYLOAD_V7);` to `p = put_u16(p, PAYLOAD_V8);`;
  - change `p = put_bytes(p, c->web_hash, sizeof c->web_hash);` to
    `p = put_bytes(p, ZERO32, sizeof ZERO32);      /* older firmware: no web password */`;
  - after `p = put_u8(p, c->usb_power);` add `p = put_bytes(p, c->web_key, sizeof c->web_key);`;
  - change the CRC line to `put_u32(p, cfg_crc32(out, HDR_LEN + PAYLOAD_V8));`.
- In `cfg_decode`:
  - change `ver == 6 ? PAYLOAD_V6 : PAYLOAD_V7) &&` to
    `ver == 6 ? PAYLOAD_V6 : ver == 7 ? PAYLOAD_V7 : PAYLOAD_V8) &&`;
  - replace `get_bytes(&p, t.web_hash, sizeof t.web_hash);` with
    ```c
        uint8_t old_hash[32];
        get_bytes(&p, old_hash, sizeof old_hash);   /* version 7's web hash: never a key */
        wipe(old_hash, sizeof old_hash);
    ```
  - after `if (ver >= 7) t.usb_power = get_u8(&p);` add
    ```c
        if (ver >= 8) get_bytes(&p, t.web_key, sizeof t.web_key);
        else memset(t.web_salt, 0, sizeof t.web_salt);   /* the key stays zero: no web password */
    ```
- In `cfg_show`: `memcmp(c->web_hash, zero, 32)` becomes `memcmp(c->web_key, zero, 32)`.
- Add at the end of `config.c`:

```c
const char *const CFG_NET_NAMES[] = {"writers", "line", "rs485_baud", "rs485_format", "rs485_timeout_ms",
    "rs485_turn_ms", "mqtt_host", "mqtt_port", "mqtt_user", "mqtt_prefix", "poll", "poll_s", "poll_unit",
    "relay_control", "input1", "input2", "usb_power", NULL};

size_t cfg_lines(const cfg_t *c, char *out, size_t cap)
{
    char w[ACL_TEXT];
    cfg_writers_text(c, w);
    int n = snprintf(out, cap,
        "writers=%s\nline=%s\nrs485_baud=%lu\nrs485_format=%s\nrs485_timeout_ms=%u\nrs485_turn_ms=%u\n"
        "mqtt_host=%s\nmqtt_port=%u\nmqtt_user=%s\nmqtt_prefix=%s\npoll=%s\npoll_s=%u\npoll_unit=%u\n"
        "relay_control=%s\ninput1=%s\ninput2=%s\nusb_power=%s\n",
        w[0] ? w : "none", c->line < 2 ? lines[c->line] : "?", (unsigned long)c->rs485_baud,
        c->rs485_format < 4 ? formats[c->rs485_format] : "?", c->rs485_timeout_ms, c->rs485_turn_ms,
        c->mqtt_host, c->mqtt_port, c->mqtt_user, c->mqtt_prefix, c->poll < 2 ? polls[c->poll] : "?",
        c->poll_s, c->poll_unit, c->relay_control < 2 ? relays[c->relay_control] : "?",
        c->input1 < 3 ? input_uses[c->input1] : "?", c->input2 < 3 ? input_uses[c->input2] : "?",
        c->usb_power < 2 ? usbs[c->usb_power] : "?");
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

bool cfg_apply_lines(cfg_t *c, const char *body, size_t len, char *err, size_t errlen)
{
    static cfg_t t;                     /* static: cfg_t is large for the stack */
    char name[24], value[ACL_TEXT], e2[160];
    uint32_t seen = 0;
    size_t pos = 0;
    int ln = 0;
    bool ok = true;
    t = *c;
    while (ok && pos < len) {
        size_t e = pos;
        while (e < len && body[e] != '\n') e++;
        const char *l = body + pos;
        size_t n = e - pos;
        pos = e + 1;
        ln++;
        if (n && l[n - 1] == '\r') n--;
        if (n == 0 || l[0] == '#') continue;
        size_t q = 0;
        while (q < n && l[q] != '=') q++;
        if (q == n || q == 0 || q >= sizeof name || n - q - 1 >= sizeof value) {
            snprintf(err, errlen, "line %d: not name=value (or too long)", ln);
            ok = false;
            break;
        }
        memcpy(name, l, q); name[q] = 0;
        memcpy(value, l + q + 1, n - q - 1); value[n - q - 1] = 0;
        int k = 0;
        while (CFG_NET_NAMES[k] && strcmp(CFG_NET_NAMES[k], name)) k++;
        if (!CFG_NET_NAMES[k]) {
            snprintf(err, errlen, "line %d: %s can't be set over the network", ln, name);
            ok = false;
        } else if (seen & (1u << k)) {
            snprintf(err, errlen, "line %d: %s is given twice", ln, name);
            ok = false;
        } else {
            seen |= 1u << k;
            if (!cfg_set(&t, name, value, e2, sizeof e2)) {
                snprintf(err, errlen, "line %d: %s", ln, e2);
                ok = false;
            }
        }
        wipe(value, sizeof value);
    }
    if (ok && !cfg_valid(&t)) {
        snprintf(err, errlen, "line %d: the settings don't fit together", ln);
        ok = false;
    }
    if (ok) *c = t;
    wipe(&t, sizeof t);                 /* it held the WiFi and MQTT passwords */
    return ok;
}
```

`lines`, `formats`, `polls`, `relays`, `input_uses` and `usbs` are the arrays `cfg_show`
already uses. If any has another name in `config.c`, use that name.

- [ ] **Step 5: Rename `web_hash` in the callers**

Run: `sed -i '' 's/web_hash/web_key/g' cmm366a/src/app/main.c cmm366a/src/app/web.c`.
For now `webpass` still stores the old hash in `web_key`; Task 8 replaces it.

- [ ] **Step 6: Run the host tests and both builds**

Run: `cd cmm366a && CC=clang tests/host.sh 2>&1 | tail -3 && ninja -C build >/dev/null && echo build ok`
Expected:
- `config: OK` among the lines (test_config prints `OK`);
- the last line before `build ok` is `safety: ok`;
- `build ok`.

- [ ] **Step 7: Commit**

```bash
git add cmm366a/src/app/config.h cmm366a/src/app/config.c cmm366a/tests/test_config.c cmm366a/src/app/main.c cmm366a/src/app/web.c
git commit -m "CMM366A: settings version 8 (the web key) and settings as name=value lines

<trailers>"
```

---

### Task 4: the CMM366A's gate (the one nonce, the lockout)

**Files:**
- Create: `cmm366a/src/app/gate.h`, `cmm366a/src/app/gate.c`, `cmm366a/tests/test_gate.c`
- Modify: `cmm366a/tests/host.sh` (one `t` line), `cmm366a/CMakeLists.txt` (`signreq.c` in `FW_SOURCES`)

**Interfaces:**
- Consumes: `signreq_check` (Task 1).
- Produces:
  ```c
  #define GATE_ROUNDS 30000
  #define GATE_PW_MIN 8
  #define GATE_PW_MAX 64
  typedef struct { char nonce[33]; uint8_t fails; uint32_t locked_until; } gate_t;
  typedef enum { GATE_GOOD, GATE_BAD, GATE_LOCKED, GATE_NOT_SET } gate_result_t;
  bool gate_is_set(const uint8_t key[32]);
  bool gate_nonce(gate_t *g, bool (*rnd)(uint8_t *d, size_t n), char out[33]);
  gate_result_t gate_check(gate_t *g, const uint8_t key[32], const char *method, const char *path,
                           const char *x_auth, const char *x_body, const uint8_t *body, size_t len,
                           uint32_t now_ms, char nonce_used[33]);
  void gate_tick(gate_t *g, uint32_t now_ms);
  uint32_t gate_locked_s(const gate_t *g, uint32_t now_ms);
  ```
  A zeroed `gate_t` is a fresh gate: no nonce, no fails.

- [ ] **Step 1: Write the failing test**

Create `cmm366a/tests/test_gate.c`:

```c
/* test_gate.c — src/app/gate.c: the one nonce, single use; the lockout after 5 bad signatures.
 * The request is tools/stopbitlib.py's (see tests/test_signreq.c at the repository's root). */
#include "gate.h"
#include "signreq.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char KEY[] = "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195";
static const char BODY[] = "mqtt_host=192.0.2.7\npoll_s=10";
static const char SHA[] = "0df647d4afef9e8c8734ee1ee2db035ff55fd5c339aa6f48f1e7778aead76712";
static const char MAC[] = "4a86f4bda931e836c70572fde683ab0493c1e6e37b5358f6e468a2e7c686d8ea";

static int calls;
static bool fail_rnd;
static bool rnd(uint8_t *d, size_t n)            /* 0123456789abcdef, twice */
{
    static const uint8_t b[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    calls++;
    if (fail_rnd) return false;
    for (size_t i = 0; i < n; i++) d[i] = b[i % 8];
    return true;
}

static gate_result_t check(gate_t *g, const uint8_t *key, const char *mac, uint32_t now, char used[33])
{
    return gate_check(g, key, "POST", "/api/config", mac, SHA, (const uint8_t *)BODY, strlen(BODY), now, used);
}

int main(void)
{
    uint8_t key[32], none[32] = {0};
    char n[33], used[33];
    assert(signreq_unhex(KEY, key, 32));
    assert(gate_is_set(key) && !gate_is_set(none));

    gate_t g;
    memset(&g, 0, sizeof g);
    /* the nonce: made once, handed out until used */
    fail_rnd = true;
    assert(!gate_nonce(&g, rnd, n) && n[0] == 0);
    fail_rnd = false;
    assert(gate_nonce(&g, rnd, n) && !strcmp(n, "0123456789abcdef0123456789abcdef"));
    int c0 = calls;
    assert(gate_nonce(&g, rnd, n) && calls == c0);         /* the same one, no new random */

    /* a good request uses the nonce; replaying it fails */
    assert(check(&g, key, MAC, 0, used) == GATE_GOOD && !strcmp(used, "0123456789abcdef0123456789abcdef"));
    assert(g.nonce[0] == 0);
    assert(check(&g, key, MAC, 0, used) == GATE_BAD && used[0] == 0);
    assert(gate_nonce(&g, rnd, n) && calls == c0 + 1);     /* a new one is made */

    /* no key set: refused without counting */
    memset(&g, 0, sizeof g);
    gate_nonce(&g, rnd, n);
    assert(check(&g, none, MAC, 0, used) == GATE_NOT_SET && g.fails == 0);

    /* a bad signature doesn't use up the nonce */
    char wrong[65];
    strcpy(wrong, MAC); wrong[0] = '5';
    assert(check(&g, key, wrong, 0, used) == GATE_BAD && g.nonce[0] != 0);
    assert(check(&g, key, MAC, 0, used) == GATE_GOOD && g.fails == 0);   /* and a good one resets the count */

    /* 5 bad in a row: locked for 60 s, even for a good request; nothing computed meanwhile */
    memset(&g, 0, sizeof g);
    gate_nonce(&g, rnd, n);
    for (int i = 0; i < 4; i++) assert(check(&g, key, wrong, 1000, used) == GATE_BAD);
    assert(gate_locked_s(&g, 1000) == 0);
    assert(check(&g, key, wrong, 1000, used) == GATE_BAD);
    assert(gate_locked_s(&g, 1000) == 60 && gate_locked_s(&g, 60999) == 1);
    assert(check(&g, key, MAC, 30000, used) == GATE_LOCKED);
    assert(check(&g, key, MAC, 60999, used) == GATE_LOCKED);
    gate_tick(&g, 61000);
    assert(gate_locked_s(&g, 61000) == 0 && g.fails == 0);
    assert(check(&g, key, MAC, 61000, used) == GATE_GOOD);

    /* the lock's end across the millisecond counter's wrap */
    memset(&g, 0, sizeof g);
    gate_nonce(&g, rnd, n);
    for (int i = 0; i < 5; i++) check(&g, key, wrong, 0xFFFFF000u, used);
    assert(check(&g, key, MAC, 0xFFFFF000u + 30000u, used) == GATE_LOCKED);
    assert(check(&g, key, MAC, 0xFFFFF000u + 60000u, used) == GATE_GOOD);
    puts("gate: ok");
    return 0;
}
```

Add to `cmm366a/tests/host.sh`, after the `t auth` line:
```sh
t gate   -I../src/lib -Isrc/app tests/test_gate.c src/app/gate.c ../src/lib/signreq.c ../src/lib/sha256.c
```

- [ ] **Step 2: Run it and watch it fail**

Run: `cd cmm366a && CC=clang tests/host.sh 2>&1 | grep -A3 '^gate'`
Expected: `gate: BUILD FAILED`.

- [ ] **Step 3: Write `cmm366a/src/app/gate.h`**

```c
/* gate.h — who may change things: requests signed with the web key (Stopbit's protocol,
 * src/lib/signreq), the one nonce they sign, and the lockout after bad signatures. Pure C: the
 * caller gives the clock and random bytes. */
#ifndef GATE_H
#define GATE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GATE_ROUNDS    30000    /* PBKDF2 rounds: tools/stopbitlib.py's PBKDF2_ROUNDS, the page's ROUNDS */
#define GATE_PW_MIN    8        /* web password length, characters */
#define GATE_PW_MAX    64
#define GATE_MAX_FAILS 5        /* bad signatures in a row before the lock */
#define GATE_LOCK_MS   60000u

typedef struct {
    char     nonce[33];         /* "" until one is handed out; 32 hex while one is current */
    uint8_t  fails;
    uint32_t locked_until;
} gate_t;                       /* zeroed: a fresh gate */

typedef enum { GATE_GOOD, GATE_BAD, GATE_LOCKED, GATE_NOT_SET } gate_result_t;

bool gate_is_set(const uint8_t key[32]);            /* not all zero */
/* GET /nonce: the current nonce into out, made from 16 random bytes if none is current. False
 * (out "") if rnd fails. */
bool gate_nonce(gate_t *g, bool (*rnd)(uint8_t *d, size_t n), char out[33]);
/* A signed request. GATE_GOOD copies the nonce into nonce_used (for the pads) and uses it up.
 * A bad one (any signreq failure, or no current nonce) keeps the nonce and counts; 5 in a row
 * lock checking for 60 s, during which nothing is computed. GATE_NOT_SET while key is zero (not
 * counted). nonce_used is "" unless GATE_GOOD. */
gate_result_t gate_check(gate_t *g, const uint8_t key[32], const char *method, const char *path,
                         const char *x_auth, const char *x_body, const uint8_t *body, size_t len,
                         uint32_t now_ms, char nonce_used[33]);
/* Clears an expired lock; call every main-loop pass, so a lock never looks current again once
 * the millisecond counter has wrapped half a range later. */
void gate_tick(gate_t *g, uint32_t now_ms);
uint32_t gate_locked_s(const gate_t *g, uint32_t now_ms);   /* seconds left, 0 if not locked */
#endif
```

- [ ] **Step 4: Write `cmm366a/src/app/gate.c`**

```c
/* gate.c — see gate.h. */
#include "gate.h"
#include <string.h>
#include "signreq.h"

bool gate_is_set(const uint8_t key[32])
{
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) acc |= key[i];
    return acc != 0;
}

bool gate_nonce(gate_t *g, bool (*rnd)(uint8_t *d, size_t n), char out[33])
{
    static const char hx[] = "0123456789abcdef";
    if (!g->nonce[0]) {
        uint8_t r[16];
        if (!rnd(r, sizeof r)) { out[0] = 0; return false; }
        for (int i = 0; i < 16; i++) { g->nonce[2 * i] = hx[r[i] >> 4]; g->nonce[2 * i + 1] = hx[r[i] & 15]; }
        g->nonce[32] = 0;
    }
    memcpy(out, g->nonce, 33);
    return true;
}

void gate_tick(gate_t *g, uint32_t now_ms)
{
    if (g->fails >= GATE_MAX_FAILS && (int32_t)(now_ms - g->locked_until) >= 0) {
        g->fails = 0;
        g->locked_until = 0;
    }
}

uint32_t gate_locked_s(const gate_t *g, uint32_t now_ms)
{
    if (g->fails < GATE_MAX_FAILS || (int32_t)(now_ms - g->locked_until) >= 0) return 0;
    return (g->locked_until - now_ms + 999) / 1000;
}

gate_result_t gate_check(gate_t *g, const uint8_t key[32], const char *method, const char *path,
                         const char *x_auth, const char *x_body, const uint8_t *body, size_t len,
                         uint32_t now_ms, char nonce_used[33])
{
    nonce_used[0] = 0;
    if (!gate_is_set(key)) return GATE_NOT_SET;
    gate_tick(g, now_ms);                       /* an expired lock is cleared first */
    if (g->fails >= GATE_MAX_FAILS) return GATE_LOCKED;
    signreq_t r = g->nonce[0] ? signreq_check(key, g->nonce, method, path, x_auth, x_body, body, len)
                              : SIGNREQ_MALFORMED;
    if (r == SIGNREQ_OK) {
        g->fails = 0;
        memcpy(nonce_used, g->nonce, 33);
        g->nonce[0] = 0;                        /* single use */
        return GATE_GOOD;
    }
    if (++g->fails >= GATE_MAX_FAILS) g->locked_until = now_ms + GATE_LOCK_MS;
    return GATE_BAD;
}
```

- [ ] **Step 5: Add `signreq.c` to the firmware's sources**

In `cmm366a/CMakeLists.txt`, change
`list(APPEND FW_SOURCES ${LIB}/acl.c ${LIB}/ip4.c ${LIB}/modbus.c ${LIB}/sha256.c)   # after src/hw, as before`
to
`list(APPEND FW_SOURCES ${LIB}/acl.c ${LIB}/ip4.c ${LIB}/modbus.c ${LIB}/sha256.c ${LIB}/signreq.c)   # after src/hw, as before`

- [ ] **Step 6: Run the tests and the build**

Run: `cd cmm366a && CC=clang tests/host.sh 2>&1 | grep -E '^gate|FAILED|safety'; cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake >/dev/null && ninja -C build >/dev/null && echo build ok`
Expected: `gate: ok`, `safety: ok`, `build ok`.

- [ ] **Step 7: Commit**

```bash
git add cmm366a/src/app/gate.h cmm366a/src/app/gate.c cmm366a/tests/test_gate.c cmm366a/tests/host.sh cmm366a/CMakeLists.txt
git commit -m "CMM366A: the gate, the one nonce and the lockout for signed requests

<trailers>"
```

---

### Task 5: HTTP, the signature headers, 4 KB requests, one GET and one POST callback

**Files:**
- Modify: `cmm366a/src/app/http.h`, `cmm366a/src/app/http.c`, `cmm366a/tests/test_http.c`,
  `cmm366a/src/app/web.c` (a small adapter so the firmware keeps building; Task 7 replaces it)

**Interfaces:**
- Produces:
  - `#define HTTP_REQ_MAX 4096`.
  - `http_req_t` gains `char x_auth[65], x_body[65];`. Each is "" if the header is absent;
    the value with blanks trimmed if it is 1 to 64 characters; else `"!"`, which never passes
    a check.
  - The new `http_app_t`:
    ```c
    typedef struct {
        const uint8_t *page; size_t page_len;                            /* GET /: gzip'd index.html */
        int (*get)(void *ctx, const char *path, char *out, size_t outlen, bool *text);
        int (*post)(void *ctx, const http_req_t *r, char *out, size_t outlen);
        void *ctx;
    } http_app_t;
    ```
  - `get`'s reply is JSON, or `text/plain` when it sets `*text`. Both callbacks return the
    HTTP status; for an unknown path, 404 with their own body.
  - The known status codes gain 401 and 503.

- [ ] **Step 1: Update the tests first**

In `cmm366a/tests/test_http.c`:

1. Replace the callbacks and `APP` (everything from `static void status_json` through
   `static const http_app_t APP = ...;`) with:

```c
static int get_cb(void *c, const char *path, char *o, size_t n, bool *text)
{
    (void)c;
    if (!strcmp(path, "/api/status")) { snprintf(o, n, "{\"s\":1}"); return 200; }
    if (!strcmp(path, "/nonce")) { snprintf(o, n, "abc\n"); *text = true; return 200; }
    if (!strcmp(path, "/api/relay")) { snprintf(o, n, "{\"ok\":false}"); return 405; }
    if (!strcmp(path, "/teapot")) { snprintf(o, n, "{}"); return 418; }
    snprintf(o, n, "{\"ok\":false,\"error\":\"not found\"}"); return 404;
}
static const http_req_t *seen;                  /* the request the POST callback got */
static int post_cb(void *c, const http_req_t *r, char *o, size_t n)
{
    (void)c; seen = r;
    if (!strcmp(r->path, "/api/x")) { snprintf(o, n, "{\"ok\":true,\"len\":%u}", r->body_len); return 200; }
    if (!strcmp(r->path, "/locked")) { snprintf(o, n, "{\"ok\":false}"); return 429; }
    if (!strcmp(r->path, "/unauth")) { snprintf(o, n, "{\"ok\":false}"); return 401; }
    if (!strcmp(r->path, "/failed")) { snprintf(o, n, "{\"ok\":false,\"error\":\"Saving failed.\"}"); return 500; }
    if (!strcmp(r->path, "/full")) { memset(o, 'a', n - 1); o[n - 1] = 0; return 200; }
    if (!strcmp(r->path, "/big")) { memset(o, 'a', 1500); o[1500] = 0; return 200; }
    snprintf(o, n, "{\"ok\":false,\"error\":\"not found\"}"); return 404;
}
static const uint8_t PAGE[5] = {0x1f, 0x8b, 8, 0, 9};
static const http_app_t APP = { PAGE, sizeof PAGE, get_cb, post_cb, 0 };
```

2. In the "bad requests" block, change `Content-Length: 2049` to `Content-Length: 4097`.
   Under the line `assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 4097\r\n\r\n") == HTTP_BAD);` add:

```c
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 4096\r\n\r\n") == HTTP_MORE);   /* the most */
    /* the signature headers: any case, blanks trimmed, at most 64 characters, once each */
    assert(parse(&r, "POST /x HTTP/1.1\r\nx-auth:  ab12 \r\nX-Body-SHA256:\tcd34\r\nContent-Length: 0\r\n\r\n") == HTTP_READY);
    assert(!strcmp(r.x_auth, "ab12") && !strcmp(r.x_body, "cd34"));
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 0\r\n\r\n") == HTTP_READY && !r.x_auth[0] && !r.x_body[0]);
    char hdr[200];
    snprintf(hdr, sizeof hdr, "POST /x HTTP/1.1\r\nX-Auth: %065d\r\nContent-Length: 0\r\n\r\n", 0);   /* 65 digits */
    assert(parse(&r, hdr) == HTTP_READY && !strcmp(r.x_auth, "!"));
    snprintf(hdr, sizeof hdr, "POST /x HTTP/1.1\r\nX-Auth: %064d\r\nContent-Length: 0\r\n\r\n", 0);   /* 64 digits */
    assert(parse(&r, hdr) == HTTP_READY && strlen(r.x_auth) == 64);
    assert(parse(&r, "POST /x HTTP/1.1\r\nX-Auth: a\r\nX-Auth: a\r\nContent-Length: 0\r\n\r\n") == HTTP_BAD);
    /* headers arriving in pieces: parsed once, never taken for a second copy */
    http_req_init(&r);
    const char *pc = "POST /x HTTP/1.1\r\nX-Auth: ab\r\nContent-Length: 2\r\n\r\nhi";
    for (size_t i = 0; i < strlen(pc); i++) http_req_feed(&r, (const uint8_t *)pc + i, 1);
    assert(r.state == HTTP_READY && !strcmp(r.x_auth, "ab"));
```

3. In "too big", use 5000 bytes instead of 3000: `static char big[5001]; memset(big, 'a', 5000); big[5000] = 0;`
   Then `assert(http_req_feed(&r, (const uint8_t *)big, 5000) == HTTP_TOO_BIG);`. The later
   `http_req_feed(&r, (const uint8_t *)big, 3000);` becomes `..., 5000);` as well.

4. Replace everything from the line `/* routes */` to the end of `main` with:

```c
    /* routes: / is the page (GET only); any other path goes to the app's GET or POST callback */
    size_t n = respond(&APP, "GET /nope HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 404 Not Found\r\n"); has("not found"); assert(n == strlen(out));
    respond(&APP, "DELETE / HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
    respond(&APP, "DELETE /api/x HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
    respond(&APP, "POST / HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
    respond(&APP, "GET /api/relay HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");

    n = respond(&APP, "GET / HTTP/1.1\r\n\r\n", &body, &bl);
    assert(n == strlen(out));
    expect_prefix("HTTP/1.1 200 OK\r\n");
    has("Content-Type: text/html; charset=utf-8\r\n");
    has("Content-Encoding: gzip\r\n");
    has("Content-Length: 5\r\n");
    has("Connection: close\r\n");
    has("X-Content-Type-Options: nosniff\r\n");
    has("Cache-Control: no-store\r\n");
    assert(strcmp(out + n - 4, "\r\n\r\n") == 0);
    assert(body == PAGE && bl == sizeof PAGE);

    n = respond(&APP, "GET /api/status HTTP/1.1\r\n\r\n", &body, &bl);
    assert(!strcmp(out, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 7\r\n"
                        "Connection: close\r\nX-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n\r\n{\"s\":1}"));
    assert(n == strlen(out) && bl == 0);
    respond(&APP, "GET /nonce HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 200 OK\r\n"); has("Content-Type: text/plain; charset=utf-8\r\n"); has("\r\n\r\nabc\n");

    /* POST: the callback sees the path, the headers and the body */
    respond(&APP, "POST /api/x HTTP/1.1\r\nX-Auth: 01\r\nX-Body-SHA256: 02\r\nContent-Length: 3\r\n\r\nx=Q", &body, &bl);
    expect_prefix("HTTP/1.1 200 OK\r\n"); has("\r\n\r\n{\"ok\":true,\"len\":3}");
    respond(&APP, "POST /locked HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 429 Too Many Requests\r\n"); has("Connection: close\r\n");
    respond(&APP, "POST /unauth HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 401 Unauthorized\r\n");

    parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 1x\r\n\r\n");
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 400 Bad Request\r\n"); has("Connection: close\r\n");
    http_req_init(&r); http_req_feed(&r, (const uint8_t *)big, 5000);
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 413 Payload Too Large\r\n"); has("Content-Length: ");

    /* a request still incomplete gets a 400 (documented behaviour) */
    parse(&r, "POST /api/x HTTP/1.1\r\nContent-Length: 9\r\n\r\nx=1");
    assert(r.state == HTTP_MORE);
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 400 Bad Request\r\n");

    /* an odd status becomes a plain 500; the app's own 500 keeps its message; a reply that
     * filled the scratch buffer to its last byte (possibly cut short) is a 500 */
    respond(&APP, "GET /teapot HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n"); has("internal error");
    respond(&APP, "POST /failed HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n"); has("Saving failed."); assert(!strstr(out, "internal error"));
    respond(&APP, "POST /full HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n"); assert(!strstr(out, "aaaa"));

    /* out too small for headers + body: a 500 with a short body, never cut */
    http_req_t p; parse(&p, "POST /big HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
    n = http_respond(&APP, &p, out, 400, &body, &bl);
    assert(n == strlen(out) && n <= 400);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n");
    n = http_respond(&APP, &p, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 200 OK\r\n"); assert(n > 1500);
    (void)seen;

    puts("http: ok");
    return 0;
}
```

`static char out[4096]` in the test stays as it is.

- [ ] **Step 2: Run it and watch it fail**

Run: `cd cmm366a && CC=clang tests/host.sh 2>&1 | grep -A5 '^http'`
Expected: `http: BUILD FAILED` (`x_auth` is not a member, and the initializer doesn't match).

- [ ] **Step 3: `http.h`**

- `#define HTTP_REQ_MAX  2048` becomes `#define HTTP_REQ_MAX  4096`.
- In `http_req_t`, after `char     method[8], path[64];` add:
  ```c
      char     x_auth[65], x_body[65];   /* X-Auth, X-Body-SHA256: "" absent; "!" longer than 64 */
  ```
- Replace the whole `http_app_t` typedef (and its comments) with the one under Interfaces
  above, commented:
  ```c
  /* What the app supplies for routing. GET / is the page; any other GET goes to get (*text set:
   * a text/plain reply, else JSON), any POST to post. Both return the HTTP status (200, 400,
   * 401, 403, 404, 405, 409, 413, 429, 500 or 503) with the body in out; an unknown path is
   * their 404. */
  ```

- [ ] **Step 4: `http.c`**

- At the start of `parse()`, before `size_t pos = 0;`, add
  `r->x_auth[0] = r->x_body[0] = 0;          /* parse runs again on every piece: start clean */`.
- In the header branch, replace
  ```c
              if (c < ll && name_is(l, c, "content-length")) {
                  if (have_len || !parse_length(l + c + 1, ll - c - 1, &len)) { r->state = HTTP_BAD; return; }
                  have_len = true;
              }
  ```
  with
  ```c
              if (c < ll && name_is(l, c, "content-length")) {
                  if (have_len || !parse_length(l + c + 1, ll - c - 1, &len)) { r->state = HTTP_BAD; return; }
                  have_len = true;
              } else if (c < ll && (name_is(l, c, "x-auth") || name_is(l, c, "x-body-sha256"))) {
                  char *dst = name_is(l, c, "x-auth") ? r->x_auth : r->x_body;
                  if (dst[0]) { r->state = HTTP_BAD; return; }               /* given twice */
                  const uint8_t *v = l + c + 1;
                  size_t vn = ll - c - 1;
                  while (vn && (*v == ' ' || *v == '\t')) { v++; vn--; }
                  while (vn && (v[vn - 1] == ' ' || v[vn - 1] == '\t')) vn--;
                  if (vn == 0 || vn > 64) { dst[0] = '!'; dst[1] = 0; }       /* never a valid signature */
                  else { memcpy(dst, v, vn); dst[vn] = 0; }
              }
  ```
- In `reason()`, add `case 401: return "Unauthorized";` and `case 503: return "Service Unavailable";`.
  In `known_code()`, add `code == 401 ||` and `|| code == 503`.
- Replace the body of `http_respond`, from `bool get = ...` to the end, with:
  ```c
      bool get = strcmp(r->method, "GET") == 0, post = strcmp(r->method, "POST") == 0, text = false;
      if (strcmp(r->path, "/") == 0) {
          if (!get) return json_reply(out, outlen, 405, "{\"ok\":false,\"error\":\"method not allowed\"}");
          size_t n = emit(out, outlen, 200, "text/html; charset=utf-8", "Content-Encoding: gzip\r\n",
                          NULL, 0, false, app->page_len);
          if (!n) return json_reply(out, outlen, 500, "{\"ok\":false,\"error\":\"reply too large\"}");
          *body = app->page; *body_len = app->page_len;
          return n;
      }
      scratch[0] = 0;
      int code;
      if (get) code = app->get(app->ctx, r->path, scratch, sizeof scratch, &text);
      else if (post) code = app->post(app->ctx, r, scratch, sizeof scratch);
      else return json_reply(out, outlen, 405, "{\"ok\":false,\"error\":\"method not allowed\"}");
      scratch[sizeof scratch - 1] = 0;
      if (!known_code(code) || strlen(scratch) == sizeof scratch - 1)   /* odd code, or a reply that may be cut */
          return json_reply(out, outlen, 500, "{\"ok\":false,\"error\":\"internal error\"}");
      if (text) {
          size_t n = emit(out, outlen, code, "text/plain; charset=utf-8", "", scratch, strlen(scratch), true, strlen(scratch));
          return n ? n : json_reply(out, outlen, 500, "{\"ok\":false,\"error\":\"reply too large\"}");
      }
      return json_reply(out, outlen, code, scratch);
  }
  ```
  (`scratch[0] = 0; int code = 200;` and the old route chain go.)

- [ ] **Step 5: Keep `web.c` building (a thin adapter, replaced in Task 7)**

In `cmm366a/src/app/web.c`, replace the line
`static http_app_t app = {status_json, settings_json, post_settings, post_password, web_page, WEB_PAGE_LEN, NULL, post_relay};`
with:

```c
/* The old routes behind the new callbacks, until Task 7 of the protocol plan. */
static int app_get(void *ctx, const char *path, char *out, size_t cap, bool *text)
{
    (void)text;
    if (!strcmp(path, "/api/status")) { status_json(ctx, out, cap); return 200; }
    if (!strcmp(path, "/api/settings")) { settings_json(ctx, out, cap); return 200; }
    if (!strcmp(path, "/api/password") || !strcmp(path, "/api/relay")) return fail(out, cap, 405, "method not allowed");
    return fail(out, cap, 404, "not found");
}
static int app_post(void *ctx, const http_req_t *r, char *out, size_t cap)
{
    if (!strcmp(r->path, "/api/settings")) return post_settings(ctx, r, out, cap);
    if (!strcmp(r->path, "/api/password")) return post_password(ctx, r, out, cap);
    if (!strcmp(r->path, "/api/relay")) return post_relay(ctx, r, out, cap);
    if (!strcmp(r->path, "/api/status")) return fail(out, cap, 405, "method not allowed");
    return fail(out, cap, 404, "not found");
}
static http_app_t app = {web_page, WEB_PAGE_LEN, app_get, app_post, NULL};
```

- [ ] **Step 6: Run the tests and both builds**

Run: `cd cmm366a && CC=clang tests/host.sh 2>&1 | grep -E '^http|FAILED|safety'; ninja -C build 2>&1 | grep -iE 'warning|error' ; ninja -C build >/dev/null && arm-none-eabi-size build/cmm366a.elf`
Expected: `http: ok`, `safety: ok`, no warnings or errors, and the size printed. bss grows by
about 8.7 KB: four 4 KB request buffers instead of four 2 KB ones.

- [ ] **Step 7: Commit**

```bash
git add cmm366a/src/app/http.h cmm366a/src/app/http.c cmm366a/tests/test_http.c cmm366a/src/app/web.c
git commit -m "CMM366A HTTP: the signature headers, 4 KB requests, one GET and one POST callback

<trailers>"
```

---

### Task 6: the protocol's pieces (`proto`): identity, boots, replies, secrets

**Files:**
- Create: `cmm366a/src/app/proto.h`, `cmm366a/src/app/proto.c`, `cmm366a/tests/test_proto.c`
- Modify: `cmm366a/tests/host.sh` (one `t` line)

**Interfaces:**
- Consumes:
  - `cfg_lines` (Task 3);
  - `signreq_pad` and `signreq_unhex` (Task 1);
  - `sha256_*`, and `ip4_fmt` (`../src/lib/ip4.h`);
  - `wipe` (`src/app/wipe.h`).
- Produces:
  ```c
  #define PROTO_HOST_MAX 16
  void proto_host(const uint8_t uid[12], char out[PROTO_HOST_MAX]);       /* "cmm366a-xxxxxx" */
  void proto_mac(const uint8_t uid[12], char out[18]);                     /* "02:xx:xx:xx:xx:xx" */
  uint32_t proto_boots(uint32_t a, uint32_t b, bool *lost, uint32_t *a_out, uint32_t *b_out);
  typedef struct { const char *version, *host, *mac; uint32_t ip, uptime_ms, boots; } proto_status_t;
  size_t proto_status_json(const proto_status_t *s, char *out, size_t cap);
  size_t proto_login_json(bool set, const uint8_t salt[16], char *out, size_t cap);
  size_t proto_hardware_json(char *out, size_t cap);
  size_t proto_settings_json(const cfg_t *c, char *out, size_t cap);
  int  proto_take_mqtt_pass(char *body, size_t *len, const uint8_t key[32], const char *nonce,
                            char pass[CFG_MQTT_PASS_MAX + 1]);
  bool proto_new_key(const char *body, size_t len, const uint8_t key[32], const char *nonce,
                     uint8_t salt_out[16], uint8_t key_out[32]);
  ```
  Each `*_json` returns the length, or 0 if it doesn't fit.

- [ ] **Step 1: Write the failing test**

Create `cmm366a/tests/test_proto.c`:

```c
/* test_proto.c — src/app/proto.c. The made-up chip ID 01..0c gives cmm366a-1d7a95 (FNV-1a, as
 * ha_node_id) and 02:20:64:02:ca:b3 (SHA-256). The pads are tools/stopbitlib.py's (key from
 * "correct horse", nonce 0123456789abcdef0123456789abcdef). */
#include "proto.h"
#include "signreq.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char NONCE[] = "0123456789abcdef0123456789abcdef";
static uint8_t key[32];

static void test_identity(void)
{
    uint8_t uid[12];
    for (int i = 0; i < 12; i++) uid[i] = (uint8_t)(i + 1);
    char h[PROTO_HOST_MAX], m[18];
    proto_host(uid, h);
    proto_mac(uid, m);
    assert(!strcmp(h, "cmm366a-1d7a95") && !strcmp(m, "02:20:64:02:ca:b3"));
}

static void test_boots(void)
{
    bool lost; uint32_t a, b;
    assert(proto_boots(0, 0, &lost, &a, &b) == 1 && lost && a == 1 && b == ~1u);   /* never counted, or lost */
    assert(proto_boots(5, ~5u, &lost, &a, &b) == 6 && !lost && a == 6 && b == ~6u);
    assert(proto_boots(5, 7, &lost, &a, &b) == 1 && lost);
    assert(proto_boots(0xFFFFFFFFu, 0, &lost, &a, &b) == 1 && !lost);                /* past the top: 1 */
}

static void test_json(void)
{
    char out[512];
    proto_status_t s = {"0.1.0-dev", "cmm366a-1d7a95", "02:20:64:02:ca:b3", 0, 1234, 3};
    size_t n = proto_status_json(&s, out, sizeof out);
    assert(n == strlen(out) && !strcmp(out, "{\"mode\":\"app\",\"board\":\"cmm366a\",\"version\":\"0.1.0-dev\","
        "\"host\":\"cmm366a-1d7a95\",\"mac\":\"02:20:64:02:ca:b3\",\"ip\":null,\"uptime_ms\":1234,\"boots\":3,"
        "\"running_slot\":0}"));
    uint8_t ipb[4] = {192, 0, 2, 9};                       /* network byte order */
    memcpy(&s.ip, ipb, 4);
    proto_status_json(&s, out, sizeof out);
    assert(strstr(out, "\"ip\":\"192.0.2.9\","));
    assert(proto_status_json(&s, out, 40) == 0);

    uint8_t salt[16];
    for (int i = 0; i < 16; i++) salt[i] = (uint8_t)i;
    proto_login_json(true, salt, out, sizeof out);
    assert(!strcmp(out, "{\"password_set\":true,\"salt\":\"000102030405060708090a0b0c0d0e0f\",\"update_key\":false}"));
    proto_login_json(false, salt, out, sizeof out);
    assert(!strcmp(out, "{\"password_set\":false,\"salt\":\"\",\"update_key\":false}"));
    proto_hardware_json(out, sizeof out);
    assert(!strcmp(out, "{\"board\":\"cmm366a\",\"mcu\":\"STM32F205RE\",\"wifi\":\"EMC3290\"}"));
}

static void test_settings_json(void)
{
    static char out[1536];
    cfg_t c; cfg_defaults(&c);
    size_t n = proto_settings_json(&c, out, sizeof out);
    assert(n == strlen(out));
    assert(!strcmp(out, "{\"text\":\"writers=none\\nline=rs485\\nrs485_baud=9600\\nrs485_format=8N1\\n"
        "rs485_timeout_ms=1000\\nrs485_turn_ms=0\\nmqtt_host=\\nmqtt_port=1883\\nmqtt_user=\\n"
        "mqtt_prefix=homeassistant\\npoll=on\\npoll_s=5\\npoll_unit=1\\nrelay_control=off\\ninput1=off\\n"
        "input2=off\\nusb_power=off\\n\"}"));
    /* quotes and backslashes in a value are escaped */
    char e[160];
    assert(cfg_set(&c, "mqtt_user", "a\"b\\c", e, sizeof e));
    proto_settings_json(&c, out, sizeof out);
    assert(strstr(out, "mqtt_user=a\\\"b\\\\c\\n"));
    /* the longest settings fit the reply scratch (http.c's 1536 bytes) */
    char w[ACL_TEXT] = "", host[65], user[65], pre[33];
    for (int i = 0; i < ACL_MAX; i++) {
        char one[24];
        snprintf(one, sizeof one, "%s198.51.100.%d/31", i ? ", " : "", 100 + 2 * i);
        strcat(w, one);
    }
    memset(host, 'h', 64); host[64] = 0;
    memset(user, '"', 64); user[64] = 0;
    memset(pre, 'p', 32); pre[32] = 0;
    assert(cfg_set(&c, "writers", w, e, sizeof e) && cfg_set(&c, "mqtt_host", host, e, sizeof e) &&
           cfg_set(&c, "mqtt_user", user, e, sizeof e) && cfg_set(&c, "mqtt_prefix", pre, e, sizeof e));
    n = proto_settings_json(&c, out, sizeof out);
    assert(n > 0 && n < sizeof out);
    assert(proto_settings_json(&c, out, 100) == 0);
}

static void test_mqtt_pass(void)
{
    static const char ENC[] = "433c257b238c9510d9faf4e9f5625732e7a59e698a59b956c4184da3a5841dca"
                              "34de07d6c4fbf45a09df5a16a3718f765a99ff65bc72b2733941acfe17fecc87";
    char body[400], pass[CFG_MQTT_PASS_MAX + 1];
    size_t len;
    /* taken out of the middle, with its newline */
    len = (size_t)snprintf(body, sizeof body, "poll_s=10\nmqtt_pass_enc=%s\nusb_power=on", ENC);
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == 1 && !strcmp(pass, "s3cret pass"));
    assert(len == strlen("poll_s=10\nusb_power=on") && !memcmp(body, "poll_s=10\nusb_power=on", len));
    /* the last line, with CRLF before it */
    len = (size_t)snprintf(body, sizeof body, "poll_s=10\r\nmqtt_pass_enc=%s", ENC);
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == 1 && len == strlen("poll_s=10\r\n"));
    /* none: 0, the body unchanged */
    len = (size_t)snprintf(body, sizeof body, "poll_s=10\nxmqtt_pass_enc=%s", ENC);
    size_t before = len;
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == 0 && len == before && pass[0] == 0);
    /* malformed or unusable: -1 */
    len = (size_t)snprintf(body, sizeof body, "mqtt_pass_enc=%.127s", ENC);
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == -1);
    len = (size_t)snprintf(body, sizeof body, "mqtt_pass_enc=%s", ENC);
    assert(proto_take_mqtt_pass(body, &len, key, "another nonce", pass) == -1 && pass[0] == 0);   /* garbage, not printable */
    char zero[129];
    memset(zero, '0', 128); zero[128] = 0;                 /* decrypts to the pad itself: not printable */
    len = (size_t)snprintf(body, sizeof body, "mqtt_pass_enc=%s", zero);
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == -1);
}

static void test_new_key(void)
{
    static const char B[] = "salt=000102030405060708090a0b0c0d0e0f&key="
                            "0fefa28936960bc77a8a027ccb52b6a34340dd733efbc74746fe5ee6656fe028";
    uint8_t salt[16], k[32];
    assert(proto_new_key(B, strlen(B), key, NONCE, salt, k));
    for (int i = 0; i < 16; i++) assert(salt[i] == i);
    for (int i = 0; i < 32; i++) assert(k[i] == 32 + i);
    char bad[120];
    strcpy(bad, B); bad[0] = 'S';
    assert(!proto_new_key(bad, strlen(bad), key, NONCE, salt, k));
    assert(!proto_new_key(B, strlen(B) - 1, key, NONCE, salt, k));
    strcpy(bad, B); bad[60] = 'z';
    assert(!proto_new_key(bad, strlen(bad), key, NONCE, salt, k));
}

int main(void)
{
    assert(signreq_unhex("8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195", key, 32));
    test_identity(); test_boots(); test_json(); test_settings_json(); test_mqtt_pass(); test_new_key();
    puts("proto: ok");
    return 0;
}
```

Add to `cmm366a/tests/host.sh`, after the `t gate` line:
```sh
t proto  -I../src/lib -Isrc/app tests/test_proto.c src/app/proto.c src/app/config.c ../src/lib/acl.c ../src/lib/ip4.c ../src/lib/sha256.c ../src/lib/signreq.c
```

- [ ] **Step 2: Run it and watch it fail**

Run: `cd cmm366a && CC=clang tests/host.sh 2>&1 | grep -A3 '^proto'`
Expected: `proto: BUILD FAILED`.

- [ ] **Step 3: Write `cmm366a/src/app/proto.h`**

```c
/* proto.h — the parts of Stopbit's protocol (tools/stopbitlib.py) that need no hardware: the
 * identity (host, mac), the boot count's check, the bodies of /status, /api/login,
 * /api/hardware and /api/settings, and the secrets that arrive under a pad. Pure C. */
#ifndef PROTO_H
#define PROTO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"

#define PROTO_HOST_MAX 16       /* "cmm366a-" + 6 hex + NUL */

/* "cmm366a-" and the low 24 bits of FNV-1a over the chip's 96-bit ID: the same hash as
 * ha_node_id (ha.c), so the host and the Home Assistant node share their digits. */
void proto_host(const uint8_t uid[12], char out[PROTO_HOST_MAX]);
/* A locally administered unicast MAC, "02:" and the first 5 bytes of SHA-256(uid): an identity
 * for the Manager, stable across reflashes and module swaps (the module's own MAC is unknown). */
void proto_mac(const uint8_t uid[12], char out[18]);
/* The boot count from two backup registers. A pair that checks out (b == ~a) counts on from a;
 * anything else starts at 1 with *lost set. Returns the count; *a_out, *b_out are to be
 * written back. */
uint32_t proto_boots(uint32_t a, uint32_t b, bool *lost, uint32_t *a_out, uint32_t *b_out);

typedef struct {
    const char *version, *host, *mac;
    uint32_t ip;                /* network byte order; 0: not known */
    uint32_t uptime_ms, boots;
} proto_status_t;
/* Each returns the length written (with a NUL after it), or 0 if out (cap) is too small. */
size_t proto_status_json(const proto_status_t *s, char *out, size_t cap);
size_t proto_login_json(bool set, const uint8_t salt[16], char *out, size_t cap);
size_t proto_hardware_json(char *out, size_t cap);
size_t proto_settings_json(const cfg_t *c, char *out, size_t cap);   /* {"text":"name=value\n..."} */

/* Takes a "mqtt_pass_enc=<128 hex>" line out of body (in place; *len shrinks; the freed tail is
 * wiped), decrypting it with HMAC(key, "mqttpw0\n" nonce) || HMAC(key, "mqttpw1\n" nonce) into
 * pass (zero-filled, NUL-terminated). 0: no such line (body unchanged, pass ""); 1: taken; -1:
 * malformed, or not 1 to 63 printable characters followed by zeros. */
int proto_take_mqtt_pass(char *body, size_t *len, const uint8_t key[32], const char *nonce,
                         char pass[CFG_MQTT_PASS_MAX + 1]);
/* POST /api/password's body, exactly "salt=<32 hex>&key=<64 hex>", the key XORed with
 * HMAC(key, "newkey\n" nonce). False if malformed, or if the new key would be all zero. */
bool proto_new_key(const char *body, size_t len, const uint8_t key[32], const char *nonce,
                   uint8_t salt_out[16], uint8_t key_out[32]);
#endif
```

- [ ] **Step 4: Write `cmm366a/src/app/proto.c`**

```c
/* proto.c — see proto.h. */
#include "proto.h"
#include <stdio.h>
#include <string.h>
#include "ip4.h"
#include "sha256.h"
#include "signreq.h"
#include "wipe.h"

void proto_host(const uint8_t uid[12], char out[PROTO_HOST_MAX])
{
    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < 12; i++) { h ^= uid[i]; h *= 0x01000193u; }
    snprintf(out, PROTO_HOST_MAX, "cmm366a-%06lx", (unsigned long)(h & 0xFFFFFFu));
}

void proto_mac(const uint8_t uid[12], char out[18])
{
    sha256_t s;
    uint8_t d[32];
    sha256_init(&s);
    sha256_update(&s, uid, 12);
    sha256_final(&s, d);
    snprintf(out, 18, "02:%02x:%02x:%02x:%02x:%02x", d[0], d[1], d[2], d[3], d[4]);
}

uint32_t proto_boots(uint32_t a, uint32_t b, bool *lost, uint32_t *a_out, uint32_t *b_out)
{
    uint32_t n;
    *lost = b != ~a;
    n = *lost ? 1 : a + 1;
    if (n == 0) n = 1;
    *a_out = n;
    *b_out = ~n;
    return n;
}

static size_t fit(int n, size_t cap) { return n > 0 && (size_t)n < cap ? (size_t)n : 0; }

size_t proto_status_json(const proto_status_t *s, char *out, size_t cap)
{
    char ip[24] = "null";
    if (s->ip) {
        char a[16];
        ip4_fmt(s->ip, a);
        snprintf(ip, sizeof ip, "\"%s\"", a);
    }
    return fit(snprintf(out, cap, "{\"mode\":\"app\",\"board\":\"cmm366a\",\"version\":\"%s\",\"host\":\"%s\","
                        "\"mac\":\"%s\",\"ip\":%s,\"uptime_ms\":%lu,\"boots\":%lu,\"running_slot\":0}",
                        s->version, s->host, s->mac, ip, (unsigned long)s->uptime_ms, (unsigned long)s->boots), cap);
}

size_t proto_login_json(bool set, const uint8_t salt[16], char *out, size_t cap)
{
    char h[33] = "";
    if (set) for (int i = 0; i < 16; i++) snprintf(h + 2 * i, 3, "%02x", salt[i]);
    return fit(snprintf(out, cap, "{\"password_set\":%s,\"salt\":\"%s\",\"update_key\":false}",
                        set ? "true" : "false", h), cap);
}

size_t proto_hardware_json(char *out, size_t cap)
{
    return fit(snprintf(out, cap, "{\"board\":\"cmm366a\",\"mcu\":\"STM32F205RE\",\"wifi\":\"EMC3290\"}"), cap);
}

size_t proto_settings_json(const cfg_t *c, char *out, size_t cap)
{
    static char text[1024];             /* the longest lines are about 700 bytes (test_proto) */
    static const char head[] = "{\"text\":\"";
    size_t tn = cfg_lines(c, text, sizeof text);
    if (!tn || cap < sizeof head + 3) return 0;
    size_t at = sizeof head - 1;
    memcpy(out, head, at);
    for (size_t i = 0; i < tn; i++) {
        char e[8];
        size_t en;
        unsigned char ch = (unsigned char)text[i];
        if (ch == '"' || ch == '\\') { e[0] = '\\'; e[1] = (char)ch; en = 2; }
        else if (ch == '\n') { e[0] = '\\'; e[1] = 'n'; en = 2; }
        else if (ch < 0x20) { snprintf(e, sizeof e, "\\u%04x", ch); en = 6; }
        else { e[0] = (char)ch; en = 1; }
        if (at + en + 3 > cap) return 0;            /* and room for "}, NUL */
        memcpy(out + at, e, en);
        at += en;
    }
    memcpy(out + at, "\"}", 3);
    return at + 2;
}

int proto_take_mqtt_pass(char *body, size_t *len, const uint8_t key[32], const char *nonce,
                         char pass[CFG_MQTT_PASS_MAX + 1])
{
    static const char K[] = "mqtt_pass_enc=";
    const size_t kl = sizeof K - 1;
    size_t n = *len, pos = 0;
    memset(pass, 0, CFG_MQTT_PASS_MAX + 1);
    while (pos < n) {
        size_t e = pos;
        while (e < n && body[e] != '\n') e++;
        size_t ll = e - pos;
        if (ll >= kl && !memcmp(body + pos, K, kl)) {
            size_t vl = ll - kl;
            if (vl && body[pos + kl + vl - 1] == '\r') vl--;
            if (vl != 128) return -1;
            char hx[129];
            uint8_t v[64], pad[64];
            memcpy(hx, body + pos + kl, 128);
            hx[128] = 0;
            bool good = signreq_unhex(hx, v, 64);
            if (good) {
                signreq_pad(key, "mqttpw0\n", nonce, pad);
                signreq_pad(key, "mqttpw1\n", nonce, pad + 32);
                for (int i = 0; i < 64; i++) v[i] ^= pad[i];
                size_t m = 0;
                while (m < 64 && v[m]) m++;
                good = m >= 1 && m <= 63;
                for (size_t i = 0; good && i < m; i++) if (v[i] < 0x20 || v[i] > 0x7e) good = false;
                for (size_t i = m; good && i < 64; i++) if (v[i]) good = false;
                if (good) memcpy(pass, v, m);
            }
            wipe(v, sizeof v); wipe(pad, sizeof pad); wipe(hx, sizeof hx);
            if (!good) return -1;
            size_t cut = e < n ? e + 1 : e;             /* the line, and its newline if any */
            memmove(body + pos, body + cut, n - cut);
            *len = n - (cut - pos);
            wipe(body + *len, cut - pos);
            return 1;
        }
        pos = e + 1;
    }
    return 0;
}

bool proto_new_key(const char *body, size_t len, const uint8_t key[32], const char *nonce,
                   uint8_t salt_out[16], uint8_t key_out[32])
{
    char s[33], k[65];
    uint8_t pad[32], acc = 0;
    if (len != 5 + 32 + 5 + 64 || memcmp(body, "salt=", 5) || memcmp(body + 37, "&key=", 5)) return false;
    memcpy(s, body + 5, 32); s[32] = 0;
    memcpy(k, body + 42, 64); k[64] = 0;
    bool ok = signreq_unhex(s, salt_out, 16) && signreq_unhex(k, key_out, 32);
    if (ok) {
        signreq_pad(key, "newkey\n", nonce, pad);
        for (int i = 0; i < 32; i++) { key_out[i] ^= pad[i]; acc |= key_out[i]; }
        ok = acc != 0;
    }
    wipe(pad, sizeof pad); wipe(k, sizeof k);
    return ok;
}
```

- [ ] **Step 5: Run the tests and watch them pass**

Run: `cd cmm366a && CC=clang tests/host.sh 2>&1 | grep -E '^proto|FAILED|safety'`
Expected: `proto: ok`, `safety: ok`.

- [ ] **Step 6: Commit**

```bash
git add cmm366a/src/app/proto.h cmm366a/src/app/proto.c cmm366a/tests/test_proto.c cmm366a/tests/host.sh
git commit -m "CMM366A: proto, the identity, the boot count, the protocol's replies and secrets

<trailers>"
```

---

### Task 7: the firmware's routes, identity and boot count

**Files:**
- Modify: `cmm366a/src/app/web.c`, `cmm366a/src/app/web.h`, `cmm366a/src/app/main.c`,
  `cmm366a/src/hw/board.c`, `cmm366a/src/hw/board.h`

**Interfaces:**
- Consumes: `gate_*` (Task 4), `proto_*` (Task 6), `cfg_apply_lines` (Task 3), and the
  `http_app_t` and `http_req_t` fields from Task 5.
- Produces:
  - `typedef struct { const char *host, *mac; uint32_t boots; bool boots_lost; } web_ident_t;` in `web.h`
  - `void web_init(net_t *net, cfg_t *cfg, const mqtt_t *mq, const poll_t *pl, const ha_t *ha, const relay_t *relay, const inputs_t *inputs, const web_ident_t *id, void (*changed)(void), int (*relay_switch)(bool on));`
  - `uint32_t board_bkp_read(int i); void board_bkp_write(int i, uint32_t v);` in `board.h` (i 0 to 19)

This task is glue to hardware and isn't host-tested. Its tests are the build, the CMM366A
host suite (unchanged pieces), the safety check, and Task 11 on the board.

- [ ] **Step 1: The backup registers (`board.h`, `board.c`)**

Add to `board.h`, after `board_uid`:
```c
/* RTC backup registers BKP0R..BKP19R (i 0 to 19; others read 0, write nothing): kept through
 * resets, the watchdog, DFU and reflashing, and through power cuts while VBAT or the supercap
 * holds. */
uint32_t board_bkp_read(int i);
void     board_bkp_write(int i, uint32_t v);
```
Add to `board.c`, after `board_uid`:
```c
uint32_t board_bkp_read(int i) {
    if (i < 0 || i > 19) return 0;
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;
    return (&RTC->BKP0R)[i];
}

void board_bkp_write(int i, uint32_t v) {
    if (i < 0 || i > 19) return;
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;
    PWR->CR |= PWR_CR_DBP;              /* the backup domain is write-protected after reset */
    (&RTC->BKP0R)[i] = v;
    PWR->CR &= ~PWR_CR_DBP;
}
```

- [ ] **Step 2: `web.h`**

Add before `web_init`:
```c
typedef struct {
    const char *host, *mac;     /* proto_host, proto_mac: /status's identity */
    uint32_t boots;             /* proto_boots */
    bool     boots_lost;        /* the count restarted at 1 (backup domain lost, or the first start) */
} web_ident_t;
```
Change `web_init`'s declaration to the one under Interfaces, and replace its comment's last
sentence with: `id: /status's identity and boot count (kept by the caller). relay_switch: POST
/api/relay's switch (main's; RELAY_DONE or RELAY_REFUSED). Every POST must be signed with
cfg->web_key (gate.h).`

- [ ] **Step 3: `web.c`, the new routes**

- Includes: replace `#include "auth.h"` with `#include "gate.h"` and `#include "proto.h"`.
- Statics: replace `static auth_guard_t guard;` with:
  ```c
  static gate_t gate;
  static const web_ident_t *w_id;
  static char pbody[HTTP_REQ_MAX + 1];  /* a signed POST's body with a NUL: wiped after use */
  ```
- In `status_json`, replace
  ```c
      at = put(out, cap, at, ",\"up\":%lu,\"pw\":%s,\"alarm\":%s,\"wifi\":{\"state\":\"%s\",\"rssi\":%d,\"ip\":",
               (unsigned long)(board_ms() / 1000), auth_is_set(w_cfg->web_key) ? "true" : "false",
  ```
  with
  ```c
      at = put(out, cap, at, ",\"up\":%lu,\"boots\":%lu,\"boots_lost\":%s,\"pw\":%s,\"alarm\":%s,"
               "\"wifi\":{\"state\":\"%s\",\"rssi\":%d,\"ip\":",
               (unsigned long)(board_ms() / 1000), (unsigned long)w_id->boots, w_id->boots_lost ? "true" : "false",
               gate_is_set(w_cfg->web_key) ? "true" : "false",
  ```
  The lines after it, `gateway_alarm()` onwards, stay as they are.
- In `settings_json`, change `auth_is_set(w_cfg->web_key)` to `gate_is_set(w_cfg->web_key)`.
- Delete:
  - the old `check()`, `post_settings()`, `post_password()` and `post_relay()`;
  - their comments;
  - Task 5's adapter (`app_get`, `app_post`, `app`).

  Keep `fail()` and `save_and_apply()`.
- Add after `save_and_apply()`:

```c
static bool rnd(uint8_t *d, size_t n) { return rng_bytes(d, n); }

/* POST /api/config: name=value lines (cfg_apply_lines) and an optional mqtt_pass_enc line, all
 * or nothing; saved only if something changed. */
static int post_config(char *b, size_t len, const char *nonce, char *out, size_t cap) {
    static cfg_t t;
    static char pass[CFG_MQTT_PASS_MAX + 1];
    char err[160];
    int code;
    t = *w_cfg;
    int k = proto_take_mqtt_pass(b, &len, w_cfg->web_key, nonce, pass);
    if (k < 0) code = fail(out, cap, 400, "mqtt_pass_enc: the MQTT password must be 1 to 63 printable characters.");
    else if (!cfg_apply_lines(&t, b, len, err, sizeof err)) code = fail(out, cap, 400, err);
    else if (k == 1 && !cfg_set(&t, "mqtt_pass", pass, err, sizeof err)) code = fail(out, cap, 400, err);
    else if (!memcmp(&t, w_cfg, sizeof t)) { put(out, cap, 0, "{\"ok\":true}"); code = 200; }   /* nothing to save */
    else code = save_and_apply(&t, out, cap);
    wipe(pass, sizeof pass);
    wipe(&t, sizeof t);                                 /* it held the WiFi and MQTT passwords */
    return code;
}

/* POST /api/password: salt=..&key=.., the new key under the old key's pad (proto_new_key). */
static int post_password(const char *b, size_t len, const char *nonce, char *out, size_t cap) {
    static cfg_t t;
    int code;
    t = *w_cfg;
    if (!proto_new_key(b, len, w_cfg->web_key, nonce, t.web_salt, t.web_key))
        code = fail(out, cap, 400, "Malformed password request.");
    else code = save_and_apply(&t, out, cap);
    wipe(&t, sizeof t);
    return code;
}

/* POST /api/relay: the body is exactly on or off; then the relay's rules (relay_control). */
static int post_relay(const char *b, size_t len, char *out, size_t cap) {
    bool on = len == 2 && !memcmp(b, "on", 2);
    if (!on && !(len == 3 && !memcmp(b, "off", 3))) return fail(out, cap, 400, "on or off");
    if (!w_relay_switch || w_relay_switch(on) != RELAY_DONE) return fail(out, cap, 409, "Relay control is off.");
    put(out, cap, 0, "{\"ok\":true,\"on\":%s}", w_relay->on ? "true" : "false");
    return 200;
}

static bool is(const char *a, const char *b) { return !strcmp(a, b); }

static int app_get(void *ctx, const char *path, char *out, size_t cap, bool *text) {
    (void)ctx;
    if (is(path, "/api/status")) { status_json(NULL, out, cap); return 200; }
    if (is(path, "/api/config")) { settings_json(NULL, out, cap); return 200; }
    if (is(path, "/api/settings"))
        return proto_settings_json(w_cfg, out, cap) ? 200 : fail(out, cap, 500, "reply too large");
    if (is(path, "/status")) {
        net_status_t ns;
        net_status(w_net, &ns);
        proto_status_t s = {FW_VERSION, w_id->host, w_id->mac, ns.ip, board_ms(), w_id->boots};
        return proto_status_json(&s, out, cap) ? 200 : fail(out, cap, 500, "reply too large");
    }
    if (is(path, "/nonce")) {
        char n[33];
        if (!gate_nonce(&gate, rnd, n)) return fail(out, cap, 503, "The random number generator failed.");
        snprintf(out, cap, "%s\n", n);
        *text = true;
        return 200;
    }
    if (is(path, "/api/login")) { proto_login_json(gate_is_set(w_cfg->web_key), w_cfg->web_salt, out, cap); return 200; }
    if (is(path, "/api/hardware")) { proto_hardware_json(out, cap); return 200; }
    if (is(path, "/api/check") || is(path, "/api/password") || is(path, "/api/relay"))
        return fail(out, cap, 405, "Use a signed POST.");
    return fail(out, cap, 404, "not found");
}

static int app_post(void *ctx, const http_req_t *r, char *out, size_t cap) {
    (void)ctx;
    const char *p = r->path;
    if (!is(p, "/api/check") && !is(p, "/api/config") && !is(p, "/api/password") && !is(p, "/api/relay")) {
        bool get_only = is(p, "/api/status") || is(p, "/api/settings") || is(p, "/status") || is(p, "/nonce") ||
                        is(p, "/api/login") || is(p, "/api/hardware");
        return get_only ? fail(out, cap, 405, "GET only.") : fail(out, cap, 404, "not found");
    }
    char nonce[33];
    const uint8_t *b = r->buf + r->body_off;
    gate_result_t g = gate_check(&gate, w_cfg->web_key, "POST", p, r->x_auth, r->x_body, b, r->body_len, now, nonce);
    if (g == GATE_NOT_SET) return fail(out, cap, 409, "No web password is set. Set one over USB with webpass.");
    if (g == GATE_LOCKED) {
        char m[80];
        snprintf(m, sizeof m, "Too many bad signatures. Try again in %lu s.", (unsigned long)gate_locked_s(&gate, now));
        return fail(out, cap, 429, m);
    }
    if (g != GATE_GOOD) return fail(out, cap, 401, "Bad signature: sign in again.");
    size_t len = r->body_len;
    memcpy(pbody, b, len);
    pbody[len] = 0;
    int code;
    if (is(p, "/api/check")) { put(out, cap, 0, "{\"ok\":true}"); code = 200; }
    else if (is(p, "/api/relay")) code = post_relay(pbody, len, out, cap);
    else if (is(p, "/api/password")) code = post_password(pbody, len, nonce, out, cap);
    else code = post_config(pbody, len, nonce, out, cap);
    wipe(pbody, sizeof pbody);
    wipe(nonce, sizeof nonce);
    return code;
}

static http_app_t app = {web_page, WEB_PAGE_LEN, app_get, app_post, NULL};
```

- In `web_init`:
  - add the parameter `const web_ident_t *id` (in the declared order);
  - set `w_id = id;`;
  - replace `memset(&guard, 0, sizeof guard);` with `memset(&gate, 0, sizeof gate);`.
- In `web_poll`, replace `auth_tick(&guard, now_ms);` with `gate_tick(&gate, now_ms);`.
- If `put` and `wipe` aren't declared before their new uses, keep the existing declaration
  order: `put` is declared at the top, and `wipe.h` is included.

- [ ] **Step 4: `main.c`, the identity and the boot count**

- Add `#include "proto.h"` with the other includes.
- After `static char node[HA_NODE_MAX];` add:
  ```c
  static char host[PROTO_HOST_MAX], mac[18];   /* /status's identity, from the chip's unique ID */
  static web_ident_t ident;
  ```
- In `main()`, replace
  ```c
      uint8_t uid[12];
      board_uid(uid);
      ha_node_id(uid, node);
      wipe(uid, sizeof uid);
  ```
  with
  ```c
      uint8_t uid[12];
      board_uid(uid);
      ha_node_id(uid, node);
      proto_host(uid, host);
      proto_mac(uid, mac);
      wipe(uid, sizeof uid);
      uint32_t ba, bb;
      ident.boots = proto_boots(board_bkp_read(0), board_bkp_read(1), &ident.boots_lost, &ba, &bb);
      board_bkp_write(0, ba);
      board_bkp_write(1, bb);
      ident.host = host;
      ident.mac = mac;
  ```
- Change `web_init(&net, &cfg, &mq, &pl, &ha, &rl, &inp, web_changed, relay_switch);` to
  `web_init(&net, &cfg, &mq, &pl, &ha, &rl, &inp, &ident, web_changed, relay_switch);`.
- In `cmd_status`, after the line that prints the firmware and uptime, add
  `console_printf("boots %lu%s\r\n", (unsigned long)ident.boots, ident.boots_lost ? " (count restarted)" : "");`.

- [ ] **Step 5: Build, check the size, run the host suite**

Run:
```bash
cd cmm366a && cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake >/dev/null && ninja -C build 2>&1 | grep -iE 'warning|error'; ninja -C build >/dev/null && arm-none-eabi-size build/cmm366a.elf && CC=clang tests/host.sh 2>&1 | tail -2
```
Expected:
- no warnings or errors;
- `data + bss` printed: about 52.6 KB before, now roughly 66 KB with the 4 KB request buffers
  and `pbody`. It must stay under 100 KB;
- `safety: ok`.

Also build the debug configuration (`-B build-debug -DFW_DEBUG=ON`). It must build with no
warnings.

- [ ] **Step 6: Commit**

```bash
git add cmm366a/src/app/web.c cmm366a/src/app/web.h cmm366a/src/app/main.c cmm366a/src/hw/board.c cmm366a/src/hw/board.h
git commit -m "CMM366A: Stopbit's routes (signed POSTs), /status's identity, the boot count

<trailers>"
```

---

### Task 8: `webpass` in slices; the old password code goes

**Files:**
- Modify: `cmm366a/src/app/console.h`, `cmm366a/src/app/console.c`, `cmm366a/src/app/main.c`,
  `cmm366a/CMakeLists.txt`, `cmm366a/tests/host.sh`
- Delete: `cmm366a/src/app/auth.h`, `cmm366a/src/app/auth.c`, `cmm366a/tests/test_auth.c`

**Interfaces:**
- Consumes: `pbkdf2_start/step/finish` (Task 2); `GATE_ROUNDS`, `GATE_PW_MIN` and
  `GATE_PW_MAX` (Task 4).
- Produces: `void console_hold(void); void console_release(void);` in `console.h`.

- [ ] **Step 1: `console_hold` and `console_release`**

Add to `console.h`, after `console_ask`:
```c
/* From a command, or a prompt's done(): hold the prompt until console_release(), and read no
 * input meanwhile (it waits in the USB buffer). For work that finishes on later main-loop
 * passes, so that a script waiting for the prompt waits for the work. */
void console_hold(void);
void console_release(void);
```
In `console.c`:
- add `static bool held;` after `static void (*ask_done)(const char *line);`;
- add:
  ```c
  void console_hold(void) { held = true; }
  void console_release(void) {
      if (!held) return;
      held = false;
      console_printf("> ");
  }
  ```
- change each of the three `if (!ask_done) console_printf("> ");` to
  `if (!ask_done && !held) console_printf("> ");`;
- change `while (tud_cdc_available()) {` to
  `while (!held && tud_cdc_available()) {          /* held: input waits in the USB buffer */`. This
  stops reading both at the start of a pass and right after a line that started a hold.

- [ ] **Step 2: `main.c`, the sliced job**

- Replace `#include "auth.h"` with `#include "gate.h"` and `#include "pbkdf2.h"`.
- Replace everything from the comment `/* webpass: asked twice, never echoed; webpass new: 16
  random characters, shown once. */` through the end of `cmd_webpass` with:

```c
/* webpass: asked twice, never echoed; webpass new: 16 random characters, shown once. The key
 * (PBKDF2, GATE_ROUNDS rounds) is derived a slice per main-loop pass, so the watchdog, the
 * module's UART and the gateway's clients are served meanwhile; the console holds its prompt
 * until it is done. The page's sign-in derives the same key from the same password and salt. */
#define WEBPASS_SLICE 120               /* rounds per pass: about 5 ms on the board (see NOTES) */
static struct {
    bool     on, show;
    pbkdf2_t p;
    uint8_t  salt[16];
    char     shown[17];                 /* webpass new's password, printed when done */
    uint32_t t0, worst_us;
} wp;
static char pw_first[GATE_PW_MAX + 1];

static void webpass_begin(const char *pw, bool show) {
    if (wp.on) { console_printf("a web password is already being set\r\n"); return; }
    if (!rng_bytes(wp.salt, sizeof wp.salt)) { console_printf("the random number generator failed; nothing changed\r\n"); return; }
    pbkdf2_start(&wp.p, (const uint8_t *)pw, strlen(pw), wp.salt, sizeof wp.salt, GATE_ROUNDS);
    wp.on = true;
    wp.show = show;
    if (show) snprintf(wp.shown, sizeof wp.shown, "%s", pw);
    wp.t0 = board_ms();
    wp.worst_us = 0;
    console_printf("deriving the key (a second or two)...\r\n");
    console_hold();
}

static void webpass_step(void) {
    if (!wp.on) return;
    uint32_t t = board_us();
    bool done = pbkdf2_step(&wp.p, WEBPASS_SLICE);
    uint32_t d = board_us() - t;
    if (d > wp.worst_us) wp.worst_us = d;
    if (!done) return;
    pbkdf2_finish(&wp.p, cfg.web_key);
    memcpy(cfg.web_salt, wp.salt, sizeof cfg.web_salt);
    dirty = true;
    if (wp.show) console_printf("the new web password (shown only now): %s\r\n", wp.shown);
    console_printf("web password set in %lu ms, longest slice %lu us (type save to keep it after a restart)\r\n",
                   (unsigned long)(board_ms() - wp.t0), (unsigned long)wp.worst_us);
    wipe(&wp, sizeof wp);
    console_release();
}

static void webpass_second(const char *line) {
    if (!line) console_printf("cancelled\r\n");
    else if (strcmp(line, pw_first)) console_printf("the two differ; nothing changed\r\n");
    else webpass_begin(line, false);
    wipe(pw_first, sizeof pw_first);
}
static void webpass_first(const char *line) {
    if (!line) { console_printf("cancelled\r\n"); return; }
    size_t n = strlen(line);
    if (n < GATE_PW_MIN || n > GATE_PW_MAX) { console_printf("a password has %d to %d characters\r\n", GATE_PW_MIN, GATE_PW_MAX); return; }
    memcpy(pw_first, line, n + 1);
    console_ask("Again: ", true, webpass_second);
}
static void cmd_webpass(int argc, char **argv) {
    if (wp.on) { console_printf("a web password is already being set\r\n"); return; }
    if (argc >= 2 && !strcmp(argv[1], "new")) {
        static const char set[] = "abcdefghjkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";   /* no 0/O, 1/l/I */
        uint8_t r[16];
        char pw[17];
        if (!rng_bytes(r, sizeof r)) { wipe(r, sizeof r); console_printf("the random number generator failed; nothing changed\r\n"); return; }
        for (int i = 0; i < 16; i++) pw[i] = set[r[i] % (sizeof set - 1)];
        pw[16] = 0;
        webpass_begin(pw, true);
        wipe(pw, sizeof pw);
        wipe(r, sizeof r);
        return;
    }
    if (argc >= 2 && !strcmp(argv[1], "off")) {
        memset(cfg.web_salt, 0, sizeof cfg.web_salt);
        memset(cfg.web_key, 0, sizeof cfg.web_key);
        dirty = true;
        console_printf("web password cleared: the page can't change anything until one is set (type save to keep this)\r\n");
        return;
    }
    if (argc >= 2) { console_printf("usage: webpass        (asks twice)\r\n       webpass new    (makes a random one and shows it once)\r\n       webpass off    (clears it; the page then changes nothing)\r\n"); return; }
    console_ask("New web password (8 to 64 characters): ", true, webpass_first);
}
```

- In the main loop, after `web_poll(board_ms());`, add `webpass_step();                     /* a slice of webpass's key, if one is being derived */`.
- Replace any remaining `AUTH_MIN_LEN` and `AUTH_MAX_LEN` in `main.c` with `GATE_PW_MIN` and
  `GATE_PW_MAX`. Check with `grep -n AUTH_ cmm366a/src/app/*.c`, which should print nothing.

- [ ] **Step 3: The old code goes; `pbkdf2.c` comes in**

```bash
git rm cmm366a/src/app/auth.h cmm366a/src/app/auth.c cmm366a/tests/test_auth.c
```
- In `cmm366a/tests/host.sh`, delete the line starting `t auth `.
- In `cmm366a/CMakeLists.txt`, add `${LIB}/pbkdf2.c` to the `list(APPEND FW_SOURCES ...)`
  line, after `${LIB}/sha256.c`.
- Check that nothing refers to the old module: `grep -rn 'auth\.h\|auth_hash\|auth_make\|auth_check\|auth_guard' cmm366a/src cmm366a/tests`
  should print nothing.

- [ ] **Step 4: Build both configurations and run the host suite**

Run:
```bash
cd cmm366a && cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake >/dev/null && ninja -C build 2>&1 | grep -iE 'warning|error'; ninja -C build >/dev/null && arm-none-eabi-size build/cmm366a.elf
cmake -S . -B build-debug -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake -DFW_DEBUG=ON >/dev/null && ninja -C build-debug 2>&1 | grep -iE 'warning|error'
CC=clang tests/host.sh 2>&1 | grep -E 'FAILED|safety|^gate|^proto|^http|^config'
```
Expected: no warnings or errors, no `FAILED`, and `gate: ok`, `proto: ok`, `http: ok`,
`config: OK`, `safety: ok`.

- [ ] **Step 5: Commit**

```bash
git add -u cmm366a && git add cmm366a/src/app/console.h cmm366a/src/app/console.c cmm366a/src/app/main.c cmm366a/CMakeLists.txt cmm366a/tests/host.sh
git commit -m "CMM366A: webpass derives the PBKDF2 key in slices; the old password hash goes

<trailers>"
```
`git add -u cmm366a` records the deletions. Never `git add -A`: `build-n580-pub/` is untracked
and must stay out.

---

### Task 9: the page, sign in once and sign every change

**Files:**
- Modify: `cmm366a/web/index.html`, `.github/workflows/tests.yml` (the `cmm366a` job)
- Create: `cmm366a/tests/page_crypto.mjs`

**Interfaces:**
- Consumes: the routes from Task 7.
- Produces: the page's crypto between the markers `/* crypto: begin */` and
  `/* crypto: end */`, defining `sha`, `hmac`, `pbkdf2`, `cat`, `utf`, `hex`, `unhex` and
  `ROUNDS`. The test reads them.

- [ ] **Step 1: Write the failing crypto test**

Create `cmm366a/tests/page_crypto.mjs`:

```js
// The page's crypto (web/index.html, between "crypto: begin" and "crypto: end") against values
// from tools/stopbitlib.py: the sign-in key, a signed request, and the pads.
//   node tests/page_crypto.mjs        (from cmm366a/)
import { readFileSync } from "node:fs";
import assert from "node:assert/strict";
const page = readFileSync(new URL("../web/index.html", import.meta.url), "utf8");
const parts = page.split("/* crypto: begin */");
assert.equal(parts.length, 2, "one crypto: begin marker");
const src = parts[1].split("/* crypto: end */")[0];
const c = new Function(src + ";return {sha,hmac,pbkdf2,cat,utf,hex,unhex,ROUNDS}")();
assert.equal(c.ROUNDS, 30000);
const key = c.pbkdf2(c.utf("correct horse"), c.unhex("00112233445566778899aabbccddeeff"), c.ROUNDS);
assert.equal(c.hex(key), "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195");
const nonce = "0123456789abcdef0123456789abcdef";
const sha = c.hex(c.sha(c.utf("mqtt_host=192.0.2.7\npoll_s=10")));
assert.equal(sha, "0df647d4afef9e8c8734ee1ee2db035ff55fd5c339aa6f48f1e7778aead76712");
assert.equal(c.hex(c.hmac(key, c.utf(nonce + "\nPOST /api/config\n" + sha))),
  "4a86f4bda931e836c70572fde683ab0493c1e6e37b5358f6e468a2e7c686d8ea");
assert.equal(c.hex(c.hmac(key, c.utf("newkey\n" + nonce))),
  "2fce80aa12b32de052a32857e77f988c7371ef400acef1707ec764dd5952de17");
const pw = new Uint8Array(64); pw.set(c.utf("s3cret pass"));
const pad = c.cat(c.hmac(key, c.utf("mqttpw0\n" + nonce)), c.hmac(key, c.utf("mqttpw1\n" + nonce)));
assert.equal(c.hex(pw.map((x, i) => x ^ pad[i])),
  "433c257b238c9510d9faf4e9f5625732e7a59e698a59b956c4184da3a5841dca" +
  "34de07d6c4fbf45a09df5a16a3718f765a99ff65bc72b2733941acfe17fecc87");
console.log("page crypto: ok");
```

Run: `cd cmm366a && node tests/page_crypto.mjs`
Expected: it fails with `one crypto: begin marker`.

- [ ] **Step 2: The page's markup**

In `cmm366a/web/index.html`:
1. Remove every per-form password box:
   ```bash
   python3 - <<'EOF'
   import pathlib
   p = pathlib.Path("cmm366a/web/index.html"); s = p.read_text()
   box = '   <div class="grid-f"><label>Web password<input name="password" type="password" autocomplete="current-password" required></label></div>\n'
   assert s.count(box) == 8, s.count(box)
   p.write_text(s.replace(box, ""))
   EOF
   ```
2. In the Password station, replace
   `    <label>Current password<input name="password" type="password" autocomplete="current-password" required></label>\n` with nothing.
   Replace its hint `<p class="hint">8 to 64 characters. After 5 wrong passwords, saving is refused for 60 seconds. This page is not encrypted, so change the password from a network you trust.</p>` with:
   ```html
   <p class="hint">8 to 64 characters. The new password never leaves this browser: the page sends the key made from it, encrypted under the current one. After 5 bad signatures, changes are refused for 60 seconds.</p>
   ```
3. Change the MQTT box `maxlength="64" autocomplete="new-password"` (the `mqtt_pass` input) to `maxlength="63" autocomplete="new-password"`.
4. After the `nopw` note (`<div id="nopw" class="note warn" hidden>…</div>`), add:
   ```html
    <div id="signin" class="note warn" hidden><form id="f-signin"><p>Sign in to change settings. The password stays in this browser: the page sends only signatures made with the key it derives.</p>
     <div class="grid-f"><label>Web password<input name="password" type="password" autocomplete="current-password" required></label></div>
     <div class="acts"><button class="primary">Sign in</button><p class="msg" role="status"></p></div></form></div>
   ```
5. In the header, before `<button id="theme"`, add `<button id="signout" type="button" hidden>Sign out</button> `.

- [ ] **Step 3: The page's crypto**

In the main `<script>`, directly after `"use strict";`, insert Stopbit's crypto between the
markers. Copy the block from the root `web/index.html` (from `const K=new Uint32Array(64)`
through `const ROUNDS=30000;`) and wrap it:

```js
/* crypto: begin — SHA-256, HMAC and PBKDF2 in plain JS (crypto.subtle needs HTTPS), the same as
   Stopbit's page; tests/page_crypto.mjs checks them against tools/stopbitlib.py */
const K=new Uint32Array(64),IV=new Uint32Array(8);
{let n=0;for(let p=2;n<64;p++){let q=1;for(let d=2;d*d<=p;d++)if(p%d===0){q=0;break}
 if(!q)continue;const f=x=>(x-Math.floor(x))*4294967296;if(n<8)IV[n]=f(Math.sqrt(p));K[n++]=f(Math.cbrt(p))}}
const W=new Uint32Array(64);
function block(h,d,o){let i;for(i=0;i<16;i++)W[i]=d[o+4*i]<<24|d[o+4*i+1]<<16|d[o+4*i+2]<<8|d[o+4*i+3];
 for(;i<64;i++){const a=W[i-15],b=W[i-2];W[i]=W[i-16]+W[i-7]+((a>>>7|a<<25)^(a>>>18|a<<14)^a>>>3)+((b>>>17|b<<15)^(b>>>19|b<<13)^b>>>10)}
 let [a,b,c,e,f,g,j,k]=h;
 for(i=0;i<64;i++){const t=k+((f>>>6|f<<26)^(f>>>11|f<<21)^(f>>>25|f<<7))+(f&g^~f&j)+K[i]+W[i]|0,
  u=((a>>>2|a<<30)^(a>>>13|a<<19)^(a>>>22|a<<10))+(a&b^a&c^b&c)|0;k=j;j=g;g=f;f=e+t|0;e=c;c=b;b=a;a=t+u|0}
 h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=e;h[4]+=f;h[5]+=g;h[6]+=j;h[7]+=k}
function sha(m){const n=m.length,d=new Uint8Array((n+72>>6)<<6);d.set(m);d[n]=128;
 new DataView(d.buffer).setUint32(d.length-4,n*8);const h=IV.slice();for(let o=0;o<d.length;o+=64)block(h,d,o);
 const r=new Uint8Array(32),v=new DataView(r.buffer);h.forEach((x,i)=>v.setUint32(4*i,x));return r}
const cat=(a,b)=>{const r=new Uint8Array(a.length+b.length);r.set(a);r.set(b,a.length);return r},
 utf=s=>new TextEncoder().encode(s),hex=b=>Array.from(b,x=>x.toString(16).padStart(2,"0")).join(""),
 unhex=s=>Uint8Array.from(s.match(/../g)||[],x=>parseInt(x,16));
function hmac(key,msg){if(key.length>64)key=sha(key);const k=new Uint8Array(64);k.set(key);
 return sha(cat(k.map(x=>x^0x5c),sha(cat(k.map(x=>x^0x36),msg))))}
function pbkdf2(pw,salt,n){let u=hmac(pw,cat(salt,Uint8Array.of(0,0,0,1)));const r=u.slice();
 for(let i=1;i<n;i++){u=hmac(pw,u);for(let j=0;j<32;j++)r[j]^=u[j]}return r}
const ROUNDS=30000; /* tools/stopbitlib.py's PBKDF2_ROUNDS, the firmware's GATE_ROUNDS */
/* crypto: end */
```

The page's own `const $=...` and the other helpers already defined (`el`, `mark` and so on) use
different names. If the page already defines any of `cat`, `utf`, `hex`, `unhex`, `sha`,
`hmac` or `K`, rename the page's own copy, never the crypto's.

Run: `cd cmm366a && node tests/page_crypto.mjs`
Expected: `page crypto: ok`.

- [ ] **Step 4: The page's key, sign-in and signed requests**

In the same script:

1. After the crypto block, add:
```js
/* ---- the web key: derived once per visit from the password and the unit's salt, kept in this
   tab's sessionStorage until Sign out or the tab closes; the password itself is never kept ---- */
let key=null;
try{const k=sessionStorage.getItem("cmmkey");if(k&&/^[0-9a-f]{64}$/.test(k))key=unhex(k)}catch(e){}
function setKey(k){key=k;try{k?sessionStorage.setItem("cmmkey",hex(k)):sessionStorage.removeItem("cmmkey")}catch(e){}if(st)draw()}
const pad=(label,n)=>hmac(key,utf(label+n));
/* A signed POST (Stopbit's protocol): X-Body-SHA256 over the body, X-Auth over the nonce, the
   method, the path and that hash. body(nonce) makes the body, so a secret is padded for the
   nonce it goes with. A 401 is tried once more with a fresh nonce: the unit has one nonce, and
   another client (the Manager, another tab) may have used it. */
async function signed(path,body){
 for(let i=0;;i++){
  const n=(await (await fetch("/nonce",{cache:"no-store"})).text()).trim(),b=utf(body(n)),h=hex(sha(b));
  const r=await fetch(path,{method:"POST",body:b,headers:{"X-Body-SHA256":h,"X-Auth":hex(hmac(key,utf(n+"\nPOST "+path+"\n"+h)))}});
  if(r.status!==401||i)return r}}
```
2. Delete the line containing `if(pwMem)for(const i of document.querySelectorAll('input[name=password]'))if(!i.value)i.value=pwMem;`,
   and change `let st=null,cfg=null,lastOk=0,fails=0,pwMem="";` to `let st=null,cfg=null,lastOk=0,fails=0;`.
   `grep -n pwMem cmm366a/web/index.html` should then print nothing.
3. Change the Password station's text
   `"A web password is set. Saving settings asks for it."` to `"A web password is set. Sign in once per visit to change settings."`.
4. Replace the form-enabling loop at the end of `draw()`:
```js
 for(const f of document.querySelectorAll("form[data-post]")){
  if(f.busy)continue;/* its POST is in flight: its buttons stay disabled */
  for(const e of f.elements)if(e.tagName!=="BUTTON")e.disabled=!st.pw;
  for(const b of f.querySelectorAll("button"))b.disabled=!st.pw;
  const m=f.querySelector(".msg");if(!st.pw){m.textContent="Set a web password over USB first: webpass";m.className="msg"}else if(m.textContent.startsWith("Set a web"))m.textContent="";
 }
```
   with
```js
 $("signin").hidden=!st.pw||!!key;$("signout").hidden=!key;
 for(const f of document.querySelectorAll("form[data-post]")){
  if(f.busy)continue;/* its POST is in flight: its buttons stay disabled */
  const can=!!st.pw&&!!key;
  for(const e of f.elements)e.disabled=!can;
  const m=f.querySelector(".msg"),why=!st.pw?"Set a web password over USB first: webpass":!key?"Sign in above to change settings.":"";
  if(why){m.textContent=why;m.className="msg"}else if(m.textContent.startsWith("Set a web")||m.textContent.startsWith("Sign in above"))m.textContent="";
 }
```
5. In `poll()`, change `cfg=await get("api/settings")` to `cfg=await get("api/config")`.
6. Replace the whole form-submit handler (from
   `for(const f of document.querySelectorAll("form[data-post]"))f.addEventListener("submit",async ev=>{`
   through its closing `});`) with:
```js
const paint=()=>new Promise(r=>setTimeout(r,30));/* let a message show before 30,000 rounds */
$("f-signin").addEventListener("submit",async ev=>{
 ev.preventDefault();const f=ev.target,m=f.querySelector(".msg"),b=f.querySelector("button");
 b.disabled=true;m.textContent="Signing in…";m.className="msg";
 try{
  const lg=await get("api/login");
  if(!lg.password_set){m.textContent="No web password is set: use webpass over USB.";m.className="msg bad"}
  else{await paint();const k=pbkdf2(utf(f.password.value),unhex(lg.salt),ROUNDS);f.password.value="";
   key=k;const r=await signed("/api/check",()=>"");
   if(r.ok){m.textContent="";setKey(k)}
   else{key=null;m.textContent=r.status===429?"Too many tries: wait a minute.":"Wrong password.";m.className="msg bad"}}
 }catch(e){key=null;m.textContent="No answer from the gateway.";m.className="msg bad"}
 f.password.value="";b.disabled=false;
});
$("signout").addEventListener("click",()=>setKey(null));
for(const f of document.querySelectorAll("form[data-post]"))f.addEventListener("submit",async ev=>{
 ev.preventDefault();
 if(f.busy||!key)return;
 const kind=f.dataset.post,act=kind==="relay",m=f.querySelector(".msg"),bs=[...f.querySelectorAll("button")];
 let path="/api/config",make;
 if(act){const v=ev.submitter&&ev.submitter.value;path="/api/relay";make=()=>v}
 else if(kind==="password"){
  const a=f.new.value;
  if(a!==f.new2.value){m.textContent="The new passwords differ.";m.className="msg bad";return}
  if(a.length<8||a.length>64){m.textContent="A password has 8 to 64 characters.";m.className="msg bad";return}
  m.textContent="Deriving the new key…";m.className="msg";await paint();
  const salt=crypto.getRandomValues(new Uint8Array(16)),nk=pbkdf2(utf(a),salt,ROUNDS);f.nk=nk;path="/api/password";
  make=n=>{const p=pad("newkey\n",n);return "salt="+hex(salt)+"&key="+hex(nk.map((x,i)=>x^p[i]))}}
 else{
  const lines=[];
  for(const e of f.elements){if(!e.name||e.tagName==="BUTTON"||e.name==="mqtt_pass")continue;
   lines.push(e.name+"="+(e.name==="writers"?e.value.split(/[\s,]+/).filter(Boolean).join(", "):e.value))}
  if(ev.submitter&&ev.submitter.name)lines.push(ev.submitter.name+"="+ev.submitter.value);
  const mp=f.mqtt_pass?f.mqtt_pass.value:"";
  if(mp&&(mp.length>63||/[^\x20-\x7e]/.test(mp))){m.textContent="The MQTT password: 1 to 63 printable characters.";m.className="msg bad";return}
  make=n=>{const l=lines.slice();
   if(mp){const b=new Uint8Array(64);b.set(utf(mp));const p=cat(pad("mqttpw0\n",n),pad("mqttpw1\n",n));l.push("mqtt_pass_enc="+hex(b.map((x,i)=>x^p[i])))}
   return l.join("\n")}}
 f.busy=true;for(const b of bs)b.disabled=true;m.textContent=act?"Switching…":"Saving…";m.className="msg";
 try{
  const r=await signed(path,make),j=await r.json().catch(()=>({}));
  if(r.ok){m.textContent=act?(j.on?"Switched on.":"Switched off."):kind==="password"?"Password changed.":"Saved.";m.className="msg ok";
   if(kind==="password"){setKey(f.nk);f.reset()}
   if(f.mqtt_pass)f.mqtt_pass.value="";
   try{if(!act){cfg=await get("api/config");fill()}st=await get("api/status")}catch(e){/* the 5 s poll catches up */}route()}
  else{if(r.status===401)setKey(null);
   m.textContent=r.status===401?"Your sign-in is no longer valid: sign in again.":r.status===429?"Too many tries: wait a minute.":(j.error||((act?"Not switched (":"Not saved (")+r.status+")."));
   m.className="msg bad"}
 }catch(e){m.textContent=act?"No answer from the gateway: check the relay's state above.":"No answer from the gateway. Not saved.";m.className="msg bad"}
 delete f.nk;f.busy=false;draw();
});
```

The relay form's buttons have `name="state"` and values `on` and `off`; the relay's body is
that value. The USB form's buttons have `name="usb_power"`, so its body is one
`usb_power=on|off` line.

- [ ] **Step 5: Check the page**

Run, from `cmm366a/`:
```bash
node tests/page_crypto.mjs
python3 -c '
import re, pathlib
page = pathlib.Path("web/index.html").read_text()
for i, js in enumerate(re.findall(r"<script>(.*?)</script>", page, re.S)):
    pathlib.Path(f"{i}.page.js").write_text(js)'
for f in *.page.js; do node --check "$f" && echo "$f parses"; done; rm -f *.page.js
grep -c 'name="password"' web/index.html
ninja -C build >/dev/null && echo build ok
```
Expected:
- `page crypto: ok`;
- every script parses;
- the `name="password"` count is `1` (the sign-in box only);
- `build ok`.

- [ ] **Step 6: The CI step**

In `.github/workflows/tests.yml`, in the `cmm366a` job, add after the step
`- name: The page's scripts parse` (and its `run` block):
```yaml
      - name: The page's crypto
        run: node tests/page_crypto.mjs
```
Check with `ruby -ryaml -e 'y=YAML.load_file(".github/workflows/tests.yml"); puts y["jobs"]["cmm366a"]["steps"].map{|s| s["name"]||s["uses"]}'`.

- [ ] **Step 7: Commit**

```bash
git add cmm366a/web/index.html cmm366a/tests/page_crypto.mjs .github/workflows/tests.yml
git commit -m "CMM366A page: sign in once, sign every change; the page's crypto tested in CI

<trailers>"
```

---

### Task 10: the board check, the docs, and the whole repository

**Files:**
- Create: `cmm366a/tools/protocol_check.py`
- Modify: `cmm366a/README.md`, `cmm366a/NOTES.md`

- [ ] **Step 1: Write `cmm366a/tools/protocol_check.py`**

```python
#!/usr/bin/env python3
"""Check the CMM366A's protocol on the board, with tools/stopbitlib.py (the Manager's client).

usage: tools/protocol_check.py HOST PASSWORD_FILE
PASSWORD_FILE: a password= line, or the password alone on its first line. It is never printed,
nor is the key. Reads first, then refusals (an unsigned request, a wrong key, a reused nonce:
three bad signatures, below the lock's five, each followed by a good one), then a round trip.
The only change is poll_s, moved by one and put back.
"""
import json, os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import stopbitlib as sb  # noqa: E402

fails = 0


def check(name, ok, detail=""):
    global fails
    print(("ok    " if ok else "FAIL  ") + name + (f": {detail}" if detail and not ok else ""))
    if not ok:
        fails += 1


def password(path):
    lines = [l.rstrip("\r\n") for l in open(path)]
    for l in lines:
        if l.startswith("password="):
            return l.split("=", 1)[1]
    return lines[0] if lines else ""


def status_of(d, method, path, body=b"", headers=None):
    st, _ = d.raw(method, path, body, headers or {}, timeout=10)
    return st


def settings(d):
    return d.get_json("/api/settings")["text"]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    d = sb.Device(sys.argv[1])
    pw = password(sys.argv[2])

    st = d.get_json("/status")
    check("/status names a CMM366A", st.get("mode") == "app" and st.get("board") == "cmm366a"
          and st.get("running_slot") == 0 and isinstance(st.get("boots"), int)
          and str(st.get("host", "")).startswith("cmm366a-") and str(st.get("mac", "")).startswith("02:"), json.dumps(st))
    lg = d.get_json("/api/login")
    check("/api/login: a password is set, a salt, no update key", lg.get("password_set") is True
          and len(lg.get("salt", "")) == 32 and lg.get("update_key") is False)
    check("/api/hardware", d.get_json("/api/hardware").get("board") == "cmm366a")
    text = settings(d)
    check("/api/settings has the network settings", text.startswith("writers=") and "usb_power=" in text)

    check("an unsigned POST is refused (401)", status_of(d, "POST", "/api/check", b"", {"Content-Length": "0"}) == 401)
    wrong = sb.Device(sys.argv[1], sb.derive(pw + "x", bytes.fromhex(lg["salt"])))
    try:
        wrong.auth("POST", "/api/check")
        check("a wrong key is refused", False, "200")
    except sb.GatewayError as e:
        check("a wrong key is refused (401)", e.status == 401, str(e))

    d.key = sb.derive(pw, bytes.fromhex(lg["salt"]))
    d.auth("POST", "/api/check")
    check("the right key is taken", True)

    nonce = d.nonce()
    hdr = sb.sign_headers(d.key, nonce, "POST", "/api/check", b"")
    hdr["Content-Length"] = "0"
    check("a signed POST", status_of(d, "POST", "/api/check", b"", hdr) == 200)
    check("the same nonce again is refused (401)", status_of(d, "POST", "/api/check", b"", hdr) == 401)
    d.auth("POST", "/api/check")                          # a good one: the count of bad ones resets

    d.auth("POST", "/api/config", text.encode())
    check("its own settings posted back change nothing", settings(d) == text)
    try:
        d.auth("POST", "/api/config", b"http_port=80")
        check("a USB-only setting is refused", False, "200")
    except sb.GatewayError as e:
        check("a USB-only setting is refused (400)", e.status == 400, str(e))
    d.auth("POST", "/api/check")

    poll_s = int(dict(l.split("=", 1) for l in text.splitlines() if "=" in l)["poll_s"])
    moved = poll_s + 1 if poll_s < 3600 else poll_s - 1
    d.auth("POST", "/api/config", f"poll_s={moved}".encode())
    check("poll_s changed", f"poll_s={moved}\n" in settings(d))
    d.auth("POST", "/api/config", f"poll_s={poll_s}".encode())
    check("poll_s put back", settings(d) == text)

    print("all ok" if not fails else f"{fails} FAILED")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
```

Check it parses: `python3 -m py_compile cmm366a/tools/protocol_check.py && echo ok`.

- [ ] **Step 2: The README**

In `cmm366a/README.md`:
- Replace the first paragraph of `## The page` (from "`http://<board>/` shows the gateway's
  state" through "change the password from a network you trust.") with:
  ```markdown
  `http://<board>/` shows the gateway's state: the Modbus TCP clients and counters, the controller
  line (its port, RS485 or RS232, and its settings), the WiFi signal, the relay and the USB
  power, the inputs. Anyone on the LAN can read it. To change anything, sign in once per visit
  with the web password: the browser turns it into a key (PBKDF2, 30,000 rounds, with the
  board's salt) and signs each change with that key. The password never crosses the network,
  and neither does the key; a new password is sent as its key, encrypted under the current
  one. After 5 bad signatures, changes are refused for 60 s. The WiFi network, the module's
  speed and the two ports are set over USB only, so a mistake on the page can't take the board
  off the network. The page is plain HTTP: what you read and the settings you save can be seen
  on the network, but not the password, and nobody without the key can change anything.
  ```
- In `## First setup`, change `Changing settings on the page needs it;` to `Signing in on the page needs it;`.
- In the relay section, change
  `with the web password (and the same lockout after wrong passwords as saving settings).` to
  `once you are signed in (and the same lockout after bad signatures as saving settings).`.
- In the USB power section, change `and has Switch on and Switch off, with the\n  web password;` to
  `and has Switch on and Switch off once you are signed in;`. Rewrap if the line breaks differ.
- In the debug-build `modlog` passage, change `(the page's requests carry the web passwords, the MQTT login its password)` to
  `(the page's requests carry signatures and settings, the MQTT login its password)`.
- In `## Going back to older firmware`, change `This firmware saves settings version 7.` to:
  ```markdown
  This firmware saves settings version 8, which adds the web key. Version 7 firmware reads a
  version 8 slot with every setting but no web password (set it again with `webpass`), and this
  firmware reads a version 7 slot the same way.
  ```
- Add a new section before `## MQTT and Home Assistant`:

```markdown
## The API

The page uses the same API as Stopbit's gateways and its Manager (`tools/stopbitlib.py`). Reads
are open; every change is a POST signed with the web key.

| Method, path | Signed | What |
|---|---|---|
| `GET /status` | no | identity: `mode`, `board`, `version`, `host`, `mac`, `ip`, `uptime_ms`, `boots`, `running_slot` |
| `GET /nonce` | no | the nonce the next signed request signs (32 hex; one at a time, used up by a good request) |
| `GET /api/login` | no | `password_set`, the `salt`, `update_key` (false) |
| `GET /api/hardware` | no | the board, the MCU and the WiFi module |
| `GET /api/status` | no | the page's live status |
| `GET /api/config` | no | the settings, as JSON |
| `GET /api/settings` | no | `{"text": …}`: the settings the network may change, as `name=value` lines, never a secret |
| `POST /api/check` | yes | `{"ok":true}` if the key is right |
| `POST /api/config` | yes | `name=value` lines, all or nothing; an optional `mqtt_pass_enc=` line |
| `POST /api/password` | yes | `salt=<32 hex>&key=<64 hex>`: the new key under the current key's pad |
| `POST /api/relay` | yes | `on` or `off` (needs `relay_control on`) |

A signed request carries `X-Body-SHA256` (hex SHA-256 of the body) and `X-Auth` (hex
HMAC-SHA256 with the key over the nonce, `\n`, the method and path, `\n`, and that hash). The key
is PBKDF2-HMAC-SHA256 of the password with the salt, 30,000 rounds. Settings the network can't
change: `wifi_ssid`, `wifi_pass`, `module_baud`, `http_port` and `mbtcp_port` (USB only).
`mac` is made from the chip's unique ID (`02:` and 5 bytes of its SHA-256), not the WiFi
module's.
```

- In `## Tools`, after the `--webpass-from FILE` text, add:
  ```markdown
  `tools/protocol_check.py HOST PASSWORD_FILE` checks the protocol on a board with
  `tools/stopbitlib.py`: reads, refusals, a signed round trip; its only change is `poll_s`,
  moved by one and put back. It never prints the password or the key.
  ```

- [ ] **Step 3: NOTES**

Add a section at the end of `cmm366a/NOTES.md`, before `## Still unknown` if that section
exists, else at the end:

```markdown
## Stopbit's protocol (stage 3, part 1)

- The web password is a PBKDF2-HMAC-SHA256 key (30000 rounds), kept with its salt in settings
  version 8. Every change is a signed POST; see the README's "The API".
- `webpass` derives the key in slices of 120 rounds per main-loop pass and prints the time it
  took and the longest slice. Fill in from the board: "<N> ms in all, longest slice <M> us".
  Slices must stay under about 5 ms (the module's 2 KB receive ring, at 460800 baud, holds
  about 44 ms; the watchdog can fire after 1.4 s).
- The boot count lives in RTC backup registers BKP0R (count) and BKP1R (its complement). Fill in
  from the board: whether it counts across `reset`, and across a power cycle with the CR2032.
- `/status`'s `mac` is made from the chip's unique ID; the module's own MAC was never read.
```

- [ ] **Step 4: The whole repository**

Run, from the root:
```bash
CC=clang tests/host.sh > /tmp/claude-root-host.log 2>&1; echo "root host: $?"; grep -E 'FAILED' /tmp/claude-root-host.log
(cd cmm366a && CC=clang tests/host.sh 2>&1 | tail -1)
cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake >/dev/null && cmake --build build >/dev/null
cmp -l build/loader_flash.bin .superpowers/n580/loader_flash.base.bin | awk '{print $1}' | tr '\n' ' '; echo
wc -c < build/app.bin; wc -c < .superpowers/sdd/n540-app-before-signreq.bin
(cd cmm366a && ninja -C build >/dev/null && ninja -C build-debug >/dev/null && arm-none-eabi-size build/cmm366a.elf)
# P: the private-names pattern, which is kept outside the repository and never written into it
git diff origin/main..HEAD | grep '^+' | grep -i -E "$P" || echo "privacy grep clean"
git grep -nE 'cmm366a[-_][0-9a-f]{6}|02(:[0-9a-f]{2}){5}' -- cmm366a docs src tests |
  grep -vE '1d7a95|02:20:64:02:ca:b3|509959|abcdef|c48855|xxxxxx' || echo "only made-up ids"
```
Expected:
- root host exit status 0, with no `FAILED`;
- `safety: ok`;
- every loader offset printed is between 680 and 703;
- the two N540 app sizes are equal;
- the CMM366A sizes printed;
- `privacy grep clean` and `only made-up ids`. If the second check lists another made-up
  id that a test legitimately uses, add it to the `grep -v` list. Never add the board's real
  one.

- [ ] **Step 5: Commit**

```bash
git add cmm366a/tools/protocol_check.py cmm366a/README.md cmm366a/NOTES.md
git commit -m "CMM366A: protocol_check.py, and the README and NOTES for Stopbit's protocol

<trailers>"
```

---

### Task 11: on the board (each step only with the user's go)

Nothing here runs without the user saying go in chat, step by step. The board is plugged into
this Mac over USB (`cmm366a/tools/console.py --port` finds it).

- [ ] **Step 1: Ask, then flash.** Tell the user: the web password is cleared by the update and
  set again over USB, and the other settings stay. With their go:
  `cd cmm366a && ninja -C build && tools/flash_dfu.sh build/cmm366a.bin`.
  Then `curl -s http://<board>/status`: `board` is `cmm366a`, `running_slot` is 0, and `boots`
  is present.
- [ ] **Step 2: The user sets the password.** Either they type `webpass` in their own console
  (`! screen $(cmm366a/tools/console.py --port)`), or they write a mode-0600 file (`password=…`)
  and run `! cmm366a/tools/console.py --webpass-from FILE save`. Claude never reads the file.
  The console prints "web password set in N ms, longest slice M us". Record N and M in NOTES.
  If M is above 5000, lower `WEBPASS_SLICE` (Task 8) in proportion, rebuild, and ask again
  before reflashing.
- [ ] **Step 3: The page.** The user signs in on `http://<board>/`, saves one setting (say the
  poll period, unchanged) and switches USB power off and on if it is safe to. Then they sign
  out, and a save is refused until they sign in again.
- [ ] **Step 4: The check.** With the user's go and their password file:
  `python3 cmm366a/tools/protocol_check.py <board> FILE`. Expected: every line `ok`, then
  `all ok`.
- [ ] **Step 5: The boot count.** With the user's go: `cmm366a/tools/console.py reset`, then
  `curl -s http://<board>/status`. `boots` must have gone up by one. Record in NOTES whether it
  did, and, if the user power-cycles the board, whether it survived (the CR2032).
- [ ] **Step 6: Commit NOTES** with the measured numbers. Then ask the user whether to push.
```
