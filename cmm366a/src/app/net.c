/* net.c — drives the WiFi module (see net.h). A state machine: POWERING → PROBING → SETUP →
 * JOINING → SERVERS → UP, and RESTART (the module off) on faults or new settings. One command or
 * send is in flight at a time. net_rx takes in events (replies, clients, data) and writes nothing
 * but a send's payload when the module prompts for it; net_poll acts on them and writes. */
#include "net.h"
#include "ip4.h"
#include "wipe.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define POWER_UP_MS      1500
#define PROBE_MS         300        /* AT probes this far apart */
#define PROBE_FAILS      10         /* unanswered at one speed: try the other; twice that: restart */
#define SETTLE_MS        5000       /* probing after a command that can stall the module */
#define SLOW_PROBE_MS    2500       /* after a send answered ERROR (the module may be writing its flash,
                                       NOTES): one AT this often, */
#define SLOW_SETTLE_MS   15000      /* ... for this long; a module restart costs about 10 s anyway */
#define QUIET_MS         1000       /* ... and, for a server-level one (not a client's CIPSTOP), no
                                       other command until this long after its answer */
#define STOP_QUIET_MS    300        /* after a client's CIPSTOP: no other command until its CLOSED, or
                                       this long. The module says CLOSED some milliseconds after its
                                       OK, and loses a command sent just then (NOTES) */
#define SEND_DEAD_MS     1000       /* a send answered ERROR this long after its bytes went: the
                                       module could not reach the peer, and a second try fails the
                                       same way 2 s later (NOTES). It does not go again */
#define VERIFY_MS        2000       /* a server's status this long after its start's OK: a start that
                                       left nothing listening shows "close" by 1.5 s (NOTES) */
#define CMD_MS           5000       /* a command or send with no answer this long: restart at once */
#define STATUS_MS        2000       /* ... but an AT+CIPSTATUS or a client's AT+CIPSTOP this long: probed,
                                       and asked again (A276 drops a command now and then, NOTES);
                                       silence to the probe too is a restart */
#define WJAP_MS          15000      /* ... AT+WJAP= this long */
#define FAILS_MAX        3          /* commands answered ERROR in a row → restart */
#define OFF_MS           1000
#define BACKOFF_MAX_MS   60000
#define BACKOFF_RESET_MS 600000     /* UP this long: the next restart is quick again */
#define JOIN_POLL_MS     2000
#define JOIN_MS          60000
#define RSSI_MS          60000      /* AT+WJAP?, then both servers' status: this often, */
#define LATE_MS          10000      /* ... after queued replies, but at most this late */
#define IDLE_MS          30000      /* no module traffic this long: AT */
#define EARLY_MS         2000       /* DATA's CONNECTED must come within this */
#define KIND_MS          10000      /* a connected client's first 4 bytes must come within this */
#define PAYLOAD_MS       1000       /* a send's payload, or its AT+CIPSEND line, refused by the UART
                                       this long: restart */
#define LINE_ROOM        32         /* UART room for an AT+CIPSEND line, besides its payload */
#define STUCK_MS         1000       /* the parser waiting this long for DATA bytes: reset it */
#define REC              4          /* send queue record header: rport, length (little-endian) */
#define BROKER_RPORT     0          /* the broker's records (no client has port 0) */
#define BROKER_START_MS  20000      /* AT+CIPSTART for the broker: its answer within this (NOTES) */
#define BROKER_OPEN_MS   45000      /* ... and the connection within this: longer than the module's own
                                       36.5 s connect timeout, which AT+CIPSTOP=3 doesn't cut short (NOTES) */
_Static_assert(NET_TXBUF - REC <= 0xFFFF, "a record's length is 16 bits");

/* What is in flight. */
enum { C_NONE, C_PROBE, C_SETUP, C_UART, C_AUTOCONN, C_WJAP, C_WJAPS, C_WJAPIP, C_RSSI,
       C_START, C_STATUS, C_STOPSRV, C_STOPCLI, C_KEEPALIVE, C_SEND, C_BAUTO, C_BSTART, C_BSTOP };
enum { R_NONE, R_OK, R_ERROR };
/* SETUP steps; S_UART only when the module answered at the other speed. */
enum { S_UART, S_WEVENT, S_CIPEVENT, S_RECVCFG, S_AUTOCONN, S_AUTOCONN_SET, S_STOP0, S_MQTT, S_END };
static const char *const SETUP_CMD[S_END] = {
    0, "AT+WEVENT=ON", "AT+CIPEVENT=ON", "AT+CIPRECVCFG=1", "AT+CIPAUTOCONN=0", "AT+CIPAUTOCONN=0,0",
    "AT+CIPSTOP=0", "AT+MQTTAUTOSTART=0"
};
/* JOINING steps. */
enum { J_IDLE, J_WJAP, J_POLL, J_IP, J_RSSI };
/* SERVERS steps, for server 1 then 2. Start it; then its status (at once if the start answered
 * ERROR, 2 s after an OK). Listening on its port: done. The module starts the servers saved as
 * running by itself at power-up and after a rejoin, so the start's ERROR is the usual case, and
 * the server is kept: a stop and start lets a client in between and can leave nothing listening
 * (NOTES, "The servers across boots and restarts"). Not listening, or on another port: stop it
 * and start again; the second time, restart the module. */
enum { V_START, V_STATUS, V_STOP };

/* ------------------------------------------------------------------ commands -- */

/* After these the module can stall and keep only 16 bytes of what follows. */
static bool stalls(const char *s)
{
    static const char *const P[] = { "AT+CIPSTART", "AT+CIPSTOP", "AT+CIPAUTOCONN", "AT+WJAP=", "AT+UART" };
    for (size_t i = 0; i < sizeof P / sizeof *P; i++) if (!strncmp(s, P[i], strlen(P[i]))) return true;
    return false;
}

