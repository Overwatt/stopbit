/* Host test for net (src/app/net.c), against a fake module: it echoes each command line and
 * answers it from a script, keeps a record of everything net wrote, and flags any write made while
 * a reply was still unread. Time moves by hand, 1 ms a tick, from just before the 32-bit wrap. */
#include "net.h"
#include "ip4.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OK     "\r\nOK\r\n"
#define ERR    "\r\nERROR\r\n"
#define SILENT NULL
#define T0     0xFFFFFC18u          /* the ms clock wraps 1 s in */
#define MAXCMD 20000

/* cmd: the whole line, or a prefix if it ends in '*'. reply: bytes after the echo; SILENT: no echo
 * and no reply. after: AT+CIPSEND only, once the payload is in. uses: 0 = always, n = the next n
 * matches. stall: then the module keeps only the first 16 bytes it hears for this many ms.
 * delay: the module is busy this long before it answers (it keeps what it hears meanwhile). */
typedef struct { const char *cmd, *reply, *after; int uses; uint32_t stall, delay; } rule_t;
#define WJAPIP_REPLY "\r\n+WJAPIP:192.0.2.128,255.255.255.0,192.0.2.1,192.0.2.53\r\n" OK
static const rule_t healthy[] = {
    {"AT", OK, 0, 0, 0, 0}, {"AT+UART=*", OK, 0, 0, 0, 0},
    {"AT+WEVENT=ON", OK, 0, 0, 0, 0}, {"AT+CIPEVENT=ON", OK, 0, 0, 0, 0}, {"AT+CIPRECVCFG=1", OK, 0, 0, 0, 0},
    {"AT+CIPAUTOCONN=0", "\r\n+CIPAUTOCONN:0\r\n" OK, 0, 0, 0, 0}, {"AT+CIPAUTOCONN=0,0", OK, 0, 0, 0, 0},
    {"AT+CIPSTOP=*", OK, 0, 0, 0, 0}, {"AT+MQTTAUTOSTART=0", OK, 0, 0, 0, 0}, {"AT+WJAP=*", OK, 0, 0, 0, 0},
    {"AT+WJAPS", "\r\n+WJAPS:STATION_UP\r\n" OK, 0, 0, 0, 0},
    {"AT+WJAPIP?", WJAPIP_REPLY, 0, 0, 0, 0},
    {"AT+WJAP?", "\r\n+WJAP:TESTNET,0,11,-55\r\n" OK, 0, 0, 0, 0},
    {"AT+CIPSTART=*", OK, 0, 0, 0, 0}, {"AT+CIPSEND=*", ">", OK, 0, 0, 0},
    {"AT+CIPAUTOCONN=3,0", OK, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0}
};

static struct {
    bool     on;
    uint32_t speed, next_speed, uart;  /* the module's speed, its speed after the next power-up, USART2's */
    bool     keeps_speed;              /* answers AT+UART but never changes */
    rule_t   over[16]; int nover;      /* tried before healthy[] */
    char     wl[256]; size_t wn;       /* the line net is writing */
    char     ml[256]; size_t mn;       /* the line the module is reading */
    size_t   payload, got; const char *after;
    bool     stalled; uint32_t stall_until; uint8_t stall[256]; size_t stalln, keep;
    char     held[512]; size_t heldn; bool holding;   /* a busy module's answer, out when it ends */
    size_t   room;                     /* what the UART takes in one write (more: refused) */
    int      refuse_payload;           /* refuse this many payload writes */
    uint8_t  out[8192]; size_t outn;   /* the module's bytes net hasn't read yet */
    size_t   rate;                     /* at most this many reach net a tick (11: 115200 baud); 0: all */
    char     cmd[MAXCMD][48]; uint32_t cmd_t[MAXCMD]; int ncmd;   /* lines net wrote; "P<n>": a payload */
    char     ev[200000]; size_t evn;   /* "<ms> power 1", baud, data, closed */
    uint8_t  sent[16384]; size_t sentn;/* payload bytes */
    int      overlap;                  /* net wrote while a reply was still unread */
    /* servers 1 and 2 (NOTES, "The servers across boots and restarts"): the port listening now and
     * the one saved for the next power-up (0: stopped). At power-up the module starts the saved
     * ones itself; AT+CIPSTART on a running one is ERROR. dead: the next n starts answer OK but
     * leave nothing listening (the 502 drop). */
    uint16_t listen[3], saved[3];
    int      dead[3];
} F;
static net_t net;
static uint32_t now;

/* ---- checks ---- */
static void dump(void)
{
    int from = F.ncmd > 40 ? F.ncmd - 40 : 0;
    printf("last commands:\n");
    for (int i = from; i < F.ncmd; i++) printf("  %u %s\n", (unsigned)F.cmd_t[i], F.cmd[i]);
    size_t e = F.evn > 1500 ? F.evn - 1500 : 0;
    printf("events:\n%s\n", F.ev + e);
}
#define CHECK(c) do { if (!(c)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #c); dump(); exit(1); } } while (0)
static void expect(int line, const char *got, const char *want)
{
    if (strcmp(got, want)) { printf("line %d\ngot:  %s\nwant: %s\n", line, got, want); dump(); exit(1); }
}
#define EXPECT(g, w) expect(__LINE__, g, w)

