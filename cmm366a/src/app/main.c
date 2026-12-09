/* main.c — CMM366A open firmware: start-up and the main loop. */
#include <stdio.h>
#include <string.h>
#include "stm32f2xx.h"
#include "tusb.h"
#include "board.h"
#include "uart.h"
#include "eeprom.h"
#include "flash.h"
#include "console.h"
#include "config.h"
#include "settings.h"
#include "net.h"
#include "gateway.h"
#include "ip4.h"
#include "version.h"
#include "fw_id.h"
#include "slots.h"
#include "fwup.h"
#include "web.h"
#include "gate.h"
#include "pbkdf2.h"
#include "proto.h"
#include "rng.h"
#include "wipe.h"
#include "blink.h"
#include "mqtt.h"
#include "poll.h"
#include "ha.h"
#include "relay.h"
#include "inputs.h"
#include "cmm.h"
#include "onoff.h"
#ifdef CMM_DEBUG
#include "modlog.h"
#endif

extern uint32_t _ebss;

void OTG_FS_IRQHandler(void) { tud_int_handler(0); }

static cfg_t cfg;                     /* the settings in effect */
static bool dirty;                    /* changed since the last save */
static settings_origin_t origin;

static net_t net;
static mqtt_t mq;                     /* the MQTT session, over net's broker socket */
static poll_t pl;                     /* the two reads (poll.c builds them) */
static ha_t ha;                       /* Home Assistant discovery and state */
static char node[HA_NODE_MAX];        /* cmm366a_xxxxxx, from the chip's unique ID */
static char host[PROTO_HOST_MAX], mac[18];   /* /status's identity, from the chip's unique ID */
static web_ident_t ident;
static relay_t rl;                    /* the relay's rules (relay.c): control off, off, at start */
static cmm_state_t cs;                /* the CMM's own state for Home Assistant (cmm.c), filled every pass */
static inputs_t inp;                  /* the inputs (inputs.c): use from the settings, the pins every pass */
enum { CMD_RELAY, CMD_USB };          /* mqtt's command topics (MQTT_CMDS): the relay's, the USB power's */

/* The relay (PC0). relay.c holds the rules; these three are the only code that drives the pin
 * (tests/host.sh checks). With relay_control off, PC0 stays an input, as in every build before
 * relay_control existed. */
static void relay_follow(void) {      /* the setting into effect (at start and on each change) */
    bool want = cfg.relay_control == CFG_RELAY_ON;
    if (want == rl.control) return;
    relay_control(&rl, want);         /* off also releases */
    board_relay_enable(want);         /* on: an output, low; off: low, then an input */
}
static int relay_switch(bool on) {    /* the page and the console: RELAY_DONE or RELAY_REFUSED */
    int r = relay_set(&rl, on);
    board_relay(rl.on);
    return r;
}
static void relay_mqtt(void) {        /* a command from the broker, if one came */
    uint8_t p[MQTT_CMD_MAX];
    size_t n;
    bool retained;
    if (!mqtt_take_command(&mq, CMD_RELAY, p, &n, &retained)) return;
    relay_command(&rl, p, n, retained);
    board_relay(rl.on);
}
/* The USB host port's 5 V (PC8). The setting is its state: there is no other. These two are the
 * only code that drives the pin after board_init (tests/host.sh checks). */
static void usb_follow(void) {        /* the setting into effect (at start and on each change) */
    board_usb_power(cfg.usb_power == CFG_USB_ON);
}
static void usb_mqtt(void) {          /* a command from the broker, if one came: the setting, unsaved */
    uint8_t p[MQTT_CMD_MAX];
    size_t n;
    bool retained, on;
    if (!mqtt_take_command(&mq, CMD_USB, p, &n, &retained) || !onoff_parse(p, n, retained, &on)) return;
    uint8_t want = on ? CFG_USB_ON : CFG_USB_OFF;
    if (cfg.usb_power == want) return;
    cfg.usb_power = want;
    dirty = true;                     /* as set does: save keeps it */
    usb_follow();
}
/* The inputs (PA6, PA7): their use from the settings, and the pins, debounced in inputs.c. */
static void inputs_follow(void) {
    inputs_use(&inp, 0, cfg.input1);
    inputs_use(&inp, 1, cfg.input2);
}
static void inputs_read(void) {
    const bool c[INPUTS] = {board_input(0), board_input(1)};
    inputs_sample(&inp, c, board_ms());
}

/* The CMM's own state for ha: the live counts, the settings and the gateway's view of the
 * controller. Every pass, before ha_tick: a few copies. */
static void cmm_fill(const net_status_t *ns) {
    mb_stats_t g;
    uint8_t ncl;
    gateway_stats(&g, &ncl);
    cs.rssi = ns->rssi;
    cs.uptime_s = board_ms() / 1000;
    cs.restart = board_reset_cause();
    cs.clients = ncl;
    cs.requests = g.requests;
    cs.replies = g.replies;
    cs.exceptions = g.exceptions;
    cs.timeouts = g.timeouts;
    cmm_settings(&cs, &cfg);
    cs.unsaved = dirty;
    cs.usb_power = cfg.usb_power == CFG_USB_ON;
    gateway_link(board_ms(), &cs.gw_known, &cs.gw_online);
}

/* MQTT and polling from the settings.
 * Polling runs only while a broker is set and poll is on (the spec). A new
 * prefix or a relay_control change starts discovery afresh (mqtt reconnects, as its
 * subscriptions changed). */