__attribute__((format(printf, 3, 4)))
static void command(net_t *n, uint8_t c, const char *fmt, ...)
{
    char b[128];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(b, sizeof b - 1, fmt, ap);
    va_end(ap);
    if (k < 0) k = 0;
    if (k > (int)sizeof b - 2) k = (int)sizeof b - 2;
    n->settle_after = stalls(b);
    n->err_ok = !strncmp(b, "AT+CIPSTOP", 10) || !strncmp(b, "AT+MQTTAUTOSTART", 16) ||   /* the module may say no */
                c == C_START ||                   /* already running: its status decides */
                c == C_BAUTO || c == C_BSTART;    /* the broker failing never restarts the module */
    b[k++] = '\r';
    n->io.write(n->io.ctx, (const uint8_t *)b, (size_t)k);   /* if refused: no answer, a restart */
    wipe(b, sizeof b);                                         /* AT+WJAP= holds the WiFi password */
    n->cmd = c; n->result = R_NONE; n->got = false; n->prompted = false;
    n->t_cmd = n->now;
    n->cmd_ms = c == C_WJAP ? WJAP_MS : c == C_BSTART ? BROKER_START_MS :
                c == C_STATUS || c == C_STOPCLI ? STATUS_MS : CMD_MS;
}

/* AT until OK, PROBE_MS apart. A stalled module may answer several probes at once, so after the
 * first OK the rest are let in (until each probe has its answer, or PROBE_MS) before going on. */
static void probe_send(net_t *n)
{
    n->io.write(n->io.ctx, (const uint8_t *)"AT\r", 3);
    n->probes++;
    n->t_probe = n->now;
}

static void probe_start(net_t *n)
{
    n->cmd = C_PROBE; n->probes = n->answers = 0; n->probe_ok = false; n->t_cmd = n->now;
    probe_send(n);
}

/* ------------------------------------------------------------------- clients -- */

static struct net_client *client(net_t *n, uint16_t rport)
{
    for (int i = 0; i < NET_CLIENTS; i++) if (n->cl[i].used && n->cl[i].rport == rport) return &n->cl[i];
    return 0;
}

static struct net_client *client_new(net_t *n, uint16_t rport)
{
    for (int i = 0; i < NET_CLIENTS; i++) {
        struct net_client *c = &n->cl[i];
        if (c->used) continue;
        memset(c, 0, offsetof(struct net_client, early));
        c->used = true; c->rport = rport; c->t_wait = n->now;
        return c;
    }
    return 0;
}

static int stop_find(const net_t *n, uint16_t rport)
{
    for (int i = 0; i < n->nstops; i++) if (n->stops[i].rport == rport) return i;
    return -1;
}

static void stop_remove(net_t *n, int i)
{
    n->nstops--;
    memmove(&n->stops[i], &n->stops[i + 1], (size_t)(n->nstops - i) * sizeof n->stops[0]);
}

/* Queue an AT+CIPSTOP=<id>,<rport>; false if the list is full. A client of unknown kind is
 * stopped on server 1, then on server 2. */
static bool stop_add(net_t *n, uint16_t rport, int kind)
{
    if (stop_find(n, rport) >= 0) return true;
    if (n->nstops >= NET_CLIENTS) return false;
    n->stops[n->nstops].rport = rport;
    n->stops[n->nstops].id = kind == NET_KIND_HTTP ? 2 : 1;
    n->stops[n->nstops].alt = kind == NET_KIND_UNKNOWN ? 2 : 0;
    n->stops[n->nstops].tries = 0;
    n->stops[n->nstops].lost = 0;
    n->nstops++;
    return true;
}

/* ---------------------------------------------------------------- send queue -- */

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static bool queued(const net_t *n, uint16_t rport)
{
    for (size_t at = 0; at < n->qn; at += REC + get16(n->q + at + 2))
        if (get16(n->q + at) == rport) return true;
    return false;
}

static bool client_queued(const net_t *n)
{
    for (size_t at = 0; at < n->qn; at += REC + get16(n->q + at + 2))
        if (get16(n->q + at) != BROKER_RPORT) return true;
    return false;
}

static void queue_drop(net_t *n, uint16_t rport)
{
    size_t at = 0;
    while (at < n->qn) {
        size_t len = REC + get16(n->q + at + 2);
        if (get16(n->q + at) != rport) { at += len; continue; }
        memmove(n->q + at, n->q + at + len, n->qn - at - len);
        n->qn -= len;
        wipe(n->q + n->qn, len);                     /* the vacated tail */
    }
}

/* The record the next piece comes from: the oldest client's (Modbus and page replies never wait
 * behind the broker), else the oldest broker's. */
static size_t next_rec(const net_t *n)
{
    for (size_t at = 0; at < n->qn; at += REC + get16(n->q + at + 2))
        if (get16(n->q + at) != BROKER_RPORT) return at;
    return 0;
}

/* How long the next piece will be. */
static size_t piece_len(const net_t *n)
{
    uint16_t len = get16(n->q + next_rec(n) + 2);
    return len < NET_PIECE ? len : NET_PIECE;
}

/* The piece in flight is finished (sent, or dropped for good): its bytes may be a password. */
static void piece_done(net_t *n)
{
    wipe(n->piece, n->piece_n);
    n->piece_n = 0;
}

/* The next piece (<= NET_PIECE bytes) out of the queue, into piece[]. */
static void piece_take(net_t *n)
{
    size_t at = next_rec(n);
    uint16_t rport = get16(n->q + at), len = get16(n->q + at + 2);
    uint16_t k = len < NET_PIECE ? len : NET_PIECE;
    memcpy(n->piece, n->q + at + REC, k);
    n->piece_n = k; n->piece_rport = rport; n->piece_tries = 0;
    if (rport == BROKER_RPORT) n->piece_id = NET_BROKER_ID;
    else {
        struct net_client *c = client(n, rport);
        n->piece_id = c && c->kind == NET_KIND_HTTP ? 2 : 1;
    }
    if (k == len) {
        memmove(n->q + at, n->q + at + REC + len, n->qn - at - REC - len);
        n->qn -= REC + len;
        wipe(n->q + n->qn, REC + len);               /* the vacated tail */
    } else {
        memmove(n->q + at + REC, n->q + at + REC + k, n->qn - at - REC - k);
        n->qn -= k;
        wipe(n->q + n->qn, k);                       /* the vacated tail */
        put16(n->q + at + 2, (uint16_t)(len - k));
    }
}

