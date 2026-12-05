/* tests/test_config.c — settings, validation, slot encoding. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "config.h"

static cfg_t sample(void)
{
    cfg_t c; cfg_defaults(&c);
    strcpy(c.wifi_ssid, "plant-net");
    strcpy(c.wifi_pass, "hunter2hunter2");
    for (int i = 0; i < 16; i++) c.web_salt[i] = (uint8_t)(i + 1);
    for (int i = 0; i < 32; i++) c.web_key[i] = (uint8_t)(0xA0 + i);
    char e[64];
    assert(cfg_set(&c, "writers", "192.0.2.10, 198.51.100.0/24", e, sizeof e));
    c.rs485_baud = 19200; c.rs485_format = CFG_8E1; c.rs485_timeout_ms = 321; c.rs485_turn_ms = 7;
    c.mbtcp_port = 1502; c.http_port = 8080; c.module_baud = 460800;
    assert(cfg_set(&c, "mqtt_host", "broker.example", e, sizeof e));
    assert(cfg_set(&c, "mqtt_user", "plant user, 2", e, sizeof e));
    assert(cfg_set(&c, "mqtt_pass", "s3cret-mqtt", e, sizeof e));
    assert(cfg_set(&c, "mqtt_prefix", "ha/test", e, sizeof e));   /* cfg_set: no tail of "homeassistant" */
    c.mqtt_port = 1884; c.poll_s = 10; c.poll_unit = 7;
    c.line = CFG_LINE_RS232;
    c.relay_control = CFG_RELAY_ON;
    c.input1 = CFG_INPUT_CLOSED; c.input2 = CFG_INPUT_OPEN;
    c.poll = CFG_POLL_OFF;
    c.usb_power = CFG_USB_ON;
    return c;
}

static int same(const cfg_t *a, const cfg_t *b)
{
    return !memcmp(a->wifi_ssid, b->wifi_ssid, sizeof a->wifi_ssid) && !memcmp(a->wifi_pass, b->wifi_pass, sizeof a->wifi_pass) &&
        !memcmp(a->web_salt, b->web_salt, 16) && !memcmp(a->web_key, b->web_key, 32) &&
        a->writers.n == b->writers.n && !memcmp(a->writers.e, b->writers.e, sizeof a->writers.e) &&
        a->rs485_baud == b->rs485_baud && a->rs485_format == b->rs485_format &&
        a->rs485_timeout_ms == b->rs485_timeout_ms && a->rs485_turn_ms == b->rs485_turn_ms &&
        a->mbtcp_port == b->mbtcp_port && a->http_port == b->http_port && a->module_baud == b->module_baud
        && !memcmp(a->mqtt_host, b->mqtt_host, sizeof a->mqtt_host) && a->mqtt_port == b->mqtt_port &&
        !memcmp(a->mqtt_user, b->mqtt_user, sizeof a->mqtt_user) &&
        !memcmp(a->mqtt_pass, b->mqtt_pass, sizeof a->mqtt_pass) &&
        !memcmp(a->mqtt_prefix, b->mqtt_prefix, sizeof a->mqtt_prefix) &&
        a->poll_s == b->poll_s && a->poll_unit == b->poll_unit && a->line == b->line &&
        a->relay_control == b->relay_control && a->input1 == b->input1 && a->input2 == b->input2 &&
        a->poll == b->poll && a->usb_power == b->usb_power;
}

static void test_defaults(void)
{
    cfg_t c; cfg_defaults(&c);
    assert(cfg_valid(&c));
    assert(c.wifi_ssid[0] == 0 && c.wifi_pass[0] == 0);
    uint8_t z[32] = {0};
    assert(!memcmp(c.web_key, z, 32));
    assert(c.writers.n == 0);
    assert(c.rs485_baud == 9600 && c.rs485_format == CFG_8N1 && c.rs485_timeout_ms == 1000 && c.rs485_turn_ms == 0);
    assert(c.mbtcp_port == 502 && c.http_port == 80 && c.module_baud == 115200);
    assert(c.mqtt_host[0] == 0 && c.mqtt_port == 1883 && c.mqtt_user[0] == 0 && c.mqtt_pass[0] == 0);
    assert(!strcmp(c.mqtt_prefix, "homeassistant") && c.poll_s == 5 && c.poll_unit == 1);
    assert(c.line == CFG_LINE_RS485);
    assert(c.relay_control == CFG_RELAY_OFF);
    assert(c.input1 == CFG_INPUT_OFF && c.input2 == CFG_INPUT_OFF);
    assert(c.poll == CFG_POLL_ON);
    assert(c.usb_power == CFG_USB_OFF);
}

static void test_crc(void)
{
    assert(cfg_crc32("123456789", 9) == 0xCBF43926u);
    assert(cfg_crc32("", 0) == 0);
}

static void test_roundtrip(void)
{
    cfg_t c = sample(), d; uint32_t seq = 0;
    assert(cfg_valid(&c));
    uint8_t s[CFG_SLOT_SIZE];
    cfg_encode(&c, 0x01020304u, s);
    assert(s[0] == 0x31 && s[3] == 0x43);       /* little-endian magic */
    assert(cfg_decode(s, &d, &seq));
    assert(seq == 0x01020304u && same(&c, &d));
    assert(s[CFG_SLOT_SIZE - 1] == 0xFF);
}

static void test_flip(void)
{
    cfg_t c = sample(), d; uint32_t seq;
    uint8_t s[CFG_SLOT_SIZE], t[CFG_SLOT_SIZE];
    cfg_encode(&c, 5, s);
    for (int i = 0; i < CFG_SLOT_SIZE; i++)
        for (int bit = 0; bit < 8; bit += 7) {
            memcpy(t, s, sizeof t); t[i] ^= (uint8_t)(1u << bit);
            if (cfg_decode(t, &d, &seq)) assert(same(&c, &d) && seq == 5);
        }
}