static void mqtt_apply(void) {
    if (strcmp(ha.prefix, cfg.mqtt_prefix)) ha_init(&ha, node, cfg.mqtt_prefix);
    char will[MQTT_TOPIC_MAX], sub[MQTT_TOPIC_MAX], relay_cmd[MQTT_TOPIC_MAX] = "", usb_cmd[MQTT_TOPIC_MAX];
    ha_topic(&ha, "status", will, sizeof will);
    snprintf(sub, sizeof sub, "%s/status", cfg.mqtt_prefix);
    if (cfg.relay_control == CFG_RELAY_ON) ha_topic(&ha, "relay/set", relay_cmd, sizeof relay_cmd);   /* subscribed only while on */
    ha_topic(&ha, "usb/set", usb_cmd, sizeof usb_cmd);   /* always */
    const char *const cmd[MQTT_CMDS] = {[CMD_RELAY] = relay_cmd, [CMD_USB] = usb_cmd};
    mqtt_configure(&mq, cfg.mqtt_host, cfg.mqtt_port, cfg.mqtt_user, cfg.mqtt_pass, node, will, sub, cmd, board_ms());
    poll_configure(&pl, cfg.mqtt_host[0] != 0 && cfg.poll == CFG_POLL_ON, cfg.poll_unit, cfg.poll_s);
}

/* The settings in effect, applied live: the relay (relay_control), the USB port's power, the
 * inputs, the gateway (write list, the controller's line), the module (WiFi, ports, speed; net
 * restarts the module only if one of those changed), MQTT and polling. */
static void apply(void) {
    relay_follow();
    usb_follow();
    inputs_follow();
    gateway_settings(&cfg);
    net_configure(&net, cfg.wifi_ssid, cfg.wifi_pass, cfg.mbtcp_port, cfg.http_port, cfg.module_baud);
    mqtt_apply();
}

#ifdef CMM_DEBUG
/* Debug builds: the last 4 KB to and from the module, for `modlog`. modlog.c scrubs the bytes
 * as they are recorded (the WiFi password, every send's payload, every client's data), so the
 * ring never holds a secret. Pauses of 100 ms or more are noted. At the first trouble (a send
 * refused, a command unanswered, a client dropped, the module restarted) the trace stops
 * MLOG_AFTER characters later, so what led to it is still there; `modlog go` records again. */
#define MLOG_AFTER 700
static modlog_t mlog;
static uint32_t mlog_trouble, mlog_t_held;
static void modlog_out(void *ctx, const char *s, size_t n) { (void)ctx; console_write(s, n); }
static void cmd_modlog(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "go")) { modlog_go(&mlog); console_printf("recording\r\n"); return; }
    modlog_print(&mlog, modlog_out, NULL);
    console_printf("\r\n");
    if (modlog_held(&mlog))
        console_printf("(stopped after trouble with the module, %lu s ago; `modlog go` records again)\r\n",
                       (unsigned long)((board_ms() - mlog_t_held) / 1000));
}
/* Called each pass with net's counts: the first change asks the trace to stop. */
static void modlog_watch(const net_status_t *s) {
    uint32_t sum = s->restarts + s->cmd_errors + s->send_errors + s->send_fails + s->dropped;
    if (sum != mlog_trouble && !modlog_held(&mlog) && !mlog.hold) { modlog_hold(&mlog, MLOG_AFTER); mlog_t_held = board_ms(); }
    mlog_trouble = sum;
}
#endif

static size_t io_write(void *ctx, const uint8_t *d, size_t n) {
    (void)ctx;
    size_t k = mod_uart_write(d, n);
#ifdef CMM_DEBUG
    if (k) { modlog_at(&mlog, board_ms()); modlog_tx(&mlog, d, k); }
#endif
    return k;
}
static size_t io_room(void *ctx) { (void)ctx; return mod_uart_room(); }
static void io_power(void *ctx, bool on) {
    (void)ctx;
    board_module_power(on);
#ifdef CMM_DEBUG
    if (!on) modlog_rx_reset(&mlog);   /* net resets its AT parser with the module off: so does modlog */
#endif
}
static void io_baud(void *ctx, uint32_t baud) { (void)ctx; mod_uart_baud(baud); }
static void io_data(void *ctx, int kind, uint16_t rport, uint32_t ip, const uint8_t *d, size_t n) {
    (void)ctx;
    if (kind == NET_KIND_MODBUS) gateway_data(rport, ip, d, n, board_ms());
    else if (kind == NET_KIND_HTTP) web_data(rport, d, n, board_ms());
    else net_close(&net, rport);
}
static void io_closed(void *ctx, int kind, uint16_t rport) {
    (void)ctx;
    if (kind == NET_KIND_MODBUS) gateway_closed(rport);
    else if (kind == NET_KIND_HTTP) web_closed(rport);
}
/* The broker socket's events, to the MQTT session (which sends only from mqtt_poll). */
static void io_broker(void *ctx, int ev, int why, const uint8_t *d, size_t n) {
    (void)ctx;
    if (ev == NET_BEV_OPEN) mqtt_opened(&mq, board_ms());
    else if (ev == NET_BEV_DATA) mqtt_rx(&mq, d, n, board_ms());
    else mqtt_closed(&mq, why == NET_BFAIL_NAME ? MQTT_WHY_NAME : why == NET_BFAIL_CONNECT ? MQTT_WHY_CONNECT : MQTT_WHY_CLOSED,
                     board_ms());
}
static bool mq_open(void *ctx, const char *host, uint16_t port) { (void)ctx; return net_broker_open(&net, host, port); }
static size_t mq_send(void *ctx, const uint8_t *d, size_t n) { (void)ctx; return net_broker_send(&net, d, n); }
static void mq_close(void *ctx) { (void)ctx; net_broker_close(&net); }

