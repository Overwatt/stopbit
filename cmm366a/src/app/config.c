/* config.c — see config.h. Pure C; tests/test_config.c. */
#include "config.h"
#include <stdio.h>
#include <string.h>
#include "wipe.h"

#define PAYLOAD_V1  (33 + 65 + 16 + 32 + 4 + ACL_MAX * 6 + 4 + 1 + 2 + 2 + 2 + 2 + 4)
#define PAYLOAD_V2  (PAYLOAD_V1 + 65 + 2 + 65 + 65 + 33 + 2 + 1)
#define PAYLOAD_V3  (PAYLOAD_V2 + 1)
#define PAYLOAD_V4  (PAYLOAD_V3 + 1)
#define PAYLOAD_V5  (PAYLOAD_V4 + 2)
#define PAYLOAD_V6  (PAYLOAD_V5 + 1)
#define PAYLOAD_V7  (PAYLOAD_V6 + 1)
#define PAYLOAD_V8  (PAYLOAD_V7 + 32)
#define HDR_LEN     12
_Static_assert(PAYLOAD_V1 == 215, "project 1's slots");
_Static_assert(PAYLOAD_V2 == 448, "project 2's slots");
_Static_assert(PAYLOAD_V3 == 449, "the RS232 option's slots");
_Static_assert(PAYLOAD_V4 == 450, "the relay's slots");
_Static_assert(PAYLOAD_V5 == 452, "the inputs' slots");
_Static_assert(PAYLOAD_V6 == 453, "polling off's slots");
_Static_assert(PAYLOAD_V7 == 454, "the USB power's slots");
_Static_assert(HDR_LEN + PAYLOAD_V8 + 4 <= CFG_SLOT_SIZE, "a version 8 slot fits");
static const uint8_t ZERO32[32];    /* version 7's web hash, as version 8 writes it */

static const uint32_t bauds[] = { 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200 };
static const char *const formats[] = { "8N1", "8E1", "8O1", "8N2" };
static const char *const lines[] = { "rs485", "rs232" };
static const char *const relays[] = { "off", "on" };
static const char *const input_uses[] = { "off", "closed", "open" };
static const char *const polls[] = { "off", "on" };                /* CFG_POLL_OFF, CFG_POLL_ON */
static const char *const usbs[] = { "off", "on" };                 /* CFG_USB_OFF, CFG_USB_ON */

void cfg_defaults(cfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->line = CFG_LINE_RS485; c->rs485_baud = 9600; c->rs485_format = CFG_8N1;
    c->rs485_timeout_ms = 1000; c->rs485_turn_ms = 0;
    c->mbtcp_port = 502; c->http_port = 80; c->module_baud = 115200;
    c->mqtt_port = 1883;
    strcpy(c->mqtt_prefix, "homeassistant");
    c->poll_s = 5; c->poll_unit = 1;
    c->relay_control = CFG_RELAY_OFF;
    c->input1 = CFG_INPUT_OFF; c->input2 = CFG_INPUT_OFF;
    c->poll = CFG_POLL_ON;
    c->usb_power = CFG_USB_OFF;
}

/* NUL within the array, printable ASCII, no commas (the module's AT commands are comma-separated). */
static bool str_ok(const char *s, size_t cap, size_t min, size_t max)
{
    size_t n = 0;
    while (n < cap && s[n]) {
        if (s[n] < 0x20 || s[n] > 0x7E || s[n] == ',') return false;
        n++;
    }
    return n < cap && n >= min && n <= max;
}

static bool pass_ok(const char *s, size_t cap)
{
    if (!str_ok(s, cap, 0, CFG_PASS_MAX)) return false;
    size_t n = strlen(s);
    return n == 0 || n >= 8;
}

static bool alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

/* A host name or IPv4 address as the module's AT+CIPSTART takes it: no commas, no spaces. */
static bool host_ok(const char *s)
{
    size_t n = strlen(s);
    if (n > CFG_HOST_MAX) return false;
    for (size_t i = 0; i < n; i++) if (!alnum(s[i]) && s[i] != '.' && s[i] != '-') return false;
    return true;
}