/* A client is gone: its queue and any retry go; the owner hears of it if it ever got data. */
static void client_free(net_t *n, struct net_client *c)
{
    int kind = c->kind;
    uint16_t rport = c->rport;
    bool told = kind != NET_KIND_UNKNOWN && c->connected;
    c->used = false;
    queue_drop(n, rport);
    if (n->piece_n && n->piece_rport == rport && n->cmd != C_SEND) piece_done(n);
    if (told) n->io.closed(n->io.ctx, kind, rport);
}

/* net gives up on a client (never seen by its owner): count it, then it is closed like a
 * net_close'd one (it stays in the table until the stop list has room). */
static void drop(net_t *n, struct net_client *c)
{
    n->dropped++;
    c->closing = true;
    c->early_n = 0;
}

/* A client with no room in the table: close it unseen. If the stop list is full too, it is
 * refused again at its next event. */
static void refuse(net_t *n, uint16_t rport)
{
    if (stop_add(n, rport, NET_KIND_UNKNOWN)) n->dropped++;
}

static void clients_clear(net_t *n)
{
    for (int i = 0; i < NET_CLIENTS; i++) if (n->cl[i].used) client_free(n, &n->cl[i]);
    n->nstops = 0;
    n->qn = 0;
    n->room_wait = false;
}

/* The broker socket is gone, or must go: its queued bytes are dropped, and its owner hears CLOSED
 * unless it asked for the close itself. stop: the module may still hold id 3, so an
 * AT+CIPSTOP=3 goes before it can be opened again. */
static void broker_lost(net_t *n, int why, bool stop)
{
    uint8_t was = n->b_state;
    if (was == NET_BROKER_IDLE) return;
    queue_drop(n, BROKER_RPORT);
    if (n->piece_n && n->piece_id == NET_BROKER_ID && n->cmd != C_SEND) piece_done(n);
    n->b_state = stop ? NET_BROKER_CLOSING : NET_BROKER_IDLE;
    if (was != NET_BROKER_CLOSING && n->io.broker) n->io.broker(n->io.ctx, NET_BEV_CLOSED, why, 0, 0);
}

/* The parser, with id 3 read as a tcp_client (SOCKET,3,<len>,). */
static void rx_reset(net_t *n)
{
    at_rx_init(&n->rx);
    at_rx_client(&n->rx, NET_BROKER_ID);
}

/* ------------------------------------------------------------------ the life -- */

static void power_on(net_t *n)
{
    n->baud = n->module_baud;
    n->io.baud(n->io.ctx, n->baud);
    n->io.power(n->io.ctx, true);
    n->state = NET_POWERING;
    n->t_state = n->now;
}

/* The module off and everything about it forgotten; back on after a while. A fault counts in
 * restarts and doubles the next off time; new settings or a new UART speed don't. */
static void module_off(net_t *n, bool fault)
{
    uint32_t ms = OFF_MS;
    if (fault) {
        n->restarts++;
        ms = n->backoff_ms;
        n->backoff_ms = ms * 2 < BACKOFF_MAX_MS ? ms * 2 : BACKOFF_MAX_MS;
    }
    n->io.power(n->io.ctx, false);
    n->cmd = C_NONE; n->settle = n->settle_slow = false; n->quiet = false; n->fails = 0; piece_done(n);
    n->payload_due = false;
    clients_clear(n);
    broker_lost(n, NET_BFAIL_CLOSED, false);          /* the module is off: id 3 is gone */
    n->b_auto = false;
    rx_reset(n);
    n->ip = 0; n->rssi = 0; n->checks = 0;
    n->state = NET_RESTART;
    n->t_state = n->now;
    n->off_ms = ms;
}

static void join_begin(net_t *n, uint8_t step)
{
    n->state = NET_JOINING;
    n->step = step;
    n->t_state = n->t_poll = n->now;
}

static void station_down(net_t *n)
{
    clients_clear(n);
    broker_lost(n, NET_BFAIL_CLOSED, true);
    n->ip = 0; n->rssi = 0;
    join_begin(n, J_POLL);            /* the module rejoins by itself */
}

/* A send ended. Failed: first the module is probed, one AT at a time for up to 15 s (it may be
 * busy). Then a client's piece goes again, and if that fails too its queue goes and the client is
 * closed (a cut reply is worse than none). An ERROR that came SEND_DEAD_MS or more after the bytes
 * is the module giving up on a peer it cannot reach: that piece does not go again. The broker's
 * session is dropped at once: part of the piece may have reached the broker, so a retry would
 * break its stream; MQTT opens a new one. */
static void sent(net_t *n, int r)
{
    if (r != R_OK) { n->send_fails++; n->settle = true; n->settle_slow = true; }
    if (n->piece_id == NET_BROKER_ID) {
        piece_done(n);
        if (r == R_OK) { n->fails = 0; return; }
        if (n->b_state != NET_BROKER_OPEN) return;                      /* closing anyway */
        n->send_errors++;
        broker_lost(n, NET_BFAIL_CLOSED, true);
        return;
    }
    struct net_client *c = client(n, n->piece_rport);
    if (r == R_OK) { piece_done(n); n->fails = 0; return; }
    if (!c) { piece_done(n); return; }                                 /* gone meanwhile */
    bool dead = n->now - n->t_cmd >= SEND_DEAD_MS;                      /* the module gave up on the peer */
    if (!dead && ++n->piece_tries < 2) return;                          /* the piece goes again */
    piece_done(n);
    queue_drop(n, c->rport);
    n->send_errors++;
    c->closing = true;
    c->finish = false;
}

/* A client's AT+CIPSTOP was answered. A client of unknown kind goes on to the other server's
 * stop whatever the answer: the module answers OK even for a client that server doesn't have
 * (NOTES). Otherwise an ERROR is a failure; after two the stop is given up, and that counts one
 * cmd_error (a single ERROR doesn't: the peer may have closed first, and its CLOSED removes the
 * stop). */
