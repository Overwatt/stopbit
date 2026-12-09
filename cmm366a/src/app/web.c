/* web.c — see web.h. Each client: its request is parsed as it arrives; once complete, the
 * reply is built and queued when net has room for it, the page (8 KB gzipped) in pieces; then
 * the connection is closed. */
#include "web.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "gate.h"
#include "proto.h"
#include "board.h"
#include "gateway.h"
#include "http.h"
#include "ip4.h"
#include "rng.h"
#include "settings.h"
#include "slots.h"
#include "uart.h"
#include "version.h"
#include "web_page.h"
#include "wipe.h"

#define REPLY_MAX   1600         /* the longest reply but the page: /api/status, at most about
                                    1,365 bytes of body (4 clients, a 64-character broker host and
                                    a 64-character escaped username, counters at maximum, boots and
                                    boots_lost, the host, slot, trial and serial errors included)
                                    plus about 150 of headers: about 1,515 (net.h's NET_BROKER_KEEP
                                    leaves room for one) */
#define IDLE_MS     10000        /* a request not complete by then is dropped */
/* Send-queue room the page leaves for Modbus replies (net.h's NET_RESERVE). Without it the page
 * fills the queue and the gateway, finding no room for a reply, closes its client. */
#define RESERVE     NET_RESERVE
#define RESTART_MS  1500         /* after an install's or a rollback's reply, the restart */

static net_t *w_net;
static cfg_t *w_cfg;
static const mqtt_t *w_mq;
static const poll_t *w_pl;
static const ha_t *w_ha;
static const relay_t *w_relay;
static const inputs_t *w_inputs;
static int (*w_relay_switch)(bool on);
static void (*w_changed)(void);
static gate_t gate;
static const web_ident_t *w_id;
static char pbody[HTTP_REQ_MAX + 1];  /* a signed POST's body with a NUL: wiped after use */
static uint32_t now;
static fwup_t *w_fw;
static bool restart_pending;
static bool restart_came;        /* restart_at has come: due until the restart, however long the relay holds it */
static uint32_t restart_at;

static struct {
    bool     used, answered;
    bool     wait;               /* POST /install/begin: answered once the erase is done */
    bool     stream;             /* POST /install: the body goes to fwup as it arrives */
    bool     done;               /* ... and its outcome is ready to send: code and msg */
    bool     restart;            /* done: an install's OK; the restart's 1.5 s start once it is queued */
    uint16_t rport;
    uint32_t since;
    http_req_t req;
    const uint8_t *body;         /* the page, still to send */
    size_t   body_len, off;
    int      code;
    char     msg[160];           /* done: "ok slot=N\n", or a JSON error */
} wc[WEB_CLIENTS];

/* ---------------------------------------------------------------- JSON -- */

static size_t put(char *out, size_t cap, size_t at, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static size_t put(char *out, size_t cap, size_t at, const char *fmt, ...) {
    if (at >= cap) return at;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + at, cap - at, fmt, ap);
    va_end(ap);
    return n < 0 ? at : at + (size_t)n;
}
/* A JSON string of plain text: quotes, backslashes and controls escaped. */
static size_t put_str(char *out, size_t cap, size_t at, const char *s) {
    at = put(out, cap, at, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') at = put(out, cap, at, "\\%c", c);
        else if (c < 0x20) at = put(out, cap, at, "\\u%04x", c);
        else at = put(out, cap, at, "%c", c);
    }
    return put(out, cap, at, "\"");
}
static size_t put_ip(char *out, size_t cap, size_t at, uint32_t ip) {
    char t[16];
    ip4_fmt(ip, t);
    return put_str(out, cap, at, t);
}

static const char *wifi_state(const net_status_t *s) {
    switch (s->state) {
    case NET_UP:      return "up";
    case NET_JOINING: return s->no_ssid ? "unset" : "joining";
    case NET_RESTART: return "restarting";
    case NET_OFF:     return "off";
    default:          return "starting";
    }
}

