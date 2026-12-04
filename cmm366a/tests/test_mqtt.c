/* tests/test_mqtt.c — the MQTT session against a fake connection: connect, CONNACK codes,
 * keepalive and its timeout, backoff, login refused, Home Assistant's `online`, clean shutdown. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mqtt.h"

static struct {
    bool open_ok; int opens, closes; char host[80]; uint16_t port;
    size_t room;                       /* bytes send takes per call */
    uint8_t out[16384]; size_t outn;   /* everything sent */
} F;
static bool f_open(void *ctx, const char *host, uint16_t port)
{
    (void)ctx;
    if (!F.open_ok) return false;
    F.opens++; snprintf(F.host, sizeof F.host, "%s", host); F.port = port;
    return true;
}
static size_t f_send(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    size_t k = n < F.room ? n : F.room;
    assert(F.outn + k <= sizeof F.out);
    memcpy(F.out + F.outn, d, k);
    F.outn += k;
    return k;
}
static void f_close(void *ctx) { (void)ctx; F.closes++; }
static const mqtt_io_t io = { f_open, f_send, f_close, NULL };

/* The packets sent so far, decoded. */
static struct { int n; uint8_t first[64]; size_t len[64]; uint8_t body[64][300]; } P;
static void pcb(void *ctx, uint8_t first, const uint8_t *b, size_t n)
{
    (void)ctx;
    assert(P.n < 64 && n <= 300);
    P.first[P.n] = first; P.len[P.n] = n; memcpy(P.body[P.n], b, n); P.n++;
}
static void parse_out(void)
{
    mqtt_rx_t r; mqtt_rx_init(&r); memset(&P, 0, sizeof P);
    assert(mqtt_rx_feed(&r, F.out, F.outn, pcb, NULL) && r.stage == 0);   /* whole packets only */
}
/* Packet i is a SUBSCRIBE (packet id id) to topic alone, at QoS 0. */
static bool is_sub(int i, int id, const char *topic)
{
    size_t tl = strlen(topic);
    return P.first[i] == 0x82 && P.len[i] == 2 + 2 + tl + 1 && P.body[i][0] == 0 && P.body[i][1] == id &&
           P.body[i][2] == 0 && P.body[i][3] == tl && !memcmp(P.body[i] + 4, topic, tl) && P.body[i][4 + tl] == 0;
}
/* Packet i is a PUBLISH of topic/payload with this retain flag. */
static bool is_pub(int i, const char *topic, const char *payload, bool retain)
{
    size_t tl = strlen(topic), pl = strlen(payload);
    return (P.first[i] >> 4) == MQTT_PUBLISH && (P.first[i] & 1) == retain && P.len[i] == 2 + tl + pl &&
           P.body[i][0] == tl >> 8 && P.body[i][1] == (tl & 0xFF) && !memcmp(P.body[i] + 2, topic, tl) &&
           !memcmp(P.body[i] + 2 + tl, payload, pl);
}

#define WILL "cmm366a/cmm366a_abcdef/status"
#define SUB  "homeassistant/status"
#define CMD  "cmm366a/cmm366a_abcdef/relay/set"
#define USB  "cmm366a/cmm366a_abcdef/usb/set"
static const char *const NONE[MQTT_CMDS] = {"", ""};
static const char *cmds[MQTT_CMDS] = {"", ""};   /* fresh()'s command topics */
static mqtt_t m;
static uint32_t now = 0xFFFF0000u;

static void run(uint32_t ms, bool link) { for (uint32_t i = 0; i < ms; i++) mqtt_poll(&m, ++now, link); }
static void feed(const void *d, size_t n) { mqtt_rx(&m, d, n, now); }
static void connack(uint8_t code) { uint8_t c[4] = {0x20, 0x02, 0x00, code}; feed(c, 4); }

/* A PUBLISH from the broker, QoS 0, retain as given. */
static void pub(const char *topic, const char *payload, bool retain)
{
    uint8_t b[300];
    size_t tl = strlen(topic), pl = strlen(payload), k = 0;
    assert(2 + tl + pl < 128);
    b[k++] = (uint8_t)(0x30 | (retain ? 1 : 0)); b[k++] = (uint8_t)(2 + tl + pl);
    b[k++] = 0; b[k++] = (uint8_t)tl;
    memcpy(b + k, topic, tl); k += tl;
    memcpy(b + k, payload, pl); k += pl;
    feed(b, k);
}

