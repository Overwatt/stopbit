/* hsc941.c — see hsc941.h. Pure C; tests/test_hsc941.c. */
#include "hsc941.h"
#include <stdio.h>
#include <string.h>

/* Units in UTF-8, spelt as bytes so the source stays ASCII. Separate literals: "\xB0" "C". */
#define DEGC "\xC2\xB0" "C"
#define DEG  "\xC2\xB0"
#define OHM  "\xCE\xA9"

/* key, name, type, address, decimals, no-data readings apply, unit, device class, state class, flags */
const hsc_entity_t hsc_entities[HSC_COUNT] = {
    {"gen_voltage_a",                     "Voltage phase A",                       HSC_U16,  0x0007, 0, true,  "V",   "voltage",         "measurement",      HSC_CORE},
    {"gen_voltage_b",                     "Voltage phase B",                       HSC_U16,  0x0008, 0, true,  "V",   "voltage",         "measurement",      HSC_CORE},
    {"gen_voltage_c",                     "Voltage phase C",                       HSC_U16,  0x0009, 0, true,  "V",   "voltage",         "measurement",      HSC_CORE},
    {"gen_voltage_ab",                    "Voltage AB",                            HSC_U16,  0x000A, 0, true,  "V",   "voltage",         "measurement",      0},
    {"gen_voltage_bc",                    "Voltage BC",                            HSC_U16,  0x000B, 0, true,  "V",   "voltage",         "measurement",      0},
    {"gen_voltage_ca",                    "Voltage CA",                            HSC_U16,  0x000C, 0, true,  "V",   "voltage",         "measurement",      0},
    {"gen_frequency",                     "Frequency",                             HSC_U16,  0x000D, 2, true,  "Hz",  "frequency",       "measurement",      HSC_CORE},
    {"phase_a_current",                   "Current phase A",                       HSC_U16,  0x000E, 1, true,  "A",   "current",         "measurement",      HSC_CORE},
    {"phase_b_current",                   "Current phase B",                       HSC_U16,  0x000F, 1, true,  "A",   "current",         "measurement",      HSC_CORE},
    {"phase_c_current",                   "Current phase C",                       HSC_U16,  0x0010, 1, true,  "A",   "current",         "measurement",      HSC_CORE},
    {"water_temperature",                 "Coolant temperature",                   HSC_U16,  0x0011, 0, true,  DEGC,  "temperature",     "measurement",      HSC_CORE},
    {"water_temp_resistance",             "Coolant temperature resistance",        HSC_U16,  0x0012, 1, true,  OHM,   NULL,              "measurement",      HSC_DIAG},
    {"oil_pressure",                      "Oil pressure",                          HSC_U16,  0x0013, 0, true,  "kPa", "pressure",        "measurement",      HSC_CORE},
    {"oil_pressure_resistance",           "Oil pressure resistance",               HSC_U16,  0x0014, 1, true,  OHM,   NULL,              "measurement",      HSC_DIAG},
    {"aux_sensor_1",                      "Aux sensor 1",                          HSC_U16,  0x0015, 0, true,  NULL,  NULL,              "measurement",      0},
    {"aux_sensor_1_resistance",           "Aux sensor 1 resistance",               HSC_U16,  0x0016, 1, true,  OHM,   NULL,              "measurement",      HSC_DIAG},
    {"engine_speed",                      "Engine speed",                          HSC_U16,  0x0017, 0, true,  "rpm", NULL,              "measurement",      HSC_CORE},
    {"battery_voltage",                   "Battery voltage",                       HSC_U16,  0x0018, 1, true,  "V",   "voltage",         "measurement",      HSC_CORE},
    {"charge_voltage",                    "D+ charge voltage",                     HSC_U16,  0x0019, 1, true,  "V",   "voltage",         "measurement",      HSC_CORE},
    {"controller_year",                   "Controller year",                       HSC_U16,  0x001A, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"controller_month",                  "Controller month",                      HSC_U16,  0x001B, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"controller_day",                    "Controller day",                        HSC_U16,  0x001C, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"controller_weekday",                "Controller weekday",                    HSC_U16,  0x001D, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"controller_hour",                   "Controller hour",                       HSC_U16,  0x001E, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"controller_minute",                 "Controller minute",                     HSC_U16,  0x001F, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"controller_second",                 "Controller second",                     HSC_U16,  0x0020, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"engine_running_status",             "Engine running status",                 HSC_U16,  0x0022, 0, false, NULL,  NULL,              NULL,               0},
    {"engine_delay",                      "Engine delay",                          HSC_U16,  0x0023, 0, false, "s",   "duration",        NULL,               HSC_DIAG},
    {"auto_running_status",               "Auto running status",                   HSC_U16,  0x0024, 0, false, NULL,  NULL,              NULL,               0},
    {"auto_delay",                        "Auto delay",                            HSC_U16,  0x0025, 0, false, "s",   "duration",        NULL,               HSC_DIAG},
    {"engine_total_hours",                "Total running hours",                   HSC_U32,  0x002A, 0, false, "h",   "duration",        "total_increasing", HSC_CORE},
    {"engine_total_minutes",              "Running minutes",                       HSC_U16,  0x002C, 0, false, "min", NULL,              NULL,               0},
    {"engine_total_seconds",              "Running seconds",                       HSC_U16,  0x002D, 0, false, "s",   NULL,              NULL,               0},
    {"total_start_times",                 "Total starts",                          HSC_U32,  0x002E, 0, false, NULL,  NULL,              "total_increasing", HSC_CORE},
    {"total_energy",                      "Total energy",                          HSC_U32,  0x0030, 0, false, "kWh", "energy",          "total_increasing", HSC_CORE},
    {"software_version",                  "Software version",                      HSC_U16,  0x0032, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"hardware_version",                  "Hardware version",                      HSC_U16,  0x0033, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"phase_a_angle",                     "Phase A angle",                         HSC_S16,  0x0034, 0, true,  DEG,   NULL,              "measurement",      HSC_DIAG},
    {"phase_b_angle",                     "Phase B angle",                         HSC_S16,  0x0035, 0, true,  DEG,   NULL,              "measurement",      HSC_DIAG},
    {"phase_c_angle",                     "Phase C angle",                         HSC_S16,  0x0036, 0, true,  DEG,   NULL,              "measurement",      HSC_DIAG},
    {"phase_a_active_power",              "Active power phase A",                  HSC_S16,  0x0037, 1, true,  "kW",  "power",           "measurement",      0},
    {"phase_b_active_power",              "Active power phase B",                  HSC_S16,  0x0038, 1, true,  "kW",  "power",           "measurement",      0},
    {"phase_c_active_power",              "Active power phase C",                  HSC_S16,  0x0039, 1, true,  "kW",  "power",           "measurement",      0},
    {"total_active_power",                "Total active power",                    HSC_S16,  0x003A, 1, true,  "kW",  "power",           "measurement",      HSC_CORE},
    {"reactive_power",                    "Reactive power",                        HSC_S16,  0x003B, 1, true,  "kvar", "reactive_power",  "measurement",      0},
    {"apparent_power",                    "Apparent power",                        HSC_S16,  0x003C, 1, true,  "kVA", "apparent_power",  "measurement",      0},
    {"power_factor",                      "Power factor",                          HSC_U16,  0x003D, 1, true,  NULL,  "power_factor",    "measurement",      0},
    {"output_load_percent",               "Output load",                           HSC_U16,  0x003E, 0, true,  "%",   NULL,              "measurement",      HSC_CORE},
    {"release_year",                      "Release year",                          HSC_U16,  0x003F, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"release_month",                     "Release month",                         HSC_U16,  0x0040, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"release_day",                       "Release day",                           HSC_U16,  0x0041, 0, false, NULL,  NULL,              NULL,               HSC_DIAG},
    {"common_alarm",                      "Common alarm",                          HSC_COIL, 0,      0, false, NULL,  "problem",         NULL,               HSC_CORE},
    {"common_warning",                    "Common warning",                        HSC_COIL, 1,      0, false, NULL,  "problem",         NULL,               HSC_CORE},
    {"common_shutdown",                   "Common shutdown",                       HSC_COIL, 2,      0, false, NULL,  "safety",          NULL,               HSC_CORE},
    {"gen_on_load",                       "On load",                               HSC_COIL, 7,      0, false, NULL,  "running",         NULL,               HSC_CORE},
    {"emergency_stop",                    "Emergency stop",                        HSC_COIL, 8,      0, false, NULL,  "safety",          NULL,               0},
    {"overspeed_shutdown",                "Overspeed shutdown",                    HSC_COIL, 9,      0, false, NULL,  "safety",          NULL,               0},
    {"underspeed_shutdown",               "Underspeed shutdown",                   HSC_COIL, 10,     0, false, NULL,  "safety",          NULL,               0},
    {"loss_speed_signal_shutdown",        "Loss speed signal shutdown",            HSC_COIL, 11,     0, false, NULL,  "safety",          NULL,               0},
    {"gen_overfrequency_shutdown",        "Overfrequency shutdown",                HSC_COIL, 12,     0, false, NULL,  "safety",          NULL,               0},
    {"gen_underfrequency_shutdown",       "Underfrequency shutdown",               HSC_COIL, 13,     0, false, NULL,  "safety",          NULL,               0},
    {"gen_overvoltage_shutdown",          "Overvoltage shutdown",                  HSC_COIL, 14,     0, false, NULL,  "safety",          NULL,               0},
    {"gen_undervoltage_shutdown",         "Undervoltage shutdown",                 HSC_COIL, 15,     0, false, NULL,  "safety",          NULL,               0},
    {"gen_overcurrent_shutdown",          "Overcurrent shutdown",                  HSC_COIL, 16,     0, false, NULL,  "safety",          NULL,               0},
    {"crank_failure_shutdown",            "Crank failure shutdown",                HSC_COIL, 17,     0, false, NULL,  "safety",          NULL,               0},
    {"high_temp_shutdown_in",             "High temp shutdown (input)",            HSC_COIL, 18,     0, false, NULL,  "safety",          NULL,               0},
    {"low_oil_pressure_shutdown_in",      "Low oil pressure shutdown (input)",     HSC_COIL, 19,     0, false, NULL,  "safety",          NULL,               0},
    {"no_gen_shutdown",                   "No generator shutdown",                 HSC_COIL, 20,     0, false, NULL,  "safety",          NULL,               0},
    {"external_shutdown_input",           "External shutdown",                     HSC_COIL, 21,     0, false, NULL,  "safety",          NULL,               0},
    {"low_fuel_level_shutdown_in",        "Low fuel shutdown (input)",             HSC_COIL, 22,     0, false, NULL,  "safety",          NULL,               0},
    {"low_coolant_level_shutdown_in",     "Low coolant shutdown (input)",          HSC_COIL, 23,     0, false, NULL,  "safety",          NULL,               0},
    {"high_temp_warning_in",              "High temp warning (input)",             HSC_COIL, 24,     0, false, NULL,  "problem",         NULL,               0},
    {"low_oil_pressure_warning_in",       "Low oil pressure warning (input)",      HSC_COIL, 25,     0, false, NULL,  "problem",         NULL,               0},
    {"stop_failure_warning",              "Stop failure warning",                  HSC_COIL, 27,     0, false, NULL,  "problem",         NULL,               0},
    {"low_fuel_level_warning_in",         "Low fuel warning (input)",              HSC_COIL, 28,     0, false, NULL,  "problem",         NULL,               0},
    {"charging_failure_warning",          "Charging failure warning",              HSC_COIL, 29,     0, false, NULL,  "problem",         NULL,               0},
    {"battery_undervoltage_warning",      "Battery undervoltage warning",          HSC_COIL, 30,     0, false, NULL,  "problem",         NULL,               0},
    {"battery_overvoltage_warning",       "Battery overvoltage warning",           HSC_COIL, 31,     0, false, NULL,  "problem",         NULL,               0},
    {"external_warning_input",            "External warning",                      HSC_COIL, 32,     0, false, NULL,  "problem",         NULL,               0},
    {"loss_speed_signal_warning",         "Loss speed signal warning",             HSC_COIL, 33,     0, false, NULL,  "problem",         NULL,               0},
    {"low_coolant_level_warning_in",      "Low coolant warning (input)",           HSC_COIL, 34,     0, false, NULL,  "problem",         NULL,               0},
    {"temp_sensor_open_warning",          "Temp sensor open warning",              HSC_COIL, 35,     0, false, NULL,  "problem",         NULL,               0},
    {"oil_pressure_sensor_open_warning",  "Oil pressure sensor open warning",      HSC_COIL, 36,     0, false, NULL,  "problem",         NULL,               0},
    {"aux_sensor_open_warning",           "Aux sensor open warning",               HSC_COIL, 37,     0, false, NULL,  "problem",         NULL,               0},
    {"aux_sensor_warning",                "Aux sensor warning",                    HSC_COIL, 38,     0, false, NULL,  "problem",         NULL,               0},
    {"aux_sensor_shutdown",               "Aux sensor shutdown",                   HSC_COIL, 40,     0, false, NULL,  "safety",          NULL,               0},
    {"in_auto_mode",                      "Auto mode",                             HSC_COIL, 41,     0, false, NULL,  "running",         NULL,               HSC_CORE},
    {"in_manual_mode",                    "Manual mode",                           HSC_COIL, 42,     0, false, NULL,  "running",         NULL,               HSC_CORE},
    {"in_stop_mode",                      "Stop mode",                             HSC_COIL, 43,     0, false, NULL,  "running",         NULL,               HSC_CORE},
    {"temp_sensor_open_shutdown",         "Temp sensor open shutdown",             HSC_COIL, 44,     0, false, NULL,  "safety",          NULL,               0},
    {"oil_pressure_sensor_open_shutdown", "Oil pressure sensor open shutdown",     HSC_COIL, 45,     0, false, NULL,  "safety",          NULL,               0},
    {"low_engine_oil_level_shutdown_in",  "Low engine oil level shutdown (input)", HSC_COIL, 46,     0, false, NULL,  "safety",          NULL,               0},
    {"aux_sensor_open_shutdown",          "Aux sensor open shutdown",              HSC_COIL, 47,     0, false, NULL,  "safety",          NULL,               0},
    {"emergency_stop_input",              "E-stop input",                          HSC_COIL, 48,     0, false, NULL,  "safety",          NULL,               0},
    {"aux_input_1",                       "Aux input 1",                           HSC_COIL, 49,     0, false, NULL,  NULL,              NULL,               0},
    {"aux_input_2",                       "Aux input 2",                           HSC_COIL, 50,     0, false, NULL,  NULL,              NULL,               0},
    {"aux_input_3",                       "Aux input 3",                           HSC_COIL, 51,     0, false, NULL,  NULL,              NULL,               0},
    {"aux_input_4",                       "Aux input 4",                           HSC_COIL, 52,     0, false, NULL,  NULL,              NULL,               0},
    {"aux_input_5",                       "Aux input 5",                           HSC_COIL, 53,     0, false, NULL,  NULL,              NULL,               0},
    {"aux_input_6",                       "Aux input 6",                           HSC_COIL, 54,     0, false, NULL,  NULL,              NULL,               0},
    {"start_relay_output",                "Start relay",                           HSC_COIL, 56,     0, false, NULL,  "running",         NULL,               0},
    {"fuel_relay_output",                 "Fuel relay",                            HSC_COIL, 57,     0, false, NULL,  "running",         NULL,               0},
    {"aux_output_1",                      "Aux output 1",                          HSC_COIL, 58,     0, false, NULL,  NULL,              NULL,               0},
    {"aux_output_2",                      "Aux output 2",                          HSC_COIL, 59,     0, false, NULL,  NULL,              NULL,               0},
    {"aux_output_3",                      "Aux output 3",                          HSC_COIL, 60,     0, false, NULL,  NULL,              NULL,               0},
    {"aux_output_4",                      "Aux output 4",                          HSC_COIL, 61,     0, false, NULL,  NULL,              NULL,               0},
    {"high_temp_shutdown",                "High temp shutdown",                    HSC_COIL, 64,     0, false, NULL,  "safety",          NULL,               0},
    {"low_oil_pressure_shutdown",         "Low oil pressure shutdown",             HSC_COIL, 65,     0, false, NULL,  "safety",          NULL,               0},
    {"high_temp_warning",                 "High temp warning",                     HSC_COIL, 80,     0, false, NULL,  "problem",         NULL,               0},
    {"low_oil_pressure_warning",          "Low oil pressure warning",              HSC_COIL, 81,     0, false, NULL,  "problem",         NULL,               0},
};

