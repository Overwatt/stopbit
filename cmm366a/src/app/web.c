/* web.c — see web.h. Each client: its request is parsed as it arrives; once complete, the
 * reply is built and queued when net has room for it, the page (8 KB gzipped) in pieces; then
 * the connection is closed. */
#include "web.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "auth.h"
#include "board.h"
#include "gateway.h"
#include "http.h"
#include "ip4.h"
#include "rng.h"
#include "settings.h"
#include "version.h"
#include "web_page.h"
#include "wipe.h"

#define REPLY_MAX   1600         /* the longest reply but the page: /api/status, at most about
                                    1400 bytes with the MQTT, relay, USB and inputs blocks (net.h's
                                    NET_BROKER_KEEP leaves room for one) */
#define IDLE_MS     10000        /* a request not complete by then is dropped */
/* Send-queue room the page leaves for Modbus replies (net.h's NET_RESERVE). Without it the page
 * fills the queue and the gateway, finding no room for a reply, closes its client. */
#define RESERVE     NET_RESERVE

static net_t *w_net;
static cfg_t *w_cfg;
static const mqtt_t *w_mq;
static const poll_t *w_pl;
static const ha_t *w_ha;
static const relay_t *w_relay;
static const inputs_t *w_inputs;
static int (*w_relay_switch)(bool on);
static void (*w_changed)(void);
static auth_guard_t guard;
static uint32_t now;

