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
