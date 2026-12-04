/* Host test for the web password hash and lockout (src/app/auth.c). */
#include "auth.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t SALT_A[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
static const uint8_t SALT_B[16] = {16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1};

int main(void)
{
    uint8_t salt[16], hash[32];
    auth_guard_t g = {0, 0};

    assert(auth_make("correct horse", SALT_A, salt, hash));
    assert(memcmp(salt, SALT_A, 16) == 0);
    assert(auth_is_set(hash));
    assert(auth_check(&g, salt, hash, "correct horse", 1000) == AUTH_GOOD);
    assert(auth_check(&g, salt, hash, "correct horsf", 1000) == AUTH_BAD);

    /* unset hash, checked before the lockout */
    uint8_t zero[32] = {0};
    assert(!auth_is_set(zero));
    auth_guard_t g2 = {9, 0xFFFFFFFFu};
    assert(auth_check(&g2, salt, zero, "anything long", 5) == AUTH_NOT_SET);

    /* 5 wrong -> locked, even for the right password, for 60 s */
    memset(&g, 0, sizeof g);
    uint32_t t = 100000;
    for (int i = 0; i < 5; i++) assert(auth_check(&g, salt, hash, "wrongwrong", t) == AUTH_BAD);
    assert(auth_check(&g, salt, hash, "correct horse", t + 1) == AUTH_LOCKED);
    assert(auth_check(&g, salt, hash, "correct horse", t + 59999) == AUTH_LOCKED);
    assert(auth_check(&g, salt, hash, "correct horse", t + 60000) == AUTH_GOOD);
    assert(g.fails == 0);

    /* a good password resets the count */
    for (int i = 0; i < 4; i++) assert(auth_check(&g, salt, hash, "wrongwrong", t) == AUTH_BAD);
    assert(auth_check(&g, salt, hash, "correct horse", t) == AUTH_GOOD);
    for (int i = 0; i < 4; i++) assert(auth_check(&g, salt, hash, "wrongwrong", t) == AUTH_BAD);
    assert(auth_check(&g, salt, hash, "correct horse", t) == AUTH_GOOD);

    /* lockout across the uint32 millisecond wrap */
    memset(&g, 0, sizeof g);
    t = 0xFFFFFFFFu - 10000u;
    for (int i = 0; i < 5; i++) assert(auth_check(&g, salt, hash, "wrongwrong", t) == AUTH_BAD);
    assert(auth_check(&g, salt, hash, "correct horse", t + 30000u) == AUTH_LOCKED);   /* wrapped */
    assert(auth_check(&g, salt, hash, "correct horse", t + 60000u) == AUTH_GOOD);

    /* lengths */
    uint8_t s2[16], h2[32];
    assert(!auth_make("1234567", SALT_A, s2, h2));
    assert(auth_make("12345678", SALT_A, s2, h2));
    char p64[65], p65[66];
    memset(p64, 'x', 64); p64[64] = 0;
    memset(p65, 'x', 65); p65[65] = 0;
    assert(auth_make(p64, SALT_A, s2, h2));
    assert(!auth_make(p65, SALT_A, s2, h2));

    /* different salts, different hashes; same inputs, same hash */
    uint8_t sa[16], ha[32], sb[16], hb[32], hc[32];
    assert(auth_make("same password", SALT_A, sa, ha));
    assert(auth_make("same password", SALT_B, sb, hb));
    assert(memcmp(ha, hb, 32) != 0);
    auth_hash(SALT_A, "same password", hc);
    assert(memcmp(ha, hc, 32) == 0);

    /* tick clears an expired lock, so a later check works */
    memset(&g, 0, sizeof g);
    t = 5000;
    for (int i = 0; i < 5; i++) assert(auth_check(&g, salt, hash, "wrongwrong", t) == AUTH_BAD);
    auth_tick(&g, t + 30000);
    assert(g.fails == 5);                                  /* still locked */
    auth_tick(&g, t + 60000);
    assert(g.fails == 0 && g.locked_until == 0);
    assert(auth_check(&g, salt, hash, "correct horse", t + 60001) == AUTH_GOOD);

    /* ticking every 10 s across the wrap: unlocks once, stays unlocked (no re-lock after ~24.8 days) */
    memset(&g, 0, sizeof g);
    uint32_t t0 = 0xFFFFFFFFu - 30000u, now = t0;
    for (int i = 0; i < 5; i++) assert(auth_check(&g, salt, hash, "wrongwrong", now) == AUTH_BAD);
    int unlocked_at = -1;
    for (int i = 1; i <= 100; i++) {
        now = t0 + (uint32_t)i * 10000u;
        auth_tick(&g, now);
        if (unlocked_at < 0 && g.fails == 0) unlocked_at = i;
        if (unlocked_at >= 0) assert(g.fails == 0);
    }
    assert(unlocked_at == 6);
    now = t0 + 0x80000000u + 5000u;                         /* far later: still not locked */
    assert(auth_check(&g, salt, hash, "correct horse", now) == AUTH_GOOD);

    /* check itself expires an old lock (no tick) */
    memset(&g, 0, sizeof g);
    for (int i = 0; i < 5; i++) assert(auth_check(&g, salt, hash, "wrongwrong", 1000) == AUTH_BAD);
    assert(auth_check(&g, salt, hash, "correct horse", 1000 + 61000) == AUTH_GOOD);

    puts("auth: ok");
    return 0;
}