static void test_pick(void)
{
    cfg_t a = sample(), b, r; uint32_t seq;
    b = a; b.mbtcp_port = 1503;
    uint8_t sa[CFG_SLOT_SIZE], sb[CFG_SLOT_SIZE];
    cfg_encode(&a, 10, sa); cfg_encode(&b, 11, sb);
    assert(cfg_pick(sa, sb, &r, &seq) == 1 && seq == 11 && r.mbtcp_port == 1503);
    assert(cfg_pick(sb, sa, &r, &seq) == 0 && seq == 11);
    cfg_encode(&a, 0xFFFFFFFFu, sa); cfg_encode(&b, 0, sb);
    assert(cfg_pick(sa, sb, &r, &seq) == 1 && seq == 0);
    cfg_encode(&a, 10, sa); cfg_encode(&b, 11, sb);
    sb[20] ^= 0x55;
    assert(cfg_pick(sa, sb, &r, &seq) == 0 && seq == 10 && same(&r, &a));
    sa[30] ^= 0x55;
    cfg_t d; cfg_defaults(&d);
    assert(cfg_pick(sa, sb, &r, &seq) == -1 && seq == 0 && same(&r, &d));
    memset(sa, 0xFF, sizeof sa); memset(sb, 0xFF, sizeof sb);
    assert(cfg_pick(sa, sb, &r, &seq) == -1 && same(&r, &d));
}

/* Where a save goes when no slot is known to be in use: the slot other than the newest valid
 * one, with its seq + 1, so the save can't be shadowed by an older slot at the next start. */
static void test_save_slot(void)
{
    cfg_t a = sample(), r; uint32_t next, seq;
    uint8_t sa[CFG_SLOT_SIZE], sb[CFG_SLOT_SIZE];
    cfg_encode(&a, 10, sa); cfg_encode(&a, 11, sb);
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 12);     /* B is newest: A gets 12 */
    cfg_encode(&a, next, sa);
    assert(cfg_pick(sa, sb, &r, &seq) == 0 && seq == 12);        /* ... and wins at the next start */
    assert(cfg_save_slot(sa, sb, &next) == 1 && next == 13);
    memset(sa, 0xFF, sizeof sa);                                 /* A erased, B valid */
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 12);
    memset(sb, 0xFF, sizeof sb);                                 /* neither valid: A, seq 1 */
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 1);
    cfg_encode(&a, 7, sa);                                       /* only A */
    assert(cfg_save_slot(sa, sb, &next) == 1 && next == 8);
    sa[40] ^= 1;                                                 /* A corrupt, B erased */
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 1);
    cfg_encode(&a, 0xFFFFFFFFu, sa); cfg_encode(&a, 0, sb);      /* across the wrap, B (0) is newer */
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 1);
}

static void test_set(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[80], buf[100];
    assert(cfg_set(&c, "writers", "192.0.2.10, 192.0.2.0/24", e, sizeof e));
    assert(c.writers.n == 2 && c.writers.e[0].write == 1 && c.writers.e[1].write == 1);
    char t[ACL_TEXT]; cfg_writers_text(&c, t);
    assert(!strcmp(t, "192.0.2.10, 192.0.2.0/24"));
    cfg_t before = c;
    assert(!cfg_set(&c, "writers", "192.0.2.300", e, sizeof e) && e[0] && same(&c, &before));
    assert(!cfg_set(&c, "writers", "192.0.2.1 read", e, sizeof e) && same(&c, &before));
    assert(!cfg_set(&c, "writers", "192.0.2.1,", e, sizeof e) && same(&c, &before));
    assert(!cfg_set(&c, "writers", "192.0.2.1, 192.0.2.2, 192.0.2.3, 192.0.2.4, 192.0.2.5, 192.0.2.6, 192.0.2.7, 192.0.2.8, 192.0.2.9", e, sizeof e) && same(&c, &before));
    assert(cfg_set(&c, "writers", "none", e, sizeof e) && c.writers.n == 0);
    assert(cfg_set(&c, "writers", "192.0.2.1", e, sizeof e) && c.writers.n == 1);
    assert(cfg_set(&c, "writers", "", e, sizeof e) && c.writers.n == 0);
    cfg_writers_text(&c, t); assert(t[0] == 0);

    before = c;
    assert(!cfg_set(&c, "rs485_baud", "9601", e, sizeof e) && same(&c, &before));
    assert(!cfg_set(&c, "rs485_baud", "96x", e, sizeof e) && !cfg_set(&c, "rs485_baud", "", e, sizeof e));
    assert(cfg_set(&c, "rs485_baud", "115200", e, sizeof e) && c.rs485_baud == 115200);
    assert(cfg_set(&c, "rs485_format", "8E1", e, sizeof e) && c.rs485_format == CFG_8E1);
    assert(cfg_set(&c, "rs485_format", "8N2", e, sizeof e) && c.rs485_format == CFG_8N2);
    assert(!cfg_set(&c, "rs485_format", "7E1", e, sizeof e) && c.rs485_format == CFG_8N2);
    assert(!cfg_set(&c, "rs485_timeout_ms", "49", e, sizeof e) && !cfg_set(&c, "rs485_timeout_ms", "5001", e, sizeof e));
    assert(cfg_set(&c, "rs485_timeout_ms", "50", e, sizeof e) && c.rs485_timeout_ms == 50);
    assert(!cfg_set(&c, "rs485_turn_ms", "1001", e, sizeof e) && cfg_set(&c, "rs485_turn_ms", "0", e, sizeof e));
    assert(!cfg_set(&c, "http_port", "502", e, sizeof e));
    assert(!cfg_set(&c, "mbtcp_port", "80", e, sizeof e));
    assert(!cfg_set(&c, "mbtcp_port", "0", e, sizeof e) && !cfg_set(&c, "mbtcp_port", "65536", e, sizeof e));
    assert(!cfg_set(&c, "mbtcp_port", "99999999999999999999", e, sizeof e));
    assert(cfg_set(&c, "http_port", "65535", e, sizeof e) && c.http_port == 65535);
    assert(!cfg_set(&c, "module_baud", "9600", e, sizeof e) && cfg_set(&c, "module_baud", "460800", e, sizeof e));
    assert(!cfg_set(&c, "nonsense", "1", e, sizeof e) && e[0]);
    assert(cfg_valid(&c));

    memset(buf, 'a', 33); buf[33] = 0;
    cfg_t k = c;
    assert(!cfg_set(&c, "wifi_ssid", buf, e, sizeof e) && same(&c, &k));
    buf[32] = 0;
    assert(cfg_set(&c, "wifi_ssid", buf, e, sizeof e) && strlen(c.wifi_ssid) == 32);
    assert(!cfg_set(&c, "wifi_ssid", "a,b", e, sizeof e) && !cfg_set(&c, "wifi_ssid", "a\tb", e, sizeof e));
    assert(cfg_set(&c, "wifi_ssid", "", e, sizeof e) && c.wifi_ssid[0] == 0);
    memset(buf, 'p', 64); buf[64] = 0;
    assert(cfg_set(&c, "wifi_pass", buf, e, sizeof e) && strlen(c.wifi_pass) == 64);
    memset(buf, 'p', 65); buf[65] = 0;
    assert(!cfg_set(&c, "wifi_pass", buf, e, sizeof e) && strlen(c.wifi_pass) == 64);
    assert(!cfg_set(&c, "wifi_pass", "short", e, sizeof e) && !cfg_set(&c, "wifi_pass", "pass,word1", e, sizeof e));
    assert(cfg_set(&c, "wifi_pass", "", e, sizeof e) && c.wifi_pass[0] == 0);
    /* tiny err buffer must not overflow */
    char tiny[4]; assert(!cfg_set(&c, "nonsense", "1", tiny, sizeof tiny) && strlen(tiny) == 3);
    assert(!cfg_set(&c, "nonsense", "1", NULL, 0));
}