static struct {
    bool     used, answered;
    uint16_t rport;
    uint32_t since;
    http_req_t req;
    const uint8_t *body;         /* the page, still to send */
    size_t   body_len, off;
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
    size_t at = put(out, cap, 0, "{\"fw\":");
    at = put_str(out, cap, at, FW_VERSION);
    at = put(out, cap, at, ",\"up\":%lu,\"pw\":%s,\"alarm\":%s,\"wifi\":{\"state\":\"%s\",\"rssi\":%d,\"ip\":",
             (unsigned long)(board_ms() / 1000), auth_is_set(w_cfg->web_key) ? "true" : "false",
             gateway_alarm() ? "true" : "false", wifi_state(&ns), ns.rssi);
    if (ns.ip) at = put_ip(out, cap, at, ns.ip); else at = put(out, cap, at, "null");
    at = put(out, cap, at, ",\"restarts\":%lu},\"gw\":{\"line\":\"%s\",\"requests\":%lu,\"replies\":%lu,\"exceptions\":%lu,"
             "\"timeouts\":%lu,\"bad\":%lu,\"busy\":%lu,\"refused\":%lu,\"last_ms\":%lu,\"max_ms\":%lu,\"avg_ms\":%lu},"
             "\"clients\":[",
             (unsigned long)ns.restarts, w_cfg->line == CFG_LINE_RS232 ? "rs232" : "rs485", (unsigned long)g.requests,
             (unsigned long)g.replies,
             (unsigned long)g.exceptions, (unsigned long)g.timeouts, (unsigned long)g.bad, (unsigned long)g.busy,
             (unsigned long)g.refused, (unsigned long)g.last_ms, (unsigned long)g.max_ms,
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
             w_cfg->rs485_turn_ms, w_cfg->mbtcp_port, w_cfg->http_port, auth_is_set(w_cfg->web_key) ? "true" : "false");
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

/* The password check every POST starts with. 0: good; else the HTTP status, with out filled. */
static int check(const http_req_t *r, char *out, size_t cap) {
    char pw[AUTH_MAX_LEN + 2] = "";
    http_form_get(r, "password", pw, sizeof pw);
    auth_result_t a = auth_check(&guard, w_cfg->web_salt, w_cfg->web_key, pw, now);
    wipe(pw, sizeof pw);
    if (a == AUTH_GOOD) return 0;
    if (a == AUTH_NOT_SET) return fail(out, cap, 409, "No web password is set. Set one over USB with webpass.");
    if (a == AUTH_LOCKED) {
        char m[80];
        uint32_t left = (guard.locked_until - now + 999) / 1000;
        snprintf(m, sizeof m, "Too many wrong passwords. Try again in %lu s.", (unsigned long)left);
        return fail(out, cap, 429, m);
    }
    return fail(out, cap, 403, "Wrong password.");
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

static int post_settings(void *ctx, const http_req_t *r, char *out, size_t cap) {
    (void)ctx;
    int c = check(r, out, cap);
    if (c) return c;
    static const char *const names[] = {"writers", "line", "rs485_baud", "rs485_format", "rs485_timeout_ms", "rs485_turn_ms",
                                        "mqtt_host", "mqtt_port", "mqtt_user", "mqtt_pass", "mqtt_prefix", "poll", "poll_s",
                                        "poll_unit", "relay_control", "input1", "input2", "usb_power"};
    static cfg_t t;                                     /* static: cfg_t is large for the stack */
    t = *w_cfg;
    bool any = false;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char v[ACL_TEXT], err[160];
        if (!http_form_get(r, names[i], v, sizeof v)) { wipe(v, sizeof v); continue; }
        if (!strcmp(names[i], "mqtt_pass") && !v[0]) continue;   /* an empty box keeps the password */
        bool ok = cfg_set(&t, names[i], v, err, sizeof err);
        wipe(v, sizeof v);                              /* it may hold the MQTT password */
        if (!ok) { wipe(&t, sizeof t); return fail(out, cap, 400, err); }
        any = true;
    }
    if (!any) { wipe(&t, sizeof t); return fail(out, cap, 400, "Nothing to change."); }
    int code = save_and_apply(&t, out, cap);
    wipe(&t, sizeof t);                                 /* it held the WiFi and MQTT passwords */
    return code;
}

static int post_password(void *ctx, const http_req_t *r, char *out, size_t cap) {
    (void)ctx;
    char a[AUTH_MAX_LEN + 2] = "", b[AUTH_MAX_LEN + 2] = "";
    http_form_get(r, "new", a, sizeof a);
    http_form_get(r, "new2", b, sizeof b);
    int code;
    uint8_t salt[16];
    static cfg_t t;
    if (strcmp(a, b)) code = fail(out, cap, 400, "The new passwords differ.");
    else if (strlen(a) < AUTH_MIN_LEN || strlen(a) > AUTH_MAX_LEN) code = fail(out, cap, 400, "A password has 8 to 64 characters.");
    else if ((code = check(r, out, cap)) != 0) {}
    else if (!rng_bytes(salt, sizeof salt)) code = fail(out, cap, 500, "The random number generator failed. Nothing changed.");
    else {
        t = *w_cfg;
        if (!auth_make(a, salt, t.web_salt, t.web_key)) code = fail(out, cap, 400, "A password has 8 to 64 characters.");
        else code = save_and_apply(&t, out, cap);
        wipe(&t, sizeof t);
    }
    wipe(a, sizeof a);                                  /* the new web password */
    wipe(b, sizeof b);
    return code;
}

/* POST /api/relay: state=on|off. The password first, as every POST; then the relay's rules. */
static int post_relay(void *ctx, const http_req_t *r, char *out, size_t cap) {
    (void)ctx;
    int c = check(r, out, cap);
    if (c) return c;
    char v[8] = "";
    http_form_get(r, "state", v, sizeof v);
    bool on = !strcmp(v, "on");
    if (!on && strcmp(v, "off")) return fail(out, cap, 400, "state: on or off");
    if (!w_relay_switch || w_relay_switch(on) != RELAY_DONE) return fail(out, cap, 409, "Relay control is off.");
    put(out, cap, 0, "{\"ok\":true,\"on\":%s}", w_relay->on ? "true" : "false");
    return 200;
}

/* The old routes behind the new callbacks, until Task 7 of the protocol plan. */
static int app_get(void *ctx, const char *path, char *out, size_t cap, bool *text)
{
    (void)text;
    if (!strcmp(path, "/api/status")) { status_json(ctx, out, cap); return 200; }
    if (!strcmp(path, "/api/settings")) { settings_json(ctx, out, cap); return 200; }
    if (!strcmp(path, "/api/password") || !strcmp(path, "/api/relay")) return fail(out, cap, 405, "method not allowed");
    return fail(out, cap, 404, "not found");
}
static int app_post(void *ctx, const http_req_t *r, char *out, size_t cap)
{
    if (!strcmp(r->path, "/api/settings")) return post_settings(ctx, r, out, cap);
    if (!strcmp(r->path, "/api/password")) return post_password(ctx, r, out, cap);
    if (!strcmp(r->path, "/api/relay")) return post_relay(ctx, r, out, cap);
    if (!strcmp(r->path, "/api/status")) return fail(out, cap, 405, "method not allowed");
    return fail(out, cap, 404, "not found");
}
static http_app_t app = {web_page, WEB_PAGE_LEN, app_get, app_post, NULL};

/* ------------------------------------------------------------ clients -- */

void web_init(net_t *net, cfg_t *cfg, const mqtt_t *mq, const poll_t *pl, const ha_t *ha, const relay_t *relay,
              const inputs_t *inputs, void (*changed)(void), int (*relay_switch)(bool on)) {
    w_net = net;
    w_cfg = cfg;
    w_mq = mq;
    w_pl = pl;
    w_ha = ha;
    w_relay = relay;
    w_inputs = inputs;
    w_changed = changed;
    w_relay_switch = relay_switch;
    memset(&guard, 0, sizeof guard);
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
    if (!wc[i].answered) http_req_feed(&wc[i].req, d, n);   /* after the answer: ignored */
}

void web_closed(uint16_t rport) {
    int i = find(rport);
    if (i >= 0) {
        wipe(&wc[i].req, sizeof wc[i].req);                   /* it may hold a password */
        wc[i].used = false;
    }
}

void web_poll(uint32_t now_ms) {
    now = now_ms;
    auth_tick(&guard, now_ms);
    static char out[REPLY_MAX];
    for (int i = 0; i < WEB_CLIENTS; i++) {
        if (!wc[i].used) continue;
        if (!wc[i].answered) {
            if (wc[i].req.state == HTTP_MORE) {
                if (now_ms - wc[i].since > IDLE_MS) { net_close(w_net, wc[i].rport); wc[i].answered = true; }
                continue;
            }
            if (net_room(w_net) < REPLY_MAX + RESERVE) continue;   /* wait for room, so no reply is half built */
            size_t len = http_respond(&app, &wc[i].req, out, sizeof out, &wc[i].body, &wc[i].body_len);
            wipe(&wc[i].req.buf, sizeof wc[i].req.buf);        /* the request may hold a password */
            wc[i].answered = true;
            wc[i].off = 0;
            if (!net_send(w_net, wc[i].rport, (const uint8_t *)out, len)) { net_close(w_net, wc[i].rport); continue; }
            if (!wc[i].body) net_close(w_net, wc[i].rport);
            continue;
        }
        if (wc[i].body && wc[i].off < wc[i].body_len) {         /* the page, as room allows */
            size_t room = net_room(w_net), k = wc[i].body_len - wc[i].off;
            room = room > RESERVE ? room - RESERVE : 0;
            if (room < 512 && room < k) continue;
            if (k > room) k = room;
            if (net_send(w_net, wc[i].rport, wc[i].body + wc[i].off, k)) wc[i].off += k;
            if (wc[i].off == wc[i].body_len) net_close(w_net, wc[i].rport);
        }
    }
}