/* poll's requests: the only Modbus requests the CMM makes of its own (tests/host.sh checks). */
static bool poll_send(void *ctx, uint8_t unit, const uint8_t *pdu, uint16_t len, uint32_t tag) {
    (void)ctx;
    return gateway_local(unit, pdu, len, tag);
}
static void poll_done(uint32_t tag, int status, const uint8_t *pdu, size_t n) { poll_reply(&pl, tag, status, pdu, n, board_ms()); }

/* The page saved new settings into cfg: they are saved and in effect. */
static void web_changed(void) {
    dirty = false;
    apply();
}

/* The LEDs: WiFi is lit once up, off with no network set, and blinks (2 Hz) while the module
 * starts, joins or restarts; LINK while a Modbus TCP client is connected. POWER/ALARM is green,
 * or red instead after 3 timeouts in a row (the gateway alarm). The LED of the
 * line's port (RS485 or RS232) flashes once per reply from the controller and is lit steady during
 * the alarm; the other port's LED and USB stay off. */
static blink_t line_blink;            /* zeroed: as blink_init(&line_blink, 0), the replies at start */
static void leds(uint32_t now) {
    net_status_t ns;
    net_status(&net, &ns);
    bool wifi;
    if (ns.state == NET_UP) wifi = true;
    else if (ns.state == NET_OFF || (ns.state == NET_JOINING && ns.no_ssid)) wifi = false;
    else wifi = (now / 250) % 2;       /* POWERING to SERVERS (JOINING with a network), RESTART */
    board_led(LED_WIFI, wifi);
    mb_stats_t g;
    uint8_t ncl;
    gateway_stats(&g, &ncl);
    board_led(LED_LINK, ncl > 0);
    bool alarm = gateway_alarm();
    board_led(alarm ? LED_POWER : LED_ALARM, false);   /* the lit half goes out first: never both */
    board_led(alarm ? LED_ALARM : LED_POWER, true);
    bool lit = blink_update(&line_blink, g.replies, now) || alarm, rs232 = line_port() == LINE_RS232;
    board_led(LED_RS485, lit && !rs232);
    board_led(LED_RS232, lit && rs232);
    board_led(LED_USB, false);
}

/* ------------------------------------------------------------- commands -- */

/* status's MQTT line. Never the broker's name (ruling 9: a pasted status stays private). */
static void mqtt_line(void) {
    uint32_t now = board_ms();
    mqtt_status_t s;
    mqtt_status(&mq, now, &s);
    if (s.state == MQTT_OFF) { console_printf("mqtt: off (no broker set; use the mqtt command)\r\n"); return; }
    char what[80];
    if (s.state == MQTT_WAIT && !mq.link) snprintf(what, sizeof what, "waiting for WiFi");
    else if (s.state == MQTT_WAIT) snprintf(what, sizeof what, "%s, next try in %lu s", s.why ? mqtt_why_text(s.why) : "waiting",
                                            (unsigned long)(s.retry_ms + 999) / 1000);
    else if (s.state == MQTT_UP) {
        unsigned sent, total;
        ha_progress(&ha, &sent, &total);
        snprintf(what, sizeof what, "connected, discovery %u/%u", sent, total);
    }
    else snprintf(what, sizeof what, "%s", mqtt_state_text(s.state));
    if (cfg.poll == CFG_POLL_OFF) {          /* the link from the gateway's traffic; no poll counts */
        bool known, online;
        gateway_link(board_ms(), &known, &online);
        console_printf("mqtt: %s; published %lu, connects %lu; polling off; controller %s\r\n", what,
                       (unsigned long)s.published, (unsigned long)s.connects,
                       !known ? "not heard lately" : online ? "online (from the gateway)" : "offline (3 timeouts in a row)");
        return;
    }
    const char *ctl = pl.have && pl.online ? "online" : pl.fails >= POLL_OFFLINE_AFTER ? "offline (no answer)" : "not yet polled";
    char good[24] = "never";
    if (pl.have) snprintf(good, sizeof good, "%lu s ago", (unsigned long)((now - pl.t_good) / 1000));
    console_printf("mqtt: %s; published %lu, connects %lu; controller %s, last good poll %s, failed polls %lu\r\n", what,
                   (unsigned long)s.published, (unsigned long)s.connects, ctl, good, (unsigned long)pl.failed);
}