static void test_no_stale_tail(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[80]; uint8_t slot[CFG_SLOT_SIZE];
    const char *vals[] = { "", "ninechars" };
    for (int k = 0; k < 2; k++) {
        assert(cfg_set(&c, "wifi_pass", "twentycharpassword1", e, sizeof e));
        assert(cfg_set(&c, "wifi_ssid", "long-ssid-name-here", e, sizeof e));
        assert(cfg_set(&c, "wifi_pass", vals[k], e, sizeof e));
        assert(cfg_set(&c, "wifi_ssid", "s", e, sizeof e));
        for (size_t i = strlen(c.wifi_pass); i < sizeof c.wifi_pass; i++) assert(c.wifi_pass[i] == 0);
        for (size_t i = strlen(c.wifi_ssid); i < sizeof c.wifi_ssid; i++) assert(c.wifi_ssid[i] == 0);
        cfg_encode(&c, 1, slot);
        for (size_t i = 12 + 33 + strlen(c.wifi_pass); i < 12 + 33 + 65; i++) assert(slot[i] == 0);
        for (size_t i = 12 + strlen(c.wifi_ssid); i < 12 + 33; i++) assert(slot[i] == 0);
    }
    /* garbage after the NUL in RAM never reaches the slot */
    memset(c.wifi_pass, 'Z', sizeof c.wifi_pass); c.wifi_pass[0] = 0;
    cfg_encode(&c, 1, slot);
    for (size_t i = 12 + 33; i < 12 + 33 + 65; i++) assert(slot[i] == 0);
}

static void test_valid(void)
{
    cfg_t c; cfg_defaults(&c);
    memset(c.wifi_ssid, 'x', sizeof c.wifi_ssid); assert(!cfg_valid(&c)); c.wifi_ssid[0] = 0;
    memset(c.wifi_pass, 'x', sizeof c.wifi_pass); assert(!cfg_valid(&c)); c.wifi_pass[0] = 0;
    c.http_port = c.mbtcp_port; assert(!cfg_valid(&c));
}

struct cap { char all[4096]; };
static void grab(void *ctx, const char *text) { struct cap *k = ctx; strcat(k->all, text); strcat(k->all, "\n"); }

static void test_show(void)
{
    cfg_t c = sample(); struct cap k; k.all[0] = 0;
    cfg_show(&c, grab, &k);
    assert(strstr(k.all, "writers 192.0.2.10, 198.51.100.0/24\n"));
    assert(strstr(k.all, "rs485_baud 19200\n") && strstr(k.all, "rs485_format 8E1\n"));
    assert(strstr(k.all, "wifi_ssid plant-net\n"));
    assert(strstr(k.all, "wifi_pass set\n") && strstr(k.all, "web_password set\n"));
    assert(!strstr(k.all, "hunter2"));
    uint8_t h[32]; memcpy(h, c.web_key, 32);
    for (int i = 0; i + 4 <= 32; i++) assert(!memmem(k.all, strlen(k.all), h + i, 4));
    cfg_defaults(&c); k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "wifi_pass not set\n") && strstr(k.all, "web_password not set\n"));
    assert(strstr(k.all, "writers \n") || strstr(k.all, "writers none\n"));
}