/* The status's MQTT block: the session, the broker (shown here, never in the console's status),
 * discovery, and polling. */
static size_t mqtt_json(char *out, size_t cap, size_t at) {
    uint32_t t = board_ms();
    mqtt_status_t s;
    mqtt_status(w_mq, t, &s);
    bool up = s.state == MQTT_UP;
    at = put(out, cap, at, ",\"mqtt\":{\"on\":%s,\"up\":%s,\"state\":", w_cfg->mqtt_host[0] ? "true" : "false",
             up ? "true" : "false");
    at = put_str(out, cap, at, s.state == MQTT_WAIT && !w_mq->link ? "waiting for WiFi" : mqtt_state_text(s.state));
    at = put(out, cap, at, ",\"why\":");
    at = put_str(out, cap, at, mqtt_why_text(s.why));
    at = put(out, cap, at, ",\"retry\":%lu,\"broker\":", (unsigned long)(s.retry_ms + 999) / 1000);
    at = put_str(out, cap, at, w_cfg->mqtt_host);
    at = put(out, cap, at, ",\"port\":%u,\"user\":", w_cfg->mqtt_port);
    at = put_str(out, cap, at, w_cfg->mqtt_user);
    at = put(out, cap, at, ",\"node\":");
    at = put_str(out, cap, at, w_ha->node);
    unsigned sent, total;
    ha_progress(w_ha, &sent, &total);
    bool from_gw = w_cfg->poll == CFG_POLL_OFF, known, online;   /* the link: the gateway's view while polling is off */
    if (from_gw) gateway_link(t, &known, &online);
    else { known = w_pl->have || w_pl->fails >= POLL_OFFLINE_AFTER; online = w_pl->have && w_pl->online; }
    at = put(out, cap, at, ",\"published\":%lu,\"connects\":%lu,\"discovery\":%u,\"entities\":%u,"
             "\"poll\":{\"on\":%s,\"from\":\"%s\",\"online\":%s,\"known\":%s,\"age\":",
             (unsigned long)s.published, (unsigned long)s.connects,
             up ? sent : 0, total, w_pl->on ? "true" : "false", from_gw ? "gateway" : "poll",
             online ? "true" : "false", known ? "true" : "false");
    if (w_pl->have && !from_gw) at = put(out, cap, at, "%lu", (unsigned long)((t - w_pl->t_good) / 1000));
    else at = put(out, cap, at, "null");
    return put(out, cap, at, ",\"failed\":%lu}}", (unsigned long)w_pl->failed);
}