/* A login field: printable ASCII (it travels inside the MQTT packet, never in an AT command). */
static bool login_ok(const char *s)
{
    size_t n = strlen(s);
    if (n > CFG_USER_MAX) return false;
    for (size_t i = 0; i < n; i++) if (s[i] < 0x20 || s[i] > 0x7E) return false;
    return true;
}

/* An MQTT topic prefix: no wildcards, no empty levels. */
static bool prefix_ok(const char *s)
{
    size_t n = strlen(s);
    if (n < 1 || n > CFG_PREFIX_MAX || s[0] == '/' || s[n - 1] == '/' || strstr(s, "//")) return false;
    for (size_t i = 0; i < n; i++) if (!alnum(s[i]) && s[i] != '_' && s[i] != '-' && s[i] != '/') return false;
    return true;
}

/* A text field read from a slot: its NUL within the array, then ok(). */
static bool field_ok(const char *s, size_t cap, bool (*ok)(const char *))
{
    return memchr(s, 0, cap) && ok(s);
}

bool cfg_valid(const cfg_t *c)
{
    if (!str_ok(c->wifi_ssid, sizeof c->wifi_ssid, 0, CFG_SSID_MAX)) return false;
    if (!pass_ok(c->wifi_pass, sizeof c->wifi_pass)) return false;
    if (!acl_valid(&c->writers)) return false;
    for (uint32_t i = 0; i < c->writers.n; i++) if (!c->writers.e[i].write) return false;
    bool b = false;
    for (size_t i = 0; i < sizeof bauds / sizeof *bauds; i++) if (c->rs485_baud == bauds[i]) b = true;
    if (!b || c->rs485_format > CFG_8N2 || c->line > CFG_LINE_RS232 || c->relay_control > CFG_RELAY_ON) return false;
    if (c->input1 > CFG_INPUT_OPEN || c->input2 > CFG_INPUT_OPEN) return false;
    if (c->poll > CFG_POLL_ON || c->usb_power > CFG_USB_ON) return false;
    if (c->rs485_timeout_ms < 50 || c->rs485_timeout_ms > 5000 || c->rs485_turn_ms > 1000) return false;
    if (c->mbtcp_port == 0 || c->http_port == 0 || c->mbtcp_port == c->http_port) return false;
    if (c->module_baud != 115200 && c->module_baud != 460800) return false;
    if (!field_ok(c->mqtt_host, sizeof c->mqtt_host, host_ok) || c->mqtt_port == 0) return false;
    if (!field_ok(c->mqtt_user, sizeof c->mqtt_user, login_ok) || !field_ok(c->mqtt_pass, sizeof c->mqtt_pass, login_ok)) return false;
    if (!field_ok(c->mqtt_prefix, sizeof c->mqtt_prefix, prefix_ok)) return false;
    return c->poll_s >= 1 && c->poll_s <= 3600 && c->poll_unit >= 1 && c->poll_unit <= 247;
}