static void cmd_status(int argc, char **argv) {
    (void)argc; (void)argv;
    uint32_t s = board_ms() / 1000;
    uint32_t flash = g_fw_id.end - g_fw_id.link_addr;   /* this image, in its slot */
    uint32_t ram = (uint32_t)&_ebss - SRAM_BASE;
#ifdef CMM_DEBUG
    static const char build[] = " (debug build)";
#else
    static const char build[] = "";
#endif
    console_printf("firmware %s%s, up %lud %02lu:%02lu:%02lu, last restart: %s\r\n", FW_VERSION, build,
                   (unsigned long)(s / 86400), (unsigned long)(s / 3600 % 24), (unsigned long)(s / 60 % 60),
                   (unsigned long)(s % 60), board_reset_cause());
    console_printf("boots %lu%s\r\n", (unsigned long)ident.boots, ident.boots_lost ? " (count restarted)" : "");
    console_printf("clock: %s, core %lu MHz\r\n", board_hse_ok() ? "8 MHz crystal" : "internal RC (crystal failed)",
                   (unsigned long)(SystemCoreClock / 1000000));
    console_printf("flash used %lu KB, RAM used %lu KB (static)\r\n", (unsigned long)(flash + 1023) / 1024,
                   (unsigned long)(ram + 1023) / 1024);
    const char *port = line_port() == LINE_RS232 ? "RS232" : "RS485";
    uint32_t sent, heard;
    line_counts(&sent, &heard);
    console_printf("serial errors: module %lu, %s %lu\r\n", (unsigned long)mod_uart_errors(), port,
                   (unsigned long)line_errors());
    console_printf("line: %s, sent %lu bytes, heard %lu\r\n", port, (unsigned long)sent, (unsigned long)heard);
    console_printf("relay: %s\r\n", !rl.control ? "not in use (control off)" : rl.on ? "on (control on)" : "off (control on)");
    console_printf("usb: power %s\r\n", cfg.usb_power == CFG_USB_ON ? "on" : "off");
    char il[INPUTS][32];
    for (int i = 0; i < INPUTS; i++)
        snprintf(il[i], sizeof il[i], "%d %s, %s", i + 1, inp.in[i].closed ? "closed" : "open",
                 inp.in[i].use == INPUT_OFF ? "not used" : inputs_active(&inp, i) ? "active" : "inactive");
    console_printf("inputs: %s; %s\r\n", il[0], il[1]);
    static const char *const from[] = {"loaded", "defaults (none saved)", "defaults (stock's settings erased)",
                                       "defaults (EEPROM read failed)"};
    static const char *const states[] = {"off", "powering on", "probing", "setting up", "joining",
                                         "opening servers", "up", "restarting"};
    net_status_t ns;
    net_status(&net, &ns);
    char ip[16] = "none";
    if (ns.ip) ip4_fmt(ns.ip, ip);
    console_printf("wifi: %s, address %s, signal %d dBm, %u clients; module restarts %lu, command errors %lu, "
                   "sends refused %lu, send errors %lu, dropped %lu\r\n",
                   ns.state == NET_JOINING && ns.no_ssid ? "no network set (use wifi)" : states[ns.state & 7], ip,
                   ns.rssi, ns.clients, (unsigned long)ns.restarts, (unsigned long)ns.cmd_errors,
                   (unsigned long)ns.send_fails, (unsigned long)ns.send_errors, (unsigned long)ns.dropped);
    mb_stats_t g;
    uint8_t ncl;
    gateway_stats(&g, &ncl);
    uint32_t turned_away, replaced, idle_closed;
    gateway_counts(&turned_away, &replaced, &idle_closed);
    console_printf("gateway: %u clients (%lu turned away, %lu slots taken from quiet ones, %lu closed after 5 min "
                   "silent); requests %lu, replies %lu, exceptions %lu, timeouts %lu, refused %lu, busy %lu%s\r\n",
                   ncl, (unsigned long)turned_away, (unsigned long)replaced, (unsigned long)idle_closed,
                   (unsigned long)g.requests,
                   (unsigned long)g.replies, (unsigned long)g.exceptions,
                   (unsigned long)g.timeouts, (unsigned long)g.refused, (unsigned long)g.busy,
                   gateway_alarm() ? "; ALARM: the last 3 requests timed out" : "");
    mqtt_line();
    if (settings_seq())
        console_printf("settings: save %lu in use%s\r\n", (unsigned long)settings_seq(), dirty ? ", unsaved changes" : "");
    else
        console_printf("settings: %s%s\r\n", from[origin], dirty ? ", unsaved changes" : "");
}

static void show_line(void *ctx, const char *text) { (void)ctx; console_printf("  %s\r\n", text); }
static void cmd_show(int argc, char **argv) {
    (void)argc; (void)argv;
    cfg_show(&cfg, show_line, NULL);
    if (dirty) console_printf("(unsaved: type save to keep them)\r\n");
}

static void cmd_set(int argc, char **argv) {
    if (argc < 2) { console_printf("usage: set <name> <value>   (names: see show)\r\n"); return; }
    if (!strcmp(argv[1], "wifi_pass") || !strcmp(argv[1], "wifi_ssid")) {
        console_printf("use the wifi command (it doesn't echo the password)\r\n");
        return;
    }
    if (!strcmp(argv[1], "mqtt_pass")) {
        console_printf("use the mqtt command (it doesn't echo the password)\r\n");
        return;
    }
    char value[200] = "";                 /* the rest of the line: writers may hold spaces */
    for (int i = 2; i < argc; i++) {
        if (i > 2) strncat(value, " ", sizeof value - strlen(value) - 1);
        strncat(value, argv[i], sizeof value - strlen(value) - 1);
    }
    char err[120];
    if (!cfg_set(&cfg, argv[1], value, err, sizeof err)) { console_printf("%s\r\n", err); return; }
    dirty = true;
    apply();
    console_printf("ok (in effect now; type save to keep it after a restart)\r\n");
}