static void load_hex(const char *path, uint8_t *out, size_t n)
{
    FILE *f = fopen(path, "r");
    assert(f);
    size_t k = 0;
    int c, hi = -1;
    while ((c = fgetc(f)) != EOF) {
        if (c == '\n' || c == '\r') continue;
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        assert(v >= 0);
        if (hi < 0) { hi = v; continue; }
        assert(k < n);
        out[k++] = (uint8_t)(hi << 4 | v);
        hi = -1;
    }
    fclose(f);
    assert(k == n && hi < 0);
}

/* Header fields set by hand and the CRC made to match, so only the version/length check can
 * refuse the slot. */
static void reseal(uint8_t *s, uint16_t ver, uint16_t len)
{
    s[4] = (uint8_t)ver; s[5] = (uint8_t)(ver >> 8); s[6] = (uint8_t)len; s[7] = (uint8_t)(len >> 8);
    uint32_t crc = cfg_crc32(s, 12u + len);
    for (int i = 0; i < 4; i++) s[12 + len + i] = (uint8_t)(crc >> (8 * i));
}

static void test_v1(void)
{
    uint8_t s[CFG_SLOT_SIZE], t[CFG_SLOT_SIZE];
    cfg_t c, d; uint32_t seq = 0, s2 = 0;
    load_hex("tests/data/config_v1.txt", s, sizeof s);
    assert(s[4] == 1 && s[5] == 0 && s[6] == 215 && s[7] == 0);
    assert(cfg_decode(s, &c, &seq) && seq == 7);
    assert(!strcmp(c.wifi_ssid, "TESTNET") && !strcmp(c.wifi_pass, "TESTKEY12"));
    char w[ACL_TEXT];
    cfg_writers_text(&c, w);
    assert(!strcmp(w, "192.0.2.10, 192.0.2.0/24"));
    assert(c.rs485_baud == 19200 && c.rs485_format == CFG_8E1 && c.rs485_timeout_ms == 500 && c.rs485_turn_ms == 2);
    assert(c.mbtcp_port == 502 && c.http_port == 80 && c.module_baud == 460800);
    for (int i = 0; i < 32; i++) assert(c.web_key[i] == 0);   /* version 7 and older: no web password */
    for (int i = 0; i < 16; i++) assert(c.web_salt[i] == 0);
    /* the MQTT settings at their defaults */
    assert(c.mqtt_host[0] == 0 && c.mqtt_port == 1883 && c.mqtt_user[0] == 0 && c.mqtt_pass[0] == 0);
    assert(!strcmp(c.mqtt_prefix, "homeassistant") && c.poll_s == 5 && c.poll_unit == 1);
    assert(c.line == CFG_LINE_RS485);                        /* a version 1 slot: RS485 */
    assert(c.relay_control == CFG_RELAY_OFF);                /* ... and the relay not in use */
    assert(c.input1 == CFG_INPUT_OFF && c.input2 == CFG_INPUT_OFF);   /* ... nor the inputs */
    assert(c.poll == CFG_POLL_ON);                          /* ... and polling on */
    assert(c.usb_power == CFG_USB_OFF);                     /* ... and the USB port off */
    /* the next save writes version 8 (payload 486 = 0x1E6), which reads back the same */
    cfg_encode(&c, 8, t);
    assert(t[4] == 8 && t[5] == 0 && t[6] == 0xE6 && t[7] == 0x01);
    assert(cfg_decode(t, &d, &s2) && s2 == 8 && same(&c, &d));
    /* the newer save wins, whichever version */
    assert(cfg_pick(s, t, &d, &s2) == 1 && s2 == 8);
    assert(cfg_pick(t, s, &d, &s2) == 0 && s2 == 8);
}

