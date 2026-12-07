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
        g->nonce[0] = 0;                        /* a request refused during the lock can't be replayed */
    }
}

uint32_t gate_locked_s(const gate_t *g, uint32_t now_ms)
{
    if (g->fails < GATE_MAX_FAILS || (int32_t)(now_ms - g->locked_until) >= 0) return 0;
    return (g->locked_until - now_ms + 999) / 1000;
}

/* A checked request's outcome: a good one uses the nonce up; a bad one counts toward the lock. */
static gate_result_t judge(gate_t *g, signreq_t r, uint32_t now_ms, char nonce_used[33])
{
    if (r == SIGNREQ_OK) {
        g->fails = 0;
        if (nonce_used) memcpy(nonce_used, g->nonce, 33);
        g->nonce[0] = 0;                        /* single use */
        return GATE_GOOD;
    }
    if (++g->fails >= GATE_MAX_FAILS) g->locked_until = now_ms + GATE_LOCK_MS;
    return GATE_BAD;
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
    return judge(g, r, now_ms, nonce_used);
}

gate_result_t gate_check_mac(gate_t *g, const uint8_t key[32], const char *method, const char *path,
                             const char *x_auth, const char *x_body, uint32_t now_ms)
{
    if (!gate_is_set(key)) return GATE_NOT_SET;
    gate_tick(g, now_ms);
    if (g->fails >= GATE_MAX_FAILS) return GATE_LOCKED;
    signreq_t r = g->nonce[0] ? signreq_check_mac(key, g->nonce, method, path, x_auth, x_body)
                              : SIGNREQ_MALFORMED;
    return judge(g, r, now_ms, NULL);
}
