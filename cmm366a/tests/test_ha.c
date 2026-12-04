/* tests/test_ha.c — Home Assistant discovery and state: the node id, topics, every config, and
 * what goes out when (through a real mqtt session on a fake connection). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ha.h"
#include "json_check.h"
#include "version.h"

static const uint8_t UID[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};

static void test_node(void)
{
    char n[HA_NODE_MAX];
    ha_node_id(UID, n);
    assert(!strcmp(n, "cmm366a_509959"));                    /* FNV-1a 0x4a509959 */
    uint8_t u[12]; memcpy(u, UID, 12); u[11] ^= 1;
    char m[HA_NODE_MAX]; ha_node_id(u, m);
    assert(strlen(m) == 14 && strcmp(n, m));
}

static void test_topics(void)
{
    ha_t h; char t[MQTT_TOPIC_MAX];
    ha_init(&h, "cmm366a_509959", "homeassistant");
    assert(ha_topic(&h, "state", t, sizeof t) && !strcmp(t, "cmm366a/cmm366a_509959/state"));
    assert(ha_topic(&h, "state", t, 10) == 0);
    assert(ha_config_topic(&h, 0, t, sizeof t) && !strcmp(t, "homeassistant/sensor/cmm366a_509959/gen_voltage_a/config"));
    int coil = -1;
    for (int i = 0; i < HSC_COUNT && coil < 0; i++) if (hsc_entities[i].type == HSC_COIL) coil = i;
    assert(ha_config_topic(&h, coil, t, sizeof t) && !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/common_alarm/config"));
    assert(ha_config_topic(&h, HSC_COUNT, t, sizeof t) && !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/controller_link/config"));
    assert(ha_config_topic(&h, HA_RELAY, t, sizeof t) && !strcmp(t, "homeassistant/switch/cmm366a_509959/relay/config"));
    assert(ha_config_topic(&h, HA_INPUT1, t, sizeof t) && !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/input1/config"));
    assert(ha_config_topic(&h, HA_INPUT2, t, sizeof t) && !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/input2/config"));
    assert(ha_config_topic(&h, HA_USB, t, sizeof t) && !strcmp(t, "homeassistant/switch/cmm366a_509959/usb/config"));
    assert(ha_config_topic(&h, HA_CMM, t, sizeof t) && !strcmp(t, "homeassistant/sensor/cmm366a_509959/cmm_rssi/config"));
    assert(ha_config_topic(&h, HA_ENTITIES - 1, t, sizeof t) &&
           !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/cmm_unsaved/config"));
    assert(ha_config_topic(&h, HA_ENTITIES, t, sizeof t) == 0);
    ha_init(&h, "cmm366a_509959", "abcdefghijklmnopqrstuvwxyz012345");   /* the longest prefix */
    for (int i = 0; i < HA_ENTITIES; i++) assert(ha_config_topic(&h, i, t, sizeof t));
    ha_init(&h, "cmm366a_509959", "ha/test");
    assert(ha_config_topic(&h, 0, t, sizeof t) && !strcmp(t, "ha/test/sensor/cmm366a_509959/gen_voltage_a/config"));
}

/* The end of entity i's unique id. */
static const char *uniq_key(int i, char *buf, size_t n)
{
    if (i < HSC_COUNT) return hsc_entities[i].key;
    if (i == HA_LINK) return "controller_link";
    if (i == HA_RELAY) return "relay";
    if (i == HA_INPUT1) return "input1";
    if (i == HA_INPUT2) return "input2";
    if (i == HA_USB) return "usb";
    snprintf(buf, n, "cmm_%s", cmm_entities[i - HA_CMM].key);
    return buf;
}

static void test_configs(void)
{
    ha_t h; static char c[HA_ENTITIES][HA_CONFIG_MAX];
    ha_init(&h, "cmm366a_509959", "homeassistant");
    size_t longest = 0;
    for (int i = 0; i < HA_ENTITIES; i++) {
        size_t n = ha_config(&h, i, c[i], HA_CONFIG_MAX);
        assert(n > 0 && n < HA_CONFIG_MAX && n == strlen(c[i]) && json_ok(c[i], n));
        if (n > longest) longest = n;
        char u[80];
        char kb[40]; snprintf(u, sizeof u, "\"uniq_id\":\"cmm366a_509959_%s\"", uniq_key(i, kb, sizeof kb));
        assert(strstr(c[i], u));
        for (int k = 0; k < i; k++) {                       /* unique ids all different */
            const char *a = strstr(c[i], "\"uniq_id\":"), *b = strstr(c[k], "\"uniq_id\":");
            assert(strncmp(a, b, strcspn(a, ",")) || strcspn(a, ",") != strcspn(b, ","));
        }
        if (i >= HA_CMM) {                                  /* the CMM366A's: diagnostic, on its own device */
            const cmm_entity_t *e = &cmm_entities[i - HA_CMM];
            assert(strstr(c[i], "\"ent_cat\":\"diagnostic\",\"exp_aft\":180,\"avty_t\":\"~/status\","));
            assert(strstr(c[i], "\"dev\":{\"ids\":[\"cmm366a_509959_cmm\"],\"name\":\"CMM366A\""));
            assert(!strstr(c[i], "\"en\":false") && !strstr(c[i], "Generator") && !strstr(c[i], "~/controller"));
            assert(!!strstr(c[i], "\"pl_on\":\"ON\",\"pl_off\":\"OFF\"") == (e->kind == CMM_BOOL));
        }
        if (i >= HSC_COUNT) continue;
        const hsc_entity_t *e = &hsc_entities[i];
        assert(!!strstr(c[i], "\"en\":false") == !(e->flags & HSC_CORE));
        assert(!!strstr(c[i], "\"ent_cat\":\"diagnostic\"") == !!(e->flags & HSC_DIAG));
        assert(!!strstr(c[i], "\"pl_on\":\"ON\",\"pl_off\":\"OFF\"") == (e->type == HSC_COIL));
        assert(strstr(c[i], "\"avty\":[{\"t\":\"~/status\"},{\"t\":\"~/controller\"}],\"avty_mode\":\"all\""));
    }
    printf("longest config %zu bytes; ", longest);
    assert(!strcmp(c[0],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"Voltage phase A\",\"uniq_id\":\"cmm366a_509959_gen_voltage_a\","
        "\"stat_t\":\"~/state\",\"val_tpl\":\"{{value_json.gen_voltage_a}}\",\"unit_of_meas\":\"V\",\"dev_cla\":\"voltage\","
        "\"stat_cla\":\"measurement\",\"avty\":[{\"t\":\"~/status\"},{\"t\":\"~/controller\"}],\"avty_mode\":\"all\","
        "\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
    assert(!strcmp(c[HSC_COUNT],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"Controller link\",\"uniq_id\":\"cmm366a_509959_controller_link\","
        "\"stat_t\":\"~/controller\",\"pl_on\":\"online\",\"pl_off\":\"offline\",\"dev_cla\":\"connectivity\","
        "\"avty_t\":\"~/status\",\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
    assert(!strcmp(c[HA_RELAY],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"CMM relay\",\"uniq_id\":\"cmm366a_509959_relay\","
        "\"cmd_t\":\"~/relay/set\",\"stat_t\":\"~/relay\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"avty_t\":\"~/status\","
        "\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
    assert(!strcmp(c[HA_INPUT1],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"CMM input 1\",\"uniq_id\":\"cmm366a_509959_input1\","
        "\"stat_t\":\"~/input1\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"avty_t\":\"~/status\","
        "\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
    assert(strstr(c[HA_INPUT2], "\"name\":\"CMM input 2\",\"uniq_id\":\"cmm366a_509959_input2\",\"stat_t\":\"~/input2\""));
    assert(!strstr(c[HA_INPUT1], "dev_cla") && !strstr(c[HA_INPUT1], "cmd_t"));
    assert(!strcmp(c[HA_USB],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"USB power\",\"uniq_id\":\"cmm366a_509959_usb\","
        "\"cmd_t\":\"~/usb/set\",\"stat_t\":\"~/usb\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"avty_t\":\"~/status\","
        "\"dev\":{\"ids\":[\"cmm366a_509959_cmm\"],\"name\":\"CMM366A\",\"mf\":\"SmartGen\",\"mdl\":\"CMM366A-WiFi\","
        "\"sw\":\"" FW_VERSION "\"}}"));
    assert(!strcmp(c[HA_CMM],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"WiFi signal\",\"uniq_id\":\"cmm366a_509959_cmm_rssi\","
        "\"stat_t\":\"~/cmm\",\"val_tpl\":\"{{value_json.rssi}}\",\"unit_of_meas\":\"dBm\",\"dev_cla\":\"signal_strength\","
        "\"stat_cla\":\"measurement\",\"ent_cat\":\"diagnostic\",\"exp_aft\":180,\"avty_t\":\"~/status\","
        "\"dev\":{\"ids\":[\"cmm366a_509959_cmm\"],\"name\":\"CMM366A\",\"mf\":\"SmartGen\",\"mdl\":\"CMM366A-WiFi\","
        "\"sw\":\"" FW_VERSION "\"}}"));
    assert(strstr(c[HA_ENTITIES - 1], "\"name\":\"Unsaved settings\",\"uniq_id\":\"cmm366a_509959_cmm_unsaved\","
                  "\"stat_t\":\"~/cmm\",\"val_tpl\":\"{{value_json.unsaved}}\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\","));
    assert(strstr(c[11], "\"unit_of_meas\":\"\xCE\xA9\""));    /* water_temp_resistance: Ohm in UTF-8 */
    char small[100];
    assert(ha_config(&h, 0, small, sizeof small) == 0);
}

/* ---- what goes out when: a real session, a fake connection ---- */
static uint8_t out[1 << 20]; static size_t outn;
static bool f_open(void *ctx, const char *host, uint16_t port) { (void)ctx; (void)host; (void)port; return true; }
static size_t f_send(void *ctx, const uint8_t *d, size_t n) { (void)ctx; assert(outn + n <= sizeof out); memcpy(out + outn, d, n); outn += n; return n; }
static void f_close(void *ctx) { (void)ctx; }
static const mqtt_io_t io = { f_open, f_send, f_close, NULL };
static const char *const NO_CMDS[MQTT_CMDS] = {"", ""};                                   /* no command topics */
static const char *const RELAY_CMDS[MQTT_CMDS] = {"cmm366a/cmm366a_509959/relay/set", ""};   /* the relay's */

/* The PUBLISH packets in out (others skipped), then out emptied. */
static bool keep_cmm;                 /* collect() keeps .../cmm messages only while set */
static bool keep_usb;                 /* ... and .../usb ones */
static struct { int n; char topic[400][MQTT_TOPIC_MAX]; char payload[400][HSC_JSON_MAX + 1]; bool retain[400]; } Q;
static void collect(void)
{
    memset(&Q, 0, sizeof Q);
    size_t at = 0;
    while (at < outn) {
        uint8_t first = out[at];
        uint32_t len = 0, mult = 1; size_t k = at + 1;
        do { len += (out[k] & 0x7F) * mult; mult *= 128; } while (out[k++] & 0x80);
        if (first >> 4 == MQTT_PUBLISH) {
            size_t tl = (size_t)out[k] << 8 | out[k + 1];
            if (!keep_cmm && tl >= 4 && !memcmp(out + k + 2 + tl - 4, "/cmm", 4)) { at = k + len; continue; }
            if (!keep_usb && tl >= 4 && !memcmp(out + k + 2 + tl - 4, "/usb", 4)) { at = k + len; continue; }
            assert(Q.n < 400 && tl < MQTT_TOPIC_MAX && len - 2 - tl <= HSC_JSON_MAX);
            memcpy(Q.topic[Q.n], out + k + 2, tl);
            memcpy(Q.payload[Q.n], out + k + 2 + tl, len - 2 - tl);
            Q.retain[Q.n++] = first & 1;
        }
        at = k + len;
    }
    assert(at == outn);
    outn = 0;
}

static mqtt_t m; static ha_t h; static poll_t p; static relay_t rl; static inputs_t inp; static cmm_state_t cs; static uint32_t now = 0xFFFFFF00u;
/* Passes of the main loop; the fake broker answers every PINGREQ. */
static void tick(int passes)
{
    for (int i = 0; i < passes; i++) {
        now++;
        ha_tick(&h, &m, &p, &rl, &inp, &cs, now);
        mqtt_poll(&m, now, true);
        if (m.ping_out) mqtt_rx(&m, (const uint8_t *)"\xD0\x00", 2, now);
    }
}
/* Passes with the contacts as given, sampled before each, as main does. */
static void tick_with(const bool c[INPUTS], int passes)
{
    for (int i = 0; i < passes; i++) { inputs_sample(&inp, c, now + 1); tick(1); }
}
static void connect(void)
{
    mqtt_poll(&m, ++now, true);
    mqtt_opened(&m, now);
    mqtt_poll(&m, ++now, true);
    mqtt_rx(&m, (const uint8_t *)"\x20\x02\x00\x00", 4, now);
}

static void test_flow(void)
{
    memset(&inp, 0, sizeof inp);
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status", "homeassistant/status", NO_CMDS, now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    memset(&p, 0, sizeof p);
    p.on = true;
    tick(10);                                                 /* not connected: nothing */
    connect();
    tick(400);
    collect();
    /* online, then every config (retained; the relay's and the inputs' empty: off), nothing else yet: the controller isn't known */
    assert(Q.n == 1 + HA_ENTITIES);
    assert(!strcmp(Q.topic[0], "cmm366a/cmm366a_509959/status") && !strcmp(Q.payload[0], "online") && Q.retain[0]);
    for (int i = 0; i < HA_ENTITIES; i++) {
        char t[MQTT_TOPIC_MAX];
        ha_config_topic(&h, i, t, sizeof t);
        assert(!strcmp(Q.topic[1 + i], t) && Q.retain[1 + i]);
        if (i == HA_RELAY || i == HA_INPUT1 || i == HA_INPUT2) assert(Q.payload[1 + i][0] == 0);   /* removes it, if ever announced */
        else assert(json_ok(Q.payload[1 + i], strlen(Q.payload[1 + i])));
    }
    assert(h.next == HA_ENTITIES);
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 2 + CMM_COUNT && total == HSC_COUNT + 2 + CMM_COUNT);   /* 135: the USB power's switch; no relay, no inputs */
    /* the first good poll: controller online, then the state */
    p.have = true; p.online = true; p.snap.regs[0] = 231;
    tick(5);
    collect();
    assert(Q.n == 2 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/controller") && !strcmp(Q.payload[0], "online") && Q.retain[0]);
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/state") && Q.retain[1]);
    assert(!strncmp(Q.payload[1], "{\"gen_voltage_a\":231,", 21) && json_ok(Q.payload[1], strlen(Q.payload[1])));
    /* unchanged: nothing until 60 s; changed: at once */
    tick(1000); collect(); assert(Q.n == 0);
    p.snap.regs[0] = 232;
    tick(2); collect(); assert(Q.n == 1 && !strncmp(Q.payload[0], "{\"gen_voltage_a\":232,", 21));
    tick(HA_STATE_MS - 2); collect(); assert(Q.n == 0);
    tick(1); collect(); assert(Q.n == 1 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/state"));
    /* controller offline (3 failures): offline, no state while offline */
    p.online = false; p.fails = 3;
    p.snap.regs[0] = 240;
    tick(HA_STATE_MS + 5); collect();
    assert(Q.n == 1 && !strcmp(Q.payload[0], "offline"));
    /* back: online, then the state at once */
    p.online = true; p.fails = 0;
    tick(3); collect();
    assert(Q.n == 2 && !strcmp(Q.payload[0], "online") && !strncmp(Q.payload[1], "{\"gen_voltage_a\":240,", 21));
    /* Home Assistant restarts: every config again, then the link and the state */
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 2);
    assert(!strcmp(Q.payload[HA_ENTITIES], "online") && !strncmp(Q.payload[HA_ENTITIES + 1], "{\"gen_voltage_a\":", 17));
    /* a reconnect: the same again */
    mqtt_closed(&m, MQTT_WHY_CLOSED, now);
    tick(MQTT_BACKOFF_MS + 1);
    mqtt_opened(&m, now); tick(1);
    mqtt_rx(&m, (const uint8_t *)"\x20\x02\x00\x00", 4, now);
    tick(400); collect();
    assert(Q.n == 1 + HA_ENTITIES + 2);
    /* polling off: test_poll_off_flow */
}

static void test_relay_flow(void)
{
    memset(&rl, 0, sizeof rl);
    memset(&inp, 0, sizeof inp);
    relay_control(&rl, true);
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", RELAY_CMDS, now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    memset(&p, 0, sizeof p);
    p.on = true;
    outn = 0;
    connect();
    tick(400);
    collect();
    /* online, the relay's state first, then every config with the switch's; the controller isn't known */
    assert(Q.n == 1 + 1 + HA_ENTITIES);
    char t[MQTT_TOPIC_MAX];
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/relay") && !strcmp(Q.payload[1], "OFF") && Q.retain[1]);
    ha_config_topic(&h, HA_RELAY, t, sizeof t);
    assert(!strcmp(Q.topic[2 + HA_RELAY], t) && Q.retain[2 + HA_RELAY] && strstr(Q.payload[2 + HA_RELAY], "\"name\":\"CMM relay\""));
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 3 + CMM_COUNT && total == HSC_COUNT + 3 + CMM_COUNT);   /* 136: with the relay's switch */
    /* a change: at once; none: nothing */
    relay_set(&rl, true);
    tick(3); collect();
    assert(Q.n == 1 && !strcmp(Q.payload[0], "ON") && Q.retain[0]);
    tick(1000); collect(); assert(Q.n == 0);
    /* Home Assistant restarts: the state first, then every config */
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 1 && !strcmp(Q.payload[0], "ON"));
    /* the controller comes online: its link and state; the relay's isn't sent again */
    p.have = true; p.online = true; p.snap.regs[0] = 231;
    tick(5); collect();
    assert(Q.n == 2 && !strcmp(Q.payload[0], "online") && !strncmp(Q.payload[1], "{\"gen_voltage_a\":231,", 21));
    /* control off (main reconnects MQTT then; here only ha sees it): no relay state any more */
    relay_control(&rl, false);
    tick(1000); collect(); assert(Q.n == 0);
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 2 + CMM_COUNT && total == HSC_COUNT + 2 + CMM_COUNT);
}

static void test_inputs_flow(void)
{
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    static const bool bothopen[INPUTS] = {false, false}, closed1[INPUTS] = {true, false};
    char t1[MQTT_TOPIC_MAX], t2[MQTT_TOPIC_MAX];
    memset(&rl, 0, sizeof rl);
    memset(&inp, 0, sizeof inp);
    inputs_sample(&inp, bothopen, now);                       /* the first sample: both open */
    inputs_use(&inp, 0, INPUT_CLOSED);                        /* input 1 on, active while closed */
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", NO_CMDS, now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    ha_config_topic(&h, HA_INPUT1, t1, sizeof t1);
    ha_config_topic(&h, HA_INPUT2, t2, sizeof t2);
    memset(&p, 0, sizeof p);
    p.on = true;
    outn = 0;
    connect();
    tick_with(bothopen, 400);
    collect();
    /* online, input 1's state first, then every config: input 1's, input 2's empty, the relay's empty */
    assert(Q.n == 1 + 1 + HA_ENTITIES);
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/input1") && !strcmp(Q.payload[1], "OFF") && Q.retain[1]);
    assert(!strcmp(Q.topic[2 + HA_INPUT1], t1) && Q.retain[2 + HA_INPUT1] && strstr(Q.payload[2 + HA_INPUT1], "\"name\":\"CMM input 1\""));
    assert(!strcmp(Q.topic[2 + HA_INPUT2], t2) && Q.retain[2 + HA_INPUT2] && Q.payload[2 + HA_INPUT2][0] == 0);
    assert(Q.payload[2 + HA_RELAY][0] == 0);
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 3 + CMM_COUNT && total == HSC_COUNT + 3 + CMM_COUNT);   /* 136: the controller's 111, input 1, USB power and the CMM366A's 23 */
    /* the contact closes: nothing until it has held 100 ms, then ON once */
    tick_with(closed1, INPUT_DEBOUNCE_MS); collect(); assert(Q.n == 0);
    tick_with(closed1, 1); collect();
    assert(Q.n == 1 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/input1") && !strcmp(Q.payload[0], "ON") && Q.retain[0]);
    tick_with(closed1, 1000); collect(); assert(Q.n == 0);
    /* active when open instead (no reconnect): the state at once, then the config again */
    inputs_use(&inp, 0, INPUT_OPEN);
    tick_with(closed1, 3); collect();
    assert(Q.n == 2 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/input1") && !strcmp(Q.payload[0], "OFF"));
    assert(!strcmp(Q.topic[1], t1) && Q.retain[1] && strstr(Q.payload[1], "\"name\":\"CMM input 1\""));
    /* input 2 on (no reconnect): its state, then its config */
    inputs_use(&inp, 1, INPUT_CLOSED);
    tick_with(closed1, 3); collect();
    assert(Q.n == 2 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/input2") && !strcmp(Q.payload[0], "OFF") && Q.retain[0]);
    assert(!strcmp(Q.topic[1], t2) && Q.retain[1] && strstr(Q.payload[1], "\"name\":\"CMM input 2\""));
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 4 + CMM_COUNT && total == HSC_COUNT + 4 + CMM_COUNT);
    /* Home Assistant restarts: both states first, then every config */
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick_with(closed1, 400); collect();
    assert(Q.n == 2 + HA_ENTITIES);
    assert(!strcmp(Q.topic[0], "cmm366a/cmm366a_509959/input1") && !strcmp(Q.topic[1], "cmm366a/cmm366a_509959/input2"));
    assert(strstr(Q.payload[2 + HA_INPUT2], "\"name\":\"CMM input 2\""));
    /* input 1 off: its config removed, no state any more, even when its contact changes */
    inputs_use(&inp, 0, INPUT_OFF);
    tick_with(closed1, 3); collect();
    assert(Q.n == 1 && !strcmp(Q.topic[0], t1) && Q.payload[0][0] == 0 && Q.retain[0]);
    tick_with(bothopen, 300); collect(); assert(Q.n == 0);
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 3 + CMM_COUNT && total == HSC_COUNT + 3 + CMM_COUNT);
}

static void test_cmm_flow(void)
{
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    memset(&rl, 0, sizeof rl);
    memset(&inp, 0, sizeof inp);
    memset(&cs, 0, sizeof cs);
    cs.rssi = -61; cs.uptime_s = 10; cs.restart = "power-on"; cs.poll = CFG_POLL_ON; cs.poll_s = 5; cs.poll_unit = 1;
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", NO_CMDS, now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    memset(&p, 0, sizeof p);
    p.on = true;
    keep_cmm = true;
    outn = 0;
    connect();
    tick(400); collect();
    /* online, every config, then the CMM's state (the controller isn't known yet) */
    assert(Q.n == 1 + HA_ENTITIES + 1);
    assert(!strcmp(Q.topic[1 + HA_ENTITIES], "cmm366a/cmm366a_509959/cmm") && Q.retain[1 + HA_ENTITIES]);
    assert(json_ok(Q.payload[1 + HA_ENTITIES], strlen(Q.payload[1 + HA_ENTITIES])));
    assert(strstr(Q.payload[1 + HA_ENTITIES], "{\"rssi\":-61,\"uptime\":10,\"restart\":\"power-on\","));
    /* the live fields: nothing until 60 s after the last; a slow one: at once */
    cs.uptime_s = 20; cs.requests = 5; cs.rssi = -65;
    tick(1000); collect(); assert(Q.n == 0);
    cs.clients = 1;
    tick(2); collect();
    assert(Q.n == 1 && strstr(Q.payload[0], "\"clients\":1,") && strstr(Q.payload[0], "\"requests\":5,"));
    tick(HA_STATE_MS - 2); collect(); assert(Q.n == 0);
    tick(1); collect(); assert(Q.n == 1 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/cmm"));
    /* the controller's state and the CMM's both due: the controller's first */
    p.have = true; p.online = true; p.snap.regs[0] = 231;
    cs.clients = 2;
    tick(5); collect();
    assert(Q.n == 3 && !strcmp(Q.payload[0], "online") && !strcmp(Q.topic[1], "cmm366a/cmm366a_509959/state"));
    assert(!strcmp(Q.topic[2], "cmm366a/cmm366a_509959/cmm") && strstr(Q.payload[2], "\"clients\":2,"));
    /* Home Assistant restarts: every config, the link, the state, then the CMM's state */
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 3 && !strcmp(Q.topic[HA_ENTITIES + 2], "cmm366a/cmm366a_509959/cmm"));
    keep_cmm = false;
}

static void test_poll_off_flow(void)
{
    memset(&rl, 0, sizeof rl);
    memset(&inp, 0, sizeof inp);
    memset(&cs, 0, sizeof cs);
    cs.poll = CFG_POLL_OFF; cs.restart = "power-on";
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", NO_CMDS, now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    memset(&p, 0, sizeof p);                                  /* p.on false: polling off */
    keep_cmm = true;
    outn = 0;
    connect();
    tick(400); collect();
    /* online, every config (the controller's 110 empty), the state cleared, the link None (the
       gateway hasn't heard the controller: a retained online from before doesn't outlive a
       restart), the CMM's state */
    assert(Q.n == 1 + HA_ENTITIES + 3);
    for (int i = 0; i < HA_ENTITIES; i++) {
        char t[MQTT_TOPIC_MAX];
        ha_config_topic(&h, i, t, sizeof t);
        assert(!strcmp(Q.topic[1 + i], t) && Q.retain[1 + i]);
        bool empty = i < HA_LINK || i == HA_RELAY || i == HA_INPUT1 || i == HA_INPUT2;
        assert(empty ? Q.payload[1 + i][0] == 0 : json_ok(Q.payload[1 + i], strlen(Q.payload[1 + i])));
    }
    assert(!strcmp(Q.topic[1 + HA_ENTITIES], "cmm366a/cmm366a_509959/state"));
    assert(Q.payload[1 + HA_ENTITIES][0] == 0 && Q.retain[1 + HA_ENTITIES]);
    assert(!strcmp(Q.topic[2 + HA_ENTITIES], "cmm366a/cmm366a_509959/controller") && !strcmp(Q.payload[2 + HA_ENTITIES], "None") && Q.retain[2 + HA_ENTITIES]);
    assert(!strcmp(Q.topic[3 + HA_ENTITIES], "cmm366a/cmm366a_509959/cmm") && strstr(Q.payload[3 + HA_ENTITIES], "\"poll\":\"off\""));
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == 2 + CMM_COUNT && total == 2 + CMM_COUNT);   /* 25: the link, USB power and the CMM366A's */
    /* the controller answers a client through the gateway: online; 3 timeouts in a row: offline */
    cs.gw_known = true; cs.gw_online = true;
    tick(3); collect();
    assert(Q.n == 1 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/controller") && !strcmp(Q.payload[0], "online") && Q.retain[0]);
    cs.gw_online = false;
    tick(3); collect();
    assert(Q.n == 1 && !strcmp(Q.payload[0], "offline"));
    /* nobody asked for 5 minutes (gateway_link: not known): None once, which Home Assistant
       shows as unknown */
    cs.gw_known = false;
    tick(1000); collect();
    assert(Q.n == 1 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/controller") && !strcmp(Q.payload[0], "None") && Q.retain[0]);
    /* a reconnect while not known: None again after the discovery */
    mqtt_closed(&m, MQTT_WHY_CLOSED, now);
    tick(MQTT_BACKOFF_MS + 1);
    mqtt_opened(&m, now); tick(1);
    mqtt_rx(&m, (const uint8_t *)"\x20\x02\x00\x00", 4, now);
    tick(400); collect();
    assert(Q.n == 1 + HA_ENTITIES + 3 && !strcmp(Q.topic[2 + HA_ENTITIES], "cmm366a/cmm366a_509959/controller") &&
           !strcmp(Q.payload[2 + HA_ENTITIES], "None") && Q.retain[2 + HA_ENTITIES]);
    /* Home Assistant's online (birth) while the link is None: None again, retained */
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 3 && !strcmp(Q.topic[1 + HA_ENTITIES], "cmm366a/cmm366a_509959/controller") &&
           !strcmp(Q.payload[1 + HA_ENTITIES], "None") && Q.retain[1 + HA_ENTITIES]);
    /* a reply: online again; no controller state, whatever poll holds */
    cs.gw_known = true; cs.gw_online = true; p.have = true; p.online = true; p.snap.regs[0] = 231;
    tick(1000); collect();
    assert(Q.n == 1 && !strcmp(Q.payload[0], "online"));
    /* polling on, no reconnect: everything afresh, the controller's configs full, no clear; the
       link waits for a poll */
    uint32_t c0 = m.connects;
    p.on = true; p.have = false; p.online = false;
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 1 && m.connects == c0);
    for (int i = 0; i < HA_LINK; i++) assert(Q.payload[i][0] == '{' && json_ok(Q.payload[i], strlen(Q.payload[i])));
    assert(!strcmp(Q.topic[HA_ENTITIES], "cmm366a/cmm366a_509959/cmm"));
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 2 + CMM_COUNT && total == HSC_COUNT + 2 + CMM_COUNT);
    /* off again: the controller's configs empty, the clear, the gateway's link at once, the CMM's state */
    p.on = false;
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 3 && m.connects == c0);
    assert(Q.payload[0][0] == 0 && !strcmp(Q.topic[HA_ENTITIES], "cmm366a/cmm366a_509959/state") && Q.payload[HA_ENTITIES][0] == 0);
    assert(!strcmp(Q.topic[HA_ENTITIES + 1], "cmm366a/cmm366a_509959/controller") && !strcmp(Q.payload[HA_ENTITIES + 1], "online"));
    assert(!strcmp(Q.topic[HA_ENTITIES + 2], "cmm366a/cmm366a_509959/cmm"));
    keep_cmm = false;
}

static void test_usb_flow(void)
{
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    char t[MQTT_TOPIC_MAX];
    memset(&rl, 0, sizeof rl);
    memset(&inp, 0, sizeof inp);
    memset(&cs, 0, sizeof cs);
    relay_control(&rl, true);                                 /* the relay's state goes out too: the order */
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", RELAY_CMDS, now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    ha_config_topic(&h, HA_USB, t, sizeof t);
    memset(&p, 0, sizeof p);
    p.on = true;
    keep_usb = true;
    outn = 0;
    connect();
    tick(400); collect();
    /* online, the relay's state, the USB power's (off, retained), then every config with the switch's */
    assert(Q.n == 1 + 2 + HA_ENTITIES);
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/relay") && !strcmp(Q.payload[1], "OFF"));
    assert(!strcmp(Q.topic[2], "cmm366a/cmm366a_509959/usb") && !strcmp(Q.payload[2], "OFF") && Q.retain[2]);
    assert(!strcmp(Q.topic[3 + HA_USB], t) && Q.retain[3 + HA_USB] && strstr(Q.payload[3 + HA_USB], "\"name\":\"USB power\""));
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 3 + CMM_COUNT && total == HSC_COUNT + 3 + CMM_COUNT);   /* 136: with the relay's switch */
    /* the setting changes (a command, the page, the console): ON at once, retained; no change: nothing */
    cs.usb_power = true;
    tick(3); collect();
    assert(Q.n == 1 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/usb") && !strcmp(Q.payload[0], "ON") && Q.retain[0]);
    tick(1000); collect(); assert(Q.n == 0);
    /* the relay and the USB power change together: the relay's first */
    relay_set(&rl, true); cs.usb_power = false;
    tick(3); collect();
    assert(Q.n == 2 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/relay") && !strcmp(Q.payload[0], "ON"));
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/usb") && !strcmp(Q.payload[1], "OFF"));
    /* Home Assistant restarts: the relay's state, the USB power's, then every config */
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick(400); collect();
    assert(Q.n == 2 + HA_ENTITIES && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/relay"));
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/usb") && !strcmp(Q.payload[1], "OFF"));
    /* polling off: everything afresh, the USB power's state among it; its switch stays */
    p.on = false; cs.usb_power = true;
    tick(400); collect();
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/usb") && !strcmp(Q.payload[1], "ON"));
    assert(!strcmp(Q.topic[2 + HA_USB], t) && strstr(Q.payload[2 + HA_USB], "\"name\":\"USB power\""));
    ha_progress(&h, &sent, &total);
    assert(sent == 3 + CMM_COUNT && total == 3 + CMM_COUNT);   /* 26: the link, both switches, the CMM366A's */
    /* a reconnect: online, the relay's state, the USB power's */
    mqtt_closed(&m, MQTT_WHY_CLOSED, now);
    tick(MQTT_BACKOFF_MS + 1);
    mqtt_opened(&m, now); tick(1);
    mqtt_rx(&m, (const uint8_t *)"\x20\x02\x00\x00", 4, now);
    tick(400); collect();
    assert(!strcmp(Q.payload[0], "online") && !strcmp(Q.topic[1], "cmm366a/cmm366a_509959/relay"));
    assert(!strcmp(Q.topic[2], "cmm366a/cmm366a_509959/usb") && !strcmp(Q.payload[2], "ON") && Q.retain[2]);
    keep_usb = false;
}

/* Polling on and never answered (the link never sent), then switched off while the gateway
   hasn't heard the controller: None right after the clear. */
static void test_poll_off_unknown(void)
{
    memset(&rl, 0, sizeof rl);
    memset(&inp, 0, sizeof inp);
    memset(&cs, 0, sizeof cs);
    cs.poll = CFG_POLL_ON; cs.restart = "power-on";
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", NO_CMDS, now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    memset(&p, 0, sizeof p);
    p.on = true;
    keep_cmm = false;
    outn = 0;
    connect();
    tick(400); collect();
    for (int i = 0; i < Q.n; i++) assert(strcmp(Q.topic[i], "cmm366a/cmm366a_509959/controller"));   /* no link yet */
    p.on = false;
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 2 && !strcmp(Q.topic[HA_ENTITIES], "cmm366a/cmm366a_509959/state") && Q.payload[HA_ENTITIES][0] == 0);
    assert(!strcmp(Q.topic[HA_ENTITIES + 1], "cmm366a/cmm366a_509959/controller") && !strcmp(Q.payload[HA_ENTITIES + 1], "None") &&
           Q.retain[HA_ENTITIES + 1]);
}

int main(void)
{
    test_node(); test_topics(); test_configs(); test_flow(); test_relay_flow(); test_inputs_flow(); test_cmm_flow(); test_poll_off_flow(); test_poll_off_unknown();
    test_usb_flow();
    puts("OK");
    return 0;
}