static void test_versions(void)
{
    cfg_t c = sample(), d, e7, e6, e5, e4, e3, e2; uint32_t seq;
    uint8_t s[CFG_SLOT_SIZE], t[CFG_SLOT_SIZE];
    cfg_encode(&c, 3, s);
    assert(s[4] == 8 && s[5] == 0 && s[6] == 0xE6 && s[7] == 0x01);   /* version 8, payload 486 */
    assert(cfg_decode(s, &d, &seq) && same(&c, &d) && d.line == CFG_LINE_RS232 && d.relay_control == CFG_RELAY_ON);
    assert(d.input1 == CFG_INPUT_CLOSED && d.input2 == CFG_INPUT_OPEN && d.poll == CFG_POLL_OFF && d.usb_power == CFG_USB_ON);
    memcpy(t, s, sizeof t); reseal(t, 8, 486); assert(cfg_decode(t, &d, &seq) && same(&c, &d));   /* reseal itself is right */
    /* a version 7 slot: every field, but no web password (the key came with version 8) */
    e7 = c; memset(e7.web_salt, 0, 16); memset(e7.web_key, 0, 32);
    memcpy(t, s, sizeof t); reseal(t, 7, 454); assert(cfg_decode(t, &d, &seq) && same(&e7, &d));
    memcpy(t, s, sizeof t); reseal(t, 7, 486); assert(cfg_decode(t, &d, &seq) && same(&e7, &d));
    /* a version 6 slot (the polling-off firmware): every field but usb_power, which reads as off */
    e6 = e7; e6.usb_power = CFG_USB_OFF;
    memcpy(t, s, sizeof t); reseal(t, 6, 453); assert(cfg_decode(t, &d, &seq) && same(&e6, &d));
    /* a version 6 slot with more bytes: still version 6, so usb_power isn't read */
    memcpy(t, s, sizeof t); reseal(t, 6, 454); assert(cfg_decode(t, &d, &seq) && same(&e6, &d));
    /* a version 5 slot (the inputs firmware): poll reads as on too */
    e5 = e6; e5.poll = CFG_POLL_ON;
    memcpy(t, s, sizeof t); reseal(t, 5, 452); assert(cfg_decode(t, &d, &seq) && same(&e5, &d));
    memcpy(t, s, sizeof t); reseal(t, 5, 453); assert(cfg_decode(t, &d, &seq) && same(&e5, &d));
    /* a version 4 slot (the relay firmware): the inputs read as off too */
    e4 = e5; e4.input1 = CFG_INPUT_OFF; e4.input2 = CFG_INPUT_OFF;
    memcpy(t, s, sizeof t); reseal(t, 4, 450); assert(cfg_decode(t, &d, &seq) && same(&e4, &d));
    memcpy(t, s, sizeof t); reseal(t, 4, 452); assert(cfg_decode(t, &d, &seq) && same(&e4, &d));
    /* a version 3 slot (the RS232 firmware): relay_control reads as off too */
    e3 = e4; e3.relay_control = CFG_RELAY_OFF;
    memcpy(t, s, sizeof t); reseal(t, 3, 449); assert(cfg_decode(t, &d, &seq) && same(&e3, &d));
    memcpy(t, s, sizeof t); reseal(t, 3, 450); assert(cfg_decode(t, &d, &seq) && same(&e3, &d));
    /* a version 2 slot (project 2): line reads as rs485 too */
    e2 = e3; e2.line = CFG_LINE_RS485;
    memcpy(t, s, sizeof t); reseal(t, 2, 448); assert(cfg_decode(t, &d, &seq) && same(&e2, &d));
    /* a later version ("version 8"): more bytes after usb_power, read for the fields this firmware knows */
    memcpy(t, s, sizeof t); memset(t + 12 + 486, 0x5A, 40); reseal(t, 9, 486 + 40);
    assert(cfg_decode(t, &d, &seq) && same(&c, &d));
    memcpy(t, s, sizeof t); reseal(t, 9, CFG_SLOT_SIZE - 16);                     /* the longest that fits */
    assert(cfg_decode(t, &d, &seq) && same(&c, &d));
    /* one byte longer: its CRC would lie past the end of the slot */
    memcpy(t, s, sizeof t); t[6] = (uint8_t)(CFG_SLOT_SIZE - 15); t[7] = (uint8_t)((CFG_SLOT_SIZE - 15) >> 8);
    assert(!cfg_decode(t, &d, &seq));
    memcpy(t, s, sizeof t); reseal(t, 7, 453); assert(!cfg_decode(t, &d, &seq));  /* v7 without usb_power */
    memcpy(t, s, sizeof t); reseal(t, 8, 485); assert(!cfg_decode(t, &d, &seq));  /* v8 without the whole key */
    memcpy(t, s, sizeof t); reseal(t, 9, 485); assert(!cfg_decode(t, &d, &seq));  /* later, but short */
    memcpy(t, s, sizeof t); reseal(t, 6, 452); assert(!cfg_decode(t, &d, &seq));  /* v6 without poll */
    memcpy(t, s, sizeof t); reseal(t, 5, 451); assert(!cfg_decode(t, &d, &seq));  /* v5 without input2 */
    memcpy(t, s, sizeof t); reseal(t, 4, 449); assert(!cfg_decode(t, &d, &seq));  /* v4 without relay_control */
    memcpy(t, s, sizeof t); reseal(t, 3, 448); assert(!cfg_decode(t, &d, &seq));  /* v3 without line */
    memcpy(t, s, sizeof t); reseal(t, 1, 448); assert(!cfg_decode(t, &d, &seq));  /* v1 with v2's length */
    memcpy(t, s, sizeof t); reseal(t, 2, 449); assert(!cfg_decode(t, &d, &seq));  /* v2 with v3's length */
    memcpy(t, s, sizeof t); reseal(t, 2, 215); assert(!cfg_decode(t, &d, &seq));  /* v2 with v1's length */
    memcpy(t, s, sizeof t); reseal(t, 0, 454); assert(!cfg_decode(t, &d, &seq));
    /* line is at offset 12 + 448: 2 is no port */
    memcpy(t, s, sizeof t); t[12 + 448] = 2; reseal(t, 7, 454); assert(!cfg_decode(t, &d, &seq));
    /* relay_control at offset 12 + 449: 2 is neither off nor on */
    memcpy(t, s, sizeof t); t[12 + 449] = 2; reseal(t, 7, 454); assert(!cfg_decode(t, &d, &seq));
    /* input1 and input2 at offsets 12 + 450 and 12 + 451: 3 is no use, 2 (open) is */
    memcpy(t, s, sizeof t); t[12 + 450] = 3; reseal(t, 7, 454); assert(!cfg_decode(t, &d, &seq));
    memcpy(t, s, sizeof t); t[12 + 451] = 3; reseal(t, 7, 454); assert(!cfg_decode(t, &d, &seq));
    memcpy(t, s, sizeof t); t[12 + 450] = 2; reseal(t, 7, 454);
    assert(cfg_decode(t, &d, &seq) && d.input1 == CFG_INPUT_OPEN && d.input2 == CFG_INPUT_OPEN);
    /* poll at offset 12 + 452: 2 is neither off nor on, 1 is on */
    assert(s[12 + 452] == CFG_POLL_OFF);
    memcpy(t, s, sizeof t); t[12 + 452] = 2; reseal(t, 7, 454); assert(!cfg_decode(t, &d, &seq));
    memcpy(t, s, sizeof t); t[12 + 452] = 1; reseal(t, 7, 454);
    assert(cfg_decode(t, &d, &seq) && d.poll == CFG_POLL_ON);
    /* usb_power at offset 12 + 453: 2 is neither off nor on, 0 is off */
    assert(s[12 + 453] == CFG_USB_ON);
    memcpy(t, s, sizeof t); t[12 + 453] = 2; reseal(t, 7, 454); assert(!cfg_decode(t, &d, &seq));
    memcpy(t, s, sizeof t); t[12 + 453] = 0; reseal(t, 7, 454);
    assert(cfg_decode(t, &d, &seq) && d.usb_power == CFG_USB_OFF);
}

