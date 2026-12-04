/* auth.h - the web password: salted, iterated HMAC-SHA256; lockout after wrong tries. Pure C. */
#ifndef AUTH_H
#define AUTH_H
#include <stdbool.h>
#include <stdint.h>
#define AUTH_ROUNDS   1000      /* about 80 ms on the board; the lockout does the real work */
#define AUTH_MIN_LEN  8
#define AUTH_MAX_LEN  64
void auth_hash(const uint8_t salt[16], const char *password, uint8_t out[32]);
bool auth_is_set(const uint8_t hash[32]);                   /* not all zero */
/* Set salt+hash from a new password; false if the length is outside 8..64. */
bool auth_make(const char *password, const uint8_t salt[16], uint8_t salt_out[16], uint8_t hash_out[32]);
typedef struct { uint8_t fails; uint32_t locked_until; } auth_guard_t;
typedef enum { AUTH_GOOD, AUTH_BAD, AUTH_LOCKED, AUTH_NOT_SET } auth_result_t;
/* 5 bad in a row -> AUTH_LOCKED for 60 s (no hash computed while locked); a good one resets. */
auth_result_t auth_check(auth_guard_t *g, const uint8_t salt[16], const uint8_t hash[32],
                         const char *password, uint32_t now_ms);
/* Call every main-loop pass: clears an expired lockout so it cannot read as locked again
 * when the millisecond counter has wrapped half a range later. */
void auth_tick(auth_guard_t *g, uint32_t now_ms);
#endif
