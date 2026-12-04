/* poll.c — see poll.h. Pure C; tests/test_poll.c. */
#include "poll.h"
#include <string.h>

enum { IDLE, COILS, REGS_DUE, REGS };

/* The only two requests: constants, never built from anything else. */
static const uint8_t READ_COILS[5] = { 0x01, 0x00, 0x00, 0x00, 0x58 };   /* FC01, coil 0, 88 */
static const uint8_t READ_REGS[5]  = { 0x03, 0x00, 0x07, 0x00, 0x3B };   /* FC03, 0x0007, 59 */

void poll_init(poll_t *p, poll_send_t send, void *ctx)
{
    memset(p, 0, sizeof *p);
    p->send = send;
    p->ctx = ctx;
    p->unit = 1;
    p->period_ms = 5000;
}

void poll_configure(poll_t *p, bool on, uint8_t unit, uint16_t poll_s)
{
    if (on != p->on || unit != p->unit) {
        p->step = IDLE; p->want = 0; p->started = false;
        p->have = false; p->online = false; p->fails = 0;
    }
    p->on = on;
    p->unit = unit;
    p->period_ms = (uint32_t)poll_s * 1000u;
}

static uint32_t fresh(poll_t *p)
{
    if (++p->tags == 0) p->tags = 1;      /* 0 means "none" */
    return p->tags;
}

static bool request(poll_t *p, const uint8_t pdu[5], uint32_t now)
{
    uint32_t tag = fresh(p);
    if (!p->send(p->ctx, p->unit, pdu, 5, tag)) return false;
    p->want = tag;
    p->t_sent = now;
    return true;
}

static void finish(poll_t *p, bool ok, uint32_t now)
{
    p->step = IDLE;
    p->want = 0;
    if (ok) {
        p->snap = p->next;
        p->have = true;
        p->online = true;
        p->fails = 0;
        p->seq++;
        p->t_good = now;
        return;
    }
    p->failed++;
    if (p->fails < 255) p->fails++;
    if (p->fails >= POLL_OFFLINE_AFTER) p->online = false;
}

void poll_tick(poll_t *p, uint32_t now)
{
    if (!p->on) return;
    switch (p->step) {
    case IDLE:
        if (p->started && now - p->t_start < p->period_ms) return;
        if (!request(p, READ_COILS, now)) return;            /* queue full: next tick */
        p->t_start = now;
        p->started = true;
        p->step = COILS;
        return;
    case REGS_DUE:
        if (request(p, READ_REGS, now)) p->step = REGS;
        return;
    default:                                                  /* COILS, REGS: waiting */
        if (now - p->t_sent >= POLL_STUCK_MS) finish(p, false, now);
        return;
    }
}

void poll_reply(poll_t *p, uint32_t tag, int status, const uint8_t *pdu, size_t n, uint32_t now)
{
    if (!p->on || tag == 0 || tag != p->want) return;
    p->want = 0;
    if (p->step == COILS) {
        if (status == 0 && hsc_take_coils(&p->next, pdu, n)) p->step = REGS_DUE;
        else finish(p, false, now);
    } else if (p->step == REGS) {
        finish(p, status == 0 && hsc_take_regs(&p->next, pdu, n), now);
    }
}