static void status_json(void *ctx, char *out, size_t cap) {
    (void)ctx;
    net_status_t ns;
    net_status(w_net, &ns);
    mb_stats_t g;
    uint8_t ncl;
    gateway_stats(&g, &ncl);
    uint32_t turned_away, replaced, idle_closed;
    gateway_counts(&turned_away, &replaced, &idle_closed);
    size_t at = put(out, cap, 0, "{\"fw\":");
    at = put_str(out, cap, at, FW_VERSION);
    bool trial = w_fw->running >= 0 && w_fw->running < SLOT_COUNT && !w_fw->info[w_fw->running].confirmed;
    at = put(out, cap, at, ",\"host\":");
    at = put_str(out, cap, at, w_id->host);
    at = put(out, cap, at, ",\"slot\":%d,\"trial\":%s,\"serial\":[%lu,%lu]", w_fw->running, trial ? "true" : "false",
             (unsigned long)mod_uart_errors(), (unsigned long)line_errors());
    at = put(out, cap, at, ",\"up\":%lu,\"boots\":%lu,\"boots_lost\":%s,\"pw\":%s,\"alarm\":%s,"
             "\"wifi\":{\"state\":\"%s\",\"rssi\":%d,\"ip\":",
             (unsigned long)(board_ms() / 1000), (unsigned long)w_id->boots, w_id->boots_lost ? "true" : "false",
             gate_is_set(w_cfg->web_key) ? "true" : "false",
             gateway_alarm() ? "true" : "false", wifi_state(&ns), ns.rssi);
    if (ns.ip) at = put_ip(out, cap, at, ns.ip); else at = put(out, cap, at, "null");
    at = put(out, cap, at, ",\"restarts\":%lu},\"gw\":{\"line\":\"%s\",\"requests\":%lu,\"replies\":%lu,\"exceptions\":%lu,"
             "\"timeouts\":%lu,\"bad\":%lu,\"busy\":%lu,\"refused\":%lu,\"turned_away\":%lu,\"replaced\":%lu,"
             "\"idle_closed\":%lu,\"last_ms\":%lu,\"max_ms\":%lu,\"avg_ms\":%lu},"
             "\"clients\":[",
             (unsigned long)ns.restarts, w_cfg->line == CFG_LINE_RS232 ? "rs232" : "rs485", (unsigned long)g.requests,
             (unsigned long)g.replies,
             (unsigned long)g.exceptions, (unsigned long)g.timeouts, (unsigned long)g.bad, (unsigned long)g.busy,
             (unsigned long)g.refused, (unsigned long)turned_away, (unsigned long)replaced, (unsigned long)idle_closed,
             (unsigned long)g.last_ms, (unsigned long)g.max_ms,
             (unsigned long)(g.replies ? g.total_ms / g.replies : 0));
    bool first = true;
    for (int i = 0; i < MB_CLIENTS; i++) {
        uint32_t ip;
        bool w;
        if (!gateway_client(i, &ip, &w)) continue;
        at = put(out, cap, at, "%s{\"ip\":", first ? "" : ",");
        at = put_ip(out, cap, at, ip);
        at = put(out, cap, at, ",\"write\":%s}", w ? "true" : "false");
        first = false;
    }
    at = put(out, cap, at, "],\"relay\":{\"control\":%s,\"on\":%s}", w_relay->control ? "true" : "false",
             w_relay->on ? "true" : "false");
    at = put(out, cap, at, ",\"usb\":{\"on\":%s}", w_cfg->usb_power == CFG_USB_ON ? "true" : "false");
    at = put(out, cap, at, ",\"inputs\":[");
    for (int i = 0; i < INPUTS; i++)
        at = put(out, cap, at, "%s{\"use\":\"%s\",\"closed\":%s,\"active\":%s}", i ? "," : "",
                 inputs_use_text(w_inputs->in[i].use), w_inputs->in[i].closed ? "true" : "false",
                 inputs_active(w_inputs, i) ? "true" : "false");
    at = put(out, cap, at, "]");
    at = mqtt_json(out, cap, at);
    put(out, cap, at, "}");
}

static const char *const FORMATS[] = {"8N1", "8E1", "8O1", "8N2"};