static void cmd_relay(int argc, char **argv) {
    bool on = argc == 2 && !strcmp(argv[1], "on");
    if (argc != 2 || (!on && strcmp(argv[1], "off"))) { console_printf("usage: relay on|off\r\n"); return; }
    if (relay_switch(on) != RELAY_DONE) {
        console_printf("relay control is off: set relay_control on first (save keeps it)\r\n");
        return;
    }
    console_printf("relay %s\r\n", on ? "on" : "off");
}

static char wifi_ssid[CFG_SSID_MAX + 1];
static void wifi_pass_done(const char *line) {
    if (!line) { wipe(wifi_ssid, sizeof wifi_ssid); console_printf("cancelled\r\n"); return; }
    cfg_t t = cfg;
    char err[120];
    bool ok = cfg_set(&t, "wifi_ssid", wifi_ssid, err, sizeof err) && cfg_set(&t, "wifi_pass", line, err, sizeof err);
    wipe(wifi_ssid, sizeof wifi_ssid);
    if (!ok) { wipe(&t, sizeof t); console_printf("%s\r\n", err); return; }
    cfg = t;
    wipe(&t, sizeof t);
    dirty = true;
    apply();
    console_printf("ok (type save to keep it after a restart)\r\n");
}
static void wifi_ssid_done(const char *line) {
    if (!line) { console_printf("cancelled\r\n"); return; }
    if (strlen(line) > CFG_SSID_MAX) { console_printf("a network name is at most %d characters\r\n", CFG_SSID_MAX); return; }
    strcpy(wifi_ssid, line);
    console_ask("Password (empty for an open network): ", true, wifi_pass_done);
}
static void cmd_wifi(int argc, char **argv) {
    (void)argc; (void)argv;
    console_ask("Network name: ", false, wifi_ssid_done);
}

/* mqtt: asks for the broker, port, username and password (never echoed). mqtt off: no broker,
 * so no MQTT and no polling; the prefix and poll settings stay (ruling 3). */
static char mq_host[CFG_HOST_MAX + 1], mq_port[8], mq_user[CFG_USER_MAX + 1];
static void mq_wipe(void) {
    wipe(mq_host, sizeof mq_host);
    wipe(mq_port, sizeof mq_port);
    wipe(mq_user, sizeof mq_user);
}
/* t's MQTT fields into effect (t wiped), or err printed and nothing changed. */
static void mq_take(cfg_t *t, bool ok, const char *err, const char *done) {
    if (!ok) { wipe(t, sizeof *t); console_printf("%s\r\n", err); return; }
    cfg = *t;
    wipe(t, sizeof *t);
    dirty = true;
    apply();
    console_printf("%s\r\n", done);
}
static void mqtt_pass_done(const char *line) {
    if (!line) { mq_wipe(); console_printf("cancelled\r\n"); return; }
    cfg_t t = cfg;
    char err[160];
    bool ok = cfg_set(&t, "mqtt_host", mq_host, err, sizeof err) &&
              cfg_set(&t, "mqtt_port", mq_port[0] ? mq_port : "1883", err, sizeof err) &&
              cfg_set(&t, "mqtt_user", mq_user, err, sizeof err) && cfg_set(&t, "mqtt_pass", line, err, sizeof err);
    mq_wipe();
    mq_take(&t, ok, err, "ok (connecting now; type save to keep it after a restart)");
}
static void mqtt_user_done(const char *line) {
    if (!line) { mq_wipe(); console_printf("cancelled\r\n"); return; }
    if (strlen(line) > CFG_USER_MAX) { mq_wipe(); console_printf("a username is at most %d characters\r\n", CFG_USER_MAX); return; }
    strcpy(mq_user, line);
    console_ask("Password (not shown; Enter for none): ", true, mqtt_pass_done);
}
static void mqtt_port_done(const char *line) {
    if (!line) { mq_wipe(); console_printf("cancelled\r\n"); return; }
    if (strlen(line) >= sizeof mq_port) { mq_wipe(); console_printf("mqtt_port: 1 to 65535\r\n"); return; }
    strcpy(mq_port, line);
    console_ask("Username (Enter for none): ", false, mqtt_user_done);
}
static void mqtt_host_done(const char *line) {
    if (!line) { console_printf("cancelled\r\n"); return; }
    if (!line[0]) { console_printf("no broker given; nothing changed (mqtt off turns MQTT off)\r\n"); return; }
    if (strlen(line) > CFG_HOST_MAX) { console_printf("a broker name is at most %d characters\r\n", CFG_HOST_MAX); return; }
    strcpy(mq_host, line);
    console_ask("Port (Enter for 1883): ", false, mqtt_port_done);
}
static void cmd_mqtt(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "off")) {
        cfg_t t = cfg;
        char err[160];
        bool ok = cfg_set(&t, "mqtt_host", "", err, sizeof err) && cfg_set(&t, "mqtt_port", "1883", err, sizeof err) &&
                  cfg_set(&t, "mqtt_user", "", err, sizeof err) && cfg_set(&t, "mqtt_pass", "", err, sizeof err);
        mq_take(&t, ok, err, "MQTT off, polling stopped (type save to keep it after a restart)");
        return;
    }
    if (argc >= 2) { console_printf("usage: mqtt       (asks for the broker; the password isn't shown)\r\n       mqtt off   (no broker: no MQTT, no polling)\r\n"); return; }
    console_ask("Broker host name or address: ", false, mqtt_host_done);
}

