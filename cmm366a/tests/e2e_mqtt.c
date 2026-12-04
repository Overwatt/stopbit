/* tests/e2e_mqtt.c — the CMM's MQTT side (mqtt, ha, poll, hsc941: the firmware's own files) on
 * the Mac, over a real TCP socket, against tools/mqtt_broker.py; a fake controller answers poll's
 * two reads (and the run fails if poll ever asks for anything else). Not in host.sh: it needs the
 * broker running. Task 11 shows how to run it:
 *   e2e_mqtt PORT SECS [USER PASSWORD] [relay]
 * It connects, runs SECS seconds (polling every 2 s), then turns MQTT off (the goodbye) and
 * waits for it to finish. Exit 0 if it ended cleanly.
 * With relay: relay_control on (it subscribes to the relay's command topic and prints each
 * command). It always subscribes to the USB power's command topic and prints each command. */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "ha.h"
#include "mqtt.h"
#include "poll.h"
#include "relay.h"
#include "inputs.h"
#include "cmm.h"
#include "onoff.h"

static int fd = -1;
static bool opened;
static mqtt_t m;
static poll_t p;
static ha_t h;
static relay_t rl;
static inputs_t inp;                  /* both off */
static cmm_state_t cs;               /* the CMM's own: a few made-up values */

static uint32_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static bool io_open(void *ctx, const char *host, uint16_t port)
{
    (void)ctx;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
    if (inet_pton(AF_INET, host, &a.sin_addr) != 1) return false;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
        if (fd >= 0) close(fd);
        fd = -1;
        return true;                                   /* tried: the failure comes as an event */
    }
    opened = true;
    return true;
}
static size_t io_send(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    if (fd < 0) return 0;
    ssize_t k = send(fd, d, n > 700 ? 700 : n, MSG_DONTWAIT);   /* in pieces, as net takes them */
    return k > 0 ? (size_t)k : 0;
}
static void io_close(void *ctx) { (void)ctx; if (fd >= 0) close(fd); fd = -1; opened = false; }

/* The fake controller: one request at a time, answered on the next pass. */
static const uint8_t READ_COILS[] = {0x01, 0x00, 0x00, 0x00, 0x58}, READ_REGS[] = {0x03, 0x00, 0x07, 0x00, 0x3B};
static uint32_t want_tag; static int want_fc; static bool want;
static bool fake_send(void *ctx, uint8_t unit, const uint8_t *pdu, uint16_t len, uint32_t tag)
{
    (void)ctx;
    bool coils = len == sizeof READ_COILS && !memcmp(pdu, READ_COILS, len);
    bool regs = len == sizeof READ_REGS && !memcmp(pdu, READ_REGS, len);
    if (unit != 1 || (!coils && !regs)) { fprintf(stderr, "poll asked for something else\n"); exit(2); }
    want = true; want_tag = tag; want_fc = pdu[0];
    return true;
}
static void fake_answer(uint32_t seq)
{
    if (!want) return;
    want = false;
    uint8_t r[2 + 118];
    if (want_fc == 1) {
        r[0] = 0x01; r[1] = 11;
        memset(r + 2, 0, 11);
        r[2] = seq & 1 ? 0x01 : 0x00;                  /* the common alarm, now and then */
        poll_reply(&p, want_tag, 0, r, 13, ms());
        return;
    }
    r[0] = 0x03; r[1] = 118;
    memset(r + 2, 0, 118);
    for (int i = 0; i < 59; i++) { r[2 + 2 * i] = 0x7F; r[3 + 2 * i] = 0xFF; }   /* "no data" */
    uint16_t v[] = {230 + seq % 3, 231, 229, 400, 401, 399, 5000};                /* 0x0007.. */
    for (int i = 0; i < 7; i++) { r[2 + 2 * i] = (uint8_t)(v[i] >> 8); r[3 + 2 * i] = (uint8_t)v[i]; }
    poll_reply(&p, want_tag, 0, r, 120, ms());
}

