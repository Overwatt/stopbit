/*
 * cfg.h — Device configuration: schema, text parsing, validation, JSON.
 * Pure C with no hardware dependencies; tests/test_cfg.c runs it on the host.
 *
 * Changes arrive as "key=value" lines (port1.baud=19200, net.mode=static).
 * A change set is applied to a copy, validated as a whole, then committed.
 */
#ifndef CFG_H
#define CFG_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "acl.h"

/* Serial ports: 4 on the N540, 8 on the N580 (BOARD_N580 comes from the build).
 * Per-port bit fields below are 8 bits wide. */
#ifdef BOARD_N580
#define PORTS     8
#define PORTS_STR "8"
#else
#define PORTS     4
#define PORTS_STR "4"
#endif
_Static_assert(PORTS <= 8, "per-port bit fields are 8 bits");
/* quiet: 4 bits per port. Stored: on 4 ports it fills the padding after web_key. */
#if PORTS > 4
typedef uint32_t quiet_bits_t;
#else
typedef uint16_t quiet_bits_t;
#endif

enum { MODE_SERVER, MODE_CLIENT, MODE_UDP, MODE_MODBUS };   /* older firmware takes an unknown mode as UDP */
#define MB_TIMEOUT_MS 1000u        /* a Modbus gateway's wait for a reply, unless set */
enum { PARITY_NONE, PARITY_EVEN, PARITY_ODD };

typedef struct {
    char     name[24];
    char     remote_host[48];      /* client: required. udp: blank = last sender */
    uint32_t baud;
    uint16_t local_port, remote_port;
    uint16_t gap_ms;               /* silence that ends a packet; 0 = 3.5 characters */
    uint16_t packet_len;           /* flush at this many bytes regardless */
    uint8_t  enabled, mode, data_bits, parity, stop_bits;
    uint8_t  echo_cancel;          /* drop what we hear while transmitting */
    uint8_t  loopback;             /* on-chip TX->RX, for testing without wiring */
    uint8_t  listen_only;          /* never transmit. Was padding, always 0 in old records */
} port_cfg_t;

typedef struct {
    uint8_t  dhcp;
    uint32_t ip, mask, gw, dns;    /* network byte order */
} net_cfg_t;

typedef struct {
    uint32_t port;                 /* first and 32-bit: fixes the struct's alignment */
    char     host[48], user[64], password[64];
    uint8_t  enabled;
    uint8_t  control;              /* accept changes over MQTT */
    uint8_t  no_announce;          /* no HA discovery. Was padding, always 0 */
} mqtt_cfg_t;

/* Settings added later, kept in a record of their own (cfg_store.c) that older
 * firmware never reads. Zero is each one's default. */
typedef struct {
    char    ntp[48];               /* time server; blank = the DHCP server's, then pool.ntp.org */
    char    topic[48];             /* MQTT base topic; blank = the host name */
    uint8_t mqtt_tls;              /* MQTT over TLS: the broker's certificate is checked (mqtt_tls.c) */
    uint8_t pad_;
    uint16_t modbus_timeout[PORTS]; /* ms a Modbus gateway waits for a reply; 0 = MB_TIMEOUT_MS */
    uint8_t modbus_broadcast;      /* bit per port: unit 0 goes to every device. Else refused */
    uint8_t modbus_no_tcp;         /* bit per port: a Modbus port opens no listener; only its devices use the line */
    uint8_t modbus_rtu;            /* bit per port: TCP clients send RTU frames (modbus_framing=rtu) */
    uint8_t modbus_answer;         /* bit per port: unit 0 is a device that answers (modbus_broadcast=answer);
                                      modbus_broadcast's bit is then clear */
    uint8_t ip[PORTS][4];          /* each port's own address (portN.ip), network byte order; 0 = every address */
    uint8_t ip_enabled;            /* in the stored record only (cfg_store.c): bit per port that is on and has, or had in
                                      the stored record, an address: the main record has such a port off, for
                                      older firmware, and a save cut short between the two records reads old or new */
    uint8_t dev_off[2];            /* bit per device (devN.enabled=0): its settings kept, not polled, not in HA.
                                      Older firmware polls it */
    uint8_t spare[127 - 6 * (PORTS - 4)];   /* for later settings: 127 on 4 ports, 103 on 8 */
} more_cfg_t;
_Static_assert(sizeof(more_cfg_t) == 256, "more_cfg_t is stored: keep its size");