uint32_t cfg_crc32(const void *d, size_t n)
{
    const uint8_t *p = d;
    uint32_t crc = 0xFFFFFFFFu;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

/* Little-endian writer and reader over a byte buffer. */
static uint8_t *put_u8(uint8_t *p, uint8_t v)   { *p++ = v; return p; }
static uint8_t *put_u16(uint8_t *p, uint16_t v) { *p++ = (uint8_t)v; *p++ = (uint8_t)(v >> 8); return p; }
static uint8_t *put_u32(uint8_t *p, uint32_t v) { p = put_u16(p, (uint16_t)v); return put_u16(p, (uint16_t)(v >> 16)); }
static uint8_t *put_bytes(uint8_t *p, const void *s, size_t n) { memcpy(p, s, n); return p + n; }
/* A string field: the text and its NUL, then zeros to the full width, whatever follows the NUL in RAM. */
static uint8_t *put_str(uint8_t *p, const char *s, size_t cap)
{
    size_t n = strnlen(s, cap - 1);
    memset(p, 0, cap);
    memcpy(p, s, n);
    return p + cap;
}
static uint8_t get_u8(const uint8_t **p)   { return *(*p)++; }
static uint16_t get_u16(const uint8_t **p) { uint16_t v = (uint16_t)(*p)[0] | (uint16_t)((*p)[1] << 8); *p += 2; return v; }
static uint32_t get_u32(const uint8_t **p) { uint32_t lo = get_u16(p); return lo | ((uint32_t)get_u16(p) << 16); }
static void get_bytes(const uint8_t **p, void *d, size_t n) { memcpy(d, *p, n); *p += n; }

void cfg_encode(const cfg_t *c, uint32_t seq, uint8_t out[CFG_SLOT_SIZE])
{
    memset(out, 0xFF, CFG_SLOT_SIZE);
    uint8_t *p = out;
    p = put_u32(p, CFG_MAGIC); p = put_u16(p, CFG_VERSION); p = put_u16(p, PAYLOAD_V8); p = put_u32(p, seq);
    p = put_str(p, c->wifi_ssid, sizeof c->wifi_ssid);
    p = put_str(p, c->wifi_pass, sizeof c->wifi_pass);
    p = put_bytes(p, c->web_salt, sizeof c->web_salt);
    p = put_bytes(p, ZERO32, sizeof ZERO32);      /* older firmware: no web password */
    p = put_u32(p, c->writers.n);
    for (int i = 0; i < ACL_MAX; i++) {
        p = put_u32(p, c->writers.e[i].ip); p = put_u8(p, c->writers.e[i].bits); p = put_u8(p, c->writers.e[i].write);
    }
    p = put_u32(p, c->rs485_baud); p = put_u8(p, c->rs485_format);
    p = put_u16(p, c->rs485_timeout_ms); p = put_u16(p, c->rs485_turn_ms);
    p = put_u16(p, c->mbtcp_port); p = put_u16(p, c->http_port);
    p = put_u32(p, c->module_baud);
    p = put_str(p, c->mqtt_host, sizeof c->mqtt_host); p = put_u16(p, c->mqtt_port);
    p = put_str(p, c->mqtt_user, sizeof c->mqtt_user);
    p = put_str(p, c->mqtt_pass, sizeof c->mqtt_pass);
    p = put_str(p, c->mqtt_prefix, sizeof c->mqtt_prefix);
    p = put_u16(p, c->poll_s); p = put_u8(p, c->poll_unit); p = put_u8(p, c->line);
    p = put_u8(p, c->relay_control);
    p = put_u8(p, c->input1); p = put_u8(p, c->input2);
    p = put_u8(p, c->poll);
    p = put_u8(p, c->usb_power);
    p = put_bytes(p, c->web_key, sizeof c->web_key);
    put_u32(p, cfg_crc32(out, HDR_LEN + PAYLOAD_V8));
}

bool cfg_decode(const uint8_t in[CFG_SLOT_SIZE], cfg_t *c, uint32_t *seq)
{
    const uint8_t *p = in;
    if (get_u32(&p) != CFG_MAGIC) return false;
    uint16_t ver = get_u16(&p), len = get_u16(&p);
    /* Versions 1 and 2 have exact lengths. From 3 on, fields are only ever appended, and
     * existing ones keep their meaning and valid values (a widened value fails cfg_valid and
     * loses the slot). A later version's slot is read for the fields this firmware knows, the
     * rest ignored, as long as its CRC lies within the slot. */
    if (!((ver == 1 && len == PAYLOAD_V1) || (ver == 2 && len == PAYLOAD_V2) ||
          (ver >= 3 && len >= (ver == 3 ? PAYLOAD_V3 : ver == 4 ? PAYLOAD_V4 : ver == 5 ? PAYLOAD_V5 :
                               ver == 6 ? PAYLOAD_V6 : ver == 7 ? PAYLOAD_V7 : PAYLOAD_V8) &&
           HDR_LEN + (size_t)len + 4 <= CFG_SLOT_SIZE))) return false;
    uint32_t s = get_u32(&p);
    const uint8_t *q = in + HDR_LEN + len;
    if (get_u32(&q) != cfg_crc32(in, HDR_LEN + (size_t)len)) return false;
    cfg_t t;
    cfg_defaults(&t);                   /* an older slot leaves what it lacks at these */
    get_bytes(&p, t.wifi_ssid, sizeof t.wifi_ssid);
    get_bytes(&p, t.wifi_pass, sizeof t.wifi_pass);
    get_bytes(&p, t.web_salt, sizeof t.web_salt);
    uint8_t old_hash[32];
    get_bytes(&p, old_hash, sizeof old_hash);   /* version 7's web hash: never a key */
    wipe(old_hash, sizeof old_hash);
    t.writers.n = get_u32(&p);
    for (int i = 0; i < ACL_MAX; i++) {
        t.writers.e[i].ip = get_u32(&p); t.writers.e[i].bits = get_u8(&p); t.writers.e[i].write = get_u8(&p);
    }
    t.rs485_baud = get_u32(&p); t.rs485_format = get_u8(&p);
    t.rs485_timeout_ms = get_u16(&p); t.rs485_turn_ms = get_u16(&p);
    t.mbtcp_port = get_u16(&p); t.http_port = get_u16(&p);
    t.module_baud = get_u32(&p);
    if (ver >= 2) {
        get_bytes(&p, t.mqtt_host, sizeof t.mqtt_host); t.mqtt_port = get_u16(&p);
        get_bytes(&p, t.mqtt_user, sizeof t.mqtt_user);
        get_bytes(&p, t.mqtt_pass, sizeof t.mqtt_pass);
        get_bytes(&p, t.mqtt_prefix, sizeof t.mqtt_prefix);
        t.poll_s = get_u16(&p); t.poll_unit = get_u8(&p);
    }
    if (ver >= 3) t.line = get_u8(&p);
    if (ver >= 4) t.relay_control = get_u8(&p);
    if (ver >= 5) { t.input1 = get_u8(&p); t.input2 = get_u8(&p); }
    if (ver >= 6) t.poll = get_u8(&p);
    if (ver >= 7) t.usb_power = get_u8(&p);
    if (ver >= 8) get_bytes(&p, t.web_key, sizeof t.web_key);
    else memset(t.web_salt, 0, sizeof t.web_salt);   /* the key stays zero: no web password */
    bool ok = cfg_valid(&t);
    if (ok) { *c = t; *seq = s; }
    wipe(&t, sizeof t);                 /* it held the WiFi and MQTT passwords */
    return ok;
}

/* Which valid slot is newer: 0, 1, or -1 for neither (serial-number arithmetic on seq). */
static int newest(bool va, uint32_t sa, bool vb, uint32_t sb)
{
    if (va && (!vb || (int32_t)(sa - sb) >= 0)) return 0;
    return vb ? 1 : -1;
}

int cfg_pick(const uint8_t a[CFG_SLOT_SIZE], const uint8_t b[CFG_SLOT_SIZE], cfg_t *c, uint32_t *seq)
{
    cfg_t ca, cb; uint32_t sa = 0, sb = 0;
    bool va = cfg_decode(a, &ca, &sa), vb = cfg_decode(b, &cb, &sb);
    int r = newest(va, sa, vb, sb);
    if (r == 0) { *c = ca; *seq = sa; }
    else if (r == 1) { *c = cb; *seq = sb; }
    else { cfg_defaults(c); *seq = 0; }
    wipe(&ca, sizeof ca);               /* they held the WiFi and MQTT passwords */
    wipe(&cb, sizeof cb);
    return r;
}

/* One decode copy rather than cfg_pick's two: this runs under the page's deepest stack. */
int cfg_save_slot(const uint8_t a[CFG_SLOT_SIZE], const uint8_t b[CFG_SLOT_SIZE], uint32_t *next)
{
    cfg_t t; uint32_t sa = 0, sb = 0;
    bool va = cfg_decode(a, &t, &sa), vb = cfg_decode(b, &t, &sb);
    wipe(&t, sizeof t);                 /* it held the WiFi and MQTT passwords */
    int r = newest(va, sa, vb, sb);
    *next = r == 0 ? sa + 1 : r == 1 ? sb + 1 : 1;
    return r == 0 ? 1 : 0;
}

static bool fail(char *err, size_t n, const char *msg)
{
    if (err && n) snprintf(err, n, "%s", msg);
    return false;
}

/* Whole-string decimal, no sign, no spaces, at most 9 digits. */
static bool num(const char *s, uint32_t *v)
{
    size_t n = strlen(s);
    if (n == 0 || n > 9) return false;
    uint32_t x = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        x = x * 10 + (uint32_t)(s[i] - '0');
    }
    *v = x;
    return true;
}

