/* config.h — the settings: defaults, checks, the EEPROM slot format, and named access for the
 * console and the web page. Pure C. */
#ifndef CONFIG_H
#define CONFIG_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "acl.h"

#define CFG_SSID_MAX      32
#define CFG_PASS_MAX      64
#define CFG_HOST_MAX      64
#define CFG_USER_MAX      64
#define CFG_MQTT_PASS_MAX 64
#define CFG_PREFIX_MAX    32
#define CFG_SLOT_SIZE     1024
#define CFG_MAGIC         0x434D4D31u      /* "CMM1" */
#define CFG_VERSION       8                /* written; versions 1 (project 1), 2 (project 2),
                                              3 (the RS232 option), 4 (the relay), 5 (the
                                              inputs), 6 (polling off) and 7 (the USB power)
                                              are read too, and any later version: from 3 on,
                                              fields are only ever appended, and existing ones
                                              keep their meaning and valid values. 8: the web
                                              key (PBKDF2), after usb_power; version 7's hash
                                              bytes stay, written as zero */
enum { CFG_8N1, CFG_8E1, CFG_8O1, CFG_8N2 };
enum { CFG_LINE_RS485, CFG_LINE_RS232 };   /* the same numbers as uart.h's LINE_RS485, LINE_RS232 */
enum { CFG_RELAY_OFF, CFG_RELAY_ON };      /* relay_control */
enum { CFG_INPUT_OFF, CFG_INPUT_CLOSED, CFG_INPUT_OPEN };   /* input1, input2; the same numbers
                                                               as inputs.h's INPUT_* */
enum { CFG_POLL_OFF, CFG_POLL_ON };       /* poll */
enum { CFG_USB_OFF, CFG_USB_ON };         /* usb_power */
typedef struct {
    char     wifi_ssid[CFG_SSID_MAX + 1];
    char     wifi_pass[CFG_PASS_MAX + 1];
    uint8_t  web_salt[16];
    uint8_t  web_key[32];           /* PBKDF2-HMAC-SHA256(web password, web_salt, 30000 rounds):
                                       signed requests are checked with it (src/lib/signreq);
                                       all zero: no web password set */
    acl_t    writers;               /* entries all have write=1; n == 0: nobody may write */
    uint32_t rs485_baud;            /* 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200 */
    uint8_t  rs485_format;          /* CFG_8N1 .. CFG_8N2 */
    uint16_t rs485_timeout_ms;      /* 50..5000 */
    uint16_t rs485_turn_ms;         /* 0..1000: quiet on the line before each request */
    uint16_t mbtcp_port;            /* 1..65535, default 502 */
    uint16_t http_port;             /* 1..65535, default 80, != mbtcp_port */
    uint32_t module_baud;           /* 115200 or 460800 */
    char     mqtt_host[CFG_HOST_MAX + 1];   /* letters, digits, '.', '-'; "" = MQTT and polling off */
    uint16_t mqtt_port;                     /* 1..65535, default 1883 */
    char     mqtt_user[CFG_USER_MAX + 1];   /* printable ASCII; "" = no login */
    char     mqtt_pass[CFG_MQTT_PASS_MAX + 1]; /* printable ASCII; never shown */
    char     mqtt_prefix[CFG_PREFIX_MAX + 1];  /* Home Assistant's discovery prefix, default "homeassistant" */
    uint16_t poll_s;                        /* 1..3600, default 5 */
    uint8_t  poll_unit;                     /* the controller's Modbus address, 1..247, default 1 */
    uint8_t  line;                          /* CFG_LINE_RS485 (default) or CFG_LINE_RS232: the
                                               controller's port; the rs485_* settings apply to it */
    uint8_t  relay_control;                 /* CFG_RELAY_OFF (default): the relay is never
                                               driven; CFG_RELAY_ON: switchable (page, MQTT,
                                               console), off at every start */
    uint8_t  input1, input2;                /* terminals 3 and 4: CFG_INPUT_OFF (default): not
                                               used; CFG_INPUT_CLOSED: active while the contact
                                               is closed (to B-); CFG_INPUT_OPEN: active while it
                                               is open */
    uint8_t  poll;                          /* CFG_POLL_ON (default): read the controller
                                               every poll_s while a broker is set;
                                               CFG_POLL_OFF: never (other clients read it
                                               through the gateway) */
    uint8_t  usb_power;                     /* the USB host port's 5 V (PC8): CFG_USB_OFF
                                               (default) or CFG_USB_ON, set at every start and
                                               switched live (page, console, MQTT) */
} cfg_t;
void     cfg_defaults(cfg_t *c);    /* empty WiFi, no web password, empty writers, RS485 9600 8N1,
                                       1000 ms, 0 ms, 502, 80, 115200; MQTT off, 1883, homeassistant, 5 s, unit 1, relay_control off,
                                       both inputs off, polling on, the USB port off */