static void stop_done(net_t *n, int r)
{
    int i = stop_find(n, n->cmd_rport);
    if (i < 0) return;                                                  /* CLOSED came meanwhile */
    if (n->stops[i].alt) { n->stops[i].id = n->stops[i].alt; n->stops[i].alt = 0; return; }
    if (r == R_OK) { stop_remove(n, i); return; }
    if (++n->stops[i].tries >= 2) { stop_remove(n, i); n->cmd_errors++; }
}

static uint16_t srv_port(const net_t *n, unsigned id) { return id == 1 ? n->mb_port : n->http_port; }

/* A server's AT+CIPSTATUS was answered. SERVERS: listening on its port, it is open (the next
 * server, or UP); not listening, or on another port, stop it and start again; no status (an
 * ERROR, or no status line), ask again. The second failure for a server restarts the module.
 * UP: not listening on its port is a fault (the module restarts, and starts the server by itself
 * as it comes up); no status proves nothing. */
static void status_done(net_t *n, int r)
{
    bool told = r == R_OK && n->got;
    bool ours = told && n->s_listen && n->s_port == srv_port(n, n->s_id);
    if (r == R_OK && !ours) n->cmd_errors++;                           /* an ERROR is counted already */
    if (n->state == NET_UP) {
        if (told && !ours) module_off(n, true);
        return;
    }
    if (n->state != NET_SERVERS) return;
    if (ours) {
        n->tries = 0;
        n->step = V_START;
        if (++n->srv > 2) { n->state = NET_UP; n->t_up = n->t_poll = n->now; n->checks = 0; }
        return;
    }
    if (n->tries++) module_off(n, true);
    else if (told) n->step = V_STOP;
    else n->t_srv = n->now;                                             /* ask again */
}

/* The command in flight has its answer (no answer in time: see net_poll). */
static void done(net_t *n, int r)
{
    uint8_t c = n->cmd;
    bool ok = r == R_OK || (r == R_ERROR && n->err_ok);
    n->cmd = C_NONE;
    if (n->settle_after) n->settle = true;
    if (n->settle_after && c != C_STOPCLI) { n->quiet = true; n->t_quiet = n->now; n->quiet_ms = QUIET_MS; n->quiet_rport = 0; }
    else if (c == C_STOPCLI && stop_find(n, n->cmd_rport) >= 0) {     /* its CLOSED is still to come */
        n->quiet = true; n->t_quiet = n->now; n->quiet_ms = STOP_QUIET_MS; n->quiet_rport = n->cmd_rport;
    }
    if (c == C_SEND) { sent(n, r); return; }
    if (ok) n->fails = 0;
    else {
        n->cmd_errors++;
        if (++n->fails >= FAILS_MAX) { module_off(n, true); return; }
    }
    switch (c) {
    case C_UART:                      /* the new speed needs a module restart; one try a boot */
        if (r == R_OK) module_off(n, false);
        else n->step = S_WEVENT;
        break;
    case C_SETUP:
        if (ok && ++n->step == S_END) join_begin(n, n->ssid[0] ? J_WJAP : J_IDLE);
        break;
    case C_AUTOCONN:
        if (ok) n->step = n->got ? S_STOP0 : S_AUTOCONN_SET;
        break;
    case C_WJAP:
        if (ok) { n->step = J_POLL; n->t_poll = n->now - JOIN_POLL_MS; }   /* poll at once */
        break;
    case C_WJAPS:
        if (ok && n->got && n->state == NET_JOINING) { n->step = J_IP; n->t_poll = n->now - JOIN_POLL_MS; }
        break;
    case C_WJAPIP:                    /* 0.0.0.0: DHCP isn't done yet, ask again */
        if (ok && n->ip && n->state == NET_JOINING) n->step = J_RSSI;
        break;
    case C_RSSI:
        if (ok && n->state == NET_JOINING && n->step == J_RSSI) {
            n->state = NET_SERVERS; n->srv = 1; n->step = V_START; n->tries = 0;
        }
        break;
    case C_START:                     /* OK or ERROR (already running): its status decides */
        if (n->state != NET_SERVERS) break;
        n->step = V_STATUS;
        n->t_srv = r == R_OK ? n->now + VERIFY_MS : n->now;
        break;
    case C_STATUS:
        status_done(n, r);
        break;
    case C_STOPSRV:
        if (n->state == NET_SERVERS) n->step = V_START;
        break;
    case C_STOPCLI:
        stop_done(n, r);
        break;
    case C_BAUTO:                     /* OK or not, go on: AUTOCONN only stops reconnects */
        n->b_auto = true;
        break;
    case C_BSTART:
        if (n->b_state != NET_BROKER_OPENING) break;                   /* closed meanwhile: the stop goes */
        if (r == R_OK) n->b_t = n->now;                                 /* the connection due within BROKER_OPEN_MS */
        else broker_lost(n, NET_BFAIL_CONNECT, true);
        break;
    case C_BSTOP:
        if (n->b_state == NET_BROKER_CLOSING) n->b_state = NET_BROKER_IDLE;
        break;
    default:
        break;
    }
}

/* PROBING or settling: called while the probe is in flight. */
static void probe_tick(net_t *n)
{
    if (n->probe_ok) {                 /* the module answers; not a command succeeding (fails stays) */
        if (n->answers < n->probes && n->now - n->t_ok < PROBE_MS) return;
        n->cmd = C_NONE; n->settle = false; n->settle_slow = false;
        if (n->state == NET_PROBING) { n->state = NET_SETUP; n->step = S_UART; }
        return;
    }
    if (n->state != NET_PROBING && n->now - n->t_cmd >= (n->settle_slow ? SLOW_SETTLE_MS : SETTLE_MS)) {
        n->cmd_errors++;               /* no answer: as a command's */
        module_off(n, true);
        return;
    }
    if (n->now - n->t_probe < (n->settle_slow ? SLOW_PROBE_MS : PROBE_MS)) return;
    if (n->state == NET_PROBING) {
        if (++n->probe_fails >= 2 * PROBE_FAILS) { n->cmd = C_NONE; module_off(n, true); return; }
        if (n->probe_fails == PROBE_FAILS) {
            n->baud = n->baud == 115200 ? 460800 : 115200;
            n->io.baud(n->io.ctx, n->baud);
            n->probes = n->answers = 0;
        }
    }
    probe_send(n);
}