static void settings_json(void *ctx, char *out, size_t cap) {
    (void)ctx;
    size_t at = put(out, cap, 0, "{\"writers\":[");
    for (uint32_t i = 0; i < w_cfg->writers.n && i < ACL_MAX; i++) {
        char t[24];
        ip4_fmt(w_cfg->writers.e[i].ip, t);
        if (w_cfg->writers.e[i].bits != 32) snprintf(t + strlen(t), sizeof t - strlen(t), "/%u", w_cfg->writers.e[i].bits);
        at = put(out, cap, at, "%s", i ? "," : "");
        at = put_str(out, cap, at, t);
    }
    at = put(out, cap, at, "],\"line\":\"%s\",\"rs485_baud\":%lu,\"rs485_format\":\"%s\",\"rs485_timeout_ms\":%u,\"rs485_turn_ms\":%u,"
             "\"mbtcp_port\":%u,\"http_port\":%u,\"pw\":%s,\"mqtt_host\":",
             w_cfg->line == CFG_LINE_RS232 ? "rs232" : "rs485",
             (unsigned long)w_cfg->rs485_baud, FORMATS[w_cfg->rs485_format & 3], w_cfg->rs485_timeout_ms,
             w_cfg->rs485_turn_ms, w_cfg->mbtcp_port, w_cfg->http_port, gate_is_set(w_cfg->web_key) ? "true" : "false");
    at = put_str(out, cap, at, w_cfg->mqtt_host);
    at = put(out, cap, at, ",\"mqtt_port\":%u,\"mqtt_user\":", w_cfg->mqtt_port);
    at = put_str(out, cap, at, w_cfg->mqtt_user);
    at = put(out, cap, at, ",\"mqtt_pass_set\":%s,\"mqtt_prefix\":", w_cfg->mqtt_pass[0] ? "true" : "false");
    at = put_str(out, cap, at, w_cfg->mqtt_prefix);
    put(out, cap, at, ",\"poll\":\"%s\",\"poll_s\":%u,\"poll_unit\":%u,\"relay_control\":\"%s\",\"input1\":\"%s\",\"input2\":\"%s\","
        "\"usb_power\":\"%s\"}",
        w_cfg->poll == CFG_POLL_ON ? "on" : "off", w_cfg->poll_s, w_cfg->poll_unit, w_cfg->relay_control == CFG_RELAY_ON ? "on" : "off",
        inputs_use_text(w_cfg->input1), inputs_use_text(w_cfg->input2), w_cfg->usb_power == CFG_USB_ON ? "on" : "off");
}

static int fail(char *out, size_t cap, int code, const char *msg) {
    size_t at = put(out, cap, 0, "{\"ok\":false,\"error\":");
    at = put_str(out, cap, at, msg);
    put(out, cap, at, "}");
    return code;
}

/* A refused signature: the status, and the sentence into text. */
static int refusal(gate_result_t g, char *text, size_t cap) {
    if (g == GATE_NOT_SET) { snprintf(text, cap, "No web password is set. Set one over USB with webpass."); return 409; }
    if (g == GATE_LOCKED) {
        snprintf(text, cap, "Too many bad signatures. Try again in %lu s.", (unsigned long)gate_locked_s(&gate, now));
        return 429;
    }
    snprintf(text, cap, "Bad signature: sign in again.");
    return 401;
}

/* Client i's answer, for web_poll to send: 200 with text, or an error as JSON. */
static void outcome(int i, int code, const char *text) {
    wc[i].done = true;
    wc[i].code = code;
    if (code == 200) snprintf(wc[i].msg, sizeof wc[i].msg, "%s", text);
    else fail(wc[i].msg, sizeof wc[i].msg, code, text);
}

/* After an install's or a rollback's OK, until the restart, no other install or rollback (a
 * second begin would erase the image just installed). The restart waits for the relay (main). */
static const char *restarting(void) {
    return w_relay->on ? "The unit restarts once the relay is off." : "The unit is restarting.";
}

/* At the outcome. An install's OK is armed again when its reply is queued (web_poll); this time
 * stands if its client goes first. */
static void schedule_restart(void) {
    restart_pending = true;
    restart_at = now + RESTART_MS;
}

/* Latched once due: main calls this every pass, but holds the restart while the relay is on, and
 * the time difference would turn negative again after 2^31 ms (24.8 days). */
bool web_restart_due(uint32_t now_ms) {
    if (!restart_pending) return false;
    if (restart_came) return true;
    for (int i = 0; i < WEB_CLIENTS; i++)
        if (wc[i].used && wc[i].restart && !wc[i].answered) return false;   /* its reply waits for room */
    restart_came = (int32_t)(now_ms - restart_at) >= 0;
    return restart_came;
}

static int save_and_apply(const cfg_t *t, char *out, size_t cap) {
    settings_save_t r = settings_save(t);
    if (r == SETTINGS_SAVE_UNREAD) return fail(out, cap, 500, "Not saved: the settings memory could not be read. The settings in use are unchanged.");
    if (r != SETTINGS_SAVED) return fail(out, cap, 500, "Saving failed. The settings in use are unchanged.");
    *w_cfg = *t;
    if (w_changed) w_changed();
    put(out, cap, 0, "{\"ok\":true}");
    return 200;
}

