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
/* The MAC alone, over X-Body-SHA256 as sent (in either case): for a body too big to hold (the
 * CMM366A's POST /install). The caller must compare the body's SHA-256 with x_body_sha256 once
 * it has all of it. */
signreq_t signreq_check_mac(const uint8_t key[32], const char *nonce, const char *method,
                            const char *path, const char *x_auth, const char *x_body_sha256);
/* out = HMAC-SHA256(key, label || nonce): the pad a secret is XORed with. */
void signreq_pad(const uint8_t key[32], const char *label, const char *nonce, uint8_t out[32]);
/* Exactly 2n hex digits (either case), then the end of s. */
bool signreq_unhex(const char *s, uint8_t *out, size_t n);
#endif