/* ----------------------------------------------------- what to send next, by state -- */

static void setup_next(net_t *n)
{
    if (n->step == S_UART) {
        if (n->baud != n->module_baud && !n->uart_tried) {
            n->uart_tried = true;
            command(n, C_UART, "AT+UART=%lu,8,1,NONE,NONE", (unsigned long)n->module_baud);
            return;
        }
        n->step = S_WEVENT;
    }
    command(n, n->step == S_AUTOCONN ? C_AUTOCONN : C_SETUP, "%s", SETUP_CMD[n->step]);
}

static void join_next(net_t *n)
{
    if (n->step == J_IDLE) return;                                     /* no WiFi settings */
    if (n->now - n->t_state >= JOIN_MS) { module_off(n, true); return; }
    switch (n->step) {
    case J_WJAP: command(n, C_WJAP, "AT+WJAP=%s,%s", n->ssid, n->pass); break;
    case J_POLL:
    case J_IP:
        if (n->now - n->t_poll < JOIN_POLL_MS) break;
        n->t_poll = n->now;
        if (n->step == J_POLL) command(n, C_WJAPS, "AT+WJAPS");
        else command(n, C_WJAPIP, "AT+WJAPIP?");
        break;
    case J_RSSI: command(n, C_RSSI, "AT+WJAP?"); break;
    }
}

static void status_ask(net_t *n, unsigned id)
{
    n->s_id = (uint8_t)id; n->s_listen = false; n->s_port = 0;
    command(n, C_STATUS, "AT+CIPSTATUS=%u", id);
}

static void servers_next(net_t *n)
{
    unsigned id = n->srv;
    switch (n->step) {
    case V_START:
        command(n, C_START, "AT+CIPSTART=%u,tcp_server,%u", id, (unsigned)srv_port(n, id));
        break;
    case V_STATUS:
        if ((int32_t)(n->now - n->t_srv) >= 0) status_ask(n, id);
        break;
    default:
        command(n, C_STOPSRV, "AT+CIPSTOP=%u", id);
        break;
    }
}

static void send_piece(net_t *n)
{
    if (n->piece_id == NET_BROKER_ID) command(n, C_SEND, "AT+CIPSEND=%u,%u", NET_BROKER_ID, (unsigned)n->piece_n);
    else command(n, C_SEND, "AT+CIPSEND=%u,%u,%u", (unsigned)n->piece_id, (unsigned)n->piece_rport, (unsigned)n->piece_n);
}

/* The broker socket's next command, if any: AUTOCONN off once per module start, then CIPSTART;
 * CIPSTOP once its queued bytes have gone. */
static bool broker_next(net_t *n)
{
    if (n->b_state == NET_BROKER_WANTED) {
        if (!n->b_auto) { command(n, C_BAUTO, "AT+CIPAUTOCONN=%u,0", NET_BROKER_ID); return true; }
        n->b_state = NET_BROKER_OPENING;
        n->b_t = n->now;
        command(n, C_BSTART, "AT+CIPSTART=%u,tcp_client,%s,%u", NET_BROKER_ID, n->b_host, (unsigned)n->b_port);
        return true;
    }
    if (n->b_state == NET_BROKER_CLOSING && !queued(n, BROKER_RPORT)) {
        command(n, C_BSTOP, "AT+CIPSTOP=%u", NET_BROKER_ID);
        return true;
    }
    return false;
}

/* Can the UART take an AT+CIPSEND line and its payload of len bytes now? Not for PAYLOAD_MS:
 * the module is restarted. */
static bool uart_room(net_t *n, size_t len)
{
    if (n->io.room(n->io.ctx) >= len + LINE_ROOM) { n->room_wait = false; return true; }
    if (!n->room_wait) { n->room_wait = true; n->t_room = n->now; }
    else if (n->now - n->t_room >= PAYLOAD_MS) module_off(n, true);
    return false;
}

static void up_next(net_t *n)
{
    if (n->now - n->t_up >= BACKOFF_RESET_MS) n->backoff_ms = OFF_MS;
    if (!n->piece_n && !n->qn) n->room_wait = false;                   /* nothing waits for room */
    if (n->piece_n) { if (uart_room(n, n->piece_n)) send_piece(n); return; }   /* a retry */
    if (n->nstops && !(n->stopped && n->qn)) {                       /* after a stop, a piece's turn */
        n->stopped = true;
        n->cmd_rport = n->stops[0].rport;
        command(n, C_STOPCLI, "AT+CIPSTOP=%u,%u", (unsigned)n->stops[0].id, (unsigned)n->stops[0].rport);
    } else if (n->now - n->t_poll >= RSSI_MS && (!client_queued(n) || n->now - n->t_poll >= RSSI_MS + LATE_MS)) {
        n->t_due = n->t_poll + RSSI_MS;                              /* a queued reply goes first, */
        n->t_poll = n->now;                                          /* but at most LATE_MS late */
        n->checks = 3;                                               /* then both servers' status */
        command(n, C_RSSI, "AT+WJAP?");
    } else if (n->checks && (!client_queued(n) || n->now - n->t_due >= LATE_MS)) {
        unsigned id = n->checks & 1 ? 1 : 2;
        n->checks &= (uint8_t)~id;
        status_ask(n, id);
    } else if (n->now - n->t_rx >= IDLE_MS) {
        command(n, C_KEEPALIVE, "AT");
    } else if (!client_queued(n) && broker_next(n)) {   /* Modbus replies never wait behind MQTT (spec) */
    } else if (n->qn && uart_room(n, piece_len(n))) {
        piece_take(n);
        send_piece(n);
        n->stopped = false;
    }
}