bool     cfg_valid(const cfg_t *c);
uint32_t cfg_crc32(const void *d, size_t n);   /* IEEE 802.3 (zlib's crc32) */
/* Slot: magic u32, version u16, length u16, seq u32, payload, crc32 u32 over everything before
 * it. Little-endian, field by field (never memcpy of the struct). Unused bytes 0xFF. */
void     cfg_encode(const cfg_t *c, uint32_t seq, uint8_t out[CFG_SLOT_SIZE]);
bool     cfg_decode(const uint8_t in[CFG_SLOT_SIZE], cfg_t *c, uint32_t *seq); /* also cfg_valid;
                                       version 1 (project 1), 2 (project 2), 3 (the RS232 option), 4 (the relay),
                                       5 (the inputs), 6 (polling off), 7, or a later version with at least
                                       version 7's fields (the rest ignored); an older slot gets the defaults for
                                       what it lacks */
/* Both slots as read: 0 or 1 for the one used (higher seq wins; a seq wrap is fine with
 * serial-number arithmetic), -1 if neither is valid (then *c = defaults, *seq = 0). */
int      cfg_pick(const uint8_t a[CFG_SLOT_SIZE], const uint8_t b[CFG_SLOT_SIZE], cfg_t *c, uint32_t *seq);
/* Where a save goes when no slot is known to be in use: 0 or 1, the slot other than the newest
 * valid one, and *next = its seq + 1 (slot 0 and seq 1 if neither is valid). */
int      cfg_save_slot(const uint8_t a[CFG_SLOT_SIZE], const uint8_t b[CFG_SLOT_SIZE], uint32_t *next);
/* Named settings for console and web: "writers", "line" (rs485 rs232), "rs485_baud", "rs485_format" (8N1 8E1 8O1
 * 8N2), "rs485_timeout_ms", "rs485_turn_ms", "mbtcp_port", "http_port", "module_baud",
 * "wifi_ssid", "wifi_pass", "mqtt_host", "mqtt_port", "mqtt_user", "mqtt_pass",
 * "mqtt_prefix", "poll_s", "poll_unit", "relay_control" (off on), "input1" and "input2" (off closed open), "poll" (on off), "usb_power" (on off). writers text: comma-separated addresses or a.b.c.d/nn subnets,
 * e.g. "192.0.2.10, 192.0.2.0/24"; "" or "none" clears. On error *c is unchanged and err
 * says why. */
bool     cfg_set(cfg_t *c, const char *name, const char *value, char *err, size_t errlen);
/* One "name value" line per setting for display, never wifi_pass, mqtt_pass or the web hash
 * (the passwords show as "set" or "not set"; the web password likewise as "web_password"). */
void     cfg_show(const cfg_t *c, void (*line)(void *ctx, const char *text), void *ctx);
/* The settings the network may change (POST /api/config), in GET /api/settings' order;
 * NULL-terminated. Never wifi_*, module_baud, http_port, mbtcp_port or a password. */
extern const char *const CFG_NET_NAMES[];
/* Those settings as "name=value\n" lines, values as cfg_set takes them, so cfg_apply_lines
 * takes the text back unchanged. Never a secret. The length, or 0 if out (cap, with its NUL)
 * is too small. */
size_t   cfg_lines(const cfg_t *c, char *out, size_t cap);
/* "name=value" lines from the network (body need not end in a NUL; len counts). Every line is
 * checked against a copy of *c, and *c changes only if all are good and the result is valid.
 * Blank lines, CR before LF, and lines starting with '#' are fine. A name not in
 * CFG_NET_NAMES, or given twice, is an error. On error err says "line N: ..." and *c is
 * unchanged. */
bool     cfg_apply_lines(cfg_t *c, const char *body, size_t len, char *err, size_t errlen);
/* writers as text: "192.0.2.10, 192.0.2.0/24" (no role words), or "" when empty. */
void     cfg_writers_text(const cfg_t *c, char out[ACL_TEXT]);
#endif
