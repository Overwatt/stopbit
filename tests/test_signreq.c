/* test_signreq.c — src/lib/signreq.c against tools/stopbitlib.py. The values came from:
 *   k = stopbitlib.derive("correct horse", bytes.fromhex("00112233445566778899aabbccddeeff"))
 *   stopbitlib.sign_headers(k, "0123456789abcdef0123456789abcdef", "POST", "/api/config",
 *                           b"mqtt_host=192.0.2.7\npoll_s=10")
 *   hmac.new(k, b"newkey\n" + nonce, hashlib.sha256).hexdigest()    (and "mqttpw0\n", "mqttpw1\n") */
#include "signreq.h"
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const char KEY[]   = "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195";
static const char NONCE[] = "0123456789abcdef0123456789abcdef";
static const char BODY[]  = "mqtt_host=192.0.2.7\npoll_s=10";
static const char SHA[]   = "0df647d4afef9e8c8734ee1ee2db035ff55fd5c339aa6f48f1e7778aead76712";
static const char MAC[]   = "4a86f4bda931e836c70572fde683ab0493c1e6e37b5358f6e468a2e7c686d8ea";

static void hex(const uint8_t *d, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static signreq_t check(const uint8_t *key, const char *nonce, const char *method, const char *path,
                       const char *mac, const char *sha, const char *body)
{
    return signreq_check(key, nonce, method, path, mac, sha, (const uint8_t *)body, strlen(body));
}

static void pad_is(const uint8_t *key, const char *label, const char *want)
{
    uint8_t p[32]; char h[65];
    signreq_pad(key, label, NONCE, p);
    hex(p, 32, h);
    assert(!strcmp(h, want));
}

int main(void)
{
    uint8_t key[32], b[2];
    assert(signreq_unhex(KEY, key, 32));

    /* hex: exactly 2n digits, either case, then the end */
    assert(signreq_unhex("00fF", b, 2) && b[0] == 0x00 && b[1] == 0xff);
    assert(!signreq_unhex("00f", b, 2) && !signreq_unhex("00ff0", b, 2));
    assert(!signreq_unhex("0g00", b, 2) && !signreq_unhex("", b, 1));

    /* good requests, the empty body too (POST /api/check) */
    assert(check(key, NONCE, "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_OK);
    assert(check(key, NONCE, "POST", "/api/check",
                 "8cc56c205cab171b39d76c2c2c3b6a1c9936cf577b7d55c8f2586f9e8ccd2260",
                 "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "") == SIGNREQ_OK);
    char um[65], us[65];                                   /* upper-case hex is the same */
    strcpy(um, MAC); strcpy(us, SHA);
    for (int i = 0; i < 64; i++) { if (um[i] >= 'a') um[i] -= 32; if (us[i] >= 'a') us[i] -= 32; }
    assert(check(key, NONCE, "POST", "/api/config", um, us, BODY) == SIGNREQ_OK);

    /* the body must match its hash */
    assert(check(key, NONCE, "POST", "/api/config", MAC, SHA, "mqtt_host=192.0.2.7\npoll_s=11") == SIGNREQ_BODY_MISMATCH);

    /* the MAC covers the nonce, the method, the path and the key */
    assert(check(key, "0123456789abcdef0123456789abcdee", "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_BAD_MAC);
    assert(check(key, NONCE, "GET", "/api/config", MAC, SHA, BODY) == SIGNREQ_BAD_MAC);
    assert(check(key, NONCE, "POST", "/api/check", MAC, SHA, BODY) == SIGNREQ_BAD_MAC);
    uint8_t other[32];
    memcpy(other, key, 32); other[31] ^= 1;
    assert(check(other, NONCE, "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_BAD_MAC);

    /* every single-bit change of the MAC is refused */
    uint8_t mac[32];
    assert(signreq_unhex(MAC, mac, 32));
    for (int bit = 0; bit < 256; bit++) {
        uint8_t m2[32]; char h[65];
        memcpy(m2, mac, 32);
        m2[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        hex(m2, 32, h);
        assert(check(key, NONCE, "POST", "/api/config", h, SHA, BODY) == SIGNREQ_BAD_MAC);
    }

    /* malformed: a missing header, wrong lengths, not hex, no nonce, too long a nonce or path */
    char s63[64], s65[66], bad[65], n65[66], longp[201];
    memcpy(s63, MAC, 63); s63[63] = 0;
    strcpy(s65, MAC); strcat(s65, "0");
    strcpy(bad, MAC); bad[10] = 'x';
    memset(n65, 'a', 65); n65[65] = 0;
    memset(longp, 'p', 200); longp[0] = '/'; longp[200] = 0;
    assert(check(key, NONCE, "POST", "/api/config", NULL, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", "/api/config", MAC, NULL, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", "/api/config", s63, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", "/api/config", s65, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", "/api/config", bad, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, "", "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NULL, "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, n65, "POST", "/api/config", MAC, SHA, BODY) == SIGNREQ_MALFORMED);
    assert(check(key, NONCE, "POST", longp, MAC, SHA, BODY) == SIGNREQ_MALFORMED);

    /* the pads secrets travel under */
    pad_is(key, "newkey\n", "2fce80aa12b32de052a32857e77f988c7371ef400acef1707ec764dd5952de17");
    pad_is(key, "mqttpw0\n", "300f460946f8b560b88987e9f5625732e7a59e698a59b956c4184da3a5841dca");
    pad_is(key, "mqttpw1\n", "34de07d6c4fbf45a09df5a16a3718f765a99ff65bc72b2733941acfe17fecc87");

    /* the MAC alone (POST /install: the body comes later), over the hash as sent */
    assert(signreq_check_mac(key, NONCE, "POST", "/api/config", MAC, SHA) == SIGNREQ_OK);
    char upper[65];
    for (int i = 0; i < 64; i++) upper[i] = (char)toupper((unsigned char)SHA[i]);
    upper[64] = 0;
    assert(signreq_check_mac(key, NONCE, "POST", "/api/config", MAC, upper) == SIGNREQ_OK);   /* either case */
    assert(signreq_check_mac(key, NONCE, "POST", "/api/confih", MAC, SHA) == SIGNREQ_BAD_MAC);
    char flipped[65];
    strcpy(flipped, SHA);
    flipped[0] = flipped[0] == '0' ? '1' : '0';
    assert(signreq_check_mac(key, NONCE, "POST", "/api/config", MAC, flipped) == SIGNREQ_BAD_MAC);   /* another body */
    assert(signreq_check_mac(key, NONCE, "POST", "/api/config", MAC, "00") == SIGNREQ_MALFORMED);
    assert(signreq_check_mac(key, NONCE, "POST", "/api/config", NULL, SHA) == SIGNREQ_MALFORMED);
    assert(signreq_check_mac(key, "", "POST", "/api/config", MAC, SHA) == SIGNREQ_MALFORMED);
    puts("ok");
    return 0;
}