/* Clients: CONNECTED or the kind overdue; closing ones whose data has all gone move to the stop
 * list (and leave the table) when it has room. */
static void clients_tick(net_t *n)
{
    for (int i = 0; i < NET_CLIENTS; i++) {
        struct net_client *c = &n->cl[i];
        if (!c->used) continue;
        if (!c->closing && (!c->connected || c->kind == NET_KIND_UNKNOWN) &&
            n->now - c->t_wait >= (c->connected ? KIND_MS : EARLY_MS)) drop(n, c);
        if (!c->closing || queued(n, c->rport) || (n->piece_n && n->piece_rport == c->rport)) continue;
        if (c->finish) {              /* the peer closes its end first: then no CIPSTOP, which on A276
                                         saves the server as stopped and may stall the module (NOTES) */
            if (!c->lingering) { c->lingering = true; c->t_wait = n->now; }
            if (n->now - c->t_wait < NET_LINGER_MS) continue;
        }
        if (stop_add(n, c->rport, c->kind)) client_free(n, c);
    }
}

/* ------------------------------------------------------------------ events in -- */

static void reply(net_t *n, bool ok)
{
    if (n->cmd == C_PROBE) {
        n->answers++;
        if (ok && !n->probe_ok) { n->probe_ok = true; n->t_ok = n->now; }
        return;
    }
    if (n->cmd == C_NONE || n->result != R_NONE) return;               /* not ours */
    if (n->cmd == C_SEND && !n->prompted && ok) return;                 /* a send's OK follows its bytes */
    n->result = ok ? R_OK : R_ERROR;
}

/* "+WJAPIP:<ip>,<mask>,<gateway>,<dns>": the ip, 0 if it isn't one. */
static uint32_t ip_of(const char *s)
{
    char a[16];
    size_t k = strcspn(s, ",");
    uint32_t ip;
    if (k >= sizeof a) return 0;
    memcpy(a, s, k);
    a[k] = 0;
    return ip4_parse(a, &ip) ? ip : 0;
}

/* "+WJAP:<ssid>,<bssid>,<channel>,<rssi>": the last field in dBm, 0 if it isn't one. */
static int8_t rssi_of(const char *s)
{
    const char *v = strrchr(s, ',');
    char *end;
    if (!v) return 0;
    long x = strtol(v + 1, &end, 10);
    return end != v + 1 && !*end && x >= -128 && x <= 0 ? (int8_t)x : 0;
}

/* "tcp_server,<clients>": a listening server (not "tcp_server,close", not another kind). */
static bool clients_of(const char *s)
{
    static const char K[] = "tcp_server,";
    if (strncmp(s, K, sizeof K - 1)) return false;
    s += sizeof K - 1;
    if (!*s) return false;
    for (; *s; s++) if (*s < '0' || *s > '9') return false;
    return true;
}

/* "<ip>,<rport>,<local port>": the local port, 0 if the line isn't one. */
static uint16_t last_port(const char *s)
{
    const char *v = strrchr(s, ',');
    char *end;
    if (!v || v == s || !strchr(s, ',') || strchr(s, ',') == v) return 0;
    unsigned long p = strtoul(v + 1, &end, 10);
    return end != v + 1 && !*end && p <= 65535 ? (uint16_t)p : 0;
}

static void reply_line(net_t *n, const char *s)
{
    if (n->result != R_NONE) return;
    switch (n->cmd) {
    case C_AUTOCONN:
        if (!strncmp(s, "+CIPAUTOCONN:", 13)) n->got = !strcmp(s + 13, "0");
        break;
    case C_WJAPS:
        if (!strcmp(s, "+WJAPS:STATION_UP")) n->got = true;
        break;
    case C_WJAPIP:
        if (!strncmp(s, "+WJAPIP:", 8)) n->ip = ip_of(s + 8);
        break;
    case C_RSSI:
        if (!strncmp(s, "+WJAP:", 6)) n->rssi = rssi_of(s + 6);
        break;
    case C_STATUS:                    /* "+CIPSTATUS:tcp_server,<clients>|close", then a line per
                                         client "<ip>,<rport>,<local port>" (none: "0.0.0.0,0,<port>") */
        if (!strncmp(s, "+CIPSTATUS:", 11)) {
            n->got = true;
            n->s_listen = clients_of(s + 11);
        } else if (n->got && n->s_listen) {
            n->s_port = last_port(s);
        }
        break;
    default:
        break;
    }
}

/* Hand the held bytes over once both the ip and the kind are known. */
static void deliver(net_t *n, struct net_client *c)
{
    if (c->kind == NET_KIND_UNKNOWN || !c->connected || !c->early_n) return;
    uint16_t len = c->early_n;
    c->early_n = 0;
    n->io.data(n->io.ctx, c->kind, c->rport, c->ip, c->early, len);
}

/* The kind from the first 4 bytes of the client's stream (held bytes, then d): false if those
 * aren't Modbus TCP or HTTP. */
static bool classify(struct net_client *c, const uint8_t *d, size_t len)
{
    uint8_t h[4];
    size_t k = 0;
    for (size_t i = 0; i < c->early_n && k < 4; i++) h[k++] = c->early[i];
    for (size_t i = 0; i < len && k < 4; i++) h[k++] = d[i];
    if (k < 4) return true;                                             /* not yet */
    if (!h[2] && !h[3]) c->kind = NET_KIND_MODBUS;                      /* protocol id 0 */
    else if (h[0] >= 'A' && h[0] <= 'Z') c->kind = NET_KIND_HTTP;
    else return false;
    return true;
}

