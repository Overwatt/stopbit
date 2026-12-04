/* cmm.h — the CMM's own entities for Home Assistant (the "CMM366A" device): their table, and the
 * state they read from (health, the gateway's counters, the settings), written as one JSON
 * object. Never anything private: no WiFi name, password, broker or address (the write list is
 * a count). Pure C. */
#ifndef CMM_H
#define CMM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"

#define CMM_COUNT 23
enum { CMM_NUM, CMM_TEXT, CMM_BOOL };          /* a number, a string, ON/OFF (a binary_sensor) */

typedef struct {
    const char *key;          /* the JSON key; the unique id and the config topic end in cmm_<key> */
    const char *name;         /* Home Assistant's entity name */
    const char *unit, *dev_cla, *stat_cla;   /* NULL: none */
    uint8_t     kind;
} cmm_entity_t;

extern const cmm_entity_t cmm_entities[CMM_COUNT];

typedef struct {
    /* live: change all the time; sent at least every 60 s */
    int8_t   rssi;                  /* dBm, 0: unknown (sent as null) */
    uint32_t uptime_s;
    uint32_t requests, replies, exceptions, timeouts;   /* the gateway's, since start */
    /* slow: a change sends the state at once */
    const char *restart;            /* board_reset_cause(): a fixed word, no quotes; NULL: null */
    uint8_t  clients;               /* Modbus TCP clients connected */
    uint8_t  line, rs485_format, poll, relay_control, input1, input2, poll_unit;
    uint8_t  writers;               /* how many entries the write list has */
    uint32_t rs485_baud;
    uint16_t rs485_timeout_ms, rs485_turn_ms, mbtcp_port, http_port, poll_s;
    bool     unsaved;               /* settings changed since the last save */
    /* for ha, not in the JSON: the controller link while polling is off (gateway_link), and the
       USB port's power (cfg.usb_power), which ha sends on its own topic */
    bool     gw_known, gw_online;
    bool     usb_power;
} cmm_state_t;

/* The settings' fields from c. */
void   cmm_settings(cmm_state_t *s, const cfg_t *c);
/* True if every slow field is equal (restart compared as text; NULL equals only NULL). The live
 * fields and gw_known, gw_online, usb_power don't count. */
bool   cmm_same(const cmm_state_t *a, const cmm_state_t *b);
/* {"rssi":...,"unsaved":"ON"}: every table key, in table order, NUL-terminated. Returns its
 * length, 0 if cap is too small. */
size_t cmm_state_json(const cmm_state_t *s, char *out, size_t cap);

#endif
