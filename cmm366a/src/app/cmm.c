/* cmm.c — the CMM's own entities: the table, the settings' fields, the state JSON. Pure C. */
#include "cmm.h"
#include <stdio.h>
#include <string.h>

const cmm_entity_t cmm_entities[CMM_COUNT] = {
    /* health */
    {"rssi",             "WiFi signal",        "dBm", "signal_strength", "measurement",      CMM_NUM},
    {"uptime",           "Uptime",             "s",   "duration",        NULL,               CMM_NUM},
    {"restart",          "Last restart cause", NULL,  NULL,              NULL,               CMM_TEXT},
    /* the gateway */
    {"clients",          "Modbus TCP clients", NULL,  NULL,              "measurement",      CMM_NUM},
    {"requests",         "Gateway requests",   NULL,  NULL,              "total_increasing", CMM_NUM},
    {"replies",          "Gateway replies",    NULL,  NULL,              "total_increasing", CMM_NUM},
    {"exceptions",       "Gateway exceptions", NULL,  NULL,              "total_increasing", CMM_NUM},
    {"timeouts",         "Gateway timeouts",   NULL,  NULL,              "total_increasing", CMM_NUM},
    /* the settings, read only */
    {"line",             "Controller line",    NULL,  NULL,              NULL,               CMM_TEXT},
    {"rs485_baud",       "Line speed",         "Bd",  NULL,              NULL,               CMM_NUM},
    {"rs485_format",     "Line format",        NULL,  NULL,              NULL,               CMM_TEXT},
    {"rs485_timeout_ms", "Line timeout",       "ms",  "duration",        NULL,               CMM_NUM},
    {"rs485_turn_ms",    "Line turn-around",   "ms",  "duration",        NULL,               CMM_NUM},
    {"mbtcp_port",       "Modbus TCP port",    NULL,  NULL,              NULL,               CMM_NUM},
    {"http_port",        "Web port",           NULL,  NULL,              NULL,               CMM_NUM},
    {"poll",             "Polling",            NULL,  NULL,              NULL,               CMM_TEXT},
    {"poll_s",           "Poll period",        "s",   "duration",        NULL,               CMM_NUM},
    {"poll_unit",        "Controller address", NULL,  NULL,              NULL,               CMM_NUM},
    {"relay_control",    "Relay control",      NULL,  NULL,              NULL,               CMM_TEXT},
    {"input1",           "Input 1 use",        NULL,  NULL,              NULL,               CMM_TEXT},
    {"input2",           "Input 2 use",        NULL,  NULL,              NULL,               CMM_TEXT},
    {"writers",          "Modbus writers",     NULL,  NULL,              NULL,               CMM_NUM},
    {"unsaved",          "Unsaved settings",   NULL,  NULL,              NULL,               CMM_BOOL},
};

void cmm_settings(cmm_state_t *s, const cfg_t *c)
{
    s->line = c->line;
    s->rs485_baud = c->rs485_baud;
    s->rs485_format = c->rs485_format;
    s->rs485_timeout_ms = c->rs485_timeout_ms;
    s->rs485_turn_ms = c->rs485_turn_ms;
    s->mbtcp_port = c->mbtcp_port;
    s->http_port = c->http_port;
    s->poll = c->poll;
    s->poll_s = c->poll_s;
    s->poll_unit = c->poll_unit;
    s->relay_control = c->relay_control;
    s->input1 = c->input1;
    s->input2 = c->input2;
    s->writers = (uint8_t)c->writers.n;      /* at most ACL_MAX (8) */
}

static bool same_text(const char *a, const char *b) { return a == b || (a && b && !strcmp(a, b)); }

bool cmm_same(const cmm_state_t *a, const cmm_state_t *b)
{
    return same_text(a->restart, b->restart) && a->clients == b->clients && a->line == b->line &&
           a->rs485_format == b->rs485_format && a->poll == b->poll && a->relay_control == b->relay_control &&
           a->input1 == b->input1 && a->input2 == b->input2 && a->poll_unit == b->poll_unit &&
           a->writers == b->writers && a->rs485_baud == b->rs485_baud &&
           a->rs485_timeout_ms == b->rs485_timeout_ms && a->rs485_turn_ms == b->rs485_turn_ms &&
           a->mbtcp_port == b->mbtcp_port && a->http_port == b->http_port && a->poll_s == b->poll_s &&
           a->unsaved == b->unsaved;
}

/* names[i], or "?" past the end (a value cfg_valid would refuse). */
static const char *name_of(const char *const *names, unsigned n, unsigned i) { return i < n ? names[i] : "?"; }

size_t cmm_state_json(const cmm_state_t *s, char *out, size_t cap)
{
    static const char *const lines[] = {"rs485", "rs232"}, *const formats[] = {"8N1", "8E1", "8O1", "8N2"},
                             *const onoff[] = {"off", "on"}, *const uses[] = {"off", "closed", "open"};
    char rssi[8] = "null", restart[48] = "null";
    if (s->rssi) snprintf(rssi, sizeof rssi, "%d", s->rssi);
    if (s->restart) snprintf(restart, sizeof restart, "\"%s\"", s->restart);
    int n = snprintf(out, cap,
        "{\"rssi\":%s,\"uptime\":%lu,\"restart\":%s,\"clients\":%u,\"requests\":%lu,\"replies\":%lu,"
        "\"exceptions\":%lu,\"timeouts\":%lu,\"line\":\"%s\",\"rs485_baud\":%lu,\"rs485_format\":\"%s\","
        "\"rs485_timeout_ms\":%u,\"rs485_turn_ms\":%u,\"mbtcp_port\":%u,\"http_port\":%u,\"poll\":\"%s\","
        "\"poll_s\":%u,\"poll_unit\":%u,\"relay_control\":\"%s\",\"input1\":\"%s\",\"input2\":\"%s\","
        "\"writers\":%u,\"unsaved\":\"%s\"}",
        rssi, (unsigned long)s->uptime_s, restart, s->clients, (unsigned long)s->requests,
        (unsigned long)s->replies, (unsigned long)s->exceptions, (unsigned long)s->timeouts,
        name_of(lines, 2, s->line), (unsigned long)s->rs485_baud, name_of(formats, 4, s->rs485_format),
        s->rs485_timeout_ms, s->rs485_turn_ms, s->mbtcp_port, s->http_port, name_of(onoff, 2, s->poll),
        s->poll_s, s->poll_unit, name_of(onoff, 2, s->relay_control), name_of(uses, 3, s->input1),
        name_of(uses, 3, s->input2), s->writers, s->unsaved ? "ON" : "OFF");
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}