static bool rnd(uint8_t *d, size_t n) { return rng_bytes(d, n); }

/* POST /api/config: name=value lines (cfg_apply_lines) and an optional mqtt_pass_enc line, all
 * or nothing; saved only if something changed. */
static int post_config(char *b, size_t len, const char *nonce, char *out, size_t cap) {
    static cfg_t t;
    static char pass[CFG_MQTT_PASS_MAX + 1];
    char err[160];
    int code;
    t = *w_cfg;
    int k = proto_take_mqtt_pass(b, &len, w_cfg->web_key, nonce, pass);
    if (k < 0) code = fail(out, cap, 400, "mqtt_pass_enc: the MQTT password must be 1 to 63 printable characters.");
    else if (!cfg_apply_lines(&t, b, len, err, sizeof err)) code = fail(out, cap, 400, err);
    else if (k == 1 && !cfg_set(&t, "mqtt_pass", pass, err, sizeof err)) code = fail(out, cap, 400, err);
    else if (!memcmp(&t, w_cfg, sizeof t)) { put(out, cap, 0, "{\"ok\":true}"); code = 200; }   /* nothing to save */
    else code = save_and_apply(&t, out, cap);
    wipe(pass, sizeof pass);
    wipe(&t, sizeof t);                                 /* it held the WiFi and MQTT passwords */
    return code;
}

/* POST /api/password: salt=.. and key=.. on two lines (Stopbit's form; "&" between them is taken
 * too), the new key under the old key's pad (proto_new_key). */
static int post_password(const char *b, size_t len, const char *nonce, char *out, size_t cap) {
    static cfg_t t;
    int code;
    t = *w_cfg;
    if (!proto_new_key(b, len, w_cfg->web_key, nonce, t.web_salt, t.web_key))
        code = fail(out, cap, 400, "Malformed password request.");
    else code = save_and_apply(&t, out, cap);
    wipe(&t, sizeof t);
    return code;
}

/* POST /api/relay: the body is exactly on or off; then the relay's rules (relay_control). */
static int post_relay(const char *b, size_t len, char *out, size_t cap) {
    bool on = len == 2 && !memcmp(b, "on", 2);
    if (!on && !(len == 3 && !memcmp(b, "off", 3))) return fail(out, cap, 400, "on or off");
    if (!w_relay_switch || w_relay_switch(on) != RELAY_DONE) return fail(out, cap, 409, "Relay control is off.");
    put(out, cap, 0, "{\"ok\":true,\"on\":%s}", w_relay->on ? "true" : "false");
    return 200;
}

static bool is(const char *a, const char *b) { return !strcmp(a, b); }

static int app_get(void *ctx, const char *path, char *out, size_t cap, bool *text) {
    (void)ctx;
    if (is(path, "/api/status")) { status_json(NULL, out, cap); return 200; }
    if (is(path, "/api/config")) { settings_json(NULL, out, cap); return 200; }
    if (is(path, "/api/settings"))
        return proto_settings_json(w_cfg, out, cap) ? 200 : fail(out, cap, 500, "reply too large");
    if (is(path, "/status")) {
        net_status_t ns;
        net_status(w_net, &ns);
        char slots[320];
        if (!fwup_slots_json(w_fw, slots, sizeof slots)) return fail(out, cap, 500, "reply too large");
        proto_status_t s = {FW_VERSION, w_id->host, w_id->mac, ns.ip, board_ms(), w_id->boots, w_fw->running,
                            slots, board_bkp_read(BKP_CRASHES), w_id->start, w_id->loader};
        return proto_status_json(&s, out, cap) ? 200 : fail(out, cap, 500, "reply too large");
    }
    if (is(path, "/api/library"))
        return fwup_library_json(w_fw, out, cap) ? 200 : fail(out, cap, 500, "reply too large");
    if (is(path, "/nonce")) {
        char n[33];
        if (!gate_nonce(&gate, rnd, n)) return fail(out, cap, 503, "The random number generator failed.");
        snprintf(out, cap, "%s\n", n);
        *text = true;
        return 200;
    }
    if (is(path, "/api/login")) { proto_login_json(gate_is_set(w_cfg->web_key), w_cfg->web_salt, out, cap); return 200; }
    if (is(path, "/api/hardware")) { proto_hardware_json(out, cap); return 200; }
    if (is(path, "/api/check") || is(path, "/api/password") || is(path, "/api/relay") || is(path, "/install") ||
        is(path, "/install/begin") || is(path, "/confirm") || is(path, "/rollback"))
        return fail(out, cap, 405, "Use a signed POST.");
    return fail(out, cap, 404, "not found");
}

