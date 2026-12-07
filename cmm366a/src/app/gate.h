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
/* As gate_check, for a request whose body comes later (POST /install): the MAC alone, over the
 * X-Body-SHA256 it was sent with. The caller compares the body's SHA-256 with x_body once it
 * has all of it. The nonce is used up as by gate_check. */
gate_result_t gate_check_mac(gate_t *g, const uint8_t key[32], const char *method, const char *path,
                             const char *x_auth, const char *x_body, uint32_t now_ms);
/* Clears an expired lock, and the nonce with it (a request refused meanwhile can't be replayed
 * afterwards); call every main-loop pass, so a lock never looks current again once the
 * millisecond counter has wrapped half a range later. */
void gate_tick(gate_t *g, uint32_t now_ms);
uint32_t gate_locked_s(const gate_t *g, uint32_t now_ms);   /* seconds left, 0 if not locked */
#endif