int main(int argc, char **argv)
{
    bool relay = argc > 3 && !strcmp(argv[argc - 1], "relay");
    if (relay) argc--;
    if (argc != 3 && argc != 5) { fprintf(stderr, "usage: e2e_mqtt PORT SECS [USER PASSWORD] [relay]\n"); return 1; }
    uint16_t port = (uint16_t)atoi(argv[1]);
    uint32_t secs = (uint32_t)atoi(argv[2]);
    const char *user = argc == 5 ? argv[3] : "", *pass = argc == 5 ? argv[4] : "";
    static const uint8_t uid[12] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC};
    char node[HA_NODE_MAX], will[MQTT_TOPIC_MAX];
    ha_node_id(uid, node);
    ha_init(&h, node, "homeassistant");
    ha_topic(&h, "status", will, sizeof will);
    char relay_cmd[MQTT_TOPIC_MAX] = "", usb_cmd[MQTT_TOPIC_MAX];
    if (relay) { relay_control(&rl, true); ha_topic(&h, "relay/set", relay_cmd, sizeof relay_cmd); }
    ha_topic(&h, "usb/set", usb_cmd, sizeof usb_cmd);
    const char *const cmd[MQTT_CMDS] = {relay_cmd, usb_cmd}, *const none[MQTT_CMDS] = {"", ""};
    static const mqtt_io_t io = {io_open, io_send, io_close, NULL};
    mqtt_init(&m, &io);
    poll_init(&p, fake_send, NULL);
    poll_configure(&p, true, 1, 2);
    mqtt_configure(&m, "127.0.0.1", port, user, pass, node, will, "homeassistant/status", cmd, ms());
    cs.rssi = -60; cs.restart = "power-on"; cs.poll = CFG_POLL_ON; cs.poll_s = 2; cs.poll_unit = 1; cs.rs485_baud = 9600;
    printf("node %s\n", node);
    uint32_t t0 = ms(), seq = 0;
    bool leaving = false;
    int last_state = -1;
    for (;;) {
        uint32_t now = ms();
        if (opened && m.state == MQTT_OPENING) mqtt_opened(&m, now);
        if (fd >= 0) {
            uint8_t b[512];
            ssize_t k = recv(fd, b, sizeof b, MSG_DONTWAIT);
            if (k > 0) mqtt_rx(&m, b, (size_t)k, now);
            else if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                close(fd); fd = -1; opened = false;
                mqtt_closed(&m, MQTT_WHY_CLOSED, now);
            }
        } else if (m.state == MQTT_OPENING) {
            mqtt_closed(&m, MQTT_WHY_CONNECT, now);
        }
        fake_answer(seq++);
        poll_tick(&p, now);
        uint8_t c[MQTT_CMD_MAX];
        size_t cn;
        bool cr;
        if (mqtt_take_command(&m, 0, c, &cn, &cr)) {
            int r = relay_command(&rl, c, cn, cr);
            printf("%6.1f s: relay command %.*s%s: %s; relay %s\n", (now - t0) / 1000.0, (int)cn, (const char *)c,
                   cr ? " (retained)" : "", relay_result_text(r), rl.on ? "on" : "off");
            fflush(stdout);
        }
        if (mqtt_take_command(&m, 1, c, &cn, &cr)) {
            bool on, ok = onoff_parse(c, cn, cr, &on);
            if (ok) cs.usb_power = on;
            printf("%6.1f s: USB power command %.*s%s: %s; USB power %s\n", (now - t0) / 1000.0, (int)cn,
                   (const char *)c, cr ? " (retained)" : "", ok ? "done" : "ignored", cs.usb_power ? "on" : "off");
            fflush(stdout);
        }
        cs.uptime_s = (now - t0) / 1000;
        ha_tick(&h, &m, &p, &rl, &inp, &cs, now);
        mqtt_poll(&m, now, true);
        if (m.state != last_state) {
            mqtt_status_t s;
            mqtt_status(&m, now, &s);
            printf("%6.1f s: %s%s%s\n", (now - t0) / 1000.0, mqtt_state_text(m.state), s.why ? ": " : "", mqtt_why_text(s.why));
            fflush(stdout);
            last_state = m.state;
        }
        if (!leaving && now - t0 >= secs * 1000) {
            leaving = true;
            mqtt_configure(&m, "", 1883, "", "", node, will, "homeassistant/status", none, now);   /* mqtt off */
            poll_configure(&p, false, 1, 2);
        }
        if (leaving && m.state == MQTT_OFF) break;
        usleep(1000);
    }
    printf("published %lu, connects %lu, good polls %lu, relay switches %lu\n", (unsigned long)m.published,
           (unsigned long)m.connects, (unsigned long)p.seq, (unsigned long)rl.switches);
    return 0;
}
