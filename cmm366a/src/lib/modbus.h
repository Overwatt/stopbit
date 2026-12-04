/* From Overwatt/stopbit (Apache-2.0). */
/*
 * modbus.h — Modbus TCP to Modbus RTU for one port: requests from up to MB_CLIENTS
 * connections go on the line one at a time, and each reply goes back to whoever asked.
 * No network code: bridge.c passes bytes in, with the time, and gets bytes out through
 * mb_io_t. See docs/superpowers/specs/2026-11-26-modbus-gateway-design.md.
 */
#ifndef MODBUS_H
#define MODBUS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MB_CLIENTS  4
#define MB_QUEUE    8           /* waiting at once, across clients */
#define MB_PDU      253         /* function and data */
#define MB_TURN_MS  100u        /* after a broadcast, before the next request */
#define MB_HIST     8           /* reply times: counts per bucket, the last for longer */
#define MB_BOUNDS_MS { 10, 25, 50, 100, 250, 500, 1000, 2500 }
#define MB_LOCAL    MB_CLIENTS  /* the gateway's own requests (device.c): replies go to io.local */
enum { MB_BC_OFF, MB_BC_ALL, MB_BC_ANSWER };   /* unit 0: refused; sent to every device, unanswered; a device that answers */

typedef struct {
    uint32_t requests;          /* taken from clients, and the gateway's own (modbus_local) */
    uint32_t replies;           /* from devices, exceptions included; to either */
    uint32_t exceptions;        /* of those, exceptions */
    uint32_t timeouts;          /* no valid reply in time: a client is answered 0x0B */
    uint32_t bad;               /* frames heard with a bad CRC, or for another unit or function */
    uint32_t busy;              /* queue full: answered 0x06 */
    uint32_t refused;           /* a function the client may not use (0x01), or a unit no device can
                                   have (0x0A): 0 without broadcasts, 248 to 255; or an RTU frame from a
                                   client that will not do (bad CRC, unknown length) */
    uint32_t broadcasts;
    uint32_t last_ms, max_ms;   /* response time */
    uint64_t total_ms;          /* over `replies`, for the average */
    uint32_t hist[MB_HIST + 1];
} mb_stats_t;

typedef struct {
    size_t (*line)(void *ctx, const uint8_t *d, size_t n);          /* all of it, or 0: not now */
    void   (*reply)(void *ctx, int client, const uint8_t *d, size_t n);
    /* A local request ended: status 0 and the reply's PDU (function, then data; an
     * exception is function | 0x80 and its code), or -1: no valid reply in time. */
    void   (*local)(void *ctx, uint32_t tag, int status, const uint8_t *pdu, size_t n);
    void   *ctx;
} mb_io_t;

typedef struct {
    int8_t   client;            /* -1: whoever asked has gone */
    uint8_t  unit;
    uint16_t tid, len;          /* len: of pdu */
    uint16_t timeout_ms;        /* 0: the port's */
    uint32_t tag;               /* a local request's, given back with its reply */
    uint8_t  pdu[MB_PDU];
} mb_req_t;

typedef struct {
    mb_io_t  io;
    uint32_t timeout_ms, gap_us;
    uint8_t  broadcast;         /* MB_BC_*: what unit 0 is (bridge sets it) */
    bool     rtu;               /* clients send RTU frames and are answered in them (modbus_set_rtu) */
    uint32_t turn_us;           /* quiet before any request, beyond gap_us (device.c sets it) */
    struct { uint8_t buf[7 + MB_PDU]; uint16_t n; bool open, may_write; } cl[MB_CLIENTS];
    mb_req_t q[MB_QUEUE];       /* q[0] is the one on the line while state != MB_IDLE */
    uint8_t  qn;
    uint8_t  state;
    uint32_t at;                /* ms: when the request went (or finished going) out */
    uint8_t  rx[256];
    uint16_t rxn;
    bool     rx_over;
    mb_stats_t s;
} modbus_t;

enum { MB_IDLE, MB_SENDING, MB_WAITING, MB_TURNAROUND };

uint16_t modbus_crc(const uint8_t *d, size_t n);

/* gap_us: the silence that ends a frame (3.5 characters, or the port's setting). */
void modbus_init(modbus_t *m, const mb_io_t *io, uint32_t timeout_ms, uint32_t gap_us);
void modbus_open(modbus_t *m, int client, bool may_write);
void modbus_may_write(modbus_t *m, int client, bool may_write);    /* its access changed */
/* Clients' framing: false Modbus TCP, true RTU frames over TCP. A change forgets what each
 * client has half sent. */
void modbus_set_rtu(modbus_t *m, bool rtu);
/* Gone: what it had waiting is dropped; one on the line finishes, unanswered. */
void modbus_close(modbus_t *m, int client);
/* Bytes from a client, in any pieces: Modbus TCP, or RTU frames when m->rtu (each RTU frame
 * replaces what that client has waiting). False: not Modbus TCP; close the connection (never
 * for RTU). */
bool modbus_from_client(modbus_t *m, int client, const uint8_t *d, size_t n, uint32_t now_ms);
/* The gateway's own request: unit, PDU (function and data). Its reply or timeout goes to
 * io.local with `tag`. False: queue full, bad length, or unit not 1-247 (0 is a broadcast,
 * which has no reply). */
/* True if any of the gateway's own requests is queued or on the line. */
bool modbus_local_pending(const modbus_t *m);
bool modbus_local(modbus_t *m, uint8_t unit, const uint8_t *pdu, uint16_t len, uint16_t timeout_ms, uint32_t tag);
/* Bytes heard on the line. */
void modbus_from_line(modbus_t *m, const uint8_t *d, size_t n);
/* quiet_us: since the last byte heard; tx_idle: all sent, the line released. */
void modbus_poll(modbus_t *m, uint32_t now_ms, uint32_t quiet_us, bool tx_idle);

#endif