static int app_post(void *ctx, const http_req_t *r, char *out, size_t cap, bool *text) {
    (void)ctx;
    const char *p = r->path;
    if (!is(p, "/api/check") && !is(p, "/api/config") && !is(p, "/api/password") && !is(p, "/api/relay") &&
        !is(p, "/confirm") && !is(p, "/rollback")) {
        bool get_only = is(p, "/api/status") || is(p, "/api/settings") || is(p, "/status") || is(p, "/nonce") ||
                        is(p, "/api/login") || is(p, "/api/hardware") || is(p, "/api/library");
        return get_only ? fail(out, cap, 405, "GET only.") : fail(out, cap, 404, "not found");
    }
    if (restart_pending && is(p, "/rollback")) return fail(out, cap, 409, restarting());   /* before the gate: no nonce used */
    char nonce[33];
    const uint8_t *b = r->buf + r->body_off;
    gate_result_t g = gate_check(&gate, w_cfg->web_key, "POST", p, r->x_auth, r->x_body, b, r->body_len, now, nonce);
    if (g != GATE_GOOD) {
        char m[80];
        int c = refusal(g, m, sizeof m);
        return fail(out, cap, c, m);
    }
    size_t len = r->body_len;
    memcpy(pbody, b, len);
    pbody[len] = 0;
    int code;
    if (is(p, "/api/check")) { put(out, cap, 0, "{\"ok\":true}"); code = 200; }
    else if (is(p, "/api/relay")) code = post_relay(pbody, len, out, cap);
    else if (is(p, "/api/password")) code = post_password(pbody, len, nonce, out, cap);
    else if (is(p, "/confirm")) {
        fwup_result_t f = fwup_confirm(w_fw);
        if (f == FWUP_OK) { put(out, cap, 0, "{\"ok\":true}"); code = 200; }
        else code = fail(out, cap, fwup_http(f), fwup_text(f));
    }
    else if (is(p, "/rollback")) {               /* "sha=<64 hex>", as the Manager sends it */
        char sha[65] = "";
        if ((len == 68 || (len == 69 && pbody[68] == '\n')) && !memcmp(pbody, "sha=", 4)) {
            memcpy(sha, pbody + 4, 64);
            sha[64] = 0;
        }
        fwup_result_t f = fwup_rollback(w_fw, sha, w_relay->on);
        if (f == FWUP_OK) {
            snprintf(out, cap, "ok slot=%d\n", 1 - w_fw->running);
            *text = true;
            code = 200;
            schedule_restart();
        } else code = fail(out, cap, fwup_http(f), fwup_text(f));
    }
    else code = post_config(pbody, len, nonce, out, cap);
    wipe(pbody, sizeof pbody);
    wipe(nonce, sizeof nonce);
    return code;
}

static http_app_t app = {web_page, WEB_PAGE_LEN, app_get, app_post, NULL};

static bool is_post(const http_req_t *r, const char *path) { return !strcmp(r->method, "POST") && !strcmp(r->path, path); }

/* POST /install/begin: signed, no body. The erase runs from main (fwup_poll); the answer waits
 * for it. True if the client now waits. */
