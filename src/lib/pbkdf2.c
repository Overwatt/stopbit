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