static void test_mqtt_set(void)
{
    cfg_t c; char e[160], h[80];
    cfg_defaults(&c);
    assert(cfg_set(&c, "mqtt_host", "broker.example", e, sizeof e) && !strcmp(c.mqtt_host, "broker.example"));
    assert(cfg_set(&c, "mqtt_host", "192.0.2.5", e, sizeof e) && !strcmp(c.mqtt_host, "192.0.2.5"));
    assert(cfg_set(&c, "mqtt_host", "mqtt-1.lan.example", e, sizeof e));
    memset(h, 'a', 64); h[64] = 0;
    assert(cfg_set(&c, "mqtt_host", h, e, sizeof e));
    h[64] = 'a'; h[65] = 0;
    assert(!cfg_set(&c, "mqtt_host", h, e, sizeof e));
    assert(!strcmp(e, "mqtt_host: at most 64 characters: letters, digits, dots and dashes (empty turns MQTT off)"));
    assert(!cfg_set(&c, "mqtt_host", "bad host", e, sizeof e) && !cfg_set(&c, "mqtt_host", "a,b", e, sizeof e));
    assert(!cfg_set(&c, "mqtt_host", "a_b", e, sizeof e) && strlen(c.mqtt_host) == 64);   /* unchanged */
    assert(cfg_set(&c, "mqtt_host", "", e, sizeof e) && c.mqtt_host[0] == 0);              /* MQTT off */

    assert(cfg_set(&c, "mqtt_port", "8883", e, sizeof e) && c.mqtt_port == 8883);
    assert(cfg_set(&c, "mqtt_port", "65535", e, sizeof e) && cfg_set(&c, "mqtt_port", "1", e, sizeof e));
    assert(!cfg_set(&c, "mqtt_port", "0", e, sizeof e) && !strcmp(e, "mqtt_port: 1 to 65535"));
    assert(!cfg_set(&c, "mqtt_port", "65536", e, sizeof e) && !cfg_set(&c, "mqtt_port", "x", e, sizeof e));
    assert(c.mqtt_port == 1);

    assert(cfg_set(&c, "mqtt_user", "plant user, 2", e, sizeof e) && !strcmp(c.mqtt_user, "plant user, 2"));
    memset(h, 'u', 65); h[65] = 0;
    assert(!cfg_set(&c, "mqtt_user", h, e, sizeof e) && !strcmp(e, "mqtt_user: at most 64 printable characters"));
    assert(!cfg_set(&c, "mqtt_user", "tab\there", e, sizeof e));
    assert(cfg_set(&c, "mqtt_user", "", e, sizeof e) && c.mqtt_user[0] == 0);

    assert(cfg_set(&c, "mqtt_pass", "p@ss, word!", e, sizeof e) && !strcmp(c.mqtt_pass, "p@ss, word!"));
    assert(!cfg_set(&c, "mqtt_pass", "\x7f", e, sizeof e) && !strcmp(e, "mqtt_pass: at most 64 printable characters"));
    assert(cfg_set(&c, "mqtt_pass", "", e, sizeof e) && c.mqtt_pass[0] == 0);

    static const char *const good[] = { "homeassistant", "ha/test", "a", "x-y_z/1", "abcdefghijklmnopqrstuvwxyz012345" };
    static const char *const bad[] = { "", "/ha", "ha/", "ha//x", "ha+x", "ha#", "ha x", "h\xc3\xa9",
                                       "abcdefghijklmnopqrstuvwxyz0123456" };
    for (size_t i = 0; i < sizeof good / sizeof *good; i++)
        assert(cfg_set(&c, "mqtt_prefix", good[i], e, sizeof e) && !strcmp(c.mqtt_prefix, good[i]));
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        assert(!cfg_set(&c, "mqtt_prefix", bad[i], e, sizeof e));
        assert(!strcmp(e, "mqtt_prefix: 1 to 32 characters: letters, digits, _ - and / (not first, last or twice in a row)"));
    }

    assert(cfg_set(&c, "poll_s", "1", e, sizeof e) && cfg_set(&c, "poll_s", "3600", e, sizeof e) && c.poll_s == 3600);
    assert(!cfg_set(&c, "poll_s", "0", e, sizeof e) && !strcmp(e, "poll_s: 1 to 3600"));
    assert(!cfg_set(&c, "poll_s", "3601", e, sizeof e) && c.poll_s == 3600);
    assert(cfg_set(&c, "poll_unit", "247", e, sizeof e) && c.poll_unit == 247);
    assert(cfg_set(&c, "poll_unit", "1", e, sizeof e) && c.poll_unit == 1);
    assert(!cfg_set(&c, "poll_unit", "0", e, sizeof e) && !strcmp(e, "poll_unit: 1 to 247"));
    assert(!cfg_set(&c, "poll_unit", "248", e, sizeof e) && !cfg_set(&c, "poll_unit", "257", e, sizeof e));
    assert(c.poll_unit == 1);                                  /* 257 didn't wrap to 1 and stick */
    assert(cfg_valid(&c));
}