static void fresh(void)
{
    memset(&F, 0, sizeof F);
    F.open_ok = true; F.room = 100000;
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, cmds, now);
}
/* Fresh, connected, and what the connect sent forgotten. */
static void connected(void)
{
    fresh();
    run(1, true); mqtt_opened(&m, now); run(1, true);
    connack(0); run(1, true);
    assert(m.state == MQTT_UP);
    F.outn = 0;
}

static void test_connect(void)
{
    fresh();
    assert(m.state == MQTT_WAIT);
    run(100, false);
    assert(F.opens == 0);                                    /* no link: no try */
    run(1, true);
    assert(F.opens == 1 && !strcmp(F.host, "broker.example") && F.port == 1883 && m.state == MQTT_OPENING);
    mqtt_opened(&m, now);
    assert(m.state == MQTT_CONNECTING);
    F.room = 10;                                             /* net takes it in small pieces */
    run(20, true);
    uint8_t want[200];
    size_t wn = mqtt_connect(want, sizeof want, "cmm366a_abcdef", 60, WILL, "offline", "u", "pw-123");
    assert(F.outn == wn && !memcmp(F.out, want, wn));
    assert(m.tx_n == 0);
    for (size_t i = 0; i < wn; i++) assert(m.tx[i] == 0);   /* the password is gone from tx */
    F.outn = 0; F.room = 100000;
    connack(0);
    assert(m.state == MQTT_UP && mqtt_take_connected(&m) && !mqtt_take_connected(&m));
    run(1, true);
    parse_out();
    assert(P.n == 2 && is_pub(0, WILL, "online", true));
    assert(P.first[1] == 0x82 && P.len[1] == 2 + 2 + strlen(SUB) + 1 && !memcmp(P.body[1] + 4, SUB, strlen(SUB)));
    mqtt_status_t s; mqtt_status(&m, now, &s);
    assert(s.state == MQTT_UP && s.connects == 1 && s.why == MQTT_WHY_NONE);
    assert(!strcmp(mqtt_state_text(s.state), "connected"));
}

static void test_publish(void)
{
    connected();
    assert(mqtt_ready(&m));
    size_t cap;
    uint8_t *p = mqtt_payload_begin(&m, "cmm366a/cmm366a_abcdef/state", &cap);
    assert(p && cap >= 3010);
    memcpy(p, "{\"a\":1}", 7);
    assert(mqtt_payload_end(&m, "cmm366a/cmm366a_abcdef/state", 7, true));
    assert(!mqtt_ready(&m) && !mqtt_publish(&m, "x", "y", 1, false));   /* one at a time */
    F.room = 3;
    run(20, true);                                         /* 39 bytes, 3 a pass */
    parse_out();
    assert(P.n == 1 && is_pub(0, "cmm366a/cmm366a_abcdef/state", "{\"a\":1}", true));
    assert(mqtt_ready(&m) && m.published == 1);
    /* a 3010-byte message goes whole, in pieces */
    static char big[3010];
    memset(big, 'x', sizeof big);
    F.outn = 0; F.room = 1024;
    assert(mqtt_publish(&m, "t", big, sizeof big, false));
    run(5, true);
    assert(F.outn == 1 + 2 + 2 + 1 + 3010 && F.out[0] == 0x30);
    assert(!mqtt_publish(&m, "t", big, MQTT_TX_MAX, false));            /* too large: refused */
}

static void test_keepalive(void)
{
    connected();
    run(MQTT_PING_MS - 2, true);
    assert(F.outn == 0);
    run(1, true);
    parse_out(); assert(P.n == 1 && P.first[0] == 0xC0);                /* PINGREQ at 30 s */
    feed("\xD0\x00", 2);                                                /* PINGRESP */
    F.outn = 0;
    run(MQTT_PING_MS, true);
    parse_out(); assert(P.n == 1 && P.first[0] == 0xC0);                /* the next at 60 s */
    /* no PINGRESP within 30 s: closed, and a retry 5 s later */
    run(MQTT_ANSWER_MS - 1, true);
    assert(m.state == MQTT_UP);
    run(1, true);
    assert(m.state == MQTT_WAIT && m.why == MQTT_WHY_TIMEOUT && F.closes == 1);
    int opens = F.opens;
    run(MQTT_BACKOFF_MS - 1, true); assert(F.opens == opens);
    run(1, true); assert(F.opens == opens + 1);
}