static void data_in(net_t *n, uint16_t rport, const uint8_t *d, size_t len)
{
    if (stop_find(n, rport) >= 0) return;              /* being closed */
    struct net_client *c = client(n, rport);
    if (!c && !(c = client_new(n, rport))) { refuse(n, rport); return; }
    if (c->closing) return;                            /* its owner (or net) is done with it */
    if (c->kind == NET_KIND_UNKNOWN && !classify(c, d, len)) { drop(n, c); return; }
    if (c->kind != NET_KIND_UNKNOWN && c->connected) { /* held bytes first, then this piece whole */
        deliver(n, c);
        n->io.data(n->io.ctx, c->kind, rport, c->ip, d, len);
        return;
    }
    if (len > (size_t)(NET_EARLY - c->early_n)) { drop(n, c); return; }
    memcpy(c->early + c->early_n, d, len);
    c->early_n = (uint16_t)(c->early_n + len);
}

static void connected_in(net_t *n, uint32_t ip, uint16_t rport)
{
    if (stop_find(n, rport) >= 0) return;
    struct net_client *c = client(n, rport);
    if (!c && !(c = client_new(n, rport))) { refuse(n, rport); return; }
    if (c->closing) return;
    c->ip = ip;
    c->connected = true;
    c->t_wait = n->now;
    deliver(n, c);
}

static void closed_in(net_t *n, uint16_t rport)
{
    int i = stop_find(n, rport);
    if (i >= 0) stop_remove(n, i);
    if (n->quiet && n->quiet_rport == rport) n->quiet = false;          /* the stop's CLOSED: commands go on */
    struct net_client *c = client(n, rport);
    if (c) client_free(n, c);
}

static void on_event(void *ctx, const at_event_t *e)
{
    net_t *n = ctx;
    bool clients_on = n->state == NET_SERVERS || n->state == NET_UP;
    switch (e->kind) {
    case AT_OK:     reply(n, true); break;
    case AT_ERROR:  reply(n, false); break;
    case AT_LINE:   reply_line(n, (const char *)e->data); break;
    case AT_PROMPT:
        if (n->cmd == C_SEND && !n->prompted && n->result == R_NONE) {
            n->prompted = true;
            n->t_cmd = n->now;
            n->payload_due = !n->io.write(n->io.ctx, n->piece, n->piece_n);   /* net_poll tries again */
        }
        break;
    case AT_DATA:
        if (e->id == NET_BROKER_ID) {
            if (n->b_state == NET_BROKER_OPEN && n->io.broker) n->io.broker(n->io.ctx, NET_BEV_DATA, 0, e->data, e->len);
        } else if (clients_on) data_in(n, e->rport, e->data, e->len);
        break;
    case AT_LINK_UP:
        if (e->id == NET_BROKER_ID && n->b_state == NET_BROKER_OPENING) {
            n->b_state = NET_BROKER_OPEN;
            if (n->io.broker) n->io.broker(n->io.ctx, NET_BEV_OPEN, 0, 0, 0);
        }
        break;
    case AT_LINK_DOWN:
        if (e->id == NET_BROKER_ID && (n->b_state == NET_BROKER_OPENING || n->b_state == NET_BROKER_OPEN))
            broker_lost(n, n->b_state == NET_BROKER_OPEN ? NET_BFAIL_CLOSED : NET_BFAIL_CONNECT, false);   /* its CLOSED frees id 3 */
        break;
    case AT_CONNECTED: if (clients_on) connected_in(n, e->ip, e->rport); break;
    case AT_CLOSED:    closed_in(n, e->rport); break;
    case AT_STATION_DOWN:
        if (clients_on) station_down(n);
        else if (n->state == NET_JOINING && n->step > J_POLL) n->step = J_POLL;
        break;
    default:           /* STATION_UP: WJAPS is polled; OVERFLOW: counted by at */
        break;
    }
}

/* ------------------------------------------------------------------------ API -- */

void net_init(net_t *n, const net_io_t *io)
{
    memset(n, 0, sizeof *n);
    n->io = *io;
    rx_reset(n);
    n->state = NET_OFF;
    n->backoff_ms = OFF_MS;
    n->mb_port = 502; n->http_port = 80; n->module_baud = 115200;
}

void net_configure(net_t *n, const char *ssid, const char *pass, uint16_t mb_port,
                   uint16_t http_port, uint32_t module_baud)
{
    bool change = strcmp(ssid, n->ssid) || strcmp(pass, n->pass) || mb_port != n->mb_port ||
                  http_port != n->http_port || module_baud != n->module_baud;
    if (module_baud != n->module_baud) n->uart_tried = false;
    snprintf(n->ssid, sizeof n->ssid, "%s", ssid);
    snprintf(n->pass, sizeof n->pass, "%s", pass);
    n->mb_port = mb_port; n->http_port = http_port; n->module_baud = module_baud;
    if (change && n->state != NET_OFF) n->changed = true;           /* net_poll restarts */
}

void net_start(net_t *n, uint32_t now_ms)
{
    n->now = now_ms;
    n->cmd = C_NONE; n->settle = n->settle_slow = false; n->quiet = false; n->fails = 0; piece_done(n);
    n->payload_due = false; n->changed = false;
    clients_clear(n);
    broker_lost(n, NET_BFAIL_CLOSED, false);
    n->b_auto = false;
    rx_reset(n);
    power_on(n);
}

void net_rx(net_t *n, const uint8_t *d, size_t len, uint32_t now_ms)
{
    n->now = now_ms;
    if (!len) return;
    n->t_rx = now_ms;
    at_rx_feed(&n->rx, d, len, on_event, n);
}