static uint16_t reg(const hsc_snapshot_t *s, uint16_t addr) { return s->regs[addr - HSC_REG_START]; }

bool hsc_take_coils(hsc_snapshot_t *s, const uint8_t *pdu, size_t n)
{
    if (n != 2 + HSC_COIL_BYTES || pdu[0] != 0x01 || pdu[1] != HSC_COIL_BYTES) return false;
    memcpy(s->coils, pdu + 2, HSC_COIL_BYTES);
    return true;
}

bool hsc_take_regs(hsc_snapshot_t *s, const uint8_t *pdu, size_t n)
{
    if (n != 2 + 2 * HSC_REG_COUNT || pdu[0] != 0x03 || pdu[1] != 2 * HSC_REG_COUNT) return false;
    for (int i = 0; i < HSC_REG_COUNT; i++) s->regs[i] = (uint16_t)(pdu[2 + 2 * i] << 8 | pdu[3 + 2 * i]);
    return true;
}

static size_t text(char *out, size_t cap, const char *t)
{
    size_t k = strlen(t);
    if (k >= cap) return 0;
    memcpy(out, t, k + 1);
    return k;
}

/* mag / 10^dec with dec decimals, and a sign: integers only (no %f in newlib-nano). */
static size_t num(char *out, size_t cap, bool neg, uint32_t mag, uint8_t dec)
{
    const char *sg = neg ? "-" : "";
    int k;
    if (dec == 0) k = snprintf(out, cap, "%s%lu", sg, (unsigned long)mag);
    else if (dec == 1) k = snprintf(out, cap, "%s%lu.%01lu", sg, (unsigned long)(mag / 10), (unsigned long)(mag % 10));
    else k = snprintf(out, cap, "%s%lu.%02lu", sg, (unsigned long)(mag / 100), (unsigned long)(mag % 100));
    return k > 0 && (size_t)k < cap ? (size_t)k : 0;
}

