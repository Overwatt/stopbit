/* gateway.c — see gateway.h. Client slots follow modbus's (MB_CLIENTS); a client is known to
 * net by its remote port. */
#include "gateway.h"
#include <string.h>
#include "acl.h"
#include "uart.h"
_Static_assert((int)CFG_LINE_RS485 == (int)LINE_RS485 && (int)CFG_LINE_RS232 == (int)LINE_RS232, "config.h's and uart.h's port numbers");

static modbus_t mb;
static net_t *gw_net;
static const cfg_t *gw_cfg;
static uint32_t line_baud;
static uint8_t line_format, line_which;
static struct { bool used; uint16_t rport; uint32_t ip; bool may_write; uint32_t t_last; } cl[MB_CLIENTS];
static uint32_t turned_away, replaced, idle_closed;
static uint32_t seen_timeouts, seen_replies;
static uint8_t timeouts_in_a_row;
static uint32_t t_heard;               /* the last reply or timeout seen */
static bool heard;                     /* t_heard is set */

static bool may_write(uint32_t ip) {
    return gw_cfg->writers.n > 0 && acl_role(&gw_cfg->writers, ip) == ACL_WRITE;
}

/* 3.5 characters at the line's speed (the Modbus RTU frame gap), at least 1750 us. */
static uint32_t gap_us(const cfg_t *c) {
    uint32_t bits = 10u + (c->rs485_format == CFG_8E1 || c->rs485_format == CFG_8O1 || c->rs485_format == CFG_8N2);
    uint32_t us = (uint32_t)(3500000ull * bits / c->rs485_baud);   /* 3.5 x bits x 1e6 us / baud */
    return us < 1750u ? 1750u : us;
}

static size_t io_line(void *ctx, const uint8_t *d, size_t n) { (void)ctx; return line_write(d, n); }
static void io_reply(void *ctx, int client, const uint8_t *d, size_t n) {
    (void)ctx;
    if (client < 0 || client >= MB_CLIENTS || !cl[client].used) return;
    if (!net_send(gw_net, cl[client].rport, d, n)) {         /* no room: the client will time out */
        net_close(gw_net, cl[client].rport);
    }
}
static void (*local_fn)(uint32_t tag, int status, const uint8_t *pdu, size_t n);

static void io_local(void *ctx, uint32_t tag, int status, const uint8_t *pdu, size_t n) {
    (void)ctx;
    if (local_fn) local_fn(tag, status, pdu, n);
}

static void line_settings(const cfg_t *c) {
    mb.timeout_ms = c->rs485_timeout_ms;
    mb.gap_us = gap_us(c);
    mb.turn_us = (uint32_t)c->rs485_turn_ms * 1000u;
    if (c->line != line_which || c->rs485_baud != line_baud || c->rs485_format != line_format) {
        line_init(c->line, c->rs485_baud, c->rs485_format);
        line_which = c->line;
        line_baud = c->rs485_baud;
        line_format = c->rs485_format;
    }
}

void gateway_init(net_t *net, const cfg_t *cfg) {
    gw_net = net;
    gw_cfg = cfg;
    static const mb_io_t io = {io_line, io_reply, io_local, NULL};
    modbus_init(&mb, &io, cfg->rs485_timeout_ms, gap_us(cfg));
    line_baud = 0;                                           /* forces the first line_init */
    line_settings(cfg);
    memset(cl, 0, sizeof cl);
    turned_away = replaced = idle_closed = 0;
    seen_timeouts = seen_replies = 0;
    timeouts_in_a_row = 0;
    heard = false;
}

static int find(uint16_t rport) {
    for (int i = 0; i < MB_CLIENTS; i++)
        if (cl[i].used && cl[i].rport == rport) return i;
    return -1;
}

/* Client i has a request queued or on the line. */
static bool busy(int i) {
    for (uint8_t k = 0; k < mb.qn; k++) if (mb.q[k].client == i) return true;
    return false;
}

/* How long client i has been silent; negative if its last bytes came after now_ms. */
static int32_t silent(int i, uint32_t now_ms) { return (int32_t)(now_ms - cl[i].t_last); }

/* The slot a new client from ip may take when all are used (gateway.h), or -1. */
static int quiet_slot(uint32_t ip, uint32_t now_ms) {
    int best = -1;
    bool best_same = false;
    int32_t best_quiet = 0;
    for (int i = 0; i < MB_CLIENTS; i++) {
        int32_t quiet = silent(i, now_ms);
        if (quiet < (int32_t)GATEWAY_IDLE_MS || busy(i)) continue;
        bool same = cl[i].ip == ip;
        if (best < 0 || (same && !best_same) || (same == best_same && quiet > best_quiet)) {
            best = i; best_same = same; best_quiet = quiet;
        }
    }
    return best;
}