void net_poll(net_t *n, uint32_t now_ms)
{
    n->now = now_ms;
    if (n->rx.want && now_ms - n->t_rx >= STUCK_MS) {   /* DATA bytes that never came */
        rx_reset(n);
        n->cmd_errors++;
    }
    if (n->state == NET_OFF) return;
    if (n->changed) { n->changed = false; module_off(n, false); }
    if (n->state == NET_RESTART) {
        if (now_ms - n->t_state >= n->off_ms) power_on(n);
        return;
    }
    if (n->state == NET_POWERING) {
        if (now_ms - n->t_state < POWER_UP_MS) return;
        n->state = NET_PROBING;
        n->probe_fails = 0;
        probe_start(n);
        return;
    }
    if (n->payload_due) {             /* the module waits for these bytes: nothing else may go */
        if (n->result != R_NONE) { n->payload_due = false; n->result = R_ERROR; }   /* it gave up: they never go */
        else {
            if (n->io.write(n->io.ctx, n->piece, n->piece_n)) { n->payload_due = false; n->t_cmd = now_ms; }
            else if (now_ms - n->t_cmd >= PAYLOAD_MS) module_off(n, true);
            return;
        }
    }
    if (n->cmd == C_PROBE) probe_tick(n);
    else if (n->cmd != C_NONE) {
        if (n->result != R_NONE) done(n, n->result);
        else if (now_ms - n->t_cmd >= n->cmd_ms) {           /* no answer in time: restart at once */
            n->cmd_errors++;
            if (n->cmd == C_STATUS) {                        /* a dropped query: probe, then as an ERROR */
                n->cmd = C_NONE;
                n->settle = true;
                status_done(n, R_ERROR);
            } else if (n->cmd == C_STOPCLI) {                /* a dropped stop: probe, then it goes again, once */
                int i = stop_find(n, n->cmd_rport);
                if (i >= 0 && n->stops[i].lost) module_off(n, true);
                else {
                    if (i >= 0) n->stops[i].lost = 1;
                    n->cmd = C_NONE;
                    n->settle = true;
                }
            } else module_off(n, true);
        }
    }
    if (n->state == NET_RESTART || n->state == NET_PROBING) return;
    clients_tick(n);
    if (n->b_state == NET_BROKER_OPENING && n->cmd != C_BSTART && now_ms - n->b_t >= BROKER_OPEN_MS)
        broker_lost(n, NET_BFAIL_CONNECT, true);           /* CIPSTART said OK, but no connection */
    if (n->cmd != C_NONE) return;
    if (n->settle) { probe_start(n); return; }
    if (n->quiet) {                   /* after a stalling command: 1 s from its answer; a client's stop: its CLOSED */
        if (now_ms - n->t_quiet < n->quiet_ms) return;
        n->quiet = false;
    }
    switch (n->state) {
    case NET_SETUP:   setup_next(n); break;
    case NET_JOINING: join_next(n); break;
    case NET_SERVERS: servers_next(n); break;
    case NET_UP:      up_next(n); break;
    default:          break;
    }
}

bool net_send(net_t *n, uint16_t rport, const uint8_t *d, size_t len)
{
    struct net_client *c = client(n, rport);
    if (!c || !c->connected || c->kind == NET_KIND_UNKNOWN || c->closing || len > net_room(n)) return false;
    if (!len) return true;
    put16(n->q + n->qn, rport);
    put16(n->q + n->qn + 2, (uint16_t)len);
    memcpy(n->q + n->qn + REC, d, len);
    n->qn += REC + len;
    return true;
}

size_t net_room(const net_t *n)
{
    size_t free = NET_TXBUF - n->qn;
    return free > REC ? free - REC : 0;
}

void net_close(net_t *n, uint16_t rport)
{
    struct net_client *c = client(n, rport);
    if (c) { c->closing = true; c->finish = false; }
}

void net_finish(net_t *n, uint16_t rport)
{
    struct net_client *c = client(n, rport);
    if (c && !c->closing) { c->closing = true; c->finish = true; }
}

void net_status(const net_t *n, net_status_t *s)
{
    memset(s, 0, sizeof *s);
    s->state = n->state;
    s->rssi = n->rssi;
    s->ip = n->ip;
    for (int i = 0; i < NET_CLIENTS; i++) s->clients += n->cl[i].used && n->cl[i].connected;
    s->restarts = n->restarts;
    s->cmd_errors = n->cmd_errors;
    s->send_errors = n->send_errors;
    s->send_fails = n->send_fails;
    s->dropped = n->dropped;
    s->no_ssid = !n->ssid[0];
}

bool net_rx_in_data(const net_t *n) { return n->rx.want != 0; }

bool net_idle(const net_t *n) { return n->cmd == C_NONE; }

bool net_broker_open(net_t *n, const char *host, uint16_t port)
{
    size_t k = strlen(host);
    if (n->b_state != NET_BROKER_IDLE || k == 0 || k >= sizeof n->b_host || port == 0) return false;
    memcpy(n->b_host, host, k + 1);
    n->b_port = port;
    n->b_state = NET_BROKER_WANTED;
    return true;
}

size_t net_broker_send(net_t *n, const uint8_t *d, size_t len)
{
    if (n->b_state != NET_BROKER_OPEN || n->state != NET_UP || !len) return 0;
    size_t free = NET_TXBUF - n->qn, last = n->qn;
    if (free <= NET_BROKER_KEEP) return 0;
    size_t room = free - NET_BROKER_KEEP;
    for (size_t at = 0; at < n->qn; at += REC + get16(n->q + at + 2)) last = at;
    bool extend = last < n->qn && get16(n->q + last) == BROKER_RPORT;   /* the last record is ours: grow it */
    if (!extend) {
        if (room <= REC) return 0;
        room -= REC;
        last = n->qn;
        put16(n->q + last, BROKER_RPORT);
        put16(n->q + last + 2, 0);
        n->qn += REC;
    }
    size_t k = len < room ? len : room;
    memcpy(n->q + n->qn, d, k);
    n->qn += k;
    put16(n->q + last + 2, (uint16_t)(get16(n->q + last + 2) + k));
    return k;
}

void net_broker_close(net_t *n)
{
    if (n->b_state == NET_BROKER_WANTED) n->b_state = NET_BROKER_IDLE;
    else if (n->b_state == NET_BROKER_OPENING || n->b_state == NET_BROKER_OPEN) n->b_state = NET_BROKER_CLOSING;
}

int net_broker_state(const net_t *n) { return n->b_state; }

int net_kind(const net_t *n, uint16_t rport)
{
    for (int i = 0; i < NET_CLIENTS; i++)
        if (n->cl[i].used && n->cl[i].rport == rport) return n->cl[i].kind;
    return NET_KIND_UNKNOWN;
}