static bool begin_install(int i) {
    if (restart_pending) { outcome(i, 409, restarting()); return false; }   /* before the gate: no nonce used */
    http_req_t *r = &wc[i].req;
    char nonce[33];
    gate_result_t g = gate_check(&gate, w_cfg->web_key, "POST", r->path, r->x_auth, r->x_body,
                                 r->buf + r->body_off, r->body_len, now, nonce);
    wipe(nonce, sizeof nonce);
    if (g != GATE_GOOD) {
        char m[80];
        int c = refusal(g, m, sizeof m);
        outcome(i, c, m);
        return false;
    }
    fwup_result_t f = fwup_begin(w_fw, w_relay->on);
    if (f != FWUP_OK) { outcome(i, fwup_http(f), fwup_text(f)); return false; }
    wc[i].wait = true;
    return true;
}

/* POST /install's headers are in: the MAC (the body's hash is checked at its end), then fwup.
 * The relay is checked again: it may have been switched on since /install/begin, and the
 * restart after the install would release it. */
static void stream_open(int i) {
    if (restart_pending) { outcome(i, 409, restarting()); return; }   /* before the gate: no nonce used */
    http_req_t *r = &wc[i].req;
    gate_result_t g = gate_check_mac(&gate, w_cfg->web_key, "POST", r->path, r->x_auth, r->x_body, now);
    if (g != GATE_GOOD) {
        char m[80];
        int c = refusal(g, m, sizeof m);
        outcome(i, c, m);
        return;
    }
    if (w_relay->on) { outcome(i, fwup_http(FWUP_RELAY), fwup_text(FWUP_RELAY)); return; }
    fwup_result_t f = fwup_start(w_fw, r->stream_len, r->x_body, now);
    if (f != FWUP_OK) { outcome(i, fwup_http(f), fwup_text(f)); return; }
    wc[i].stream = true;
}

/* Body bytes of POST /install. At its end: "ok slot=N", and the restart. */
static void stream(int i, const uint8_t *d, size_t n) {
    fwup_result_t f = fwup_write(w_fw, d, n, now);
    if (f == FWUP_MORE) return;
    wc[i].stream = false;
    if (f != FWUP_OK) { outcome(i, fwup_http(f), fwup_text(f)); return; }
    char t[16];
    snprintf(t, sizeof t, "ok slot=%d\n", w_fw->slot);
    outcome(i, 200, t);
    wc[i].restart = true;
    schedule_restart();
}

/* ------------------------------------------------------------ clients -- */

void web_init(net_t *net, cfg_t *cfg, const mqtt_t *mq, const poll_t *pl, const ha_t *ha, const relay_t *relay,
              const inputs_t *inputs, const web_ident_t *id, fwup_t *fw, void (*changed)(void),
              int (*relay_switch)(bool on)) {
    w_net = net;
    w_cfg = cfg;
    w_mq = mq;
    w_pl = pl;
    w_ha = ha;
    w_relay = relay;
    w_inputs = inputs;
    w_id = id;
    w_fw = fw;
    restart_pending = restart_came = false;
    w_changed = changed;
    w_relay_switch = relay_switch;
    memset(&gate, 0, sizeof gate);
    memset(wc, 0, sizeof wc);
}

static int find(uint16_t rport) {
    for (int i = 0; i < WEB_CLIENTS; i++)
        if (wc[i].used && wc[i].rport == rport) return i;
    return -1;
}

void web_data(uint16_t rport, const uint8_t *d, size_t n, uint32_t now_ms) {
    now = now_ms;
    int i = find(rport);
    if (i < 0) {
        for (i = 0; i < WEB_CLIENTS && wc[i].used; i++) {}
        if (i == WEB_CLIENTS) { net_close(w_net, rport); return; }
        memset(&wc[i], 0, sizeof wc[i]);
        wc[i].used = true;
        wc[i].rport = rport;
        wc[i].since = now_ms;
        http_req_init(&wc[i].req);
    }
    if (wc[i].answered || wc[i].done) return;              /* after the answer: ignored */
    if (wc[i].stream) { stream(i, d, n); return; }
    uint16_t before = wc[i].req.n;
    if (http_req_feed(&wc[i].req, d, n) != HTTP_STREAM) return;
    size_t took = (size_t)(wc[i].req.n - before);           /* the rest of d is body, not buffered */
    stream_open(i);
    if (!wc[i].stream) return;
    stream(i, wc[i].req.buf + wc[i].req.body_off, (size_t)(wc[i].req.n - wc[i].req.body_off));
    if (wc[i].stream && took < n) stream(i, d + took, n - took);
}