static void test_line(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[80]; struct cap k;
    assert(c.line == CFG_LINE_RS485);
    assert(cfg_set(&c, "line", "rs232", e, sizeof e) && c.line == CFG_LINE_RS232);
    cfg_t before = c;
    assert(!cfg_set(&c, "line", "RS485", e, sizeof e) && !strcmp(e, "line: rs485 or rs232") && same(&c, &before));
    assert(!cfg_set(&c, "line", "", e, sizeof e) && !cfg_set(&c, "line", "rs422", e, sizeof e) && same(&c, &before));
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "line rs232\nrs485_baud 9600\n"));     /* just before the rs485_* settings */
    assert(cfg_set(&c, "line", "rs485", e, sizeof e) && c.line == CFG_LINE_RS485);
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "line rs485\n"));
    c.line = 2; assert(!cfg_valid(&c));
}

static void test_relay_control(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[80]; struct cap k;
    assert(c.relay_control == CFG_RELAY_OFF);
    assert(cfg_set(&c, "relay_control", "on", e, sizeof e) && c.relay_control == CFG_RELAY_ON);
    cfg_t before = c;
    assert(!cfg_set(&c, "relay_control", "ON", e, sizeof e) && !strcmp(e, "relay_control: off or on") && same(&c, &before));
    assert(!cfg_set(&c, "relay_control", "", e, sizeof e) && !cfg_set(&c, "relay_control", "1", e, sizeof e));
    assert(same(&c, &before));
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "rs485_turn_ms 0\nrelay_control on\n"));   /* right after the line settings */
    assert(cfg_set(&c, "relay_control", "off", e, sizeof e) && c.relay_control == CFG_RELAY_OFF);
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "relay_control off\n"));
    c.relay_control = 2; assert(!cfg_valid(&c));
}

static void test_inputs(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[80]; struct cap k;
    assert(c.input1 == CFG_INPUT_OFF && c.input2 == CFG_INPUT_OFF);
    assert(cfg_set(&c, "input1", "closed", e, sizeof e) && c.input1 == CFG_INPUT_CLOSED && c.input2 == CFG_INPUT_OFF);
    assert(cfg_set(&c, "input2", "open", e, sizeof e) && c.input2 == CFG_INPUT_OPEN && c.input1 == CFG_INPUT_CLOSED);
    cfg_t before = c;
    assert(!cfg_set(&c, "input1", "on", e, sizeof e) && !strcmp(e, "input1: off, closed or open") && same(&c, &before));
    assert(!cfg_set(&c, "input2", "", e, sizeof e) && !strcmp(e, "input2: off, closed or open") && same(&c, &before));
    assert(!cfg_set(&c, "input2", "CLOSED", e, sizeof e) && !cfg_set(&c, "input1", "2", e, sizeof e));
    assert(!cfg_set(&c, "input3", "closed", e, sizeof e) && !strcmp(e, "unknown setting"));
    assert(same(&c, &before));
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "relay_control off\ninput1 closed\ninput2 open\n"));   /* right after relay_control */
    assert(cfg_set(&c, "input1", "off", e, sizeof e) && c.input1 == CFG_INPUT_OFF && c.input2 == CFG_INPUT_OPEN);
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "input1 off\ninput2 open\n"));
    c.input1 = 3; assert(!cfg_valid(&c));
    c.input1 = CFG_INPUT_OFF; c.input2 = 3; assert(!cfg_valid(&c));
    c.input2 = CFG_INPUT_CLOSED; assert(cfg_valid(&c));
}

static void test_poll(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[64];
    assert(c.poll == CFG_POLL_ON);
    assert(cfg_set(&c, "poll", "off", e, sizeof e) && c.poll == CFG_POLL_OFF);
    assert(cfg_set(&c, "poll", "on", e, sizeof e) && c.poll == CFG_POLL_ON);
    cfg_t before = c;
    assert(!cfg_set(&c, "poll", "0", e, sizeof e) && !strcmp(e, "poll: on or off") && same(&c, &before));
    assert(!cfg_set(&c, "poll", "OFF", e, sizeof e) && !cfg_set(&c, "poll", "", e, sizeof e) && same(&c, &before));
    struct cap k; k.all[0] = 0;
    assert(cfg_set(&c, "poll", "off", e, sizeof e));
    cfg_show(&c, grab, &k);
    assert(strstr(k.all, "mqtt_prefix homeassistant\npoll off\npoll_s 5\n"));   /* after the prefix, before poll_s */
    c.poll = 2; assert(!cfg_valid(&c));
    c.poll = CFG_POLL_ON; assert(cfg_valid(&c));
}

static void test_usb_power(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[64]; struct cap k;
    assert(c.usb_power == CFG_USB_OFF);
    assert(cfg_set(&c, "usb_power", "on", e, sizeof e) && c.usb_power == CFG_USB_ON);
    cfg_t before = c;
    assert(!cfg_set(&c, "usb_power", "ON", e, sizeof e) && !strcmp(e, "usb_power: on or off") && same(&c, &before));
    assert(!cfg_set(&c, "usb_power", "", e, sizeof e) && !cfg_set(&c, "usb_power", "1", e, sizeof e) && same(&c, &before));
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "input2 off\nusb_power on\nmbtcp_port 502\n"));   /* right after input2 */
    assert(cfg_set(&c, "usb_power", "off", e, sizeof e) && c.usb_power == CFG_USB_OFF);
    k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "usb_power off\n"));
    c.usb_power = 2; assert(!cfg_valid(&c));
    c.usb_power = CFG_USB_ON; assert(cfg_valid(&c));
}

