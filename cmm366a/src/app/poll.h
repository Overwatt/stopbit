/* poll.h — reads the HSC941 every period while MQTT and poll are on: FC01 coils 0 to 87, then FC03
 * registers 0x0007 to 0x0041, to one unit. These two reads are the firmware's only Modbus
 * requests of its own, and they are built from constants (only the unit is a setting). Keeps
 * the last good snapshot and whether the controller answers. Pure C: requests go out through
 * `send` (main.c: gateway_local), replies come back through poll_reply. */
#ifndef POLL_H
#define POLL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hsc941.h"

#define POLL_OFFLINE_AFTER 3          /* failed polls in a row: the controller is offline */
#define POLL_STUCK_MS      60000      /* a request with no reply this long fails (a backstop:
                                         modbus always answers, after at most 8 x 5 s queued) */

/* Queue a request; false: not now (the queue is full), try again later. */
typedef bool (*poll_send_t)(void *ctx, uint8_t unit, const uint8_t *pdu, uint16_t len, uint32_t tag);

typedef struct {
    poll_send_t send;
    void       *ctx;
    bool        on;
    uint8_t     unit;
    uint32_t    period_ms;
    uint8_t     step;                 /* poll.c's: idle, coils sent, registers due, registers sent */
    uint32_t    tags;                 /* the last tag given out */
    uint32_t    want;                 /* the tag of the request on its way; 0: none */
    uint32_t    t_start, t_sent;      /* this poll began; its request went */
    bool        started;              /* t_start is set */
    hsc_snapshot_t next;              /* this poll's replies so far */
    hsc_snapshot_t snap;              /* the last good poll's */
    bool        have;                 /* snap is set */
    bool        online;               /* the last poll was good, or fewer than 3 failed since */
    uint8_t     fails;                /* failed polls in a row */
    uint32_t    seq;                  /* good polls */
    uint32_t    t_good;               /* when the last good poll ended */
    uint32_t    failed;               /* failed polls in all */
} poll_t;

void poll_init(poll_t *p, poll_send_t send, void *ctx);
/* on: a broker is set and poll is on. A change of on or unit starts afresh (no snapshot, not online). */
void poll_configure(poll_t *p, bool on, uint8_t unit, uint16_t poll_s);
void poll_tick(poll_t *p, uint32_t now);
/* A local request ended (gateway's io.local): status 0 and the reply's PDU, or -1. Replies
 * whose tag isn't the one awaited are ignored. Sends nothing itself (it runs inside modbus). */
void poll_reply(poll_t *p, uint32_t tag, int status, const uint8_t *pdu, size_t n, uint32_t now);

#endif