/* webpass: asked twice, never echoed; webpass new: 16 random characters, shown once. The key
 * (PBKDF2, GATE_ROUNDS rounds) is derived a slice per main-loop pass, so the watchdog, the
 * module's UART and the gateway's clients are served meanwhile; the console holds its prompt
 * until it is done. The page's sign-in derives the same key from the same password and salt. */
#define WEBPASS_SLICE 30                /* rounds per pass: about 154 us a round on the board, so about 4.6 ms (see NOTES) */
static struct {
    bool     on, show;
    pbkdf2_t p;
    uint8_t  salt[16];
    char     shown[17];                 /* webpass new's password, printed when done */
    uint32_t t0, worst_us;
} wp;
static char pw_first[GATE_PW_MAX + 1];

static void webpass_begin(const char *pw, bool show) {
    if (wp.on) { console_printf("a web password is already being set\r\n"); return; }
    if (!rng_bytes(wp.salt, sizeof wp.salt)) { console_printf("the random number generator failed; nothing changed\r\n"); return; }
    pbkdf2_start(&wp.p, (const uint8_t *)pw, strlen(pw), wp.salt, sizeof wp.salt, GATE_ROUNDS);
    wp.on = true;
    wp.show = show;
    if (show) snprintf(wp.shown, sizeof wp.shown, "%s", pw);
    wp.t0 = board_ms();
    wp.worst_us = 0;
    console_printf("deriving the key (about 5 s)...\r\n");
    console_hold();
}

static void webpass_step(void) {
    if (!wp.on) return;
    uint32_t t = board_us();
    bool done = pbkdf2_step(&wp.p, WEBPASS_SLICE);
    uint32_t d = board_us() - t;
    if (d > wp.worst_us) wp.worst_us = d;
    if (!done) return;
    pbkdf2_finish(&wp.p, cfg.web_key);
    memcpy(cfg.web_salt, wp.salt, sizeof cfg.web_salt);
    dirty = true;
    if (wp.show) console_printf("the new web password (shown only now): %s\r\n", wp.shown);
    console_printf("web password set in %lu ms, longest slice %lu us (type save to keep it after a restart)\r\n",
                   (unsigned long)(board_ms() - wp.t0), (unsigned long)wp.worst_us);
    wipe(&wp, sizeof wp);
    console_release();
}

static void webpass_second(const char *line) {
    if (!line) console_printf("cancelled\r\n");
    else if (strcmp(line, pw_first)) console_printf("the two differ; nothing changed\r\n");
    else webpass_begin(line, false);
    wipe(pw_first, sizeof pw_first);
}
static void webpass_first(const char *line) {
    if (!line) { console_printf("cancelled\r\n"); return; }
    size_t n = strlen(line);
    if (n < GATE_PW_MIN || n > GATE_PW_MAX) { console_printf("a password has %d to %d characters\r\n", GATE_PW_MIN, GATE_PW_MAX); return; }
    memcpy(pw_first, line, n + 1);
    console_ask("Again: ", true, webpass_second);
}
static void cmd_webpass(int argc, char **argv) {
    if (wp.on) { console_printf("a web password is already being set\r\n"); return; }
    if (argc >= 2 && !strcmp(argv[1], "new")) {
        static const char set[] = "abcdefghjkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";   /* no 0/O, 1/l/I */
        uint8_t r[16];
        char pw[17];
        if (!rng_bytes(r, sizeof r)) { wipe(r, sizeof r); console_printf("the random number generator failed; nothing changed\r\n"); return; }
        for (int i = 0; i < 16; i++) pw[i] = set[r[i] % (sizeof set - 1)];
        pw[16] = 0;
        webpass_begin(pw, true);
        wipe(pw, sizeof pw);
        wipe(r, sizeof r);
        return;
    }
    if (argc >= 2 && !strcmp(argv[1], "off")) {
        memset(cfg.web_salt, 0, sizeof cfg.web_salt);
        memset(cfg.web_key, 0, sizeof cfg.web_key);
        dirty = true;
        console_printf("web password cleared: the page can't change anything until one is set (type save to keep this)\r\n");
        return;
    }
    if (argc >= 2) { console_printf("usage: webpass        (asks twice)\r\n       webpass new    (makes a random one and shows it once)\r\n       webpass off    (clears it; the page then changes nothing)\r\n"); return; }
    console_ask("New web password (8 to 64 characters): ", true, webpass_first);
}

static void cmd_save(int argc, char **argv) {
    (void)argc; (void)argv;
    uint32_t t0 = board_ms();
    settings_save_t r = settings_save(&cfg);
    unsigned long ms = (unsigned long)(board_ms() - t0);
    if (r == SETTINGS_SAVE_UNREAD) {
        console_printf("not saved: the EEPROM couldn't be read, so the newest saved settings are unknown and could hide this save; nothing was written\r\n");
        return;
    }
    if (r != SETTINGS_SAVED) { console_printf("save failed (the EEPROM write or its check); the previous settings are intact\r\n"); return; }
    dirty = false;
    console_printf("saved (save %lu, %lu ms)\r\n", (unsigned long)settings_seq(), ms);
}

static void factory_done(const char *line) {
    if (!line || strcmp(line, "yes")) { console_printf("not erased\r\n"); return; }
    uint32_t t0 = board_ms();
    if (!settings_erase()) { console_printf("erase failed\r\n"); return; }
    console_printf("settings erased (%lu ms); restarting with defaults\r\n", (unsigned long)(board_ms() - t0));
    t0 = board_ms();
    while (board_ms() - t0 < 100) tud_task();
    board_reset();
}
static void cmd_factory(int argc, char **argv) {
    (void)argc; (void)argv;
    console_ask("Erase all settings (WiFi, web password, write list, MQTT)? Type yes: ", false, factory_done);
}

