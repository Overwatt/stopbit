/* test_sha256.c — SHA-256, HMAC-SHA256 and ct_equal (src/lib/sha256.c). */
#include "sha256.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void hex(const uint8_t d[32], char out[65])
{
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static void check_hash(const char *msg, const char *want)
{
    sha256_t s; uint8_t d[32]; char h[65];
    sha256_init(&s); sha256_update(&s, msg, strlen(msg)); sha256_final(&s, d);
    hex(d, h);
    assert(!strcmp(h, want));
}

int main(void)
{
    check_hash("", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    check_hash("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    /* RFC 4231 case 2, key "Jefe" zero-padded to the API's 32 bytes (value from Python hmac). */
    uint8_t key[32] = "Jefe", mac[32]; char h[65];
    const char *data = "what do ya want for nothing?";
    hmac_sha256(key, data, strlen(data), NULL, 0, mac);
    hex(mac, h);
    assert(!strcmp(h, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    /* The same data split over the two parts gives the same MAC. */
    uint8_t mac2[32];
    hmac_sha256(key, data, 10, data + 10, strlen(data) - 10, mac2);
    assert(!memcmp(mac, mac2, 32));

    uint8_t a[4] = {1, 2, 3, 4}, b[4] = {1, 2, 3, 4}, c[4] = {1, 2, 3, 5};
    assert(ct_equal(a, b, 4));
    assert(!ct_equal(a, c, 4));
    puts("ok");
    return 0;
}
