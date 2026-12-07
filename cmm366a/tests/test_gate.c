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
    assert(g.nonce[0] == 0);                               /* the lock's end drops the nonce: no replay of what was refused */
    assert(check(&g, key, MAC, 61000, used) == GATE_BAD && g.fails == 1);
    int c1 = calls;
    assert(gate_nonce(&g, rnd, n) && calls == c1 + 1);     /* a new draw (the test's random repeats, so it signs the same) */
    assert(check(&g, key, MAC, 61000, used) == GATE_GOOD);

    /* the lock's end across the millisecond counter's wrap */
    memset(&g, 0, sizeof g);
    gate_nonce(&g, rnd, n);
    for (int i = 0; i < 5; i++) check(&g, key, wrong, 0xFFFFF000u, used);
    assert(check(&g, key, MAC, 0xFFFFF000u + 30000u, used) == GATE_LOCKED);
    assert(check(&g, key, MAC, 0xFFFFF000u + 60000u, used) == GATE_BAD && g.nonce[0] == 0);   /* checked first: the lock ends, the nonce goes */
    int c2 = calls;
    assert(gate_nonce(&g, rnd, n) && calls == c2 + 1);
    assert(check(&g, key, MAC, 0xFFFFF000u + 60000u, used) == GATE_GOOD);

    /* the MAC alone (POST /install's body comes later): it uses the nonce; a bad one counts */
    memset(&g, 0, sizeof g);
    assert(gate_nonce(&g, rnd, n));
    assert(gate_check_mac(&g, none, "POST", "/api/config", MAC, SHA, 0) == GATE_NOT_SET && g.fails == 0);
    assert(gate_check_mac(&g, key, "POST", "/api/confih", MAC, SHA, 0) == GATE_BAD && g.fails == 1 && g.nonce[0]);
    assert(gate_check_mac(&g, key, "POST", "/api/config", MAC, SHA, 0) == GATE_GOOD && g.fails == 0 && !g.nonce[0]);
    assert(gate_check_mac(&g, key, "POST", "/api/config", MAC, SHA, 0) == GATE_BAD);    /* the nonce is used up */
    for (int i = 0; i < 4; i++) gate_check_mac(&g, key, "POST", "/x", MAC, SHA, 0);
    assert(gate_check_mac(&g, key, "POST", "/api/config", MAC, SHA, 1) == GATE_LOCKED);
    puts("gate: ok");
    return 0;
}
