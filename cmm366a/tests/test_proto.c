/* test_proto.c — src/app/proto.c. The made-up chip ID 01..0c gives cmm366a-1d7a95 (FNV-1a, as
 * ha_node_id) and 02:20:64:02:ca:b3 (SHA-256). The pads are tools/stopbitlib.py's (key from
 * "correct horse", nonce 0123456789abcdef0123456789abcdef). */
#include "proto.h"
#include "signreq.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char NONCE[] = "0123456789abcdef0123456789abcdef";
static uint8_t key[32];

static void test_identity(void)
{
    uint8_t uid[12];
    for (int i = 0; i < 12; i++) uid[i] = (uint8_t)(i + 1);
    char h[PROTO_HOST_MAX], m[18];
    proto_host(uid, h);
    proto_mac(uid, m);
    assert(!strcmp(h, "cmm366a-1d7a95") && !strcmp(m, "02:20:64:02:ca:b3"));
}

static void test_boots(void)
{
    bool lost; uint32_t a, b;
    assert(proto_boots(0, 0, &lost, &a, &b) == 1 && lost && a == 1 && b == ~1u);   /* never counted, or lost */
    assert(proto_boots(5, ~5u, &lost, &a, &b) == 6 && !lost && a == 6 && b == ~6u);
    assert(proto_boots(5, 7, &lost, &a, &b) == 1 && lost);
    assert(proto_boots(0xFFFFFFFFu, 0, &lost, &a, &b) == 1 && !lost);                /* past the top: 1 */
}

static void test_json(void)
{
    char out[512];
    proto_status_t s = {"0.1.0-dev", "cmm366a-1d7a95", "02:20:64:02:ca:b3", 0, 1234, 3, 1, "[]", 2, "trial", "abc1234"};
    size_t n = proto_status_json(&s, out, sizeof out);
    assert(n == strlen(out) && !strcmp(out, "{\"mode\":\"app\",\"board\":\"cmm366a\",\"version\":\"0.1.0-dev\","
        "\"host\":\"cmm366a-1d7a95\",\"mac\":\"02:20:64:02:ca:b3\",\"ip\":null,\"uptime_ms\":1234,\"boots\":3,"
        "\"running_slot\":1,\"slots\":[],\"crashes\":2,\"start\":\"trial\",\"loader\":\"abc1234\"}"));
    uint8_t ipb[4] = {192, 0, 2, 9};                       /* network byte order */
    memcpy(&s.ip, ipb, 4);
    proto_status_json(&s, out, sizeof out);
    assert(strstr(out, "\"ip\":\"192.0.2.9\","));
    assert(proto_status_json(&s, out, 40) == 0);

    uint8_t salt[16];
    for (int i = 0; i < 16; i++) salt[i] = (uint8_t)i;
    proto_login_json(true, salt, out, sizeof out);
    assert(!strcmp(out, "{\"password_set\":true,\"salt\":\"000102030405060708090a0b0c0d0e0f\",\"update_key\":false}"));
    proto_login_json(false, salt, out, sizeof out);
    assert(!strcmp(out, "{\"password_set\":false,\"salt\":\"\",\"update_key\":false}"));
    proto_hardware_json(out, sizeof out);
    assert(!strcmp(out, "{\"board\":\"cmm366a\",\"mcu\":\"STM32F205RE\",\"wifi\":\"EMC3290\"}"));
}

static void test_settings_json(void)
{
    static char out[1536];
    cfg_t c; cfg_defaults(&c);
    size_t n = proto_settings_json(&c, out, sizeof out);
    assert(n == strlen(out));
    assert(!strcmp(out, "{\"text\":\"writers=none\\nline=rs485\\nrs485_baud=9600\\nrs485_format=8N1\\n"
        "rs485_timeout_ms=1000\\nrs485_turn_ms=0\\nmqtt_host=\\nmqtt_port=1883\\nmqtt_user=\\n"
        "mqtt_prefix=homeassistant\\npoll=on\\npoll_s=5\\npoll_unit=1\\nrelay_control=off\\ninput1=off\\n"
        "input2=off\\nusb_power=off\\n\"}"));
    /* quotes and backslashes in a value are escaped */
    char e[160];
    assert(cfg_set(&c, "mqtt_user", "a\"b\\c", e, sizeof e));
    proto_settings_json(&c, out, sizeof out);
    assert(strstr(out, "mqtt_user=a\\\"b\\\\c\\n"));
    /* the longest settings fit the reply scratch (http.c's 1536 bytes) */
    char w[ACL_TEXT] = "", host[65], user[65], pre[33];
    for (int i = 0; i < ACL_MAX; i++) {
        char one[24];
        snprintf(one, sizeof one, "%s198.51.100.%d/31", i ? ", " : "", 100 + 2 * i);
        strcat(w, one);
    }
    memset(host, 'h', 64); host[64] = 0;
    memset(user, '"', 64); user[64] = 0;
    memset(pre, 'p', 32); pre[32] = 0;
    assert(cfg_set(&c, "writers", w, e, sizeof e) && cfg_set(&c, "mqtt_host", host, e, sizeof e) &&
           cfg_set(&c, "mqtt_user", user, e, sizeof e) && cfg_set(&c, "mqtt_prefix", pre, e, sizeof e));
    n = proto_settings_json(&c, out, sizeof out);
    assert(n > 0 && n < sizeof out);
    assert(proto_settings_json(&c, out, 100) == 0);
}

