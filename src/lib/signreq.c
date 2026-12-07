/* signreq.c — see signreq.h. */
#include "signreq.h"
#include "sha256.h"
#include <stdio.h>
#include <string.h>

#define MSG_MAX 256             /* nonce, method, path and the body's hash, with room to spare */

static void zero(void *d, size_t n)            /* a wipe the compiler keeps */
{
    volatile uint8_t *p = d;
    while (n--) *p++ = 0;
}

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

/* The common checks: the arguments, both headers as 64 hex digits, and the signed text's head
 * (nonce, method, path) in msg. Returns its length, or -1 (MALFORMED). */
static int prepare(const uint8_t key[32], const char *nonce, const char *method, const char *path,
                   const char *x_auth, const char *x_body_sha256, uint8_t got[32], uint8_t sent[32],
                   char msg[MSG_MAX])
{
    if (!key || !nonce || !method || !path || !x_auth || !x_body_sha256) return -1;
    size_t nl = strlen(nonce);
    if (nl == 0 || nl > SIGNREQ_NONCE_MAX) return -1;
    if (!signreq_unhex(x_auth, got, 32) || !signreq_unhex(x_body_sha256, sent, 32)) return -1;
    int n = snprintf(msg, MSG_MAX, "%s\n%s %s\n", nonce, method, path);
    if (n < 0 || (size_t)n + 64 > MSG_MAX) return -1;
    return n;
}

/* The MAC over msg's head and sha in lower-case hex (the signed text carries it so). */
static signreq_t mac_ok(const uint8_t key[32], char msg[MSG_MAX], int n, const uint8_t got[32],
                        const uint8_t sha[32])
{
    static const char hx[] = "0123456789abcdef";
    uint8_t want[32];
    for (int i = 0; i < 32; i++) {
        msg[n + 2 * i] = hx[sha[i] >> 4];
        msg[n + 2 * i + 1] = hx[sha[i] & 15];
    }
    hmac_sha256(key, msg, (size_t)n + 64, NULL, 0, want);
    signreq_t r = ct_equal(got, want, 32) ? SIGNREQ_OK : SIGNREQ_BAD_MAC;
    zero(want, sizeof want);
    return r;
}

signreq_t signreq_check(const uint8_t key[32], const char *nonce, const char *method,
                        const char *path, const char *x_auth, const char *x_body_sha256,
                        const uint8_t *body, size_t body_len)
{
    uint8_t got[32], sent[32], sha[32];
    char msg[MSG_MAX];
    int n = prepare(key, nonce, method, path, x_auth, x_body_sha256, got, sent, msg);
    if (n < 0) return SIGNREQ_MALFORMED;
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, body, body_len);
    sha256_final(&s, sha);
    signreq_t r = ct_equal(sha, sent, 32) ? mac_ok(key, msg, n, got, sha) : SIGNREQ_BODY_MISMATCH;
    zero(got, sizeof got);
    return r;
}

signreq_t signreq_check_mac(const uint8_t key[32], const char *nonce, const char *method,
                            const char *path, const char *x_auth, const char *x_body_sha256)
{
    uint8_t got[32], sent[32];
    char msg[MSG_MAX];
    int n = prepare(key, nonce, method, path, x_auth, x_body_sha256, got, sent, msg);
    if (n < 0) return SIGNREQ_MALFORMED;
    signreq_t r = mac_ok(key, msg, n, got, sent);
    zero(got, sizeof got);
    return r;
}

void signreq_pad(const uint8_t key[32], const char *label, const char *nonce, uint8_t out[32])
{
    hmac_sha256(key, label, strlen(label), nonce, strlen(nonce), out);
}
