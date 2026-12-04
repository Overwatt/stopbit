/* tests/test_hsc941.c — the HSC941 map: the table, decoding, the state JSON. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hsc941.h"
#include "json_check.h"

static const hsc_entity_t *E(const char *key)
{
    for (int i = 0; i < HSC_COUNT; i++) if (!strcmp(hsc_entities[i].key, key)) return &hsc_entities[i];
    assert(!"no such key");
    return 0;
}
static void set_reg(hsc_snapshot_t *s, uint16_t addr, uint16_t v) { s->regs[addr - HSC_REG_START] = v; }
static void set_coil(hsc_snapshot_t *s, int i, int on)
{
    if (on) s->coils[i / 8] |= (uint8_t)(1u << (i % 8)); else s->coils[i / 8] &= (uint8_t)~(1u << (i % 8));
}
static const char *V(const hsc_snapshot_t *s, const char *key)
{
    static char b[32];
    assert(hsc_value(s, E(key), b, sizeof b));
    return b;
}

static const char *const CORE[] = {
    "gen_voltage_a", "gen_voltage_b", "gen_voltage_c", "gen_frequency", "phase_a_current", "phase_b_current",
    "phase_c_current", "total_active_power", "output_load_percent", "water_temperature", "oil_pressure",
    "engine_speed", "battery_voltage", "charge_voltage", "engine_total_hours", "total_start_times", "total_energy",
    "common_alarm", "common_warning", "common_shutdown", "gen_on_load", "in_auto_mode", "in_manual_mode", "in_stop_mode" };
static const char *const DIAG[] = {
    "water_temp_resistance", "oil_pressure_resistance", "aux_sensor_1_resistance", "controller_year",
    "controller_month", "controller_day", "controller_weekday", "controller_hour", "controller_minute",
    "controller_second", "software_version", "hardware_version", "release_year", "release_month", "release_day",
    "phase_a_angle", "phase_b_angle", "phase_c_angle", "engine_delay", "auto_delay" };

static bool listed(const char *const *list, size_t n, const char *key)
{
    for (size_t i = 0; i < n; i++) if (!strcmp(list[i], key)) return true;
    return false;
}

static void test_table(void)
{
    int sensors = 0, binary = 0, core = 0, diag = 0;
    for (int i = 0; i < HSC_COUNT; i++) {
        const hsc_entity_t *e = &hsc_entities[i];
        assert(e->key && e->name && strlen(e->key) <= 40 && strlen(e->name) <= 48);
        for (int k = 0; k < i; k++) assert(strcmp(e->key, hsc_entities[k].key));          /* keys unique */
        for (const char *c = e->key; *c; c++) assert((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_');
        if (e->type == HSC_COIL) {
            binary++;
            assert(e->addr < HSC_COIL_COUNT && !e->unit && !e->stat_cla && !e->dec && !e->nodata);
        } else {
            sensors++;
            int words = e->type == HSC_U32 ? 2 : 1;
            assert(e->addr >= HSC_REG_START && e->addr + words <= HSC_REG_START + HSC_REG_COUNT && e->dec <= 2);
        }
        bool c = e->flags & HSC_CORE, d = e->flags & HSC_DIAG;
        assert(c == listed(CORE, sizeof CORE / sizeof *CORE, e->key));
        assert(d == listed(DIAG, sizeof DIAG / sizeof *DIAG, e->key));
        core += c; diag += d;
    }
    assert(sensors == 51 && binary == 59 && core == 24 && diag == 20);
}