static void cmd_dfu(int argc, char **argv) {
    (void)argc; (void)argv;
    console_printf("restarting into the USB bootloader\r\n");
    uint32_t t0 = board_ms();
    while (board_ms() - t0 < 100) tud_task();
    board_dfu();
}

static void cmd_reset(int argc, char **argv) {
    (void)argc; (void)argv;
    console_printf("restarting\r\n");
    uint32_t t0 = board_ms();
    while (board_ms() - t0 < 100) tud_task();
    board_reset();
}

#ifdef TEST_HANG
static void cmd_hang(int argc, char **argv) {     /* test builds only: the watchdog must reset us */
    (void)argc; (void)argv;
    console_printf("hanging; the watchdog should restart the board in about 2 s\r\n");
    for (;;) {}
}
#endif

#ifdef CMM_DEBUG
static void cmd_module(int argc, char **argv) {   /* debug builds: a fault test, the module loses power */
    if (argc < 2 || strcmp(argv[1], "off")) { console_printf("usage: module off   (net should restart it)\r\n"); return; }
    board_module_power(false);
    console_printf("module power off; net should notice and restart it\r\n");
}
#endif

/* Installing over the network (fwup.c): flash through flash.c, which allows only what the
 * running slot may write. */
static fwup_t fw;
static int running;                       /* this image's slot: 0 (A) or 1 (B), from its link address */
static bool hw_erase(void *ctx, int sector) { (void)ctx; return flash_erase(running, sector); }
static bool hw_program(void *ctx, uint32_t addr, const void *d, size_t n) { (void)ctx; return flash_program(running, addr, d, n); }
static const flash_io_t fio = {(const uint8_t *)FLASH_ADDR, hw_erase, hw_program, NULL};
static char loader_version[24];

/* How the loader chose this slot (BKP_START): START_NORMAL to START_LAST_RESORT, or -1 if the
 * register doesn't describe this start. */
static int start_how;
static int start_read(void) {
    uint32_t r = board_bkp_read(BKP_START), k = (r >> 8) & 0xFFu;
    if ((r & 0xFFFF0000u) != BKP_START_TAG || k > START_LAST_RESORT || (int)(r & 0xFFu) != running) return -1;
    return (int)k;
}
static const char *start_text(int how) {
    static const char *const text[] = {"normal", "trial", "fallback", "last_resort"};
    return how < 0 ? "unknown" : text[how];
}

static void loader_id(void) {            /* the loader's version, from its identity block */
    const fw_id_t *id = (const fw_id_t *)(FLASH_ADDR + FW_ID_OFFSET);
    if (id->magic == FW_ID_MAGIC_LOADER && slots_version_ok(id->version)) memcpy(loader_version, id->version, sizeof loader_version);
    else strcpy(loader_version, "none");
}

/* The restart an install, a rollback or a trial's 3 minutes asked for: the crash count is
 * cleared (board_reset). */
static void restart_now(void) {
    uint32_t t0 = board_ms();
    while (board_ms() - t0 < 100) tud_task();
    board_reset();
}

static void cmd_fw(int argc, char **argv) {
    (void)argc; (void)argv;
    console_printf("running slot %c (start: %s), loader %s\r\n", 'A' + fw.running, ident.start, ident.loader);
    for (int s = 0; s < SLOT_COUNT; s++) {
        const slot_info_t *i = &fw.info[s];
        if (!i->recorded) { console_printf("slot %c: empty\r\n", 'A' + s); continue; }
        char how[40];
        if (!i->intact) snprintf(how, sizeof how, "DAMAGED");
        else if (i->confirmed) snprintf(how, sizeof how, "confirmed");
        else snprintf(how, sizeof how, "on trial, %d attempt%s left", i->tries_left, i->tries_left == 1 ? "" : "s");
        console_printf("slot %c: %s, seq %lu, %lu bytes, %s%s%s\r\n", 'A' + s, i->rec.version,
                       (unsigned long)i->rec.seq, (unsigned long)i->rec.size, how,
                       i->dropped ? ", dropped" : "", s == fw.running ? ", running" : "");
    }
}

static const console_cmd_t commands[] = {
#ifdef TEST_HANG
    {"hang",   "              TEST BUILD: stop feeding the watchdog", cmd_hang},
#endif
    {"status", "              uptime, clock, memory, serial errors, the relay, the USB power, the inputs, MQTT, settings", cmd_status},
    {"fw",     "              the two firmware slots, the loader, and how this start was chosen", cmd_fw},
    {"show",   "              the settings (never the passwords)", cmd_show},
    {"set",    "<name> <value> change a setting (see show for names)", cmd_set},
    {"relay",  "on|off        switch the relay (needs relay_control on)", cmd_relay},
    {"wifi",   "              set the WiFi network and password (asks; no echo)", cmd_wifi},
    {"save",   "              keep the settings after a restart", cmd_save},
    {"factory","              erase all settings (asks)", cmd_factory},
    {"dfu",    "              restart into the USB bootloader (for flashing)", cmd_dfu},
    {"reset",  "              restart", cmd_reset},
    {"webpass", "[new|off]    set the web password (or make a random one, or clear it)", cmd_webpass},
    {"mqtt",   "[off]         set the MQTT broker (asks; the password isn't shown), or turn MQTT off", cmd_mqtt},
#ifdef CMM_DEBUG
    {"module", "off           DEBUG BUILD: cut the module's power (a fault test)", cmd_module},
    {"modlog", "[go]         DEBUG BUILD: the last 4 KB to and from the module (secrets and payloads hidden); it stops after trouble, go records again", cmd_modlog},
#endif
};

