/* tests/test_mqtt_pkt.c — MQTT 3.1.1 packets byte for byte, and the parser fed every split. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mqtt_pkt.h"

static void test_len(void)
{
    static const struct { uint32_t v; uint8_t n, b[4]; } T[] = {
        {0, 1, {0x00}}, {127, 1, {0x7F}}, {128, 2, {0x80, 0x01}}, {16383, 2, {0xFF, 0x7F}},
        {16384, 3, {0x80, 0x80, 0x01}}, {2097151, 3, {0xFF, 0xFF, 0x7F}}, {2097152, 4, {0x80, 0x80, 0x80, 0x01}},
        {268435455u, 4, {0xFF, 0xFF, 0xFF, 0x7F}} };
    for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
        uint8_t b[4];
        assert(mqtt_len_encode(T[i].v, b) == T[i].n && !memcmp(b, T[i].b, T[i].n));
    }
    uint8_t b[4];
    assert(mqtt_len_encode(268435456u, b) == 0);
}

static void test_encode(void)
{
    uint8_t b[300];
    static const uint8_t CONNECT[] =
        "\x10\x48\x00\x04MQTT\x04\xE6\x00\x3C\x00\x0E" "cmm366a_abcdef" "\x00\x1D" "cmm366a/cmm366a_abcdef/status"
        "\x00\x07" "offline" "\x00\x01" "u" "\x00\x01" "p";
    size_t n = mqtt_connect(b, sizeof b, "cmm366a_abcdef", 60, "cmm366a/cmm366a_abcdef/status", "offline", "u", "p");
    assert(n == 74 && sizeof CONNECT - 1 == 74 && !memcmp(b, CONNECT, 74));
    assert(mqtt_connect(b, 73, "cmm366a_abcdef", 60, "cmm366a/cmm366a_abcdef/status", "offline", "u", "p") == 0);
    /* no login, no will: flags 0x02 only */
    static const uint8_t BARE[] = "\x10\x0E\x00\x04MQTT\x04\x02\x00\x3C\x00\x02" "id";
    n = mqtt_connect(b, sizeof b, "id", 60, NULL, NULL, "", "");
    assert(n == 16 && !memcmp(b, BARE, 16));
    /* a password without a username is not sent (3.1.1 forbids it) */
    n = mqtt_connect(b, sizeof b, "id", 60, NULL, NULL, "", "secret");
    assert(n == 16 && b[9] == 0x02);
    /* a username without a password: 0x80 */
    n = mqtt_connect(b, sizeof b, "id", 60, NULL, NULL, "u", "");
    assert(n == 19 && b[9] == 0x82);

    static const uint8_t PUB[] = "\x31\x07\x00\x03" "a/b";
    n = mqtt_publish_header(b, sizeof b, "a/b", 2, true);
    assert(n == 7 && !memcmp(b, PUB, 7));
    n = mqtt_publish_header(b, sizeof b, "a/b", 2, false);
    assert(n == 7 && b[0] == 0x30);
    n = mqtt_publish_header(b, sizeof b, "a/b", 3000, true);                 /* 2 + 3 + 3000 = 3005 */
    assert(n == 8 && b[1] == (3005 % 128 | 0x80) && b[2] == 3005 / 128);
    assert(mqtt_publish_header(b, 6, "a/b", 2, true) == 0);

    static const uint8_t SUB[] = "\x82\x19\x00\x01\x00\x14" "homeassistant/status" "\x00";
    n = mqtt_subscribe(b, sizeof b, 1, "homeassistant/status");
    assert(n == 27 && !memcmp(b, SUB, 27));

    assert(mqtt_pingreq(b, sizeof b) == 2 && b[0] == 0xC0 && b[1] == 0);
    assert(mqtt_disconnect(b, sizeof b) == 2 && b[0] == 0xE0 && b[1] == 0);
    assert(mqtt_pingreq(b, 1) == 0);
}

