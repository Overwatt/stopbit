/* tests/test_cmm.c — the CMM366A's entities: the table, cmm_settings, cmm_same, the state JSON. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "cmm.h"
#include "json_check.h"

static void test_table(void)
{
    for (int i = 0; i < CMM_COUNT; i++) {
        const cmm_entity_t *e = &cmm_entities[i];
        assert(e->key && e->name && e->kind <= CMM_BOOL);
        for (const char *c = e->key; *c; c++) assert((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_');
        for (int k = 0; k < i; k++) assert(strcmp(e->key, cmm_entities[k].key) && strcmp(e->name, cmm_entities[k].name));
        assert(!e->stat_cla || e->kind == CMM_NUM);         /* only numbers have statistics */
        assert(e->kind != CMM_BOOL || !strcmp(e->key, "unsaved"));
    }
    assert(!strcmp(cmm_entities[0].key, "rssi") && !strcmp(cmm_entities[CMM_COUNT - 1].key, "unsaved"));
    assert(cmm_entities[CMM_COUNT - 1].kind == CMM_BOOL);
}

/* A state with every field set, the settings from a config. */
static cmm_state_t sample(void)
{
    cmm_state_t s; memset(&s, 0, sizeof s);
    cfg_t c; cfg_defaults(&c);
    char e[64];
    assert(cfg_set(&c, "writers", "192.0.2.10, 198.51.100.0/24", e, sizeof e));
    c.line = CFG_LINE_RS232; c.rs485_format = CFG_8E1; c.poll = CFG_POLL_OFF;
    c.relay_control = CFG_RELAY_ON; c.input2 = CFG_INPUT_OPEN;
    cmm_settings(&s, &c);
    s.rssi = -61; s.uptime_s = 3600; s.restart = "power-on"; s.clients = 2;
    s.requests = 100; s.replies = 97; s.exceptions = 1; s.timeouts = 3; s.unsaved = true;
    return s;
}

static void test_settings(void)
{
    cfg_t c; cfg_defaults(&c);
    cmm_state_t s; memset(&s, 0, sizeof s);
    cmm_settings(&s, &c);
    assert(s.line == CFG_LINE_RS485 && s.rs485_baud == 9600 && s.rs485_format == CFG_8N1);
    assert(s.rs485_timeout_ms == 1000 && s.rs485_turn_ms == 0 && s.mbtcp_port == 502 && s.http_port == 80);
    assert(s.poll == CFG_POLL_ON && s.poll_s == 5 && s.poll_unit == 1);
    assert(s.relay_control == CFG_RELAY_OFF && s.input1 == CFG_INPUT_OFF && s.input2 == CFG_INPUT_OFF);
    assert(s.writers == 0);
    cmm_state_t t = sample();
    assert(t.writers == 2 && t.line == CFG_LINE_RS232 && t.poll == CFG_POLL_OFF && t.input2 == CFG_INPUT_OPEN);
}

static void test_json(void)
{
    cmm_state_t s = sample();
    s.usb_power = true;                                      /* not in the JSON: ha sends it on ~/usb */
    char b[1024];
    size_t n = cmm_state_json(&s, b, sizeof b);
    assert(n > 0 && n < sizeof b && n == strlen(b) && json_ok(b, n));
    assert(!strcmp(b, "{\"rssi\":-61,\"uptime\":3600,\"restart\":\"power-on\",\"clients\":2,\"requests\":100,"
        "\"replies\":97,\"exceptions\":1,\"timeouts\":3,\"line\":\"rs232\",\"rs485_baud\":9600,"
        "\"rs485_format\":\"8E1\",\"rs485_timeout_ms\":1000,\"rs485_turn_ms\":0,\"mbtcp_port\":502,"
        "\"http_port\":80,\"poll\":\"off\",\"poll_s\":5,\"poll_unit\":1,\"relay_control\":\"on\","
        "\"input1\":\"off\",\"input2\":\"open\",\"writers\":2,\"unsaved\":\"ON\"}"));
    /* the keys are the table's, in its order, and there are no others */
    const char *at = b;
    for (int i = 0; i < CMM_COUNT; i++) {
        char k[40];
        snprintf(k, sizeof k, "\"%s\":", cmm_entities[i].key);
        const char *f = strstr(at, k);
        assert(f);
        at = f + strlen(k);
    }
    int keys = 0;
    for (const char *q = b; (q = strstr(q, "\":")); q += 2) keys++;
    assert(keys == CMM_COUNT);
    /* nothing private: no address from the write list */
    assert(!strstr(b, "192.0.2") && !strstr(b, "198.51.100"));
    /* an unknown signal and no restart cause: null; saved: OFF */
    s.rssi = 0; s.restart = NULL; s.unsaved = false;
    n = cmm_state_json(&s, b, sizeof b);
    assert(n && json_ok(b, n) && strstr(b, "\"rssi\":null,") && strstr(b, "\"restart\":null,"));
    assert(strstr(b, "\"unsaved\":\"OFF\"}"));
    /* too small: 0 (the NUL needs room too) */
    char small[1024];
    assert(cmm_state_json(&s, small, 100) == 0 && cmm_state_json(&s, small, n) == 0);
    assert(cmm_state_json(&s, small, n + 1) == n);
}

static void test_same(void)
{
    cmm_state_t a = sample(), b = a;
    assert(cmm_same(&a, &b));
    b.rssi = -70; b.uptime_s++; b.requests++; b.replies++; b.exceptions++; b.timeouts++;
    b.gw_known = !b.gw_known; b.gw_online = true; b.usb_power = !b.usb_power;
    assert(cmm_same(&a, &b));                                /* the live fields and the link don't count */
    char other[] = "power-on";                               /* the same text elsewhere: the same */
    b = a; b.restart = other; assert(cmm_same(&a, &b));
    b = a; b.restart = "watchdog"; assert(!cmm_same(&a, &b));
    b = a; b.restart = NULL; assert(!cmm_same(&a, &b) && !cmm_same(&b, &a));
    a.restart = NULL; assert(cmm_same(&a, &b));
    a = sample();
#define DIFF(f, v) do { b = a; b.f = v; assert(!cmm_same(&a, &b)); } while (0)
    DIFF(clients, 3); DIFF(line, CFG_LINE_RS485); DIFF(rs485_format, CFG_8N1); DIFF(poll, CFG_POLL_ON);
    DIFF(relay_control, CFG_RELAY_OFF); DIFF(input1, CFG_INPUT_CLOSED); DIFF(input2, CFG_INPUT_OFF);
    DIFF(poll_unit, 9); DIFF(writers, 1); DIFF(rs485_baud, 19200); DIFF(rs485_timeout_ms, 500);
    DIFF(rs485_turn_ms, 5); DIFF(mbtcp_port, 1502); DIFF(http_port, 8080); DIFF(poll_s, 10);
    DIFF(unsaved, false);
#undef DIFF
}

int main(void)
{
    test_table(); test_settings(); test_json(); test_same();
    puts("OK");
    return 0;
}