/* ----------------------------------------------------------------- main -- */

static bool up30;   /* the crash count was cleared after 30 s up */

int main(void) {
    board_early();
    board_init();
    running = slot_of_addr(g_fw_id.link_addr);
    fwup_init(&fw, &fio, running);        /* reads and checks both slots (about 0.3 s) */
    loader_id();
    eeprom_init();
    origin = settings_load(&cfg);
    relay_follow();                        /* off at every start; PC0 enabled (released) if relay_control is on */
    usb_follow();                          /* the USB port's power as saved, before WiFi */
    inputs_follow();
    inputs_read();                         /* the first sample, taken as it is */
    mod_uart_init(cfg.module_baud);
    gateway_init(&net, &cfg);              /* also opens the controller's line */
    static const net_io_t io = {io_write, io_room, io_power, io_baud, io_data, io_closed, io_broker, NULL};
    net_init(&net, &io);
    net_configure(&net, cfg.wifi_ssid, cfg.wifi_pass, cfg.mbtcp_port, cfg.http_port, cfg.module_baud);
    net_start(&net, board_ms());
    uint8_t uid[12];
    board_uid(uid);
    ha_node_id(uid, node);
    proto_host(uid, host);
    proto_mac(uid, mac);
    wipe(uid, sizeof uid);
    uint32_t ba, bb;
    ident.boots = proto_boots(board_bkp_read(BKP_BOOTS_A), board_bkp_read(BKP_BOOTS_B), &ident.boots_lost, &ba, &bb);
    board_bkp_write(BKP_BOOTS_A, ba);
    board_bkp_write(BKP_BOOTS_B, bb);
    ident.host = host;
    ident.mac = mac;
    static const mqtt_io_t mio = {mq_open, mq_send, mq_close, NULL};
    mqtt_init(&mq, &mio);
    poll_init(&pl, poll_send, NULL);
    gateway_local_handler(poll_done);
    ha_init(&ha, node, cfg.mqtt_prefix);
    mqtt_apply();
    ident.loader = loader_version;
    start_how = start_read();
    ident.start = start_text(start_how);
    web_init(&net, &cfg, &mq, &pl, &ha, &rl, &inp, &ident, &fw, web_changed, relay_switch);

    RCC->AHB2ENR |= RCC_AHB2ENR_OTGFSEN;
    (void)RCC->AHB2ENR;
    NVIC_SetPriority(OTG_FS_IRQn, 2);
    tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    tusb_init(0, &dev_init);
    console_init(commands, sizeof commands / sizeof commands[0]);
    board_watchdog_start();          /* ~2 s; everything above may take longer (a stock erase) */

    for (;;) {
        board_watchdog_feed();
        if (!up30 && board_ms() >= 30000) {        /* 30 s up: not a crash (the loader's count) */
            board_bkp_write(BKP_CRASHES, 0);
            up30 = true;
        }
        uint8_t buf[256];
        size_t k;
        while ((k = mod_uart_read(buf, sizeof buf)) > 0) {
#ifdef CMM_DEBUG
            modlog_at(&mlog, board_ms());
            modlog_rx(&mlog, buf, k);
#endif
            net_rx(&net, buf, k, board_ms());
        }
        net_poll(&net, board_ms());
#ifdef CMM_DEBUG
        if (modlog_rx_in_data(&mlog) && !net_rx_in_data(&net)) modlog_rx_reset(&mlog);   /* net gave up on DATA */
#endif
        gateway_poll(board_ms());          /* poll's replies come from here */
        poll_tick(&pl, board_ms());
        inputs_read();                     /* ha then sends a debounced change */
        relay_mqtt();                      /* a command from MQTT; ha then sends the new state */
        usb_mqtt();                        /* ... and the USB power's */
        net_status_t ns;
        net_status(&net, &ns);
#ifdef CMM_DEBUG
        modlog_watch(&ns);
#endif
        cmm_fill(&ns);
        ha_tick(&ha, &mq, &pl, &rl, &inp, &cs, board_ms());  /* at most one message, sent by mqtt_poll */
        mqtt_poll(&mq, board_ms(), ns.state == NET_UP);
        web_poll(board_ms());
        fwup_poll(&fw, net_idle(&net), board_ms());   /* begin's erases, one sector a pass, the module idle */
        /* A restart releases the relay, which may stop the generator: a pending restart waits
         * until the relay is off (it may have been switched on since the install's checks). */
        if (web_restart_due(board_ms()) && !rl.on) restart_now();
        /* On trial and not confirmed after 3 minutes up: restart, so the loader counts another
         * attempt and, after the last, goes back to the old image. A new image that starts but
         * can't be reached so goes back by itself. It too waits while the relay is on. */
        if (fwup_trial_due(&fw, start_how, board_ms()) && !rl.on) {
            console_printf("on trial and not confirmed after 3 minutes: restarting\r\n");
            restart_now();
        }
        webpass_step();                     /* a slice of webpass's key, if one is being derived */
        leds(board_ms());
        tud_task();
        console_poll();
    }
}