static void test_take(void)
{
    hsc_snapshot_t s;
    memset(&s, 0, sizeof s);
    uint8_t c[13] = {0x01, 11, 0x81, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02};
    assert(hsc_take_coils(&s, c, sizeof c) && s.coils[0] == 0x81 && s.coils[10] == 0x02);
    assert(!hsc_take_coils(&s, c, 12));                 /* short */
    c[1] = 10; assert(!hsc_take_coils(&s, c, sizeof c)); c[1] = 11;
    c[0] = 0x81; assert(!hsc_take_coils(&s, c, sizeof c));   /* an exception's function code */
    uint8_t r[120] = {0x03, 118};
    for (int i = 0; i < 59; i++) { r[2 + 2 * i] = (uint8_t)(i + 1); r[3 + 2 * i] = (uint8_t)(0x10 + i); }
    assert(hsc_take_regs(&s, r, sizeof r) && s.regs[0] == 0x0110 && s.regs[58] == 0x3B4A);
    s.regs[0] = 0;
    assert(!hsc_take_regs(&s, r, 119) && s.regs[0] == 0);
    r[1] = 116; assert(!hsc_take_regs(&s, r, sizeof r));
    r[1] = 118; r[0] = 0x04; assert(!hsc_take_regs(&s, r, sizeof r));
    uint8_t ex[2] = {0x83, 0x02};
    assert(!hsc_take_regs(&s, ex, sizeof ex));
}

static void test_values(void)
{
    hsc_snapshot_t s;
    memset(&s, 0, sizeof s);
    set_reg(&s, 0x0007, 231);   assert(!strcmp(V(&s, "gen_voltage_a"), "231"));
    set_reg(&s, 0x000D, 5002);  assert(!strcmp(V(&s, "gen_frequency"), "50.02"));
    set_reg(&s, 0x000D, 5);     assert(!strcmp(V(&s, "gen_frequency"), "0.05"));
    set_reg(&s, 0x000E, 1234);  assert(!strcmp(V(&s, "phase_a_current"), "123.4"));
    set_reg(&s, 0x0018, 136);   assert(!strcmp(V(&s, "battery_voltage"), "13.6"));
    /* no data: unsigned */
    set_reg(&s, 0x0018, 0x7FFE); assert(!strcmp(V(&s, "battery_voltage"), "null"));
    set_reg(&s, 0x0018, 0x7FFF); assert(!strcmp(V(&s, "battery_voltage"), "null"));
    set_reg(&s, 0x0018, 0xFFFF); assert(!strcmp(V(&s, "battery_voltage"), "null"));
    set_reg(&s, 0x0018, 0x7FFD); assert(!strcmp(V(&s, "battery_voltage"), "3276.5"));
    /* signed */
    set_reg(&s, 0x003A, 0xFF85); assert(!strcmp(V(&s, "total_active_power"), "-12.3"));
    set_reg(&s, 0x003A, 0xFFFB); assert(!strcmp(V(&s, "total_active_power"), "-0.5"));
    set_reg(&s, 0x003A, 123);    assert(!strcmp(V(&s, "total_active_power"), "12.3"));
    set_reg(&s, 0x003A, 32766);  assert(!strcmp(V(&s, "total_active_power"), "null"));
    set_reg(&s, 0x003A, 32767);  assert(!strcmp(V(&s, "total_active_power"), "null"));
    set_reg(&s, 0x003A, 0x8000); assert(!strcmp(V(&s, "total_active_power"), "null"));
    set_reg(&s, 0x003A, 0x8001); assert(!strcmp(V(&s, "total_active_power"), "-3276.7"));
    set_reg(&s, 0x0034, 0xFFFB); assert(!strcmp(V(&s, "phase_a_angle"), "-5"));
    /* 32-bit, high word first; no sentinel */
    set_reg(&s, 0x002A, 0x0001); set_reg(&s, 0x002B, 0xE240); assert(!strcmp(V(&s, "engine_total_hours"), "123456"));
    set_reg(&s, 0x002A, 0xFFFF); set_reg(&s, 0x002B, 0xFFFF); assert(!strcmp(V(&s, "engine_total_hours"), "4294967295"));
    set_reg(&s, 0x0030, 0x0000); set_reg(&s, 0x0031, 0x7FFF); assert(!strcmp(V(&s, "total_energy"), "32767"));
    /* no sentinel on the clock, versions, statuses, delays */
    set_reg(&s, 0x001A, 0xFFFF); assert(!strcmp(V(&s, "controller_year"), "65535"));
    set_reg(&s, 0x0023, 0x7FFF); assert(!strcmp(V(&s, "engine_delay"), "32767"));
    /* power factor: 1 decimal (ruling 4) */
    set_reg(&s, 0x003D, 9);      assert(!strcmp(V(&s, "power_factor"), "0.9"));
    /* coils */
    set_coil(&s, 0, 1); set_coil(&s, 81, 1); set_coil(&s, 80, 0);
    assert(!strcmp(V(&s, "common_alarm"), "\"ON\"") && !strcmp(V(&s, "low_oil_pressure_warning"), "\"ON\""));
    assert(!strcmp(V(&s, "high_temp_warning"), "\"OFF\"") && !strcmp(V(&s, "common_warning"), "\"OFF\""));
    /* cap */
    char b[4];
    assert(hsc_value(&s, E("common_alarm"), b, sizeof b) == 0);       /* "ON" with quotes needs 5 */
    assert(hsc_value(&s, E("gen_voltage_a"), b, sizeof b) == 3);      /* "231" */
}