/* ---- the fake module ---- */
static void ev(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    F.evn += (size_t)snprintf(F.ev + F.evn, sizeof F.ev - F.evn, "%u ", (unsigned)(now - T0));
    F.evn += (size_t)vsnprintf(F.ev + F.evn, sizeof F.ev - F.evn, fmt, ap);
    F.evn += (size_t)snprintf(F.ev + F.evn, sizeof F.ev - F.evn, "\n");
    va_end(ap);
    CHECK(F.evn < sizeof F.ev - 1);
}
static void wrote(const char *s)
{
    CHECK(F.ncmd < MAXCMD);
    snprintf(F.cmd[F.ncmd], sizeof F.cmd[0], "%s", s);
    F.cmd_t[F.ncmd++] = now - T0;
}
static void out(const void *d, size_t k)
{
    CHECK(F.outn + k <= sizeof F.out);
    memcpy(F.out + F.outn, d, k);
    F.outn += k;
}
static void outs(const char *s) { out(s, strlen(s)); }
static void say(const char *s)                                /* the module's answer: now, or when no longer busy */
{
    if (!F.holding) { outs(s); return; }
    CHECK(F.heldn + strlen(s) <= sizeof F.held);
    memcpy(F.held + F.heldn, s, strlen(s));
    F.heldn += strlen(s);
}
static bool fits(const char *pat, const char *line)
{
    size_t k = strlen(pat);
    return pat[k - 1] == '*' ? !strncmp(line, pat, k - 1) : !strcmp(line, pat);
}
/* "AT+CIPSTART=<1|2>,tcp_server,<port>": its id and port, else 0. */
static unsigned srv_start(const char *line, unsigned *port)
{
    unsigned id, p; char c;
    if (sscanf(line, "AT+CIPSTART=%u,tcp_server,%u%c", &id, &p, &c) != 2 || (id != 1 && id != 2)) return 0;
    *port = p;
    return id;
}
/* The servers' answers: start, stop (no rport), status. NULL: not one of these. */
static const char *servers(const char *line)
{
    static char b[96];
    unsigned id, p; char c;
    if ((id = srv_start(line, &p))) {
        if (F.listen[id]) return ERR;
        F.saved[id] = (uint16_t)p;
        if (F.dead[id] > 0) F.dead[id]--;
        else F.listen[id] = (uint16_t)p;
        return OK;
    }
    if (sscanf(line, "AT+CIPSTOP=%u%c", &id, &c) == 1 && (id == 1 || id == 2)) {
        F.listen[id] = F.saved[id] = 0;
        return OK;
    }
    if (sscanf(line, "AT+CIPSTATUS=%u%c", &id, &c) == 1 && (id == 1 || id == 2)) {
        if (!F.listen[id]) return "\r\n+CIPSTATUS:tcp_server,close\r\n" OK;
        snprintf(b, sizeof b, "\r\n+CIPSTATUS:tcp_server,0\r\n0.0.0.0,0,%u\r\n" OK, F.listen[id]);
        return b;
    }
    return NULL;
}
static void answer(const char *line)
{
    const rule_t *r = 0;
    const char *m = 0;
    for (int i = 0; i < F.nover && !r; i++) {
        rule_t *o = &F.over[i];
        if (o->uses < 0 || !fits(o->cmd, line)) continue;
        r = o;
        if (o->uses > 0 && --o->uses == 0) o->uses = -1;
    }
    unsigned sid, sp;
    if (r && r->reply && !strcmp(r->reply, OK) && (sid = srv_start(line, &sp)))   /* a rule's OK starts it too */
        F.listen[sid] = F.saved[sid] = (uint16_t)sp;
    if (!r) m = servers(line);
    for (const rule_t *h = healthy; h->cmd && !r && !m; h++) if (fits(h->cmd, line)) r = h;
    if (r && !r->reply) return;
    if (r && r->delay) { F.holding = F.stalled = true; F.stall_until = now + r->delay; F.keep = sizeof F.stall; }
    say(line); say("\r");                                    /* the echo */
    say(m ? m : r ? r->reply : ERR);
    F.holding = false;
    if (!r) return;
    if (!strncmp(line, "AT+UART=", 8) && !F.keeps_speed) F.next_speed = (uint32_t)strtoul(line + 8, 0, 10);
    if (!strncmp(line, "AT+CIPSEND=", 11) && r->reply[strlen(r->reply) - 1] == '>') {
        F.payload = strtoul(strrchr(line, ',') + 1, 0, 10);
        F.got = 0; F.after = r->after;
    }
    if (r->stall) { F.stalled = true; F.stall_until = now + r->stall; F.keep = 16; }
}
static void mod_byte(uint8_t c)                               /* the module reads a byte */
{
    if (F.payload) {
        CHECK(F.sentn < sizeof F.sent);
        F.sent[F.sentn++] = c;
        if (++F.got == F.payload) {
            char p[16];
            snprintf(p, sizeof p, "P%zu", F.got);
            wrote(p);
            F.payload = 0;
            if (F.after) outs(F.after);
        }
        return;
    }
    if (c != '\r') { if (F.mn < sizeof F.ml - 1) F.ml[F.mn++] = (char)c; return; }
    F.ml[F.mn] = 0; F.mn = 0;
    answer(F.ml);
}
static bool unread(void)                                     /* reply bytes net hasn't seen (not just line ends) */
{
    for (size_t i = 0; i < F.outn; i++) if (F.out[i] != '\r' && F.out[i] != '\n') return true;
    return false;
}
static size_t f_room(void *ctx) { (void)ctx; return F.room; }
static size_t f_write(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    if (n > F.room) return 0;                                 /* all or nothing */
    if (F.payload && F.got == 0 && F.refuse_payload) { F.refuse_payload--; return 0; }
    for (size_t i = 0; i < n; i++) {
        uint8_t c = d[i];
        if (F.payload) {
            if (F.got == 0 && unread()) F.overlap++;          /* payload before the '>' was read */
        } else {
            if (F.wn == 0 && unread()) F.overlap++;           /* a line before the last reply was read */
            if (c == '\r') { F.wl[F.wn] = 0; wrote(F.wl); F.wn = 0; }
            else if (F.wn < sizeof F.wl - 1) F.wl[F.wn++] = (char)c;
        }
        if (!F.on || F.uart != F.speed) continue;
        if (F.stalled) { if (F.stalln < F.keep) F.stall[F.stalln++] = c; continue; }
        mod_byte(c);
    }
    return n;
}
static void f_power(void *ctx, bool on)
{
    (void)ctx;
    ev("power %d", on);
    F.on = on; F.outn = 0; F.mn = 0; F.payload = 0; F.stalled = false; F.stalln = 0; F.heldn = 0;
    if (on) F.speed = F.next_speed;
    for (int id = 1; id <= 2; id++) F.listen[id] = on ? F.saved[id] : 0;   /* the saved ones start by themselves */
}
static void f_baud(void *ctx, uint32_t b) { (void)ctx; ev("baud %u", (unsigned)b); F.uart = b; }
static void f_data(void *ctx, int kind, uint16_t rport, uint32_t ip, const uint8_t *d, size_t n)
{
    static char hex[2 * 1100 + 1];
    char a[16];
    (void)ctx;
    CHECK(n <= 1100);
    ip4_fmt(ip, a);
    hex[0] = 0;
    for (size_t i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", d[i]);
    ev("data %d %u %s %s", kind, rport, a, hex);
}
static void f_closed(void *ctx, int kind, uint16_t rport) { (void)ctx; ev("closed %d %u", kind, rport); }
static void f_broker(void *ctx, int e, int why, const uint8_t *d, size_t n)
{
    static char hex[2 * 1100 + 1];
    (void)ctx;
    CHECK(n <= 1100);
    hex[0] = 0;
    for (size_t i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", d[i]);
    if (e == NET_BEV_OPEN) ev("broker open");
    else if (e == NET_BEV_DATA) ev("broker data %s", hex);
    else ev("broker closed %d", why);
}
static const net_io_t io = { f_write, f_room, f_power, f_baud, f_data, f_closed, f_broker, 0 };

static void tick(void)
{
    if (F.stalled && (int32_t)(now - F.stall_until) >= 0) {    /* the stall ends: its answer, what it kept */
        uint8_t b[sizeof F.stall]; size_t k = F.stalln;
        memcpy(b, F.stall, k); F.stalln = 0; F.stalled = false;
        out(F.held, F.heldn); F.heldn = 0;
        for (size_t i = 0; i < k; i++) mod_byte(b[i]);
    }
    if (F.outn) {
        static uint8_t b[sizeof F.out];
        size_t k = F.rate && F.rate < F.outn ? F.rate : F.outn;
        memcpy(b, F.out, k);
        memmove(F.out, F.out + k, F.outn - k);
        F.outn -= k;
        net_rx(&net, b, k, now);
    }
    net_poll(&net, now);
}
static void run(uint32_t ms) { while (ms--) { now++; tick(); } }

/* ---- helpers ---- */
static void rule(const char *cmd, const char *reply, const char *after, int uses, uint32_t stall)
{
    CHECK(F.nover < 15);
    F.over[F.nover++] = (rule_t){cmd, reply, after, uses, stall, 0};
}
static void rule_late(const char *cmd, const char *reply, int uses, uint32_t delay)
{
    CHECK(F.nover < 15);
    F.over[F.nover++] = (rule_t){cmd, reply, 0, uses, 0, delay};
}
static void reset(uint32_t module_speed)
{
    memset(&F, 0, sizeof F);
    F.speed = F.next_speed = module_speed;
    F.room = 2048;                                     /* USART2's TX ring */
    now = T0;
    net_init(&net, &io);
}
static void start(const char *ssid, uint32_t module_baud)
{
    net_configure(&net, ssid, "TESTKEY", 502, 80, module_baud);
    net_start(&net, now);
}
static net_status_t st(void) { net_status_t s; net_status(&net, &s); return s; }
static void clear(void) { F.ncmd = 0; F.evn = 0; F.ev[0] = 0; F.sentn = 0; }
static void until_up(uint32_t max_ms)
{
    for (uint32_t i = 0; i < max_ms && st().state != NET_UP; i++) run(1);
    CHECK(st().state == NET_UP);
}
static void up(void)                       /* a healthy module, UP and idle (1 s on), the records cleared */
{
    reset(115200);
    start("TESTNET", 115200);
    until_up(10000);
    run(1000);
    clear();
}
static const char *cmds(int from)          /* the lines from index from, joined by '|' */
{
    static char b[200000];
    size_t k = 0;
    b[0] = 0;
    for (int i = from; i < F.ncmd; i++) k += (size_t)snprintf(b + k, sizeof b - k, "%s%s", i > from ? "|" : "", F.cmd[i]);
    return b;
}
static int count(const char *prefix)
{
    int c = 0;
    for (int i = 0; i < F.ncmd; i++) c += !strncmp(F.cmd[i], prefix, strlen(prefix));
    return c;
}
static int exact(const char *line)
{
    int c = 0;
    for (int i = 0; i < F.ncmd; i++) c += !strcmp(F.cmd[i], line);
    return c;
}
static int find(const char *line)
{
    for (int i = 0; i < F.ncmd; i++) if (!strcmp(F.cmd[i], line)) return i;
    return -1;
}
static int evcount(const char *s)
{
    int c = 0;
    for (const char *p = F.ev; (p = strstr(p, s)); p++) c++;
    return c;
}
static long evtime(const char *what, int nth)   /* the time of the nth event naming what, -1 if none */
{
    for (const char *l = F.ev; *l; l = strchr(l, '\n') + 1) {
        const char *e = strchr(l, '\n');
        char line[2400];
        size_t k = (size_t)(e - l) < sizeof line - 1 ? (size_t)(e - l) : sizeof line - 1;
        memcpy(line, l, k); line[k] = 0;
        if (strstr(line, what) && --nth == 0) return atol(line);
    }
    return -1;
}
static size_t evdatalen(int nth)                   /* bytes in the nth data event */
{
    for (const char *l = F.ev; *l; l = strchr(l, '\n') + 1) {
        const char *e = strchr(l, '\n'), *h = e;
        if (strncmp(strchr(l, ' ') + 1, "data ", 5) || --nth) continue;
        while (h > l && h[-1] != ' ') h--;
        return (size_t)(e - h) / 2;
    }
    return 0;
}
/* After a server-level command that can stall the module, the next command but an AT probe goes
 * 1 s after its answer (which comes 1 ms after it here). A client's AT+CIPSTOP=<id>,<rport> isn't
 * one. */
static bool quiet_ok(void)
{
    static const char *const P[] = { "AT+CIPSTART", "AT+CIPSTOP", "AT+CIPAUTOCONN", "AT+WJAP=", "AT+UART" };
    for (int i = 0; i < F.ncmd; i++) {
        bool st = false;
        for (size_t k = 0; k < 5; k++) st |= !strncmp(F.cmd[i], P[k], strlen(P[k]));
        if (!st || (!strncmp(F.cmd[i], "AT+CIPSTOP", 10) && strchr(F.cmd[i], ','))) continue;
        for (int j = i + 1; j < F.ncmd; j++) {
            if (!strcmp(F.cmd[j], "AT") || F.cmd[j][0] == 'P') continue;
            if (F.cmd_t[j] - F.cmd_t[i] < 1001) { printf("too soon: %s, %s\n", F.cmd[i], F.cmd[j]); return false; }
            break;
        }
    }
    return true;
}
static uint32_t ip(const char *s) { uint32_t v = 0; CHECK(ip4_parse(s, &v)); return v; }
static void sock(uint16_t rport, const void *d, size_t n)
{
    char h[64];
    int k = snprintf(h, sizeof h, "\r\n+CIPEVENT:SOCKET,0,%u,%zu,", rport, n);
    out(h, (size_t)k); out(d, n); outs("\r\n");
}
static void conn(uint16_t rport)
{
    char h[80];
    snprintf(h, sizeof h, "\r\n+CIPEVENT:CLIENT,CONNECTED,192.0.2.19,%u\r\n", rport);
    outs(h);
}
static void gone(uint16_t rport)
{
    char h[80];
    snprintf(h, sizeof h, "\r\n+CIPEVENT:CLIENT,CLOSED,192.0.2.19,%u\r\n", rport);
    outs(h);
}
static const uint8_t MB[12] = {0, 1, 0, 0, 0, 6, 1, 3, 0, 0, 0, 2};
#define MBHEX "000100000006010300000002"
static const char GET[] = "GET / HTTP/1.1\r\n\r\n";
static void mb_client(uint16_t rport) { conn(rport); sock(rport, MB, sizeof MB); run(2); }
static void http_client(uint16_t rport) { conn(rport); sock(rport, GET, sizeof GET - 1); run(2); }
static uint8_t big[8192];

#define START_CMDS "AT|AT+WEVENT=ON|AT+CIPEVENT=ON|AT+CIPRECVCFG=1|AT+CIPAUTOCONN=0|AT|AT+CIPSTOP=0|AT|" \
    "AT+MQTTAUTOSTART=0|AT+WJAP=TESTNET,TESTKEY|AT|AT+WJAPS|AT+WJAPIP?|AT+WJAP?|"                  \
    "AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2"

/* ---- 1. start: power, probing, setup, joining, servers ---- */
static void t_start(void)
{
    reset(115200);
    start("TESTNET", 115200);
    CHECK(evtime("baud 115200", 1) == 0 && evtime("power 1", 1) == 0);
    run(1499);
    CHECK(F.ncmd == 0 && st().state == NET_POWERING);
    run(1);
    CHECK(F.ncmd == 1 && F.cmd_t[0] == 1500 && st().state == NET_PROBING);
    until_up(10000);
    EXPECT(cmds(0), START_CMDS);
    /* five stalling commands, 1 s after each; then each server's status 2 s after its start's OK */
    CHECK(quiet_ok() && now - T0 == 8515);
    CHECK(F.cmd_t[16] - F.cmd_t[14] == 2001 && F.cmd_t[19] - F.cmd_t[17] == 2001);
    net_status_t s = st();
    CHECK(s.state == NET_UP && s.ip == ip("192.0.2.128") && s.rssi == -55 && !s.no_ssid && s.clients == 0);
    CHECK(s.restarts == 0 && s.cmd_errors == 0 && s.send_errors == 0 && s.dropped == 0 && F.overlap == 0);
    /* the WiFi password goes out once, in the WJAP line, and nowhere else */
    int k = 0;
    for (int i = 0; i < F.ncmd; i++) k += strstr(F.cmd[i], "TESTKEY") != 0;
    CHECK(k == 1 && !strstr(F.ev, "TESTKEY"));
}

/* ---- 2. probing falls back to the other speed; AT+UART sets the module to module_baud ---- */
static void t_probe_speed(void)
{
    reset(460800);                                     /* answers only at 460800 */
    start("TESTNET", 115200);
    run(1500 + 300 * 10 - 1);
    CHECK(exact("AT") == 10 && evcount("baud 460800") == 0);
    for (int i = 0; i < 10; i++) CHECK(F.cmd_t[i] == 1500u + 300u * (unsigned)i);
    run(1);
    CHECK(evtime("baud 460800", 1) == 4500 && F.ncmd == 11 && F.cmd_t[10] == 4500);
    run(2);                                            /* OK at 460800, then AT+UART, OK */
    EXPECT(cmds(10), "AT|AT+UART=115200,8,1,NONE,NONE");
    CHECK(evtime("power 0", 1) == 4502);
    run(1000);
    CHECK(evtime("baud 115200", 2) == 5502 && evtime("power 1", 2) == 5502);
    until_up(10000);
    EXPECT(cmds(12), START_CMDS);                      /* the module now answers at 115200 */
    net_status_t s = st();
    CHECK(s.restarts == 0 && s.cmd_errors == 0 && F.uart == 115200 && F.overlap == 0);

    /* the other way: module_baud 460800, a module at 115200 */
    reset(115200);
    start("TESTNET", 460800);
    run(1500 + 300 * 10);
    CHECK(exact("AT") == 11 && evtime("baud 115200", 1) == 4500);
    run(2);
    EXPECT(cmds(10), "AT|AT+UART=460800,8,1,NONE,NONE");
    until_up(10000);
    CHECK(F.uart == 460800 && st().restarts == 0 && count("AT+UART") == 1);
}

/* ---- 2 (ruling 1): one AT+UART a boot; still the old speed after it: carry on at that ---- */
static void t_uart_once(void)
{
    reset(460800);
    F.keeps_speed = true;
    start("TESTNET", 115200);
    run(1500 + 300 * 10 + 2);
    CHECK(count("AT+UART=115200,8,1,NONE,NONE") == 1 && evcount("power 0") == 1);
    until_up(20000);
    int i = find("AT+UART=115200,8,1,NONE,NONE");
    CHECK(exact("AT") == 2 * (10 + 1) + 5);            /* 2 x (10 at 115200, 1 at 460800), 5 settles */
    EXPECT(cmds(i + 11), START_CMDS);                  /* no second AT+UART */
    CHECK(F.uart == 460800 && st().restarts == 0 && st().cmd_errors == 0);
    /* not after a fault restart either */
    clear();
    F.speed = 1;                                       /* deaf until its next power-up */
    run(30000 + 5000 + 1000 + 1500 + 300 * 10 + 6000);
    CHECK(st().restarts == 1 && st().state == NET_UP && count("AT+UART") == 0 && F.uart == 460800);
}

/* ---- 3 (fix 2.6): a command unanswered in its time: off at once for 1 s, then on; the next
 * restart waits 2 s ---- */
static void t_timeouts(void)
{
    reset(115200);
    rule("AT+WEVENT=ON", SILENT, 0, 0, 0);
    start("TESTNET", 115200);
    run(1501);
    CHECK(count("AT+WEVENT=ON") == 1 && F.cmd_t[1] == 1501);
    run(4999);
    CHECK(evcount("power 0") == 0 && st().cmd_errors == 0);
    run(1);
    CHECK(evtime("power 0", 1) == 6501 && st().restarts == 1 && st().cmd_errors == 1 && st().state == NET_RESTART);
    EXPECT(cmds(0), "AT|AT+WEVENT=ON");                /* no probe, no retry */
    run(999);
    CHECK(evcount("power 1") == 1);
    run(1);
    CHECK(evtime("power 1", 2) == 7501 && st().state == NET_POWERING);
    run(1500 + 1 + 5000);
    CHECK(evtime("power 0", 2) == 14002 && st().restarts == 2 && F.ncmd == 4);
    run(2000);
    CHECK(evtime("power 1", 3) == 16002);
}

/* ---- 1, 2: 20 probes unanswered → restart; the off time doubles to 60 s; 10 min UP resets it ---- */
static void t_backoff(void)
{
    static const long want[] = {1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000};
    reset(1);                                          /* deaf at both speeds */
    start("TESTNET", 115200);
    run(7499);
    CHECK(exact("AT") == 20 && evcount("power 0") == 0 && evtime("baud 460800", 1) == 4500);
    run(1);
    CHECK(evtime("power 0", 1) == 7500 && st().restarts == 1);
    for (int k = 1; k <= 8; k++) {
        while (evcount("power 0") < k + 1) run(100);
        CHECK(evtime("power 1", k + 1) - evtime("power 0", k) == want[k - 1]);
    }
    CHECK(st().restarts == 9 && st().cmd_errors == 0);
    F.next_speed = 115200;                             /* alive from the next power-up */
    until_up(80000);
    run(1000);
    F.speed = 1;                                       /* dies 1 s into UP: backoff still 60 s */
    int k = evcount("power 0");
    while (evcount("power 0") == k) run(100);
    run(60000);
    CHECK(evtime("power 1", k + 2) - evtime("power 0", k + 1) == 60000);
    until_up(10000);
    run(600000);                                       /* 10 min UP */
    F.speed = 1;
    k = evcount("power 0");
    while (evcount("power 0") == k) run(100);
    run(1000);
    CHECK(evtime("power 1", k + 2) - evtime("power 0", k + 1) == 1000);
}

/* ---- 3: probe until OK after a command that can stall the module ---- */
static void t_settle(void)
{
    /* a stall holding three probes: all three answered before the next command (the bytes
     * reach net at the real 115200 pace, so the three OKs come in separate pieces) */
    reset(115200);
    F.rate = 11;
    rule("AT+CIPSTART=1*", OK, 0, 1, 700);
    start("TESTNET", 115200);
    until_up(10000);
    int i = find("AT+CIPSTART=1,tcp_server,502");
    EXPECT(cmds(i), "AT+CIPSTART=1,tcp_server,502|AT|AT|AT|AT+CIPSTATUS=1|AT+CIPSTART=2,tcp_server,80|AT|"
                    "AT+CIPSTATUS=2");
    CHECK(F.cmd_t[i + 2] - F.cmd_t[i + 1] == 300 && F.cmd_t[i + 3] - F.cmd_t[i + 2] == 300);
    CHECK(F.cmd_t[i + 4] - F.cmd_t[i] > 2001 && F.cmd_t[i + 4] - F.cmd_t[i] < 2010);   /* 2 s after the (paced) OK */
    CHECK(st().cmd_errors == 0 && F.overlap == 0 && quiet_ok());

    /* a longer stall: the module keeps 16 bytes (5 probes and an 'A'), so the next command (the
     * status) comes out garbled and fails once; it is asked again, not taken as a dead server, and
     * the probe answers don't get mistaken for it */
    reset(115200);
    F.rate = 11;
    rule("AT+CIPSTART=1*", OK, 0, 1, 1700);
    start("TESTNET", 115200);
    until_up(15000);
    i = find("AT+CIPSTART=1,tcp_server,502");
    EXPECT(cmds(i), "AT+CIPSTART=1,tcp_server,502|AT|AT|AT|AT|AT|AT|AT+CIPSTATUS=1|AT+CIPSTATUS=1|"
                    "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(st().cmd_errors == 1 && st().restarts == 0 && F.overlap == 0 && exact("AT+CIPSTOP=1") == 0);

    /* no OK in the 5 s settle window: off at once (fix 2.6) */
    up();
    rule("AT", SILENT, 0, 17, 0);
    conn(40003); sock(40003, "\x01\x02\x03\x04", 4);   /* garbage: closed, then a settle */
    run(2 + 4999);
    CHECK(count("AT+CIPSTOP=1,40003") == 1 && exact("AT") == 17 && evcount("power 0") == 0);
    run(1);
    CHECK(evcount("power 0") == 1 && st().restarts == 1 && st().cmd_errors == 1 && exact("AT") == 17);
}

/* ---- 4: setup's conditional steps ---- */
static void t_setup_variants(void)
{
    reset(115200);
    rule("AT+CIPAUTOCONN=0", "\r\n+CIPAUTOCONN:1\r\n" OK, 0, 0, 0);
    rule("AT+CIPSTOP=0", ERR, 0, 0, 0);
    start("TESTNET", 115200);
    until_up(10000);
    EXPECT(cmds(0), "AT|AT+WEVENT=ON|AT+CIPEVENT=ON|AT+CIPRECVCFG=1|AT+CIPAUTOCONN=0|AT|AT+CIPAUTOCONN=0,0|AT|"
                    "AT+CIPSTOP=0|AT|AT+MQTTAUTOSTART=0|AT+WJAP=TESTNET,TESTKEY|AT|AT+WJAPS|AT+WJAPIP?|"
                    "AT+WJAP?|AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(st().cmd_errors == 0 && quiet_ok());
}

/* ---- 5: joining: WJAPS every 2 s; 60 s without UP → restart; WJAP has 15 s ---- */
static void t_join(void)
{
    reset(115200);
    rule("AT+WJAPS", "\r\n+WJAPS:CONNECTING\r\n" OK, 0, 2, 0);
    start("TESTNET", 115200);
    until_up(15000);
    int i = find("AT+WJAPS");
    EXPECT(cmds(i), "AT+WJAPS|AT+WJAPS|AT+WJAPS|AT+WJAPIP?|AT+WJAP?|AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|"
                    "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(F.cmd_t[i + 1] - F.cmd_t[i] == 2000 && F.cmd_t[i + 2] - F.cmd_t[i + 1] == 2000);

    reset(115200);
    rule("AT+WJAPS", "\r\n+WJAPS:CONNECTING\r\n" OK, 0, 0, 0);
    start("TESTNET", 115200);
    run(64000);                                        /* to just before the module is back on */
    i = find("AT+WJAP=TESTNET,TESTKEY");
    CHECK(evtime("power 0", 1) == (long)F.cmd_t[i] + 60000 && st().restarts == 1);
    CHECK(count("AT+WJAPS") == 30 && count("AT+CIPSTART") == 0);

    reset(115200);
    rule("AT+WJAP=*", SILENT, 0, 1, 0);                /* WJAP= has 15 s, then the module is restarted */
    start("TESTNET", 115200);
    run(4000);
    i = find("AT+WJAP=TESTNET,TESTKEY");
    run(F.cmd_t[i] + 14999 - 4000);
    CHECK(count("AT+WJAP=") == 1 && evcount("power 0") == 0);
    run(1);
    CHECK(evtime("power 0", 1) == (long)F.cmd_t[i] + 15000 && st().cmd_errors == 1 && st().restarts == 1);
    EXPECT(cmds(i), "AT+WJAP=TESTNET,TESTKEY");
    until_up(15000);
    CHECK(count("AT+WJAP=") == 2);

    reset(115200);                                     /* DHCP not done yet: ask again, 2 s apart */
    rule("AT+WJAPIP?", "\r\n+WJAPIP:0.0.0.0,0.0.0.0,0.0.0.0,0.0.0.0\r\n" OK, 0, 2, 0);
    start("TESTNET", 115200);
    until_up(15000);
    i = find("AT+WJAPIP?");
    EXPECT(cmds(i), "AT+WJAPIP?|AT+WJAPIP?|AT+WJAPIP?|AT+WJAP?|AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|"
                    "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(F.cmd_t[i + 1] - F.cmd_t[i] == 2000 && F.cmd_t[i + 2] - F.cmd_t[i + 1] == 2000);
    CHECK(st().ip == ip("192.0.2.128") && st().cmd_errors == 0);

    reset(115200);                                     /* never an address: the join timeout */
    rule("AT+WJAPIP?", "\r\n+WJAPIP:0.0.0.0,0.0.0.0,0.0.0.0,0.0.0.0\r\n" OK, 0, 0, 0);
    start("TESTNET", 115200);
    run(64000);
    i = find("AT+WJAP=TESTNET,TESTKEY");
    CHECK(evtime("power 0", 1) == (long)F.cmd_t[i] + 60000 && st().restarts == 1);
    CHECK(count("AT+WJAPIP?") == 30 && count("AT+CIPSTART") == 0);
}

/* ---- 6: servers: CIPSTART ERROR and nothing listening → CIPSTOP=<id>, one retry, then restart;
 * no sends before UP ---- */
static void t_servers(void)
{
    reset(115200);
    rule("AT+CIPSTART=2*", ERR, 0, 1, 0);
    start("TESTNET", 115200);
    until_up(15000);
    int i = find("AT+CIPSTART=2,tcp_server,80");
    EXPECT(cmds(i), "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2|AT+CIPSTOP=2|AT|AT+CIPSTART=2,tcp_server,80|AT|"
                    "AT+CIPSTATUS=2");
    CHECK(st().cmd_errors == 1 && st().restarts == 0);
    /* the status at once after the ERROR (1 s quiet); CIPSTOP=2 OK, AT OK, then CIPSTART=2 1 s
     * after that OK */
    CHECK(F.cmd_t[i + 2] - F.cmd_t[i] == 1001);
    CHECK(F.cmd_t[i + 5] - F.cmd_t[i + 3] == 1001 && F.cmd_t[i + 4] - F.cmd_t[i + 3] == 1 && quiet_ok());

    reset(115200);
    rule("AT+CIPSTART=2*", ERR, 0, 2, 0);
    start("TESTNET", 115200);
    for (int k = 0; k < 15000 && !evcount("power 0"); k++) run(1);
    i = find("AT+CIPSTART=2,tcp_server,80");
    EXPECT(cmds(i), "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2|AT+CIPSTOP=2|AT|AT+CIPSTART=2,tcp_server,80|AT|"
                    "AT+CIPSTATUS=2");
    CHECK(evcount("power 0") == 1 && st().restarts == 1 && st().state == NET_RESTART);

    /* a Modbus client of server 1 while server 2 is still opening: its reply waits for UP */
    reset(115200);
    rule_late("AT+CIPSTART=2*", OK, 1, 3000);         /* server 2's OK takes 3 s */
    start("TESTNET", 115200);
    for (int k = 0; k < 10000 && !count("AT+CIPSTART=2"); k++) run(1);
    run(1);
    CHECK(st().state == NET_SERVERS);
    mb_client(40001);
    CHECK(evcount("data 1 40001") == 1);
    CHECK(net_send(&net, 40001, (const uint8_t *)"0123456789A", 11));
    run(2000);
    CHECK(count("AT+CIPSEND") == 0);
    until_up(4000);
    run(1005);
    i = find("AT+CIPSTART=2,tcp_server,80");
    EXPECT(cmds(i), "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2|AT+CIPSEND=1,40001,11|P11");
    CHECK(st().cmd_errors == 0 && !memcmp(F.sent, "0123456789A", 11));
}

/* ---- 6b: the module started the servers itself (saved running at the last boot). Kept as they
 * are when AT+CIPSTATUS shows them listening on the right port: no stop and start, whose window
 * left 502 dead (NOTES). On another port they are stopped and started on the right one. ---- */
static void t_servers_kept(void)
{
    reset(115200);
    F.saved[1] = 502; F.saved[2] = 80;
    start("TESTNET", 115200);
    until_up(15000);
    int i = find("AT+CIPSTART=1,tcp_server,502");
    EXPECT(cmds(i), "AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|"
                    "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(exact("AT+CIPSTOP=1") == 0 && exact("AT+CIPSTOP=2") == 0);
    CHECK(st().cmd_errors == 0 && st().restarts == 0 && quiet_ok());

    /* the board's form with clients: a line per client, "<ip>,<rport>,<local port>"; a client's
     * CONNECTED between them is still an event */
    reset(115200);
    F.saved[1] = 502; F.saved[2] = 80;
    rule("AT+CIPSTATUS=1", "\r\n+CIPSTATUS:tcp_server,2\r\n192.0.2.19,40001,502\r\n"
                           "\r\n+CIPEVENT:CLIENT,CONNECTED,192.0.2.21,40003\r\n192.0.2.20,40002,502\r\n" OK, 0, 1, 0);
    start("TESTNET", 115200);
    until_up(15000);
    CHECK(exact("AT+CIPSTOP=1") == 0 && st().cmd_errors == 0 && st().clients == 1);

    reset(115200);
    F.saved[1] = 1502;                                /* the port setting changed since */
    start("TESTNET", 115200);
    until_up(15000);
    i = find("AT+CIPSTART=1,tcp_server,502");
    EXPECT(cmds(i), "AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|AT+CIPSTOP=1|AT|"
                    "AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(F.listen[1] == 502 && st().cmd_errors == 1 && st().restarts == 0 && quiet_ok());
}

/* ---- 6c: a start that answers OK with nothing listening (CIPSTATUS close 2 s after the OK) is
 * stopped and started once more; a second one restarts the module, which then starts the server
 * itself (saved by the start that answered OK) ---- */
static void t_servers_dead(void)
{
    reset(115200);
    F.dead[1] = 1;
    start("TESTNET", 115200);
    until_up(15000);
    int i = find("AT+CIPSTART=1,tcp_server,502");
    EXPECT(cmds(i), "AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|AT+CIPSTOP=1|AT|"
                    "AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(F.cmd_t[i + 2] - F.cmd_t[i] == 2001);       /* the check: 2 s after the start's OK */
    CHECK(F.listen[1] == 502 && st().cmd_errors == 1 && st().restarts == 0 && quiet_ok());

    reset(115200);
    F.dead[1] = 2;
    start("TESTNET", 115200);
    for (int k = 0; k < 20000 && !evcount("power 0"); k++) run(1);
    CHECK(evcount("power 0") == 1 && st().restarts == 1 && st().state == NET_RESTART);
    clear();
    until_up(20000);
    i = find("AT+CIPSTART=1,tcp_server,502");
    EXPECT(cmds(i), "AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|"
                    "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(F.listen[1] == 502 && F.listen[2] == 80 && st().restarts == 1);
}

/* ---- 7b: UP: both servers' status after each AT+WJAP? (60 s). One not listening on its port:
 * the module restarts (a fault), and its own start brings the server back. A status answered
 * ERROR is only a command error. ---- */
static void t_up_check(void)
{
    up();
    run(61000);
    EXPECT(cmds(0), "AT|AT+WJAP?|AT+CIPSTATUS=1|AT+CIPSTATUS=2");
    CHECK(st().restarts == 0 && st().cmd_errors == 0);

    rule("AT+CIPSTATUS=1", ERR, 0, 1, 0);
    run(60000);
    CHECK(st().restarts == 0 && st().cmd_errors == 1 && st().state == NET_UP);

    F.listen[1] = 0;                                   /* 502 dies by itself */
    run(60000);
    CHECK(evcount("power 0") == 1 && st().restarts == 1 && st().cmd_errors == 2);
    until_up(20000);
    CHECK(F.listen[1] == 502 && exact("AT+CIPSTOP=1") == 0);

    /* A276 drops a command now and then (no echo, no answer): a status unanswered for 2 s is
     * probed with AT, not a module restart; a module that doesn't answer the probe either is */
    up();
    rule("AT+CIPSTATUS=1", SILENT, 0, 1, 0);
    run(60000 + 2000 + 10);
    EXPECT(cmds(0), "AT|AT+WJAP?|AT+CIPSTATUS=1|AT|AT+CIPSTATUS=2");
    CHECK(F.cmd_t[3] - F.cmd_t[2] == 2000 && evcount("power 0") == 0 && st().cmd_errors == 1);
    rule("AT+CIPSTATUS=1", SILENT, 0, 1, 0);
    for (int k = 0; k < 70000 && exact("AT+CIPSTATUS=1") < 2; k++) run(1);
    long t = (long)F.cmd_t[F.ncmd - 1];                /* the dropped status */
    rule("AT", SILENT, 0, 0, 0);                       /* and from now the module is deaf */
    run(2000 + 5000 + 10);
    CHECK(evtime("power 0", 1) == t + 2000 + 5000 && st().restarts == 1);

    /* ... and while opening, the status is asked again */
    reset(115200);
    F.saved[1] = 502;
    rule("AT+CIPSTATUS=1", SILENT, 0, 1, 0);
    start("TESTNET", 115200);
    until_up(20000);
    int i = find("AT+CIPSTART=1,tcp_server,502");
    EXPECT(cmds(i), "AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|AT|AT+CIPSTATUS=1|"
                    "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(st().restarts == 0 && st().cmd_errors == 1 && exact("AT+CIPSTOP=1") == 0);
}

/* ---- 7c: the minute's WJAP? and server checks let a queued reply go first, but go at most 10 s
 * late (a client polling all the time would put them off for good) ---- */
static void t_up_defer(void)
{
    up();
    uint32_t due = now - T0 - 1000 + 60000;            /* UP came 1 s ago; the minute's checks then */
    mb_client(40001);
    run(due - 500 - (now - T0));
    F.room = 30;                                       /* a reply that can't go yet (commands can), over the due time */
    CHECK(net_send(&net, 40001, MB, sizeof MB));
    run(900);
    CHECK(count("AT+WJAP?") == 0 && count("AT+CIPSEND") == 0);
    F.room = 2048;
    int k = F.ncmd;
    run(50);
    EXPECT(cmds(k), "AT+CIPSEND=1,40001,12|P12|AT+WJAP?|AT+CIPSTATUS=1|AT+CIPSTATUS=2");

    up();                                              /* replies queued all the time */
    due = now - T0 - 1000 + 60000;
    mb_client(40001);
    run(due - 1000 - (now - T0));                      /* busy from 1 s before the minute's checks */
    F.rate = 11;
    while (now - T0 < due + 12000) {
        if (net_room(&net) > 1100) CHECK(net_send(&net, 40001, big, 1000));
        F.sentn = 0;
        run(1);
    }
    int w = find("AT+WJAP?");
    CHECK(w >= 0 && F.cmd_t[w] >= due + 10000 && F.cmd_t[w] < due + 10050);
    CHECK(!strcmp(F.cmd[w + 1], "AT+CIPSTATUS=1") && !strcmp(F.cmd[w + 2], "AT+CIPSTATUS=2"));
    CHECK(st().restarts == 0 && st().cmd_errors == 0);
}

/* ---- a client of unknown kind is stopped on both servers: the module answers OK whatever the
 * rport (NOTES), so server 1's OK doesn't mean it was closed ---- */
static void t_stops_unknown(void)
{
    up();
    conn(40002);                                       /* connected, says nothing: dropped in 10 s */
    run(10000 + 10 + 300);                             /* the second stop 300 ms after the first's answer: no CLOSED came */
    EXPECT(cmds(0), "AT+CIPSTOP=1,40002|AT|AT+CIPSTOP=2,40002|AT");
    CHECK(st().dropped == 1 && st().cmd_errors == 0 && st().clients == 0);

    up();                                              /* its CLOSED after the first: no second */
    rule("AT+CIPSTOP=1,*", OK "\r\n+CIPEVENT:CLIENT,CLOSED,192.0.2.19,40003\r\n", 0, 1, 0);
    conn(40003);
    run(10000 + 10);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40003|AT");
    CHECK(st().dropped == 1 && st().cmd_errors == 0);
}

/* ---- 7: UP: WJAP? every 60 s, AT after 30 s quiet; a dead module → restart, clients closed ---- */
static void t_up(void)
{
    up();
    uint32_t u = now - T0 - 1000;                      /* UP came then */
    rule("AT+WJAP?", "\r\n+WJAP:TESTNET,0,11,-61\r\n" OK, 0, 0, 0);
    run(61000);
    EXPECT(cmds(0), "AT|AT+WJAP?|AT+CIPSTATUS=1|AT+CIPSTATUS=2");
    /* the last module bytes were server 2's status, which made it UP; the servers' status after WJAP? */
    CHECK(F.cmd_t[0] == u + 30000 && F.cmd_t[1] == u + 60000 && st().rssi == -61);
    CHECK(F.cmd_t[2] == u + 60001 && F.cmd_t[3] == u + 60002 && st().cmd_errors == 0);

    /* fix 2.6: a module that stops answering is off 5 s after the command it doesn't answer; with
     * no traffic that is the keepalive, 30 s after its last bytes */
    uint32_t q = now - T0 + 1;                         /* the module's last bytes come then */
    mb_client(40001);
    F.speed = 1;                                       /* deaf from now */
    int k = F.ncmd;
    run(30000 + 5000 + 10);
    CHECK(evtime("power 0", 1) == (long)q + 30000 + 5000 && evtime("closed 1 40001", 1) == evtime("power 0", 1));
    EXPECT(cmds(k), "AT");
    CHECK(st().restarts == 1 && st().cmd_errors == 1 && st().clients == 0 && st().ip == 0 && st().rssi == 0);

    up();                                              /* with traffic: 5 s after the send */
    mb_client(40001);
    F.speed = 1;
    CHECK(net_send(&net, 40001, MB, sizeof MB));
    run(1);
    EXPECT(cmds(0), "AT+CIPSEND=1,40001,12");
    run(4999);
    CHECK(evcount("power 0") == 0);
    run(1);
    CHECK(evtime("power 0", 1) == (long)F.cmd_t[0] + 5000 && F.ncmd == 1 && st().restarts == 1);
}

/* ---- 4, 5, 7, 8: clients ---- */
static void t_clients(void)
{
    char want[200];
    up();                                              /* 4: CONNECTED, then Modbus DATA */
    mb_client(40001);
    snprintf(want, sizeof want, "data %d 40001 192.0.2.19 " MBHEX, NET_KIND_MODBUS);
    CHECK(evcount(want) == 1 && net_kind(&net, 40001) == NET_KIND_MODBUS && st().clients == 1);
    sock(40001, MB, sizeof MB); run(2);
    CHECK(evcount(want) == 2);

    up();                                              /* 5: DATA before CONNECTED */
    sock(40001, MB, 7); sock(40001, MB + 7, 5);
    run(5);
    CHECK(evcount("data") == 0 && st().clients == 0);
    conn(40001); run(2);
    CHECK(evcount("data") == 1 && evcount(want) == 1 && st().clients == 1);

    up();                                              /* 7: HTTP */
    http_client(40002);
    CHECK(evcount("data 2 40002 192.0.2.19 474554202f20485454502f312e310d0a0d0a") == 1);
    CHECK(net_kind(&net, 40002) == NET_KIND_HTTP);

    up();                                              /* 8: garbage first bytes */
    conn(40003); sock(40003, "\x01\x02\x03\x04", 4);
    sock(40003, "\x05\x06\x07\x08", 4);                /* more, while it is being closed: ignored */
    run(5 + 300);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40003|AT|AT+CIPSTOP=2,40003|AT");   /* unknown kind: both servers */
    CHECK(evcount("data") == 0 && net_kind(&net, 40003) == NET_KIND_UNKNOWN && st().clients == 0);
    CHECK(st().dropped == 1 && st().cmd_errors == 0);

    memset(big, 'a', 1100); memcpy(big, "GET /", 5);
    up();                                              /* C1: a 500-byte request after CONNECTED */
    conn(40002); sock(40002, big, 500); run(3);
    CHECK(evcount("data 2 40002") == 1 && evdatalen(1) == 500 && st().dropped == 0 && F.ncmd == 0);
    sock(40002, big, 1100); run(3);                    /* every piece whole */
    CHECK(evcount("data 2 40002") == 2 && evdatalen(2) == 1100);
    up();                                              /* a 1000-byte one before CONNECTED: held */
    sock(40002, big, 1000); run(3);
    CHECK(evcount("data") == 0);
    conn(40002); run(2);
    CHECK(evcount("data 2 40002") == 1 && evdatalen(1) == 1000 && st().dropped == 0 && F.ncmd == 0);

    up();                                              /* kind unknown 10 s after CONNECTED: closed */
    conn(40001); run(1);
    run(9999);
    CHECK(F.ncmd == 0 && st().clients == 1);
    run(1);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40001");
    CHECK(st().dropped == 1);
    mb_client(40002);                                  /* a quiet Modbus client stays */
    run(60000);
    CHECK(net_kind(&net, 40002) == NET_KIND_MODBUS && count("AT+CIPSTOP=1,40002") == 0 && st().dropped == 1);

    up();                                              /* kind waits for 4 bytes, ip for CONNECTED */
    conn(40004); sock(40004, "GE", 2); run(3);
    CHECK(evcount("data") == 0 && net_kind(&net, 40004) == NET_KIND_UNKNOWN);
    sock(40004, "T /", 3); run(2);                     /* the held bytes, then the piece whole */
    CHECK(evcount("data 2 40004 192.0.2.19 4745\n") == 1 && evcount("data 2 40004 192.0.2.19 54202f\n") == 1);
    CHECK(evtime("4745\n", 1) == evtime("54202f\n", 1) && strstr(F.ev, "4745\n") < strstr(F.ev, "54202f\n"));

    up();                                              /* CLOSED → closed, entry freed */
    mb_client(40001);
    gone(40001); run(2);
    snprintf(want, sizeof want, "closed %d 40001", NET_KIND_MODBUS);
    CHECK(evcount(want) == 1 && st().clients == 0 && net_kind(&net, 40001) == NET_KIND_UNKNOWN);
    CHECK(F.ncmd == 0);
}

/* ---- 6: DATA with no CONNECTED for 2 s; early overflow; unknown kind tries server 1, then 2 ---- */
static void t_early_drop(void)
{
    up();
    sock(40001, MB, sizeof MB);
    run(2000);
    CHECK(count("AT+CIPSTOP") == 0 && st().dropped == 0);
    run(1);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40001");
    run(5);
    gone(40001); run(2);                               /* what the module says after CIPSTOP */
    EXPECT(cmds(0), "AT+CIPSTOP=1,40001|AT");
    CHECK(st().dropped == 1 && evcount("data") == 0 && evcount("closed") == 0 && st().cmd_errors == 0);

    up();                                              /* early overflow (HTTP: server 2) */
    memset(big, 'x', 1200); memcpy(big, "GET ", 4);
    sock(40004, big, 1000); sock(40004, big + 1000, 101);
    run(5);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40004|AT");
    CHECK(st().dropped == 1 && evcount("data") == 0);

    up();                                              /* ruling 3: kind unknown */
    rule("AT+CIPSTOP=1*", ERR, 0, 1, 0);
    sock(40001, "\x00\x01", 2);
    run(3010);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40001|AT|AT+CIPSTOP=2,40001|AT");
    CHECK(st().dropped == 1 && st().cmd_errors == 0 && F.overlap == 0);
}

/* ---- 13: a 9th client ---- */
static void t_full(void)
{
    up();
    for (uint16_t p = 40001; p <= 40008; p++) conn(p);
    run(2);
    CHECK(st().clients == 8 && F.ncmd == 0);
    conn(40009);
    run(5 + 300);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40009|AT|AT+CIPSTOP=2,40009|AT");   /* its server unknown: both */
    CHECK(st().clients == 8 && st().dropped == 1);
}

/* ---- 9, 14: sending ---- */
static void t_send(void)
{
    for (int i = 0; i < 2500; i++) big[i] = (uint8_t)(i * 7 + (i >> 8));
    up();
    http_client(40002);
    CHECK(net_room(&net) == NET_TXBUF - 4);
    CHECK(net_send(&net, 40002, big, 2500));
    CHECK(net_room(&net) == NET_TXBUF - 4 - 2504);
    run(20);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,1024|P1024|AT+CIPSEND=2,40002,1024|P1024|AT+CIPSEND=2,40002,452|P452");
    CHECK(F.sentn == 2500 && !memcmp(F.sent, big, 2500) && F.overlap == 0);
    CHECK(net_room(&net) == NET_TXBUF - 4 && st().send_errors == 0);

    /* nothing to send: fine, and nothing goes out */
    CHECK(net_send(&net, 40002, big, 0));
    run(5);
    CHECK(F.ncmd == 6 && net_room(&net) == NET_TXBUF - 4);

    /* refusals: unknown client, too big (nothing queued) */
    CHECK(!net_send(&net, 40009, big, 10));
    size_t r = net_room(&net);
    CHECK(!net_send(&net, 40002, big, r + 1) && net_room(&net) == r);
    CHECK(net_send(&net, 40002, big, r) && net_room(&net) == 0);

    /* 14: net_close after a send: CIPSTOP after the last piece's OK; closed; no more sends */
    up();
    http_client(40002);
    CHECK(net_send(&net, 40002, big, 1500));
    net_close(&net, 40002);
    CHECK(!net_send(&net, 40002, big, 1));
    sock(40002, GET, sizeof GET - 1);                  /* more from it: not passed on */
    run(20);
    CHECK(evcount("data 2 40002") == 1);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,1024|P1024|AT+CIPSEND=2,40002,476|P476|AT+CIPSTOP=2,40002|AT");
    CHECK(evcount("closed 2 40002") == 1 && evtime("closed 2 40002", 1) >= (long)F.cmd_t[3]);
    CHECK(st().clients == 0 && F.overlap == 0);

    /* a stray OK between AT+CIPSEND and its '>' is not taken as the send's answer */
    up();
    http_client(40002);
    rule("AT+CIPSEND=*", OK ">", OK, 1, 0);
    CHECK(net_send(&net, 40002, big, 10));
    run(5);
    CHECK(net_send(&net, 40002, big + 10, 5));
    run(5);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,10|P10|AT+CIPSEND=2,40002,5|P5");
    CHECK(F.sentn == 15 && !memcmp(F.sent, big, 15) && st().send_errors == 0);

    /* a client sends after Modbus data: kind 1 → server 1 */
    up();
    mb_client(40001);
    CHECK(net_send(&net, 40001, MB, sizeof MB));
    run(5);
    EXPECT(cmds(0), "AT+CIPSEND=1,40001,12|P12");
}

/* ---- 10: send failures ---- */
static void t_send_errors(void)
{
    up();
    http_client(40002);
    rule("AT+CIPSEND=*", ">", ERR, 2, 0);              /* prompt, then ERROR after the bytes */
    CHECK(net_send(&net, 40002, big, 1500));
    run(20);                                           /* twice (an AT after each): queue gone, client closed */
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,1024|P1024|AT|AT+CIPSEND=2,40002,1024|P1024|AT|AT+CIPSTOP=2,40002|AT");
    CHECK(st().send_errors == 1 && st().cmd_errors == 0 && net_room(&net) == NET_TXBUF - 4);
    CHECK(st().send_fails == 2);                       /* each refused send counts; one client given up on */
    char cl[40];
    snprintf(cl, sizeof cl, "closed %d 40002", NET_KIND_HTTP);
    CHECK(evcount(cl) == 1 && net_kind(&net, 40002) == NET_KIND_UNKNOWN && st().clients == 0);
    CHECK(!net_send(&net, 40002, big, 10));

    up();                                              /* ERROR at once (no prompt) */
    http_client(40002);
    rule("AT+CIPSEND=*", ERR, 0, 2, 0);
    CHECK(net_send(&net, 40002, big, 10));
    run(10);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,10|AT|AT+CIPSEND=2,40002,10|AT|AT+CIPSTOP=2,40002|AT");
    CHECK(st().send_errors == 1);

    up();                                              /* fix 2.1: no '>' in 5 s: off at once, no probe */
    http_client(40002);
    rule("AT+CIPSEND=*", SILENT, 0, 1, 0);
    CHECK(net_send(&net, 40002, big, 100));
    run(1);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,100");
    run(4999);
    CHECK(evcount("power 0") == 0);
    run(1);
    CHECK(evtime("power 0", 1) == (long)F.cmd_t[0] + 5000 && F.ncmd == 1);
    CHECK(st().restarts == 1 && st().cmd_errors == 1);
    outs(">");                                         /* the '>' comes late, while it is off: nothing goes */
    run(999);
    CHECK(F.ncmd == 1 && F.sentn == 0 && evcount("power 1") == 0);   /* still off */

    up();                                              /* the bytes in, no OK in 5 s: the same */
    http_client(40002);
    rule("AT+CIPSEND=*", ">", "", 1, 0);
    CHECK(net_send(&net, 40002, big, 100));
    run(2);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,100|P100");
    run(4999);
    CHECK(evcount("power 0") == 0);
    run(1);
    CHECK(evtime("power 0", 1) == (long)F.cmd_t[1] + 5000 && F.ncmd == 2 && st().restarts == 1);

    /* ERROR a second or more after the bytes went: the module could not reach the peer (NOTES,
     * 2026-12-09), and a second try fails the same way 2 s later while every client waits. The
     * piece does not go again: its queue goes and the client is closed. */
    up();
    http_client(40002);
    rule("AT+CIPSEND=*", ">", "", 1, 0);
    CHECK(net_send(&net, 40002, big, 100));
    run(2);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,100|P100");
    run(1000);
    outs(ERR);
    run(400);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,100|P100|AT|AT+CIPSTOP=2,40002|AT");
    CHECK(st().send_fails == 1 && st().send_errors == 1 && st().restarts == 0 && net_room(&net) == NET_TXBUF - 4);
    snprintf(cl, sizeof cl, "closed %d 40002", NET_KIND_HTTP);
    CHECK(evcount(cl) == 1);

    up();                                              /* just under a second: it goes again, as before */
    http_client(40002);
    rule("AT+CIPSEND=*", ">", "", 1, 0);
    CHECK(net_send(&net, 40002, big, 100));
    run(2);
    run(990);
    outs(ERR);
    run(20);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,100|P100|AT|AT+CIPSEND=2,40002,100|P100");
    CHECK(st().send_fails == 1 && st().send_errors == 0);

    /* the client goes while its piece is out: no retry, its queue gone */
    up();
    mb_client(40001);
    rule_late("AT+CIPSEND=*", ERR, 1, 100);
    CHECK(net_send(&net, 40001, big, 2000));
    run(2);
    gone(40001);
    run(2);
    CHECK(evcount("closed 1 40001") == 1 && net_room(&net) == NET_TXBUF - 4);
    run(200);
    CHECK(count("AT+CIPSEND") == 1 && st().send_errors == 0 && st().restarts == 0);
    CHECK(st().send_fails == 1);                       /* refused once, though no client was given up on */
}

/* ---- a send answered ERROR: the module may be busy (an A276 flash write after a client stop,
 * NOTES). One AT at a time, 2.5 s apart, for up to 15 s, before anything else goes; then a
 * client's piece goes again, but the broker's session is dropped (part of the piece may have
 * reached the broker, so its stream is broken) ---- */
static void b_link(const char *what);
static void t_send_settle(void)
{
    up();                                              /* the broker: settled, then closed, no retry */
    CHECK(net_broker_open(&net, "broker.example", 1883));
    run(1200);
    b_link("CONNECTED");
    run(1200);
    clear();
    rule("AT+CIPSEND=3,*", ">", ERR, 1, 0);
    CHECK(net_broker_send(&net, big, 50) == 50);
    run(1300);
    EXPECT(cmds(0), "AT+CIPSEND=3,50|P50|AT|AT+CIPSTOP=3|AT");
    CHECK(evcount("broker closed 0") == 1 && st().send_errors == 1 && st().restarts == 0);

    up();                                              /* a client: the module deaf for 5 s, then the retry */
    http_client(40002);
    rule("AT+CIPSEND=*", ">", ERR, 1, 0);
    rule("AT", SILENT, 0, 2, 0);
    CHECK(net_send(&net, 40002, big, 10));
    run(5000 + 300 + 10);                              /* the third AT answered; the other two get 300 ms */
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,10|P10|AT|AT|AT|AT+CIPSEND=2,40002,10|P10");
    CHECK(F.cmd_t[3] - F.cmd_t[2] == 2500 && F.cmd_t[4] - F.cmd_t[3] == 2500 && F.cmd_t[5] - F.cmd_t[4] == 301);   /* its OK 1 ms on, then 300 ms */
    CHECK(st().restarts == 0 && st().send_errors == 0 && F.overlap == 0);

    up();                                              /* deaf for good: off 15 s after the ERROR */
    http_client(40002);
    rule("AT+CIPSEND=*", ">", ERR, 1, 0);
    rule("AT", SILENT, 0, 0, 0);
    CHECK(net_send(&net, 40002, big, 10));
    run(3);
    long t = (long)F.cmd_t[2];                         /* the first probe, as the ERROR came */
    run(15000 + 10);
    CHECK(evtime("power 0", 1) == t + 15000 && st().restarts == 1);
}

/* ---- net_finish: a page reply ends with Connection: close, so the browser closes its end; net
 * waits for that (3 s at most) instead of AT+CIPSTOP=2,<rport>, which on A276 saves server 2 as
 * stopped and may stall the module (NOTES) ---- */
static void t_finish(void)
{
    char cl[40];
    snprintf(cl, sizeof cl, "closed %d 40002", NET_KIND_HTTP);
    up();
    http_client(40002);
    CHECK(net_send(&net, 40002, big, 100));
    net_finish(&net, 40002);
    run(2990);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,100|P100");
    gone(40002);                                       /* the browser closes */
    run(2);
    CHECK(evcount(cl) == 1 && st().clients == 0);
    run(10000);
    CHECK(count("AT+CIPSTOP") == 0 && st().dropped == 0);

    up();                                              /* it doesn't: closed 3 s after the reply went */
    http_client(40002);
    CHECK(net_send(&net, 40002, big, 100));
    net_finish(&net, 40002);
    run(10);
    long t = (long)F.cmd_t[1];                         /* the payload went then */
    run(3000);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,100|P100|AT+CIPSTOP=2,40002|AT");
    CHECK(F.cmd_t[2] >= t + 3000 && F.cmd_t[2] <= t + 3002 && evcount(cl) == 1);

    up();                                              /* net_close afterwards: at once */
    http_client(40002);
    net_finish(&net, 40002);
    net_close(&net, 40002);
    run(5);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002|AT");
}

/* ---- fix 1.6: the payload goes whole, or the module is restarted ---- */
static void t_payload_write(void)
{
    memset(big, 'p', 1000);
    up();
    http_client(40002);
    F.room = 500;                                      /* the UART can't take the piece yet: wait */
    CHECK(net_send(&net, 40002, big, 1000));
    run(50);
    CHECK(count("AT+CIPSEND") == 0);
    F.room = 2048;
    F.refuse_payload = 1;                              /* then the payload is refused once */
    run(5);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,1000|P1000");
    CHECK(F.sentn == 1000 && !memcmp(F.sent, big, 1000) && F.overlap == 0 && st().send_errors == 0);

    up();                                              /* a retry waits for room too ... */
    http_client(40002);
    rule_late("AT+CIPSEND=*", ERR, 1, 100);            /* ERROR (no prompt) 100 ms on */
    CHECK(net_send(&net, 40002, big, 1000));
    run(2);
    F.room = 500;
    run(500);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,1000|AT");               /* the probe after the ERROR */
    F.room = 2048;
    run(5);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,1000|AT|AT+CIPSEND=2,40002,1000|P1000");
    CHECK(st().restarts == 0);

    up();                                              /* ... for at most 1 s (fix 2.2) */
    http_client(40002);
    rule_late("AT+CIPSEND=*", ERR, 1, 100);
    CHECK(net_send(&net, 40002, big, 1000));
    run(2);
    F.room = 500;
    uint32_t e = F.cmd_t[0] + 100;                     /* the ERROR comes then, the probe's OK 1 ms on */
    run(e + 1000 - (now - T0));
    CHECK(evcount("power 0") == 0 && F.ncmd == 2);
    run(1);
    CHECK(evtime("power 0", 1) == (long)e + 1001 && st().restarts == 1);

    up();                                              /* a first piece waits at most 1 s too */
    http_client(40002);
    F.room = 500;
    CHECK(net_send(&net, 40002, big, 1000));
    run(1000);
    CHECK(evcount("power 0") == 0 && F.ncmd == 0);
    run(1);
    CHECK(evcount("power 0") == 1 && st().restarts == 1);

    up();                                              /* a wait ends with its data: a later one gets its own 1 s */
    http_client(40002);
    F.room = 500;
    CHECK(net_send(&net, 40002, big, 1000));
    run(500);
    gone(40002);                                       /* its data goes with it */
    run(2000);
    http_client(40003);
    CHECK(net_send(&net, 40003, big, 1000));
    uint32_t w = now - T0 + 1;                         /* it waits from then */
    run(1000);
    CHECK(evcount("power 0") == 0);
    run(1);
    CHECK(evtime("power 0", 1) == (long)w + 1000);
    F.room = 2048;

    up();                                              /* fix 2.4: ERROR while the payload waits: it never goes */
    http_client(40002);
    F.refuse_payload = 1 << 30;
    CHECK(net_send(&net, 40002, big, 10));
    run(3);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,10");
    F.refuse_payload = 0;
    F.payload = 0;                                     /* the module gives up waiting */
    outs(ERR);
    run(3);
    EXPECT(cmds(0), "AT+CIPSEND=2,40002,10|AT|AT+CIPSEND=2,40002,10|P10");   /* a probe, the send's one retry */
    CHECK(F.sentn == 10 && st().send_errors == 0 && st().restarts == 0 && F.overlap == 0);

    up();
    http_client(40002);
    F.refuse_payload = 1 << 30;                        /* never taken: nothing else goes, restart in 1 s */
    CHECK(net_send(&net, 40002, big, 10));
    run(2);
    run(999);
    CHECK(evcount("power 0") == 0 && F.ncmd == 1);
    run(1);
    CHECK(evcount("power 0") == 1 && st().restarts == 1);
}

/* ---- fix 1.4, 1.7: ERRORs in a row; MQTTAUTOSTART's ERROR ---- */
static void t_failures(void)
{
    reset(115200);                                     /* CIPAUTOCONN=0 always ERROR: restart after 3 */
    rule("AT+CIPAUTOCONN=0", ERR, 0, 0, 0);
    start("TESTNET", 115200);
    for (int k = 0; k < 10000 && !evcount("power 0"); k++) run(1);
    EXPECT(cmds(0), "AT|AT+WEVENT=ON|AT+CIPEVENT=ON|AT+CIPRECVCFG=1|AT+CIPAUTOCONN=0|AT|AT+CIPAUTOCONN=0|AT|"
                    "AT+CIPAUTOCONN=0");
    CHECK(evcount("power 0") == 1 && st().restarts == 1 && st().cmd_errors == 3);

    reset(115200);                                     /* this module answers MQTTAUTOSTART=0 with ERROR */
    rule("AT+MQTTAUTOSTART=0", ERR, 0, 0, 0);
    start("TESTNET", 115200);
    until_up(10000);
    EXPECT(cmds(0), START_CMDS);
    CHECK(st().cmd_errors == 0);
}

/* ---- fix 1.5, 2.3, 2.6, 1.10: client stops: ERRORs, the peer closing first, no answer; more
 * stops than the list holds ---- */
static void t_stops(void)
{
    up();                                              /* ERROR twice: given up, one cmd_error; sends go on */
    mb_client(40001);
    mb_client(40002);
    rule("AT+CIPSTOP=*", ERR, 0, 0, 0);
    net_close(&net, 40002);
    CHECK(net_send(&net, 40001, MB, sizeof MB));
    run(2500);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40002|AT|AT+CIPSEND=1,40001,12|P12|AT+CIPSTOP=1,40002|AT");
    CHECK(st().cmd_errors == 1 && st().restarts == 0 && st().dropped == 0);

    up();                                              /* kind unknown: =1, then =2 twice */
    rule("AT+CIPSTOP=*", ERR, 0, 0, 0);
    sock(40001, "\x00\x01", 2);
    run(6000);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40001|AT|AT+CIPSTOP=2,40001|AT|AT+CIPSTOP=2,40001|AT");
    CHECK(st().cmd_errors == 1 && st().dropped == 1 && st().restarts == 0);

    up();                                              /* the peer closes as we do: not an error */
    mb_client(40001);
    rule("AT+CIPSTOP=*", ERR "\r\n+CIPEVENT:CLIENT,CLOSED,192.0.2.19,40001\r\n", 0, 1, 0);   /* ERROR, CLOSED */
    net_close(&net, 40001);
    run(3000);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40001|AT");
    CHECK(st().cmd_errors == 0);
    mb_client(40002);
    rule("AT+CIPSTOP=*", "\r\n+CIPEVENT:CLIENT,CLOSED,192.0.2.19,40002\r\n" ERR, 0, 1, 0);   /* CLOSED, ERROR */
    net_close(&net, 40002);
    run(3000);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40001|AT|AT+CIPSTOP=1,40002|AT");
    CHECK(st().cmd_errors == 0);
    conn(40003); sock(40003, "\x01\x02\x03\x04", 4);   /* two to close; the second's peer goes first */
    conn(40004); sock(40004, "\x01\x02\x03\x04", 4);
    run(2);
    gone(40004);
    run(3000);
    EXPECT(cmds(4), "AT+CIPSTOP=1,40003|AT|AT+CIPSTOP=2,40003|AT");
    CHECK(st().cmd_errors == 0 && st().dropped == 2);

    up();                                              /* no answer: probed 2 s on and sent once more; again none: off (fix 2.6) */
    rule("AT+CIPSTOP=*", SILENT, 0, 0, 0);
    conn(40003); sock(40003, "\x01\x02\x03\x04", 4);
    run(1);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40003");
    run(2001);
    EXPECT(cmds(0), "AT+CIPSTOP=1,40003|AT|AT+CIPSTOP=1,40003");
    run(1999);
    CHECK(evcount("power 0") == 0);
    run(1);
    CHECK(evtime("power 0", 1) == (long)F.cmd_t[2] + 2000 && F.ncmd == 3);
    CHECK(st().restarts == 1 && st().cmd_errors == 2);

    up();                                              /* 9 to close at once: none lost, each counted once */
    for (uint16_t p = 40001; p <= 40009; p++) { conn(p); sock(p, "\x01\x02\x03\x04", 4); }
    run(12000);
    for (uint16_t p = 40001; p <= 40009; p++) {
        char line[32];
        snprintf(line, sizeof line, "AT+CIPSTOP=1,%u", p);
        CHECK(exact(line) == 1);
        snprintf(line, sizeof line, "AT+CIPSTOP=2,%u", p);
        CHECK(exact(line) == 1);
    }
    CHECK(count("AT+CIPSTOP") == 18 && st().dropped == 9 && st().clients == 0 && F.overlap == 0);
}

/* ---- fix 2.5, 3.1, 3.3: after a server-level command that can stall the module, the next command
 * (not a probe) waits until 1 s after its answer as well as for the probe's OK; a client's close
 * waits only for the probe ---- */
static void t_quiet(void)
{
    /* A client's stop: the module says CLOSED some milliseconds after its OK, and a command sent
     * just then is lost (NOTES, 2026-12-09: the second of two stops, then a module restart). So
     * the next command waits for that CLOSED, 300 ms at most. */
    up();
    mb_client(40001);
    http_client(40002);
    net_close(&net, 40002);
    CHECK(net_send(&net, 40001, MB, sizeof MB));
    run(3);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002|AT");
    run(200);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002|AT");          /* waiting for its CLOSED */
    gone(40002);
    run(3);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002|AT|AT+CIPSEND=1,40001,12|P12");
    CHECK(st().cmd_errors == 0 && F.overlap == 0);

    up();                                              /* no CLOSED: 300 ms from the stop's answer */
    mb_client(40001);
    http_client(40002);
    net_close(&net, 40002);
    CHECK(net_send(&net, 40001, MB, sizeof MB));
    run(400);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002|AT|AT+CIPSEND=1,40001,12|P12");
    CHECK(F.cmd_t[2] - F.cmd_t[0] == 1 + 300 && F.overlap == 0);

    up();                                              /* a stop the module never answers: probed 2 s on, sent again; no restart */
    http_client(40002);
    rule("AT+CIPSTOP=*", SILENT, 0, 1, 0);
    net_close(&net, 40002);
    run(2400);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002|AT|AT+CIPSTOP=2,40002|AT");
    CHECK(F.cmd_t[1] - F.cmd_t[0] == 2000 && st().restarts == 0 && st().cmd_errors == 1 && evcount("power 0") == 0);

    up();                                              /* the probe unanswered too: the module restarts */
    http_client(40002);
    rule("AT+CIPSTOP=*", SILENT, 0, 0, 0);
    rule("AT", SILENT, 0, 0, 0);
    net_close(&net, 40002);
    run(2000 + 5000 + 10);
    CHECK(st().restarts == 1 && evcount("power 0") == 1);

    up();                                              /* an HTTP close, then a queued Modbus reply */
    mb_client(40001);
    http_client(40002);
    rule("AT+CIPSTOP=2,*", OK "\r\n+CIPEVENT:CLIENT,CLOSED,192.0.2.19,40002\r\n", 0, 1, 0);   /* CLOSED right after the OK */
    rule_late("AT", OK, 1, 50);                        /* the close's probe: OK 50 ms on */
    net_close(&net, 40002);
    CHECK(net_send(&net, 40001, MB, sizeof MB));
    run(1);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002");
    run(1);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002|AT");
    uint32_t t = F.cmd_t[1] + 50;                      /* the probe's OK comes then */
    run(60);
    EXPECT(cmds(0), "AT+CIPSTOP=2,40002|AT|AT+CIPSEND=1,40001,12|P12");
    CHECK(F.cmd_t[2] == t && F.cmd_t[2] - F.cmd_t[0] < 100 && st().cmd_errors == 0 && F.overlap == 0);

    reset(115200);                                     /* a server's stop: probe OK at +50, then 1 s from its OK */
    rule("AT+CIPSTART=2*", ERR, 0, 1, 0);
    start("TESTNET", 115200);
    for (int k = 0; k < 10000 && !count("AT+CIPSTOP=2"); k++) run(1);
    rule_late("AT", OK, 1, 50);
    until_up(5000);
    int i = find("AT+CIPSTOP=2");
    EXPECT(cmds(i), "AT+CIPSTOP=2|AT|AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(F.cmd_t[i + 2] == F.cmd_t[i] + 1 + 1000 && quiet_ok());

    reset(460800);                                     /* AT+UART answered ERROR: WEVENT 1 s after it */
    F.keeps_speed = true;
    rule("AT+UART=*", ERR, 0, 1, 0);
    start("TESTNET", 115200);
    until_up(15000);
    i = find("AT+UART=115200,8,1,NONE,NONE");
    EXPECT(cmds(i), "AT+UART=115200,8,1,NONE,NONE|" START_CMDS);
    CHECK(F.cmd_t[i + 2] == F.cmd_t[i] + 1 + 1000 && quiet_ok());
    CHECK(st().restarts == 0 && st().cmd_errors == 1 && evcount("power 0") == 0);
}

/* ---- fix 3.2: stops don't starve sends: a queued piece goes after at most one stop ---- */
static void t_fair(void)
{
    up();                                              /* four to close, two replies queued: they alternate */
    mb_client(40001);
    CHECK(net_send(&net, 40001, MB, sizeof MB) && net_send(&net, 40001, MB, sizeof MB));
    for (uint16_t p = 40003; p <= 40006; p++) { conn(p); sock(p, "\x01\x02\x03\x04", 4); }
    run(50 + 8 * 300);                                 /* 300 ms after each stop: no CLOSED comes here */
    EXPECT(cmds(0), "AT+CIPSTOP=1,40003|AT|AT+CIPSEND=1,40001,12|P12|AT+CIPSTOP=2,40003|AT|"
                    "AT+CIPSEND=1,40001,12|P12|AT+CIPSTOP=1,40004|AT|AT+CIPSTOP=2,40004|AT|"
                    "AT+CIPSTOP=1,40005|AT|AT+CIPSTOP=2,40005|AT|AT+CIPSTOP=1,40006|AT|AT+CIPSTOP=2,40006|AT");
    CHECK(st().dropped == 4 && st().cmd_errors == 0 && F.overlap == 0);

    up();                                              /* a garbage client every 800 ms, a reply queued */
    mb_client(40001);
    int q = -1;
    uint32_t tq = 0;
    for (int k = 0; k < 25; k++) {
        uint16_t p = (uint16_t)(40010 + k);
        conn(p); sock(p, "\x01\x02\x03\x04", 4);
        if (k == 3) { CHECK(net_send(&net, 40001, MB, sizeof MB)); q = F.ncmd; tq = now - T0; }
        run(800);
    }
    int i = find("AT+CIPSEND=1,40001,12"), n = 0;
    for (int k = q; k < i; k++) n += !strncmp(F.cmd[k], "AT+CIPSTOP", 10);
    CHECK(i >= q && n <= 1 && F.cmd_t[i] - tq < 10 && exact("P12") == 1);
    CHECK(count("AT+CIPSTOP") == 50 && st().dropped == 25 && st().clients == 1);   /* each on both servers */
}

/* ---- 11: station down: clients closed, poll WJAPS, servers reopened on UP ---- */
static void t_station_down(void)
{
    up();
    mb_client(40001);
    http_client(40002);
    rule("AT+WJAPS", "\r\n+WJAPS:STATION_DOWN\r\n" OK, 0, 2, 0);
    outs("\r\n+WEVENT:STATION_DOWN\r\n");
    run(1);
    char a[40], b[40];
    snprintf(a, sizeof a, "closed %d 40001", NET_KIND_MODBUS);
    snprintf(b, sizeof b, "closed %d 40002", NET_KIND_HTTP);
    CHECK(evcount(a) == 1 && evcount(b) == 1);
    net_status_t s = st();
    CHECK(s.state == NET_JOINING && s.clients == 0 && s.ip == 0 && s.restarts == 0);
    CHECK(!net_send(&net, 40001, MB, sizeof MB));
    conn(40005); run(1);                               /* no servers now: client events ignored */
    CHECK(st().clients == 0);
    uint32_t d = now - T0 - 1;
    until_up(10000);
    EXPECT(cmds(0), "AT+WJAPS|AT+WJAPS|AT+WJAPS|AT+WJAPIP?|AT+WJAP?|AT+CIPSTART=1,tcp_server,502|AT|AT+CIPSTATUS=1|"
                    "AT+CIPSTART=2,tcp_server,80|AT|AT+CIPSTATUS=2");
    CHECK(F.cmd_t[0] == d + 2000 && F.cmd_t[2] == d + 6000 && st().ip == ip("192.0.2.128"));
}

/* ---- 12: no WiFi settings: nothing joined, nothing more sent ---- */
static void t_no_ssid(void)
{
    reset(115200);
    start("", 115200);
    run(300000);
    EXPECT(cmds(0), "AT|AT+WEVENT=ON|AT+CIPEVENT=ON|AT+CIPRECVCFG=1|AT+CIPAUTOCONN=0|AT|AT+CIPSTOP=0|AT|"
                    "AT+MQTTAUTOSTART=0");
    net_status_t s = st();
    CHECK(s.state == NET_JOINING && s.no_ssid && s.restarts == 0 && s.cmd_errors == 0);
}

/* ---- ruling 4: the parser waiting for DATA bytes that never come ---- */
static void t_parser_guard(void)
{
    up();
    outs("\r\n+CIPEVENT:SOCKET,0,40001,500,abc");
    run(1);
    CHECK(net.rx.want > 0 && net_rx_in_data(&net));
    run(999);
    CHECK(net.rx.want > 0 && st().cmd_errors == 0);
    run(1);
    CHECK(net.rx.want == 0 && !net_rx_in_data(&net) && st().cmd_errors == 1);
    conn(40001); run(2);
    CHECK(st().clients == 1 && evcount("data") == 0);
}

/* ---- settings: a change restarts the module (not a fault); the same settings do nothing ---- */
static void t_configure(void)
{
    up();
    net_configure(&net, "TESTNET", "TESTKEY", 502, 80, 115200);
    run(10);
    CHECK(evcount("power") == 0);
    mb_client(40001);
    net_configure(&net, "TESTNET", "TESTKEY", 1502, 80, 115200);
    run(1);
    CHECK(evtime("power 0", 1) >= 0 && evcount("closed 1 40001") == 1 && st().state == NET_RESTART);
    run(1000);
    CHECK(evtime("power 1", 1) - evtime("power 0", 1) == 1000);
    until_up(10000);
    CHECK(find("AT+CIPSTART=1,tcp_server,1502") >= 0 && st().restarts == 0);

    /* a new module_baud gets its own AT+UART, even after one this boot */
    reset(460800);
    start("TESTNET", 115200);
    until_up(20000);
    CHECK(count("AT+UART=115200,8,1,NONE,NONE") == 1 && F.uart == 115200);
    net_configure(&net, "TESTNET", "TESTKEY", 502, 80, 460800);
    run(1);
    CHECK(st().state == NET_RESTART);
    until_up(25000);
    CHECK(count("AT+UART=460800,8,1,NONE,NONE") == 1 && F.uart == 460800 && st().restarts == 0);
}

/* ---- 25. the broker socket (id 3): a tcp_client, its own record kind in the queue ---- */
#define BSTART "AT+CIPSTART=3,tcp_client,broker.example,1883"
static void b_link(const char *what)                /* the module: "+CIPEVENT:3,SERVER,<what>" */
{
    char h[64];
    snprintf(h, sizeof h, "\r\n+CIPEVENT:3,SERVER,%s\r\n", what);
    outs(h);
}
static void b_sock(const void *d, size_t n)         /* the module: broker data (client form) */
{
    char h[48];
    int k = snprintf(h, sizeof h, "\r\n+CIPEVENT:SOCKET,3,%zu,", n);
    out(h, (size_t)k); out(d, n); outs("\r\n");
}
static void b_open(void)                            /* UP, then the broker socket OPEN; records cleared */
{
    up();
    CHECK(net_broker_open(&net, "broker.example", 1883));
    run(1200);
    CHECK(find(BSTART) >= 0);
    b_link("CONNECTED");
    run(1200);
    CHECK(net_broker_state(&net) == NET_BROKER_OPEN && evcount("broker open") == 1);
    clear();
}

static void t_broker_open(void)
{
    up();
    CHECK(net_broker_state(&net) == NET_BROKER_IDLE);
    CHECK(!net_broker_open(&net, "", 1883) && !net_broker_open(&net, "broker.example", 0));
    char longest[65]; memset(longest, 'a', 64); longest[64] = 0;
    CHECK(!net_broker_open(&net, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1883));   /* 65 */
    CHECK(net_broker_open(&net, longest, 1883));
    net_broker_close(&net);                         /* WANTED: back to idle, nothing sent */
    CHECK(net_broker_state(&net) == NET_BROKER_IDLE);
    run(10);
    CHECK(count("AT+CIPSTART=3") == 0 && count("AT+CIPAUTOCONN=3") == 0);
    CHECK(net_broker_open(&net, "broker.example", 1883));
    CHECK(!net_broker_open(&net, "broker.example", 1883));       /* not idle */
    run(2);
    EXPECT(cmds(0), "AT+CIPAUTOCONN=3,0|AT");                  /* each stalls: a probe, then 1 s quiet */
    run(1200);
    EXPECT(cmds(0), "AT+CIPAUTOCONN=3,0|AT|" BSTART "|AT");
    CHECK(net_broker_state(&net) == NET_BROKER_OPENING && net_broker_send(&net, (const uint8_t *)"x", 1) == 0);
    b_link("CONNECTED");
    run(2);
    CHECK(net_broker_state(&net) == NET_BROKER_OPEN && evcount("broker open") == 1 && evcount("broker closed") == 0);
    CHECK(quiet_ok() && st().cmd_errors == 0 && st().restarts == 0);
    /* the connect event may come before the OK */
    up();
    rule("AT+CIPSTART=3,*", "\r\n+CIPEVENT:3,SERVER,CONNECTED\r\n" OK, 0, 1, 0);
    CHECK(net_broker_open(&net, "broker.example", 1883));
    run(1300);
    CHECK(net_broker_state(&net) == NET_BROKER_OPEN && evcount("broker open") == 1);
    /* AUTOCONN once per module start: not again after a close */
    net_broker_close(&net);
    run(1300);
    CHECK(net_broker_state(&net) == NET_BROKER_IDLE && net_broker_open(&net, "broker.example", 1883));
    run(1300);
    CHECK(count("AT+CIPAUTOCONN=3") == 1 && count("AT+CIPSTART=3") == 2);
}

static void t_broker_send(void)
{
    b_open();
    for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 7 + 1);
    CHECK(net_broker_send(&net, big, 100) == 100);
    run(5);
    EXPECT(cmds(0), "AT+CIPSEND=3,100|P100");
    CHECK(F.sentn == 100 && !memcmp(F.sent, big, 100));
    /* sends before the queue moves grow one record: one AT+CIPSEND */
    clear();
    CHECK(net_broker_send(&net, big, 10) == 10 && net_broker_send(&net, big + 10, 20) == 20);
    run(5);
    EXPECT(cmds(0), "AT+CIPSEND=3,30|P30");
    CHECK(F.sentn == 30 && !memcmp(F.sent, big, 30));
    /* a big one in NET_PIECE pieces, in order */
    clear();
    CHECK(net_broker_send(&net, big, 2500) == 2500);
    run(20);
    EXPECT(cmds(0), "AT+CIPSEND=3,1024|P1024|AT+CIPSEND=3,1024|P1024|AT+CIPSEND=3,452|P452");
    CHECK(F.sentn == 2500 && !memcmp(F.sent, big, 2500) && st().send_errors == 0);
    /* nothing taken unless OPEN */
    net_broker_close(&net);
    CHECK(net_broker_send(&net, big, 10) == 0);
}

/* what was sent (a CONNECT holds the MQTT password) is not left in the queue or the piece */
static bool holds(const uint8_t *b, size_t n, const char *mark)
{
    size_t k = strlen(mark);
    for (size_t i = 0; i + k <= n; i++) if (!memcmp(b + i, mark, k)) return true;
    return false;
}

static void t_broker_wipe(void)
{
    b_open();
    static uint8_t buf[2500];
    for (size_t i = 0; i < sizeof buf; i++) buf[i] = "SECRETMARKER-0123"[i % 17];
    CHECK(net_broker_send(&net, buf, sizeof buf) == sizeof buf);
    CHECK(holds(net.q, sizeof net.q, "SECRETMARKER-0123"));            /* it is in the queue now */
    run(1);
    CHECK(holds(net.piece, sizeof net.piece, "SECRETMARKER-0123"));    /* ... and in a piece in flight */
    run(60);
    CHECK(net.qn == 0 && net.piece_n == 0 && count("AT+CIPSEND=3,") == 3);
    CHECK(!holds(net.q, sizeof net.q, "SECRETMARKER") && !holds(net.piece, sizeof net.piece, "SECRETMARKER"));
    /* queued, then dropped with the socket */
    CHECK(net_broker_send(&net, buf, 100) == 100);
    net_broker_close(&net);
    run(5);
    CHECK(!holds(net.q, sizeof net.q, "SECRETMARKER") && !holds(net.piece, sizeof net.piece, "SECRETMARKER"));
}

static void t_broker_room(void)
{
    b_open();
    F.room = 0;                                     /* the UART takes nothing: the queue fills */
    size_t took = net_broker_send(&net, big, sizeof big);
    CHECK(took == NET_TXBUF - NET_BROKER_KEEP - 4);          /* one record header */
    CHECK(net_broker_send(&net, big, 1) == 0 && net_room(&net) >= NET_BROKER_KEEP - 4);
    /* Modbus replies (and a page) still fit, and go before the broker's bytes */
    mb_client(40001);
    static const uint8_t reply[] = {0, 1, 0, 0, 0, 5, 1, 3, 2, 0, 7};
    for (int i = 0; i < 4; i++) CHECK(net_send(&net, 40001, reply, sizeof reply));
    CHECK(net_send(&net, 40001, big, 2048));
    clear();
    F.room = 2048;
    run(30);
    int last_client = -1, first_broker = -1;                 /* every client piece before the broker's */
    for (int i = 0; i < F.ncmd; i++) {
        if (!strncmp(F.cmd[i], "AT+CIPSEND=1,40001,", 19)) last_client = i;
        if (first_broker < 0 && !strncmp(F.cmd[i], "AT+CIPSEND=3,", 13)) first_broker = i;
    }
    CHECK(find("AT+CIPSEND=1,40001,11") == 0 && last_client < first_broker);
    CHECK(count("AT+CIPSEND=1,40001,") == 6 && count("AT+CIPSEND=3,") == 3);
    CHECK(F.sentn == 4 * sizeof reply + 2048 + took && st().send_errors == 0);
}

static void t_broker_fair(void)
{
    b_open();
    mb_client(40002);
    CHECK(net_broker_send(&net, big, 2500) == 2500);
    clear();
    static const uint8_t reply[] = {0, 1, 0, 0, 0, 5, 1, 3, 2, 0, 7};
    run(1);                                          /* the first broker piece is on its way */
    CHECK(net_send(&net, 40002, reply, sizeof reply));
    run(30);
    EXPECT(cmds(0), "AT+CIPSEND=3,1024|P1024|AT+CIPSEND=1,40002,11|P11|AT+CIPSEND=3,1024|P1024|AT+CIPSEND=3,452|P452");
}

/* Modbus replies never wait behind the broker's commands (spec) */
static void t_broker_cmd_order(void)
{
    up();
    mb_client(40002);
    clear();
    static const uint8_t reply[] = {0, 1, 0, 0, 0, 5, 1, 3, 2, 0, 7};
    CHECK(net_broker_open(&net, "broker.example", 1883));
    CHECK(net_send(&net, 40002, reply, sizeof reply));        /* queued while the broker is WANTED */
    run(2500);
    const char *c = cmds(0);
    const char *s = strstr(c, "AT+CIPSEND=1,40002,11"), *a = strstr(c, "AT+CIPAUTOCONN=3,0"), *b = strstr(c, "AT+CIPSTART=3");
    CHECK(s && a && b && s < a && a < b);
}

static void t_broker_data(void)
{
    b_open();
    b_sock("\x20\x02\x00\x00", 4);
    run(2);
    CHECK(evcount("broker data 20020000") == 1 && evcount(" data ") == 1);   /* not a client's */
    net_broker_close(&net);
    b_sock("\x30\x00", 2);                           /* closing: dropped */
    run(1300);
    CHECK(evcount("broker data") == 1 && evcount("broker data 3000") == 0);
}

static void t_broker_close(void)
{
    b_open();
    CHECK(net_broker_send(&net, big, 40) == 40);
    net_broker_close(&net);
    CHECK(net_broker_state(&net) == NET_BROKER_CLOSING && !net_broker_open(&net, "broker.example", 1883));
    run(5);
    EXPECT(cmds(0), "AT+CIPSEND=3,40|P40|AT+CIPSTOP=3|AT");  /* its bytes, then the stop */
    CHECK(net_broker_state(&net) == NET_BROKER_IDLE && evcount("broker closed") == 0);
    b_link("DISCONNECTED");                          /* an event for our own close: ignored */
    run(2);
    CHECK(evcount("broker closed") == 0 && net_broker_open(&net, "broker.example", 1883));
    /* closed while CIPSTART is being answered: the stop follows the answer */
    up();
    rule_late("AT+CIPSTART=3,*", OK, 1, 3000);
    CHECK(net_broker_open(&net, "broker.example", 1883));
    run(1100);
    CHECK(net_broker_state(&net) == NET_BROKER_OPENING);
    net_broker_close(&net);
    run(3000);
    CHECK(count("AT+CIPSTOP=3") == 0);
    run(1500);
    CHECK(count("AT+CIPSTOP=3") == 1 && net_broker_state(&net) == NET_BROKER_IDLE && evcount("broker") == 0);
}

static void t_broker_fail(void)
{
    /* the broker ends it */
    b_open();
    b_link("DISCONNECTED");
    run(5);
    run(2000);
    CHECK(evcount("broker closed 0") == 1 && count("AT+CIPSTOP=3") == 0 && net_broker_state(&net) == NET_BROKER_IDLE);
    b_link("CLOSED");                                /* its own CLOSED after DISCONNECTED: ignored in IDLE */
    run(2000);
    CHECK(evcount("broker closed") == 1 && count("AT+CIPSTOP=3") == 0 && net_broker_state(&net) == NET_BROKER_IDLE);
    /* CIPSTART refused, again and again: CONNECT each time, never a module restart */
    up();
    rule("AT+CIPSTART=3,*", ERR, 0, 0, 0);
    for (int i = 0; i < 5; i++) {
        CHECK(net_broker_open(&net, "broker.example", 1883));
        for (int k = 0; k < 5000 && net_broker_state(&net) != NET_BROKER_IDLE; k++) run(1);
        CHECK(net_broker_state(&net) == NET_BROKER_IDLE);
    }
    CHECK(evcount("broker closed 1") == 5 && evcount("power 0") == 0 && st().restarts == 0 && quiet_ok());
    /* CIPSTART OK, no connection within BROKER_OPEN_MS (45 s) */
    up();
    CHECK(net_broker_open(&net, "broker.example", 1883));
    run(1200);                                       /* CIPSTART answered OK */
    run(44000);
    CHECK(evcount("broker closed") == 0);
    run(2000);
    CHECK(evcount("broker closed 1") == 1);
    /* closed then failed while connecting: CONNECT */
    up();
    CHECK(net_broker_open(&net, "broker.example", 1883));
    run(1200);
    b_link("CLOSED");
    run(2000);
    CHECK(evcount("broker closed 1") == 1 && count("AT+CIPSTOP=3") == 0 && net_broker_state(&net) == NET_BROKER_IDLE);
}

static void t_broker_lost(void)
{
    /* WiFi drops: CLOSED; the stop goes once WiFi is back */
    b_open();
    outs("\r\n+WEVENT:STATION_DOWN\r\n");
    run(2);
    CHECK(evcount("broker closed 0") == 1 && net_broker_state(&net) == NET_BROKER_CLOSING);
    CHECK(!net_broker_open(&net, "broker.example", 1883));
    outs("\r\n+WEVENT:STATION_UP\r\n");
    until_up(20000);
    run(1300);
    CHECK(count("AT+CIPSTOP=3") == 1 && net_broker_state(&net) == NET_BROKER_IDLE);
    /* the module restarts (here: net_start): CLOSED, idle at once, AUTOCONN again */
    b_open();
    CHECK(net_broker_send(&net, big, 40) == 40);     /* dropped with the module */
    net_start(&net, now);
    CHECK(evcount("broker closed 0") == 1 && net_broker_state(&net) == NET_BROKER_IDLE);
    until_up(20000);
    CHECK(net_broker_open(&net, "broker.example", 1883));
    run(1300);
    CHECK(count("AT+CIPAUTOCONN=3,0") == 1 && count("AT+CIPSEND=3") == 0);
    /* a broker piece answered ERROR: CLOSED at once (no retry), a send error, no module restart */
    b_open();
    rule("AT+CIPSEND=3,*", ERR, 0, 1, 0);
    CHECK(net_broker_send(&net, big, 50) == 50);
    run(1300);
    CHECK(count("AT+CIPSEND=3,50") == 1 && evcount("broker closed 0") == 1 && st().send_errors == 1);
    CHECK(count("AT+CIPSTOP=3") == 1 && st().restarts == 0);
}

static void t_idle(void)                    /* net_idle: no command and no send in flight */
{
    up();
    CHECK(net_idle(&net));
    http_client(40002);
    CHECK(net_send(&net, 40002, big, 100));
    net_poll(&net, now);                    /* the send starts: AT+CIPSEND is in flight */
    CHECK(!net_idle(&net));
    run(20);
    CHECK(net_idle(&net));
}

int main(void)
{
    t_start();
    t_probe_speed();
    t_uart_once();
    t_timeouts();
    t_backoff();
    t_settle();
    t_setup_variants();
    t_join();
    t_servers_kept();
    t_servers_dead();
    t_up_check();
    t_up_defer();
    t_stops_unknown();
    t_servers();
    t_up();
    t_clients();
    t_early_drop();
    t_full();
    t_send();
    t_idle();
    t_send_errors();
    t_send_settle();
    t_finish();
    t_payload_write();
    t_failures();
    t_stops();
    t_quiet();
    t_fair();
    t_station_down();
    t_no_ssid();
    t_parser_guard();
    t_configure();
    t_broker_open();
    t_broker_send();
    t_broker_room();
    t_broker_fair();
    t_broker_cmd_order();
    t_broker_data();
    t_broker_close();
    t_broker_fail();
    t_broker_wipe();
    t_broker_lost();
    puts("net: ok");
    return 0;
}