size_t hsc_value(const hsc_snapshot_t *s, const hsc_entity_t *e, char *out, size_t cap)
{
    switch (e->type) {
    case HSC_COIL:
        return text(out, cap, s->coils[e->addr / 8] >> (e->addr % 8) & 1 ? "\"ON\"" : "\"OFF\"");
    case HSC_U32:
        return num(out, cap, false, (uint32_t)reg(s, e->addr) << 16 | reg(s, (uint16_t)(e->addr + 1)), e->dec);
    case HSC_S16: {
        int32_t v = reg(s, e->addr);
        if (v >= 0x8000) v -= 0x10000;
        if (e->nodata && (v == 32766 || v == 32767 || v == -32768)) return text(out, cap, "null");
        return num(out, cap, v < 0, (uint32_t)(v < 0 ? -v : v), e->dec);
    }
    default: {
        uint16_t r = reg(s, e->addr);
        if (e->nodata && (r == 0x7FFE || r == 0x7FFF || r == 0xFFFF)) return text(out, cap, "null");
        return num(out, cap, false, r, e->dec);
    }
    }
}

size_t hsc_state_json(const hsc_snapshot_t *s, char *out, size_t cap)
{
    size_t at = 0;
    for (int i = 0; i < HSC_COUNT; i++) {
        const hsc_entity_t *e = &hsc_entities[i];
        char v[16];
        size_t kl = strlen(e->key), vl = hsc_value(s, e, v, sizeof v);
        if (!vl || at + 1 + kl + 3 + vl + 1 > cap) return 0;   /* sep, "key":, value, and the '}' */
        out[at++] = i ? ',' : '{';
        out[at++] = '"';
        memcpy(out + at, e->key, kl); at += kl;
        out[at++] = '"'; out[at++] = ':';
        memcpy(out + at, v, vl); at += vl;
    }
    out[at++] = '}';
    return at;
}