static void test_json_check(void)
{
    static const char *const good[] = { "{}", "[]", "0", "-0.5", "1e3", "\"a\\u00e9\\n\"", "{\"a\":[1,true,null,{\"b\":\"c\"}]}", " {\"a\" : 1 } " };
    static const char *const bad[] = { "", "{", "{\"a\":01}", "{\"a\":1,}", "{\"a\" 1}", "\"\x01\"", "{\"a\":1}x", "-", "1.",
                                       "[1,]", "{a:1}", "\"\\x\"", "tru", "nul", "\"abc" };
    for (size_t i = 0; i < sizeof good / sizeof *good; i++) assert(json_ok(good[i], strlen(good[i])));
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) assert(!json_ok(bad[i], strlen(bad[i])));
}

static void test_state_json(void)
{
    static char out[HSC_JSON_MAX];
    hsc_snapshot_t s;
    memset(&s, 0, sizeof s);
    size_t n = hsc_state_json(&s, out, sizeof out);
    assert(n > 0 && json_ok(out, n));
    assert(!strncmp(out, "{\"gen_voltage_a\":0,\"gen_voltage_b\":0,", 37) && out[n - 1] == '}');
    for (int i = 0; i < HSC_COUNT; i++) {                     /* every key once */
        char k[64];
        snprintf(k, sizeof k, "\"%s\":", hsc_entities[i].key);
        const char *p = memmem(out, n, k, strlen(k));
        assert(p && !memmem(p + 1, n - (size_t)(p + 1 - out), k, strlen(k)));
    }
    assert(memmem(out, n, "\"common_alarm\":\"OFF\"", 20));
    /* the longest: every register 0x8001, every coil OFF */
    for (int i = 0; i < HSC_REG_COUNT; i++) s.regs[i] = 0x8001;
    n = hsc_state_json(&s, out, sizeof out);
    assert(n == 3010 && n <= HSC_JSON_MAX && json_ok(out, n));
    assert(hsc_state_json(&s, out, 3010) == 3010);           /* no NUL needed */
    assert(hsc_state_json(&s, out, 3009) == 0);
    assert(hsc_state_json(&s, out, 100) == 0);
    /* no data reads as null, and stays valid JSON */
    for (int i = 0; i < HSC_REG_COUNT; i++) s.regs[i] = 0xFFFF;
    memset(s.coils, 0xFF, sizeof s.coils);
    n = hsc_state_json(&s, out, sizeof out);
    assert(n && json_ok(out, n) && memmem(out, n, "\"battery_voltage\":null", 22) && memmem(out, n, "\"common_alarm\":\"ON\"", 19));
    assert(memmem(out, n, "\"engine_total_hours\":4294967295", 31));
}

int main(void)
{
    test_table(); test_take(); test_values(); test_json_check(); test_state_json();
    puts("OK");
    return 0;
}