void web_closed(uint16_t rport) {
    int i = find(rport);
    if (i >= 0) {
        if (wc[i].stream) fwup_abort(w_fw);   /* the image stopped coming: its slot keeps no record */
        wipe(&wc[i].req, sizeof wc[i].req);                   /* it may hold a password */
        wc[i].used = false;
    }
}

void web_poll(uint32_t now_ms) {
    now = now_ms;
    gate_tick(&gate, now_ms);
    static char out[REPLY_MAX];
    for (int i = 0; i < WEB_CLIENTS; i++) {
        if (!wc[i].used) continue;
        if (!wc[i].answered) {
            if (wc[i].stream) {                                /* POST /install: its body is on its way */
                if (w_fw->state == FWUP_WRITE) continue;
                wc[i].stream = false;                          /* dropped by fwup_poll: it stalled */
                outcome(i, fwup_http(FWUP_STALLED), fwup_text(FWUP_STALLED));
            }
            if (wc[i].wait) {                                  /* POST /install/begin: the erase */
                if (w_fw->state == FWUP_ERASE) continue;
                wc[i].wait = false;
                if (w_fw->state != FWUP_IDLE) {               /* READY, or WRITE already: erased */
                    char t[16];
                    snprintf(t, sizeof t, "ok slot=%d\n", w_fw->slot);
                    outcome(i, 200, t);
                } else outcome(i, fwup_http(FWUP_FLASH), fwup_text(FWUP_FLASH));   /* an erase failed */
            }
            if (!wc[i].done) {
                if (wc[i].req.state == HTTP_MORE) {
                    if (now_ms - wc[i].since > IDLE_MS) { net_close(w_net, wc[i].rport); wc[i].answered = true; }
                    continue;
                }
                if (wc[i].req.state == HTTP_READY && is_post(&wc[i].req, "/install/begin") && begin_install(i)) continue;
            }
            if (net_room(w_net) < REPLY_MAX + RESERVE) continue;   /* wait for room, so no reply is half built */
            size_t len = wc[i].done
                ? http_reply(out, sizeof out, wc[i].code, wc[i].code == 200 ? "text/plain; charset=utf-8" : "application/json", wc[i].msg)
                : http_respond(&app, &wc[i].req, out, sizeof out, &wc[i].body, &wc[i].body_len);
            wipe(&wc[i].req.buf, sizeof wc[i].req.buf);        /* the request may hold a password */
            wc[i].answered = true;
            wc[i].off = 0;
            if (!net_send(w_net, wc[i].rport, (const uint8_t *)out, len)) { net_close(w_net, wc[i].rport); continue; }
            if (wc[i].restart) restart_at = now_ms + RESTART_MS;   /* the install's OK is queued: 1.5 s from now */
            if (!wc[i].body) net_finish(w_net, wc[i].rport);   /* the browser closes its end (Connection: close) */
            continue;
        }
        if (wc[i].body && wc[i].off < wc[i].body_len) {         /* the page, as room allows */
            size_t room = net_room(w_net), k = wc[i].body_len - wc[i].off;
            room = room > RESERVE ? room - RESERVE : 0;
            if (room < 512 && room < k) continue;
            if (k > room) k = room;
            if (net_send(w_net, wc[i].rport, wc[i].body + wc[i].off, k)) wc[i].off += k;
            if (wc[i].off == wc[i].body_len) net_finish(w_net, wc[i].rport);
        }
    }
}