static void test_mqtt_pass(void)
{
    static const char ENC[] = "433c257b238c9510d9faf4e9f5625732e7a59e698a59b956c4184da3a5841dca"
                              "34de07d6c4fbf45a09df5a16a3718f765a99ff65bc72b2733941acfe17fecc87";
    char body[400], pass[CFG_MQTT_PASS_MAX + 1];
    size_t len;
    /* taken out of the middle, with its newline */
    len = (size_t)snprintf(body, sizeof body, "poll_s=10\nmqtt_pass_enc=%s\nusb_power=on", ENC);
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == 1 && !strcmp(pass, "s3cret pass"));
    assert(len == strlen("poll_s=10\nusb_power=on") && !memcmp(body, "poll_s=10\nusb_power=on", len));
    /* the last line, with CRLF before it */
    len = (size_t)snprintf(body, sizeof body, "poll_s=10\r\nmqtt_pass_enc=%s", ENC);
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == 1 && len == strlen("poll_s=10\r\n"));
    /* none: 0, the body unchanged */
    len = (size_t)snprintf(body, sizeof body, "poll_s=10\nxmqtt_pass_enc=%s", ENC);
    size_t before = len;
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == 0 && len == before && pass[0] == 0);
    /* malformed or unusable: -1 */
    len = (size_t)snprintf(body, sizeof body, "mqtt_pass_enc=%.127s", ENC);
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == -1);
    len = (size_t)snprintf(body, sizeof body, "mqtt_pass_enc=%s", ENC);
    assert(proto_take_mqtt_pass(body, &len, key, "another nonce", pass) == -1 && pass[0] == 0);   /* garbage, not printable */
    char zero[129];
    memset(zero, '0', 128); zero[128] = 0;                 /* decrypts to the pad itself: not printable */
    len = (size_t)snprintf(body, sizeof body, "mqtt_pass_enc=%s", zero);
    assert(proto_take_mqtt_pass(body, &len, key, NONCE, pass) == -1);
}

static void test_new_key(void)
{
    static const char B[] = "salt=000102030405060708090a0b0c0d0e0f&key="
                            "0fefa28936960bc77a8a027ccb52b6a34340dd733efbc74746fe5ee6656fe028";
    uint8_t salt[16], k[32];
    assert(proto_new_key(B, strlen(B), key, NONCE, salt, k));
    for (int i = 0; i < 16; i++) assert(salt[i] == i);
    for (int i = 0; i < 32; i++) assert(k[i] == 32 + i);
    char bad[120];
    strcpy(bad, B); bad[37] = '\n';                        /* Stopbit's own form: a newline between the fields */
    assert(proto_new_key(bad, strlen(bad), key, NONCE, salt, k));
    for (int i = 0; i < 32; i++) assert(k[i] == 32 + i);
    strcpy(bad, B); bad[37] = ' ';
    assert(!proto_new_key(bad, strlen(bad), key, NONCE, salt, k));
    /* a new key that decrypts to all zero would clear the password: refused */
    uint8_t pad[32];
    char zb[120];
    size_t zn = (size_t)snprintf(zb, sizeof zb, "salt=000102030405060708090a0b0c0d0e0f\nkey=");
    signreq_pad(key, "newkey\n", NONCE, pad);
    for (int i = 0; i < 32; i++) zn += (size_t)snprintf(zb + zn, sizeof zb - zn, "%02x", pad[i]);
    assert(zn == 106);
    assert(!proto_new_key(zb, strlen(zb), key, NONCE, salt, k));
    strcpy(bad, B); bad[0] = 'S';
    assert(!proto_new_key(bad, strlen(bad), key, NONCE, salt, k));
    assert(!proto_new_key(B, strlen(B) - 1, key, NONCE, salt, k));
    strcpy(bad, B); bad[60] = 'z';
    assert(!proto_new_key(bad, strlen(bad), key, NONCE, salt, k));
}

int main(void)
{
    assert(signreq_unhex("8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195", key, 32));
    test_identity(); test_boots(); test_json(); test_settings_json(); test_mqtt_pass(); test_new_key();
    puts("proto: ok");
    return 0;
}