/* A device polled on a port, by a profile (device.c). Kept in a record of its own
 * (cfg_store.c), so older firmware never reads it. */
#define DEVS 16
typedef struct {
    char    profile[25];           /* a profile id; empty: no device here */
    char    name[25];              /* in MQTT topics and HA IDs: a-z 0-9 _ - */
    char    label[33];             /* HA's name for the device; empty: the name */
    char    prefix[25];            /* ids=esphome: the ESP32's entity ID prefix, a-z 0-9 _ */
    uint8_t port, address, controls, ids;   /* ids: 0 own IDs, 1 the ESP32's */
} dev_cfg_t;

typedef struct {
    char       device_name[32];
    net_cfg_t  net;
    port_cfg_t port[PORTS];
    uint8_t    web_set;            /* a web password exists */
    uint8_t    web_salt[16], web_key[32];
    quiet_bits_t quiet;             /* 4 bits per port, see cfg_quiet_min. Was padding, always 0 */
    /* --- end of schema 1 --- */
    mqtt_cfg_t mqtt;
    /* --- end of schema 2; what follows is stored apart, see cfg_store.c --- */
    acl_t      access[PORTS];
    more_cfg_t more;
    dev_cfg_t  dev[DEVS];
} cfg_t;

/* For the event log: the ports a change touched (bit per port), its own record and what is
 * kept apart from it (access list, quiet, Modbus options, address); and whether the devices changed. */
uint32_t cfg_ports_changed(const cfg_t *was, const cfg_t *now);
bool cfg_devs_changed(const cfg_t *was, const cfg_t *now);
/* Whether device i (0-based) is on (devN.enabled, the default). */
bool cfg_dev_enabled(const cfg_t *c, int i);
/* Minutes without traffic or a client before a port alerts; 0 = never. */
uint16_t cfg_quiet_min(const cfg_t *c, int port);
/* How long a Modbus gateway on this port waits for a reply, ms. */
unsigned cfg_modbus_timeout(const cfg_t *c, int port);
/* Whether a Modbus gateway on this port listens for Modbus TCP clients (the default). */
bool cfg_modbus_tcp(const cfg_t *c, int port);
/* What unit 0 is on this port's Modbus gateway: "0" refused, "1" every device, "answer" a device that answers. */
const char *cfg_modbus_unit0(const cfg_t *c, int port);
/* Whether this port's TCP clients send RTU frames rather than Modbus TCP. */
bool cfg_modbus_rtu(const cfg_t *c, int port);

/* The port's own address (portN.ip), network byte order; 0: every address the gateway has. */
uint32_t cfg_port_ip(const cfg_t *c, int port);
#define EXTRA_IPS (PORTS - 1)      /* addresses besides the main one, at most: one per port (src/ipalias: IPALIAS_MAX) */
void cfg_defaults(cfg_t *c);
/* Network back to DHCP, web password cleared; the rest stays. */
void cfg_reset_access(cfg_t *c);
/* Applies lines in `body` (modified in place) to *c. False + message on error. */
bool cfg_parse(cfg_t *c, char *body, char *err, size_t errlen);
bool cfg_validate(const cfg_t *c, char *err, size_t errlen);
/* JSON without secrets. Returns length, or 0 if it did not fit. */
size_t cfg_json(const cfg_t *c, char *out, size_t max);
/* One port's settings as a JSON object. */
size_t cfg_port_json(const port_cfg_t *p, char *out, size_t max);
/* Every setting as "key=value" lines that cfg_parse accepts back (no secrets). */
size_t cfg_lines(const cfg_t *c, char *out, size_t max);
/* Device i's lines (devN.*), or "devN.profile=" alone if there is none. 0 if they do not fit. */
size_t cfg_dev_lines(const cfg_t *c, int i, char *out, size_t max);
/* "..." with escapes; returns chars written (no NUL counted). */
size_t json_str(const char *s, char *out, size_t max);
bool ip4_parse(const char *s, uint32_t *out);
void ip4_fmt(uint32_t ip, char out[16]);
#endif
