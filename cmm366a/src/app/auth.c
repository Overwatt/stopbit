/* auth.c - web password: key = SHA256(salt||password), then 1000 chained HMACs XOR-accumulated;
 * five wrong tries in a row lock out checking for 60 s. Pure C, no hardware. */
#include "auth.h"
#include "sha256.h"
#include "wipe.h"
#include <string.h>

#define AUTH_MAX_FAILS 5
#define AUTH_LOCK_MS   60000u

void auth_hash(const uint8_t salt[16], const char *password, uint8_t out[32])
{
    uint8_t key[32], h[32], next[32];
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, salt, 16);
    sha256_update(&s, password, strlen(password));
    sha256_final(&s, key);
    hmac_sha256(key, salt, 16, NULL, 0, h);
    memcpy(out, h, 32);
    for (int i = 1; i < AUTH_ROUNDS; i++) {
        hmac_sha256(key, h, 32, NULL, 0, next);
        memcpy(h, next, 32);
        for (int j = 0; j < 32; j++) out[j] ^= h[j];
    }
    wipe(&s, sizeof s);
    wipe(key, sizeof key);
    wipe(h, sizeof h);
    wipe(next, sizeof next);
}

bool auth_is_set(const uint8_t hash[32])
{
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) acc |= hash[i];
    return acc != 0;
}

bool auth_make(const char *password, const uint8_t salt[16], uint8_t salt_out[16], uint8_t hash_out[32])
{
    size_t n = strlen(password);
    if (n < AUTH_MIN_LEN || n > AUTH_MAX_LEN) return false;
    memmove(salt_out, salt, 16);
    auth_hash(salt_out, password, hash_out);
    return true;
}

void auth_tick(auth_guard_t *g, uint32_t now_ms)
{
    if (g->fails >= AUTH_MAX_FAILS && (int32_t)(now_ms - g->locked_until) >= 0) {
        g->fails = 0;
        g->locked_until = 0;
    }
}

auth_result_t auth_check(auth_guard_t *g, const uint8_t salt[16], const uint8_t hash[32],
                         const char *password, uint32_t now_ms)
{
    if (!auth_is_set(hash)) return AUTH_NOT_SET;
    auth_tick(g, now_ms);                      /* an expired lock is cleared first */
    if (g->fails >= AUTH_MAX_FAILS) return AUTH_LOCKED;
    uint8_t h[32];
    auth_hash(salt, password, h);
    int ok = ct_equal(h, hash, 32);
    wipe(h, sizeof h);
    if (ok) { g->fails = 0; return AUTH_GOOD; }
    if (++g->fails >= AUTH_MAX_FAILS) g->locked_until = now_ms + AUTH_LOCK_MS;
    return AUTH_BAD;
}