/* Comma-separated addresses or subnets -> acl text with every entry "write". */
static bool writers_set(cfg_t *t, const char *value, char *err, size_t errlen)
{
    char text[ACL_TEXT + 64];
    size_t used = 0;
    acl_t a;
    memset(&a, 0, sizeof a);
    text[0] = 0;
    if (strcmp(value, "none") != 0 && value[0] != 0) {
        const char *p = value;
        for (;;) {
            while (*p == ' ') p++;
            char tok[24];
            size_t n = 0;
            while (*p && *p != ',' && *p != ' ') {
                if (n >= 20 || !((*p >= '0' && *p <= '9') || *p == '.' || *p == '/'))
                    return fail(err, errlen, "writers: use addresses like 192.0.2.10 or subnets like 192.0.2.0/24, comma separated");
                tok[n++] = *p++;
            }
            tok[n] = 0;
            while (*p == ' ') p++;
            if (n == 0 || (*p && *p != ','))
                return fail(err, errlen, "writers: use addresses like 192.0.2.10 or subnets like 192.0.2.0/24, comma separated");
            if (used + n + 9 >= sizeof text) return fail(err, errlen, "writers: too many entries");
            used += (size_t)snprintf(text + used, sizeof text - used, "%s%s write", used ? ", " : "", tok);
            if (!*p) break;
            p++;
        }
        if (!acl_parse(&a, text)) return fail(err, errlen, "writers: bad address or subnet, or more than 8 entries");
    }
    t->writers = a;
    return true;
}