static struct { int n; uint8_t first[16]; size_t len[16]; uint8_t body[16][64]; } got;
static void cb(void *ctx, uint8_t first, const uint8_t *body, size_t n)
{
    (void)ctx;
    assert(got.n < 16);
    got.first[got.n] = first; got.len[got.n] = n;
    memcpy(got.body[got.n], body, n < 64 ? n : 64);
    got.n++;
}

static const uint8_t STREAM[] =
    "\x20\x02\x00\x00"                                             /* CONNACK, accepted */
    "\x90\x03\x00\x01\x00"                                         /* SUBACK id 1, QoS 0 */
    "\x30\x1C\x00\x14" "homeassistant/status" "online"             /* PUBLISH */
    "\xD0\x00";                                                    /* PINGRESP */
#define STREAM_LEN (sizeof STREAM - 1)

static void check_stream(void)
{
    assert(got.n == 4);
    assert(got.first[0] == 0x20 && got.len[0] == 2 && got.body[0][1] == 0);
    assert(got.first[1] == 0x90 && got.len[1] == 3);
    assert(got.first[2] == 0x30 && got.len[2] == 28 && !memcmp(got.body[2] + 2, "homeassistant/status", 20) &&
           !memcmp(got.body[2] + 22, "online", 6));
    assert(got.first[3] == 0xD0 && got.len[3] == 0);
}

static void test_parse(void)
{
    mqtt_rx_t r;
    assert(STREAM_LEN == 4 + 5 + 30 + 2);
    memset(&got, 0, sizeof got); mqtt_rx_init(&r);
    assert(mqtt_rx_feed(&r, STREAM, STREAM_LEN, cb, NULL)); check_stream();
    memset(&got, 0, sizeof got); mqtt_rx_init(&r);
    for (size_t i = 0; i < STREAM_LEN; i++) assert(mqtt_rx_feed(&r, STREAM + i, 1, cb, NULL));
    check_stream();
    for (size_t a = 0; a <= STREAM_LEN; a++)
        for (size_t b = a; b <= STREAM_LEN; b++) {
            memset(&got, 0, sizeof got); mqtt_rx_init(&r);
            assert(mqtt_rx_feed(&r, STREAM, a, cb, NULL));
            assert(mqtt_rx_feed(&r, STREAM + a, b - a, cb, NULL));
            assert(mqtt_rx_feed(&r, STREAM + b, STREAM_LEN - b, cb, NULL));
            check_stream();
        }
}

static void test_oversize(void)
{
    mqtt_rx_t r;
    static uint8_t big[3 + 300 + STREAM_LEN];
    big[0] = 0x30; big[1] = 0xAC; big[2] = 0x02;                   /* PUBLISH, length 300 */
    for (int i = 0; i < 300; i++) big[3 + i] = (uint8_t)i;
    memcpy(big + 303, STREAM, STREAM_LEN);
    memset(&got, 0, sizeof got); mqtt_rx_init(&r);
    assert(mqtt_rx_feed(&r, big, sizeof big, cb, NULL));
    assert(r.skipped == 1);
    check_stream();                                                /* in step after the big one */
    memset(&got, 0, sizeof got); mqtt_rx_init(&r);
    for (size_t i = 0; i < sizeof big; i++) assert(mqtt_rx_feed(&r, big + i, 1, cb, NULL));
    assert(r.skipped == 1);
    check_stream();
    /* a 5-byte length breaks the stream */
    static const uint8_t bad[] = { 0x30, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 };
    mqtt_rx_init(&r);
    assert(!mqtt_rx_feed(&r, bad, sizeof bad, cb, NULL));
    /* the 4-byte maximum is fine (and skipped) */
    static const uint8_t max[] = { 0x30, 0xFF, 0xFF, 0xFF, 0x7F, 0x00 };
    mqtt_rx_init(&r);
    assert(mqtt_rx_feed(&r, max, sizeof max, cb, NULL) && r.stage != 0);
}

int main(void)
{
    test_len(); test_encode(); test_parse(); test_oversize();
    puts("OK");
    return 0;
}