static void test_backoff(void)
{
    fresh();
    uint32_t waits[] = {5000, 10000, 20000, 40000, 80000, 160000, 300000, 300000};
    for (size_t i = 0; i < sizeof waits / sizeof *waits; i++) {
        int opens = F.opens;
        run(1, true);
        if (i == 0) assert(F.opens == opens + 1);
        else {
            run(waits[i - 1] - 2, true); assert(F.opens == opens);
            run(1, true); assert(F.opens == opens + 1);
        }
        mqtt_closed(&m, MQTT_WHY_CONNECT, now);
        mqtt_status_t s; mqtt_status(&m, now, &s);
        assert(s.state == MQTT_WAIT && s.why == MQTT_WHY_CONNECT && s.retry_ms == waits[i]);
        assert(!strcmp(mqtt_why_text(s.why), "could not connect"));
    }
    /* a good CONNACK: back to 5 s */
    run(300000, true); mqtt_opened(&m, now); run(1, true); connack(0); run(1, true);
    mqtt_closed(&m, MQTT_WHY_CLOSED, now);
    mqtt_status_t s; mqtt_status(&m, now, &s);
    assert(s.retry_ms == 5000 && s.why == MQTT_WHY_CLOSED);
    /* net coming up ends the wait at once */
    run(1000, false);
    int opens = F.opens;
    run(1, true);
    assert(F.opens == opens + 1);
    /* open refused (net busy): tried again next pass */
    mqtt_closed(&m, MQTT_WHY_CLOSED, now);
    F.open_ok = false; run(5000, true); assert(m.state == MQTT_WAIT);
    F.open_ok = true; run(1, true); assert(m.state == MQTT_OPENING);
    /* no CONNACK within 10 s; no open within 30 s */
    mqtt_opened(&m, now);
    run(MQTT_CONNACK_MS, true); assert(m.state == MQTT_WAIT && m.why == MQTT_WHY_TIMEOUT);
    run(10000, true); assert(m.state == MQTT_OPENING);
    run(MQTT_OPEN_MS, true); assert(m.state == MQTT_WAIT && m.why == MQTT_WHY_TIMEOUT);
}

static void test_refused(void)
{
    fresh();
    run(1, true); mqtt_opened(&m, now); run(1, true);
    connack(5);
    assert(m.state == MQTT_WAIT && m.why == MQTT_WHY_LOGIN && m.connack == 5 && F.closes == 1);
    mqtt_status_t s; mqtt_status(&m, now, &s);
    assert(s.retry_ms == MQTT_LOGIN_WAIT_MS && !strcmp(mqtt_why_text(s.why), "login refused"));
    run(MQTT_LOGIN_WAIT_MS, true);
    mqtt_opened(&m, now); run(1, true);
    connack(4); assert(m.why == MQTT_WHY_LOGIN);
    run(MQTT_LOGIN_WAIT_MS, true); mqtt_opened(&m, now); run(1, true);
    connack(2); assert(m.why == MQTT_WHY_REFUSED);
    mqtt_status(&m, now, &s); assert(s.retry_ms == MQTT_BACKOFF_MS);
    /* bad data: a 5-byte length, or a CONNACK while connected */
    connected();
    feed("\x30\xFF\xFF\xFF\xFF\x01", 6);
    assert(m.state == MQTT_WAIT && m.why == MQTT_WHY_PROTOCOL);
    connected();
    connack(0);
    assert(m.state == MQTT_WAIT && m.why == MQTT_WHY_PROTOCOL);
}