static bool text_set(char *dst, size_t cap, const char *v, bool is_pass, char *err, size_t errlen)
{
    size_t max = cap - 1;
    if (strlen(v) > max) return fail(err, errlen, is_pass ? "wifi_pass: at most 64 characters" : "wifi_ssid: at most 32 characters");
    if (!str_ok(v, strlen(v) + 1, 0, max)) return fail(err, errlen, "only printable ASCII, no commas");
    if (is_pass && v[0] && strlen(v) < 8) return fail(err, errlen, "wifi_pass: 8 to 64 characters, or empty for an open network");
    memset(dst, 0, cap);                /* no tail of the old value */
    memcpy(dst, v, strlen(v));
    return true;
}

/* A text setting: the whole value checked, then copied with no tail of the old one. */
static bool text_put(char *dst, size_t cap, const char *v, bool (*ok)(const char *))
{
    size_t n = strlen(v);
    if (n >= cap || !ok(v)) return false;
    memset(dst, 0, cap);
    memcpy(dst, v, n);
    return true;
}

/* cfg_set's work, on a copy. */
static bool set_into(cfg_t *t, const char *name, const char *value, char *err, size_t errlen)
{
    uint32_t v;
    if (err && errlen) err[0] = 0;
    if (!name || !value) return fail(err, errlen, "missing name or value");
    if (!strcmp(name, "writers")) {
        if (!writers_set(t, value, err, errlen)) return false;
    } else if (!strcmp(name, "rs485_format")) {
        int i;
        for (i = 0; i < 4 && strcmp(value, formats[i]); i++) ;
        if (i == 4) return fail(err, errlen, "rs485_format: one of 8N1 8E1 8O1 8N2");
        t->rs485_format = (uint8_t)i;
    } else if (!strcmp(name, "line")) {
        int i;
        for (i = 0; i < 2 && strcmp(value, lines[i]); i++) ;
        if (i == 2) return fail(err, errlen, "line: rs485 or rs232");
        t->line = (uint8_t)i;
    } else if (!strcmp(name, "relay_control")) {
        int i;
        for (i = 0; i < 2 && strcmp(value, relays[i]); i++) ;
        if (i == 2) return fail(err, errlen, "relay_control: off or on");
        t->relay_control = (uint8_t)i;
    } else if (!strcmp(name, "input1") || !strcmp(name, "input2")) {
        bool one = !strcmp(name, "input1");
        int i;
        for (i = 0; i < 3 && strcmp(value, input_uses[i]); i++) ;
        if (i == 3) return fail(err, errlen, one ? "input1: off, closed or open" : "input2: off, closed or open");
        if (one) t->input1 = (uint8_t)i; else t->input2 = (uint8_t)i;
    } else if (!strcmp(name, "poll")) {
        int i;
        for (i = 0; i < 2 && strcmp(value, polls[i]); i++) ;
        if (i == 2) return fail(err, errlen, "poll: on or off");
        t->poll = (uint8_t)i;
    } else if (!strcmp(name, "usb_power")) {
        int i;
        for (i = 0; i < 2 && strcmp(value, usbs[i]); i++) ;
        if (i == 2) return fail(err, errlen, "usb_power: on or off");
        t->usb_power = (uint8_t)i;
    } else if (!strcmp(name, "wifi_ssid")) {
        if (!text_set(t->wifi_ssid, sizeof t->wifi_ssid, value, false, err, errlen)) return false;
    } else if (!strcmp(name, "wifi_pass")) {
        if (!text_set(t->wifi_pass, sizeof t->wifi_pass, value, true, err, errlen)) return false;
    } else if (!strcmp(name, "mqtt_host")) {
        if (!text_put(t->mqtt_host, sizeof t->mqtt_host, value, host_ok))
            return fail(err, errlen, "mqtt_host: at most 64 characters: letters, digits, dots and dashes (empty turns MQTT off)");
    } else if (!strcmp(name, "mqtt_user")) {
        if (!text_put(t->mqtt_user, sizeof t->mqtt_user, value, login_ok))
            return fail(err, errlen, "mqtt_user: at most 64 printable characters");
    } else if (!strcmp(name, "mqtt_pass")) {
        if (!text_put(t->mqtt_pass, sizeof t->mqtt_pass, value, login_ok))
            return fail(err, errlen, "mqtt_pass: at most 64 printable characters");
    } else if (!strcmp(name, "mqtt_prefix")) {
        if (!text_put(t->mqtt_prefix, sizeof t->mqtt_prefix, value, prefix_ok))
            return fail(err, errlen, "mqtt_prefix: 1 to 32 characters: letters, digits, _ - and / (not first, last or twice in a row)");
    } else if (!strcmp(name, "mqtt_port") || !strcmp(name, "poll_s") || !strcmp(name, "poll_unit")) {
        bool port = !strcmp(name, "mqtt_port"), ps = !strcmp(name, "poll_s");
        uint32_t hi = port ? 65535 : ps ? 3600 : 247;
        if (!num(value, &v) || v < 1 || v > hi)             /* checked before any narrowing */
            return fail(err, errlen, port ? "mqtt_port: 1 to 65535" : ps ? "poll_s: 1 to 3600" : "poll_unit: 1 to 247");
        if (port) t->mqtt_port = (uint16_t)v;
        else if (ps) t->poll_s = (uint16_t)v;
        else t->poll_unit = (uint8_t)v;
    } else {
        if (!strcmp(name, "rs485_baud") || !strcmp(name, "rs485_timeout_ms") || !strcmp(name, "rs485_turn_ms") ||
            !strcmp(name, "mbtcp_port") || !strcmp(name, "http_port") || !strcmp(name, "module_baud")) {
            if (!num(value, &v)) return fail(err, errlen, "expected a plain number");
            if (v > 0xFFFFFFFFu) return fail(err, errlen, "number too large");
            if (!strcmp(name, "rs485_baud")) t->rs485_baud = v;
            else if (!strcmp(name, "module_baud")) t->module_baud = v;
            else if (v > 65535) return fail(err, errlen, "number too large (max 65535)");
            else if (!strcmp(name, "rs485_timeout_ms")) t->rs485_timeout_ms = (uint16_t)v;
            else if (!strcmp(name, "rs485_turn_ms")) t->rs485_turn_ms = (uint16_t)v;
            else if (!strcmp(name, "mbtcp_port")) t->mbtcp_port = (uint16_t)v;
            else t->http_port = (uint16_t)v;
        } else return fail(err, errlen, "unknown setting");
    }
    if (!cfg_valid(t)) {
        if (!strcmp(name, "rs485_baud")) return fail(err, errlen, "rs485_baud: 1200 2400 4800 9600 19200 38400 57600 115200");
        if (!strcmp(name, "module_baud")) return fail(err, errlen, "module_baud: 115200 or 460800");
        if (!strcmp(name, "rs485_timeout_ms")) return fail(err, errlen, "rs485_timeout_ms: 50 to 5000");
        if (!strcmp(name, "rs485_turn_ms")) return fail(err, errlen, "rs485_turn_ms: 0 to 1000");
        if (!strcmp(name, "mbtcp_port") || !strcmp(name, "http_port"))
            return fail(err, errlen, "ports: 1 to 65535, and mbtcp_port and http_port must differ");
        return fail(err, errlen, "value not allowed");
    }
    return true;
}