static void test_mqtt_show(void)
{
    cfg_t c = sample(); struct cap k; k.all[0] = 0;
    cfg_show(&c, grab, &k);
    assert(strstr(k.all, "mqtt_host broker.example\n") && strstr(k.all, "mqtt_port 1884\n"));
    assert(strstr(k.all, "mqtt_user plant user, 2\n") && strstr(k.all, "mqtt_pass set\n"));
    assert(strstr(k.all, "mqtt_prefix ha/test\n") && strstr(k.all, "poll_s 10\n") && strstr(k.all, "poll_unit 7\n"));
    assert(!strstr(k.all, "s3cret-mqtt"));
    cfg_defaults(&c); k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "mqtt_host none (MQTT off)\n") && strstr(k.all, "mqtt_pass not set\n"));
    assert(strstr(k.all, "mqtt_user none\n") && strstr(k.all, "mqtt_prefix homeassistant\n"));
}

/* Version 8 keeps version 7's hash bytes (offset 12 + 33 + 65 + 16 = 126) at zero, so older
 * firmware sees no web password; the key itself comes after usb_power. */
static void test_v8_key(void)
{
    cfg_t c = sample(), d; uint32_t seq;
    uint8_t s[CFG_SLOT_SIZE];
    cfg_encode(&c, 1, s);
    for (int i = 0; i < 32; i++) assert(s[126 + i] == 0);
    for (int i = 0; i < 32; i++) assert(s[12 + 454 + i] == 0xA0 + i);
    assert(cfg_decode(s, &d, &seq) && !memcmp(d.web_key, c.web_key, 32) && !memcmp(d.web_salt, c.web_salt, 16));
}

static void test_lines(void)
{
    static char out[1024];
    char err[160];
    cfg_t c; cfg_defaults(&c);
    size_t n = cfg_lines(&c, out, sizeof out);
    assert(n == strlen(out));
    assert(!strcmp(out, "writers=none\nline=rs485\nrs485_baud=9600\nrs485_format=8N1\nrs485_timeout_ms=1000\n"
                        "rs485_turn_ms=0\nmqtt_host=\nmqtt_port=1883\nmqtt_user=\nmqtt_prefix=homeassistant\n"
                        "poll=on\npoll_s=5\npoll_unit=1\nrelay_control=off\ninput1=off\ninput2=off\nusb_power=off\n"));
    assert(cfg_lines(&c, out, 20) == 0);                    /* too small: 0, never cut */

    /* the network names, in order */
    static const char *const want[] = {"writers", "line", "rs485_baud", "rs485_format", "rs485_timeout_ms",
        "rs485_turn_ms", "mqtt_host", "mqtt_port", "mqtt_user", "mqtt_prefix", "poll", "poll_s", "poll_unit",
        "relay_control", "input1", "input2", "usb_power"};
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) assert(!strcmp(CFG_NET_NAMES[i], want[i]));
    assert(CFG_NET_NAMES[sizeof want / sizeof want[0]] == NULL);

    /* a sample's lines, applied to the defaults, give the sample's network settings; applied to
     * the sample itself they change nothing */
    cfg_t s = sample(), d; cfg_defaults(&d);
    static char a[1024], b[1024];
    n = cfg_lines(&s, a, sizeof a);
    assert(n && cfg_apply_lines(&d, a, n, err, sizeof err));
    cfg_lines(&d, b, sizeof b);
    assert(!strcmp(a, b));
    cfg_t s2 = s;
    assert(cfg_apply_lines(&s2, a, n, err, sizeof err) && same(&s, &s2));

    /* blank lines, comments and CRLF are fine */
    const char *ok = "# a comment\r\n\r\npoll_s=30\r\nusb_power=on";
    cfg_defaults(&d);
    assert(cfg_apply_lines(&d, ok, strlen(ok), err, sizeof err) && d.poll_s == 30 && d.usb_power == CFG_USB_ON);

    /* all or nothing: a bad line anywhere changes nothing */
    static const char *const bad[] = {
        "poll_s=30\nrs485_baud=1234",                       /* a bad value */
        "poll_s=30\nwifi_ssid=x",                           /* USB only */
        "poll_s=30\nwifi_pass=x", "poll_s=30\nmodule_baud=115200", "poll_s=30\nhttp_port=81",
        "poll_s=30\nmbtcp_port=503", "poll_s=30\nmqtt_pass=x", "poll_s=30\nmqtt_pass_enc=00",
        "poll_s=30\nweb_key=00",
        "poll_s=30\npoll_s=31",                             /* given twice */
        "poll_s=30\nnonsense",                              /* not name=value */
        "poll_s=30\n=5",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        cfg_defaults(&d); cfg_t before = d;
        err[0] = 0;
        assert(!cfg_apply_lines(&d, bad[i], strlen(bad[i]), err, sizeof err));
        assert(same(&before, &d) && !strncmp(err, "line 2", 6));
    }
    /* a value longer than any setting's */
    static char lng[400];
    memset(lng, 'x', sizeof lng - 1);
    memcpy(lng, "mqtt_host=", 10);
    cfg_defaults(&d);
    assert(!cfg_apply_lines(&d, lng, strlen(lng), err, sizeof err) && !strncmp(err, "line 1", 6));
    /* the body need not end in a NUL: only len counts */
    const char *two = "poll_s=40\npoll_s=41";
    cfg_defaults(&d);
    assert(cfg_apply_lines(&d, two, 9, err, sizeof err) && d.poll_s == 40);
}

int main(void)
{
    test_defaults(); test_crc(); test_roundtrip(); test_flip(); test_pick(); test_save_slot();
    test_set(); test_no_stale_tail(); test_valid(); test_show();
    test_v1(); test_versions(); test_mqtt_set(); test_mqtt_show(); test_line(); test_relay_control(); test_inputs(); test_poll();
    test_usb_power();
    test_v8_key(); test_lines();
    puts("OK");
    return 0;
}