static void test_ha_online(void)
{
    connected();
    static const uint8_t on[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    static const uint8_t off[] = "\x30\x1D\x00\x14" "homeassistant/status" "offline";
    static const uint8_t other[] = "\x30\x15\x00\x0D" "other/status1" "online";
    feed(off, sizeof off - 1); assert(!mqtt_take_ha_online(&m));
    feed(other, sizeof other - 1); assert(!mqtt_take_ha_online(&m));
    feed("\x90\x03\x00\x01\x00", 5);                                    /* SUBACK: read past */
    for (size_t i = 0; i < sizeof on - 1; i++) feed(on + i, 1);
    assert(mqtt_take_ha_online(&m) && !mqtt_take_ha_online(&m));
    assert(m.state == MQTT_UP);
}

static void test_leave(void)
{
    connected();
    /* new settings while connected: offline (old topic) and DISCONNECT, then a fresh connect */
    mqtt_configure(&m, "broker2.example", 1884, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, NONE, now);
    assert(m.state == MQTT_LEAVING);
    run(1, true);
    parse_out();
    assert(P.n == 2 && is_pub(0, WILL, "offline", true) && P.first[1] == 0xE0);
    assert(F.closes == 1 && m.state == MQTT_WAIT);
    run(MQTT_REOPEN_MS - 1, true);                                     /* its CLOSED may still come */
    assert(F.opens == 1);
    run(1, true);
    assert(F.opens == 2 && !strcmp(F.host, "broker2.example") && F.port == 1884);
    /* the same settings again: nothing happens */
    mqtt_configure(&m, "broker2.example", 1884, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, NONE, now);
    assert(m.state == MQTT_OPENING && F.closes == 1);
    /* changed while opening: closed, then tried again */
    mqtt_configure(&m, "broker3.example", 1884, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, NONE, now);
    assert(F.closes == 2 && m.state == MQTT_WAIT);
    run(MQTT_REOPEN_MS - 1, true); assert(F.opens == 2);              /* our own close: a pause first */
    run(1, true); assert(F.opens == 3 && !strcmp(F.host, "broker3.example"));
    /* changed while connecting: closed, a pause, then tried again */
    mqtt_opened(&m, now);
    assert(m.state == MQTT_CONNECTING);
    mqtt_configure(&m, "broker4.example", 1884, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, NONE, now);
    assert(F.closes == 3 && m.state == MQTT_WAIT);
    run(MQTT_REOPEN_MS - 1, true); assert(F.opens == 3);
    run(1, true); assert(F.opens == 4 && !strcmp(F.host, "broker4.example"));
    /* changed while waiting: nothing was closed, so it opens at once */
    fresh();
    mqtt_poll(&m, ++now, false);
    mqtt_configure(&m, "broker5.example", 1884, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, NONE, now);
    assert(m.state == MQTT_WAIT && F.closes == 0);
    run(1, true); assert(F.opens == 1 && !strcmp(F.host, "broker5.example"));
    /* turned off while connected: the goodbye, then off */
    connected();
    mqtt_configure(&m, "", 1883, "", "", "cmm366a_abcdef", WILL, SUB, NONE, now);
    F.room = 0;                                                        /* net takes nothing ... */
    run(MQTT_BYE_MS - 1, true); assert(m.state == MQTT_LEAVING);
    run(1, true);                                                      /* ... the goodbye gives up */
    assert(m.state == MQTT_OFF && F.closes == 1);
    run(600000, true);
    assert(F.opens == 1 && m.state == MQTT_OFF);
    for (size_t i = 0; i < sizeof m.pass; i++) assert(m.pass[i] == 0);
    /* the connection dropping while leaving: done at once */
    connected();
    mqtt_configure(&m, "", 1883, "", "", "cmm366a_abcdef", WILL, SUB, NONE, now);
    mqtt_closed(&m, MQTT_WHY_CLOSED, now);
    assert(m.state == MQTT_OFF);
    /* the connection dropping while leaving, to new settings: a pause before the reopen too */
    connected();
    mqtt_configure(&m, "broker2.example", 1884, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, NONE, now);
    mqtt_closed(&m, MQTT_WHY_CLOSED, now);
    assert(m.state == MQTT_WAIT);
    run(MQTT_REOPEN_MS - 1, true); assert(F.opens == 1);
    run(1, true); assert(F.opens == 2);
}

static void test_command(void)
{
    uint8_t c[MQTT_CMD_MAX]; size_t n = 99; bool ret = true;
    /* without command topics: one subscription; a PUBLISH on either topic is read past */
    connected();
    pub(CMD, "ON", false); pub(USB, "ON", false);
    assert(!mqtt_take_command(&m, 0, c, &n, &ret) && !mqtt_take_command(&m, 1, c, &n, &ret));
    /* with both: a SUBSCRIBE for each after Home Assistant's, packet ids 2 (the relay's) and 3
       (the USB power's), QoS 0 */
    cmds[0] = CMD; cmds[1] = USB;
    fresh(); run(1, true); mqtt_opened(&m, now); run(1, true); F.outn = 0;
    connack(0); run(1, true); parse_out();
    assert(P.n == 4 && is_pub(0, WILL, "online", true) && is_sub(1, 1, SUB) && is_sub(2, 2, CMD) && is_sub(3, 3, USB));
    /* a live command on each: taken from its own topic, once, with its payload and retain flag */
    pub(CMD, "ON", false);
    assert(!mqtt_take_command(&m, 1, c, &n, &ret));
    assert(mqtt_take_command(&m, 0, c, &n, &ret) && n == 2 && !memcmp(c, "ON", 2) && !ret);
    assert(!mqtt_take_command(&m, 0, c, &n, &ret));
    /* a stored one (the broker sets RETAIN on what it held): the flag says so */
    pub(USB, "OFF", true);
    assert(!mqtt_take_command(&m, 0, c, &n, &ret));
    assert(mqtt_take_command(&m, 1, c, &n, &ret) && n == 3 && !memcmp(c, "OFF", 3) && ret);
    assert(!mqtt_take_command(&m, 1, c, &n, &ret));
    /* both arriving before either is taken: neither replaces the other */
    pub(USB, "ON", false); pub(CMD, "OFF", false);
    assert(mqtt_take_command(&m, 0, c, &n, &ret) && n == 3 && !memcmp(c, "OFF", 3) && !ret);
    assert(mqtt_take_command(&m, 1, c, &n, &ret) && n == 2 && !memcmp(c, "ON", 2) && !ret);
    /* two on one topic before main takes them: the newer wins */
    pub(CMD, "ON", false); pub(CMD, "OFF", false);
    assert(mqtt_take_command(&m, 0, c, &n, &ret) && n == 3 && !memcmp(c, "OFF", 3) && !ret);
    assert(!mqtt_take_command(&m, 0, c, &n, &ret) && !mqtt_take_command(&m, 1, c, &n, &ret));
    /* longer than MQTT_CMD_MAX, another topic, a longer topic: read past */
    pub(CMD, "123456789", false); pub(USB, "123456789", false);
    pub("cmm366a/other/relay/set", "ON", false); pub(USB "x", "ON", false);
    assert(!mqtt_take_command(&m, 0, c, &n, &ret) && !mqtt_take_command(&m, 1, c, &n, &ret));
    /* MQTT_CMD_MAX bytes fit; an empty payload is a command too (onoff_parse ignores it) */
    pub(USB, "12345678", false);
    assert(mqtt_take_command(&m, 1, c, &n, &ret) && n == 8 && !memcmp(c, "12345678", 8));
    pub(CMD, "", false);
    assert(mqtt_take_command(&m, 0, c, &n, &ret) && n == 0);
    /* no such topic: nothing */
    assert(!mqtt_take_command(&m, -1, c, &n, &ret) && !mqtt_take_command(&m, MQTT_CMDS, c, &n, &ret));
    /* Home Assistant's online still works alongside */
    pub(SUB, "online", false);
    assert(mqtt_take_ha_online(&m) && !mqtt_take_command(&m, 0, c, &n, &ret) && !mqtt_take_command(&m, 1, c, &n, &ret));
    assert(m.state == MQTT_UP);
    /* each command topic is a setting: a change of the relay's says offline and leaves, to reconnect */
    static const char *const usb_only[MQTT_CMDS] = {"", USB};
    F.outn = 0;
    mqtt_configure(&m, "broker.example", 1883, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, usb_only, now);
    run(1, true); parse_out();
    assert(P.n == 2 && is_pub(0, WILL, "offline", true) && P.first[1] == 0xE0);
    /* ... and the next connect subscribes to the USB power's alone, still packet id 3 */
    run(MQTT_REOPEN_MS, true); mqtt_opened(&m, now); run(1, true); F.outn = 0;
    connack(0); run(1, true); parse_out();
    assert(P.n == 3 && is_sub(1, 1, SUB) && is_sub(2, 3, USB));
    pub(CMD, "ON", false);                                   /* the relay's: no longer read */
    assert(!mqtt_take_command(&m, 0, c, &n, &ret));
    /* a change of the USB power's: the same */
    F.outn = 0;
    mqtt_configure(&m, "broker.example", 1883, "u", "pw-123", "cmm366a_abcdef", WILL, SUB, NONE, now);
    run(1, true); parse_out();
    assert(P.n == 2 && is_pub(0, WILL, "offline", true) && P.first[1] == 0xE0);
    cmds[0] = cmds[1] = "";
}

int main(void)
{
    test_connect(); test_publish(); test_keepalive(); test_backoff(); test_refused(); test_ha_online(); test_command(); test_leave();
    puts("OK");
    return 0;
}
