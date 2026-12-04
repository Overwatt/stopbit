/* hsc941.h — the SmartGen HSC941's Modbus map as one table: per entity its key, source (a coil,
 * or a register with its scale, sign and width), name, unit and Home Assistant classes. Decodes
 * the two polled replies into a snapshot and writes the state JSON. Pure C.
 * Source: the user's ESPHome component (RAR/esphome-smartgen-hsc941 at 629af2d) and its
 * docs/HSC941_Protocol_en.pdf; where they disagree the document wins (see the plan's rulings). */
#ifndef HSC941_H
#define HSC941_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HSC_COIL_START  0         /* FC01: coils 0 to 87 */
#define HSC_COIL_COUNT  88
#define HSC_COIL_BYTES  11
#define HSC_REG_START   0x0007    /* FC03: holding registers 0x0007 to 0x0041 */
#define HSC_REG_COUNT   59
#define HSC_COUNT       110       /* entities: 51 sensors, 59 binary sensors */
#define HSC_JSON_MAX    3072      /* the state JSON's longest (3010 bytes) fits */

enum { HSC_U16, HSC_S16, HSC_U32, HSC_COIL };   /* U32: two registers, high word first */
enum { HSC_CORE = 1, HSC_DIAG = 2 };            /* enabled by default; diagnostic category */

typedef struct {
    const char *key;          /* the component's key: JSON key and the end of the unique id */
    const char *name;         /* Home Assistant's entity name */
    uint8_t     type;
    uint16_t    addr;         /* register address, or coil number */
    uint8_t     dec;          /* decimals: the value is raw / 10^dec */
    bool        nodata;       /* the "no data" readings apply (null) */
    const char *unit, *dev_cla, *stat_cla;   /* NULL: none */
    uint8_t     flags;
} hsc_entity_t;

extern const hsc_entity_t hsc_entities[HSC_COUNT];

typedef struct {
    uint8_t  coils[HSC_COIL_BYTES];   /* coil i: coils[i / 8] bit i % 8 */
    uint16_t regs[HSC_REG_COUNT];     /* register HSC_REG_START + i */
} hsc_snapshot_t;

/* A reply's PDU (function code first) into the snapshot. False, and s unchanged, unless it is
 * exactly the reply to our read: FC01 with 11 data bytes, or FC03 with 118. */
bool   hsc_take_coils(hsc_snapshot_t *s, const uint8_t *pdu, size_t n);
bool   hsc_take_regs(hsc_snapshot_t *s, const uint8_t *pdu, size_t n);
/* One entity's JSON value ("231", "50.02", "-0.5", "null", "\"ON\""), NUL-terminated. Returns
 * its length, 0 if cap is too small. */
size_t hsc_value(const hsc_snapshot_t *s, const hsc_entity_t *e, char *out, size_t cap);
/* {"<key>":<value>,...} for every entity, in table order, not NUL-terminated. Returns its
 * length, 0 if cap is too small. */
size_t hsc_state_json(const hsc_snapshot_t *s, char *out, size_t cap);

#endif