void gateway_data(uint16_t rport, uint32_t ip, const uint8_t *d, size_t n, uint32_t now_ms) {
    int i = find(rport);
    if (i < 0) {
        for (i = 0; i < MB_CLIENTS && cl[i].used; i++) {}
        if (i == MB_CLIENTS) {                                  /* all used: a quiet one's, or none */
            i = quiet_slot(ip, now_ms);
            if (i < 0) { turned_away++; net_close(gw_net, rport); return; }
            modbus_close(&mb, i);
            net_close(gw_net, cl[i].rport);                     /* its close later finds no slot */
            replaced++;
        }
        cl[i].used = true;
        cl[i].rport = rport;
        cl[i].ip = ip;
        cl[i].may_write = may_write(ip);
        modbus_open(&mb, i, cl[i].may_write);
    }
    cl[i].t_last = now_ms;
    if (!modbus_from_client(&mb, i, d, n, now_ms)) {          /* not Modbus TCP */
        modbus_close(&mb, i);
        cl[i].used = false;
        net_close(gw_net, rport);
    }
}

void gateway_closed(uint16_t rport) {
    int i = find(rport);
    if (i < 0) return;
    modbus_close(&mb, i);
    cl[i].used = false;
}

void gateway_poll(uint32_t now_ms) {
    uint8_t buf[64];
    size_t n;
    while ((n = line_read(buf, sizeof buf)) > 0) modbus_from_line(&mb, buf, n);
    modbus_poll(&mb, now_ms, line_quiet_us(), line_tx_idle());
    if (mb.s.replies != seen_replies) { seen_replies = mb.s.replies; timeouts_in_a_row = 0; heard = true; t_heard = now_ms; }
    if (mb.s.timeouts != seen_timeouts) {
        uint32_t t = timeouts_in_a_row + (mb.s.timeouts - seen_timeouts);
        timeouts_in_a_row = (uint8_t)(t > 3 ? 3 : t);
        seen_timeouts = mb.s.timeouts;
        heard = true; t_heard = now_ms;
    }
    for (int i = 0; i < MB_CLIENTS; i++) {
        if (!cl[i].used || silent(i, now_ms) < (int32_t)GATEWAY_TIMEOUT_MS || busy(i)) continue;
        modbus_close(&mb, i);
        cl[i].used = false;
        net_close(gw_net, cl[i].rport);                       /* its close later finds no slot */
        idle_closed++;
    }
}

void gateway_settings(const cfg_t *cfg) {
    gw_cfg = cfg;
    line_settings(cfg);
    for (int i = 0; i < MB_CLIENTS; i++) {
        if (!cl[i].used) continue;
        bool w = may_write(cl[i].ip);
        if (w != cl[i].may_write) { cl[i].may_write = w; modbus_may_write(&mb, i, w); }
    }
}

void gateway_stats(mb_stats_t *s, uint8_t *clients) {
    *s = mb.s;
    uint8_t k = 0;
    for (int i = 0; i < MB_CLIENTS; i++) k += cl[i].used;
    *clients = k;
}

bool gateway_client(int i, uint32_t *ip, bool *w) {
    if (i < 0 || i >= MB_CLIENTS || !cl[i].used) return false;
    *ip = cl[i].ip;
    *w = cl[i].may_write;
    return true;
}

void gateway_counts(uint32_t *t, uint32_t *r, uint32_t *i) { *t = turned_away; *r = replaced; *i = idle_closed; }

bool gateway_alarm(void) { return timeouts_in_a_row >= 3; }

void gateway_link(uint32_t now_ms, bool *known, bool *online) {
    bool alarm = gateway_alarm();
    *known = heard && now_ms - t_heard < GATEWAY_QUIET_MS && (mb.s.replies > 0 || alarm);
    *online = *known && !alarm;
}

bool gateway_local(uint8_t unit, const uint8_t *pdu, uint16_t len, uint32_t tag) {
    return modbus_local(&mb, unit, pdu, len, 0, tag);        /* 0: the line timeout */
}

void gateway_local_handler(void (*fn)(uint32_t tag, int status, const uint8_t *pdu, size_t n)) { local_fn = fn; }