bool cfg_set(cfg_t *c, const char *name, const char *value, char *err, size_t errlen)
{
    cfg_t t = *c;
    bool ok = set_into(&t, name, value, err, errlen);
    if (ok) *c = t;
    wipe(&t, sizeof t);                 /* it held the WiFi and MQTT passwords */
    return ok;
}

void cfg_writers_text(const cfg_t *c, char out[ACL_TEXT])
{
    acl_text(&c->writers, out);
    /* acl_text writes "<addr> write, ..."; drop the role words. */
    char *w = out;
    for (const char *r = out; *r; ) {
        if (!strncmp(r, " write", 6) && (r[6] == ',' || r[6] == 0)) r += 6;
        else *w++ = *r++;
    }
    *w = 0;
}

void cfg_show(const cfg_t *c, void (*line)(void *ctx, const char *text), void *ctx)
{
    char b[ACL_TEXT + 16], w[ACL_TEXT];
    static const uint8_t zero[32];
    cfg_writers_text(c, w);
    snprintf(b, sizeof b, "writers %s", w[0] ? w : "none"); line(ctx, b);
    snprintf(b, sizeof b, "line %s", c->line < 2 ? lines[c->line] : "?"); line(ctx, b);
    snprintf(b, sizeof b, "rs485_baud %lu", (unsigned long)c->rs485_baud); line(ctx, b);
    snprintf(b, sizeof b, "rs485_format %s", c->rs485_format < 4 ? formats[c->rs485_format] : "?"); line(ctx, b);
    snprintf(b, sizeof b, "rs485_timeout_ms %u", c->rs485_timeout_ms); line(ctx, b);
    snprintf(b, sizeof b, "rs485_turn_ms %u", c->rs485_turn_ms); line(ctx, b);
    snprintf(b, sizeof b, "relay_control %s", c->relay_control < 2 ? relays[c->relay_control] : "?"); line(ctx, b);
    snprintf(b, sizeof b, "input1 %s", c->input1 < 3 ? input_uses[c->input1] : "?"); line(ctx, b);
    snprintf(b, sizeof b, "input2 %s", c->input2 < 3 ? input_uses[c->input2] : "?"); line(ctx, b);
    snprintf(b, sizeof b, "usb_power %s", c->usb_power < 2 ? usbs[c->usb_power] : "?"); line(ctx, b);
    snprintf(b, sizeof b, "mbtcp_port %u", c->mbtcp_port); line(ctx, b);
    snprintf(b, sizeof b, "http_port %u", c->http_port); line(ctx, b);
    snprintf(b, sizeof b, "module_baud %lu", (unsigned long)c->module_baud); line(ctx, b);
    snprintf(b, sizeof b, "wifi_ssid %s", c->wifi_ssid); line(ctx, b);
    snprintf(b, sizeof b, "wifi_pass %s", c->wifi_pass[0] ? "set" : "not set"); line(ctx, b);
    snprintf(b, sizeof b, "web_password %s", memcmp(c->web_key, zero, 32) ? "set" : "not set"); line(ctx, b);
    snprintf(b, sizeof b, "mqtt_host %s", c->mqtt_host[0] ? c->mqtt_host : "none (MQTT off)"); line(ctx, b);
    snprintf(b, sizeof b, "mqtt_port %u", c->mqtt_port); line(ctx, b);
    snprintf(b, sizeof b, "mqtt_user %s", c->mqtt_user[0] ? c->mqtt_user : "none"); line(ctx, b);
    snprintf(b, sizeof b, "mqtt_pass %s", c->mqtt_pass[0] ? "set" : "not set"); line(ctx, b);
    snprintf(b, sizeof b, "mqtt_prefix %s", c->mqtt_prefix); line(ctx, b);
    snprintf(b, sizeof b, "poll %s", c->poll < 2 ? polls[c->poll] : "?"); line(ctx, b);
    snprintf(b, sizeof b, "poll_s %u", c->poll_s); line(ctx, b);
    snprintf(b, sizeof b, "poll_unit %u", c->poll_unit); line(ctx, b);
}

