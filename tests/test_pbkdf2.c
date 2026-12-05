/* test_pbkdf2.c — src/lib/pbkdf2.c: RFC 7914's PBKDF2-HMAC-SHA256 vector, tools/stopbitlib.py's
 * key (30000 rounds), passwords longer than and exactly the HMAC block, and the same key
 * whatever the slices. Values from Python's hashlib.pbkdf2_hmac("sha256", ...). */
#include "pbkdf2.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void hex(const uint8_t *d, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

/* slices: NULL = all at once; else the slice sizes in turn, the last one repeated */
static void derive(const char *pw, size_t pwl, const char *salt, size_t sl, uint32_t rounds,
                   const uint32_t *slices, size_t ns, const char *want)
{
    pbkdf2_t p;
    uint8_t out[32]; char h[65];
    pbkdf2_start(&p, (const uint8_t *)pw, pwl, (const uint8_t *)salt, sl, rounds);
    if (!slices) assert(pbkdf2_step(&p, rounds));
    else for (size_t i = 0; !pbkdf2_step(&p, slices[i < ns ? i : ns - 1]); i++) {}
    pbkdf2_finish(&p, out);
    static const pbkdf2_t zero;
    assert(!memcmp(&p, &zero, sizeof p));                  /* wiped */
    hex(out, 32, h);
    assert(!strcmp(h, want));
}

int main(void)
{
    static const uint32_t one[] = {1}, uneven[] = {1, 7, 1000, 3, 9999};
    derive("passwd", 6, "salt", 4, 1, NULL, 0,
           "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc");
    const char salt[] = "\x00\x11\x22\x33\x44\x55\x66\x77\x88\x99\xaa\xbb\xcc\xdd\xee\xff";
    const char *key = "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195";
    derive("correct horse", 13, salt, 16, 30000, NULL, 0, key);
    derive("correct horse", 13, salt, 16, 30000, one, 1, key);
    derive("correct horse", 13, salt, 16, 30000, uneven, 5, key);
    char a70[70], b64[64];
    memset(a70, 'a', sizeof a70); memset(b64, 'b', sizeof b64);
    derive(a70, 70, "salt", 4, 2, NULL, 0,                 /* longer than 64: hashed first */
           "6d61a3360fc32217dc6d26ee94638e62c7c8e8f2a60f9457b3a2ed77b90f8d97");
    derive(b64, 64, "NaCl", 4, 3, one, 1,                  /* exactly 64: used as it is */
           "d1350380a4287bd67254c880c64d8898209854cd42d275fcd73685ad96d27b5f");

    /* step(0) does nothing; one round is done at start */
    pbkdf2_t p;
    pbkdf2_start(&p, (const uint8_t *)"passwd", 6, (const uint8_t *)"salt", 4, 2);
    assert(!pbkdf2_step(&p, 0) && pbkdf2_step(&p, 1) && pbkdf2_step(&p, 5));
    pbkdf2_start(&p, (const uint8_t *)"passwd", 6, (const uint8_t *)"salt", 4, 1);
    assert(pbkdf2_step(&p, 0));
    uint8_t out[32];
    pbkdf2_finish(&p, out);
    puts("ok");
    return 0;
}