const char *const CFG_NET_NAMES[] = {"writers", "line", "rs485_baud", "rs485_format", "rs485_timeout_ms",
    "rs485_turn_ms", "mqtt_host", "mqtt_port", "mqtt_user", "mqtt_prefix", "poll", "poll_s", "poll_unit",
    "relay_control", "input1", "input2", "usb_power", NULL};

size_t cfg_lines(const cfg_t *c, char *out, size_t cap)
{
    char w[ACL_TEXT];
    cfg_writers_text(c, w);
    int n = snprintf(out, cap,
        "writers=%s\nline=%s\nrs485_baud=%lu\nrs485_format=%s\nrs485_timeout_ms=%u\nrs485_turn_ms=%u\n"
        "mqtt_host=%s\nmqtt_port=%u\nmqtt_user=%s\nmqtt_prefix=%s\npoll=%s\npoll_s=%u\npoll_unit=%u\n"
        "relay_control=%s\ninput1=%s\ninput2=%s\nusb_power=%s\n",
        w[0] ? w : "none", c->line < 2 ? lines[c->line] : "?", (unsigned long)c->rs485_baud,
        c->rs485_format < 4 ? formats[c->rs485_format] : "?", c->rs485_timeout_ms, c->rs485_turn_ms,
        c->mqtt_host, c->mqtt_port, c->mqtt_user, c->mqtt_prefix, c->poll < 2 ? polls[c->poll] : "?",
        c->poll_s, c->poll_unit, c->relay_control < 2 ? relays[c->relay_control] : "?",
        c->input1 < 3 ? input_uses[c->input1] : "?", c->input2 < 3 ? input_uses[c->input2] : "?",
        c->usb_power < 2 ? usbs[c->usb_power] : "?");
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

bool cfg_apply_lines(cfg_t *c, const char *body, size_t len, char *err, size_t errlen)
{
    static cfg_t t;                     /* static: cfg_t is large for the stack */
    char name[24], value[ACL_TEXT], e2[160];
    uint32_t seen = 0;
    size_t pos = 0;
    int ln = 0;
    bool ok = true;
    t = *c;
    while (ok && pos < len) {
        size_t e = pos;
        while (e < len && body[e] != '\n') e++;
        const char *l = body + pos;
        size_t n = e - pos;
        pos = e + 1;
        ln++;
        if (n && l[n - 1] == '\r') n--;
        if (n == 0 || l[0] == '#') continue;
        size_t q = 0;
        while (q < n && l[q] != '=') q++;
        if (q == n || q == 0 || q >= sizeof name || n - q - 1 >= sizeof value) {
            snprintf(err, errlen, "line %d: not name=value (or too long)", ln);
            ok = false;
            break;
        }
        memcpy(name, l, q); name[q] = 0;
        memcpy(value, l + q + 1, n - q - 1); value[n - q - 1] = 0;
        int k = 0;
        while (CFG_NET_NAMES[k] && strcmp(CFG_NET_NAMES[k], name)) k++;
        if (!CFG_NET_NAMES[k]) {
            snprintf(err, errlen, "line %d: %s can't be set over the network", ln, name);
            ok = false;
        } else if (seen & (1u << k)) {
            snprintf(err, errlen, "line %d: %s is given twice", ln, name);
            ok = false;
        } else {
            seen |= 1u << k;
            if (!cfg_set(&t, name, value, e2, sizeof e2)) {
                snprintf(err, errlen, "line %d: %s", ln, e2);
                ok = false;
            }
        }
        wipe(value, sizeof value);
    }
    if (ok && !cfg_valid(&t)) {
        snprintf(err, errlen, "line %d: the settings don't fit together", ln);
        ok = false;
    }
    if (ok) *c = t;
    wipe(&t, sizeof t);                 /* it held the WiFi and MQTT passwords */
    return ok;
}
