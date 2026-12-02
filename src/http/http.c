/*
 * http.c — Minimal HTTP/1.0-style control server (lwIP raw API), built into
 * both the loader and the app (APP_IMAGE selects the endpoints).
 *
 *   GET  /status                      JSON, open
 *   GET  /nonce                       32 hex chars, open
 *   GET  /flash/<0|1>?off=N&len=N     raw external flash      (auth)
 *   POST /reboot                                              (auth)
 * loader only:
 *   POST /run                         image -> SRAM, jump     (auth)
 *   POST /install                     image -> app slot       (auth)
 *   POST /selfupdate                  replace the loader      (auth)
 * app only:
 *   GET  /                            web UI, open
 *   GET  /api/{state,config,login}    JSON, open
 *   GET  /api/library                 JSON, open: firmware kept, and progress
 *   POST /api/...                     see api.c               (auth)
 *   POST /install                     image -> library -> spare slot, restart (auth)
 *   POST /rollback                    "sha=<64 hex>": kept image -> spare slot, restart (auth)
 *   POST /loader                      reboot into the loader  (auth)
 *   POST /confirm                     keep the running image  (auth)
 *
 * Auth: X-Auth = hex HMAC-SHA256(key, "nonce\nMETHOD path\nbodysha256hex").
 * The nonce is single-use, and the MAC is checked before any body is accepted;
 * the body hash (X-Body-SHA256) is checked before it is acted on. The key never
 * crosses the wire. Replies on port 80 are not encrypted. The app serves the same
 * on 443 once that is turned on (tls.c), and keeps those connections open. In the app, some endpoints also
 * accept the key derived from the web password: see web_key_allowed().
 */
#include "http.h"
#include "net.h"
#include "eth_mac.h"
#include "extflash.h"
#include "sha256.h"
#include "system.h"
#include "fw_id.h"
#include "slots.h"
#ifndef NO_UPDATE_KEY
#include "secret_key.h"
#endif
#include "lwip/tcp.h"
#include "stm32h7xx_hal.h"
#ifdef RESTORE_NET
#include "restore.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef APP_IMAGE
#include "api.h"
#include "cli.h"
#include "fwlib.h"
#include "tls.h"
#include "acme.h"
#include "events.h"
#include "bufsizes.h"          /* RESP_MAX: the longest reply (N540: one /api/devices part, 40 values each at its longest; N580: /api/state), borrowed from s_replies */
#define MAX_CONN   8
#define OWN_MAX    640             /* each connection's own: short replies, headers before data */
#define REPLIES    3
#define BODY_MAX   4608            /* a certificate chain */
#ifndef CONN_MEM
#define CONN_MEM   __attribute__((section(".itcm_bss")))   /* ITCM: not zeroed, see http_init */
#endif
#else
#define MAX_CONN   4
#define RESP_MAX   1460
#define OWN_MAX    RESP_MAX
#define CONN_MEM
#endif
#define HDR_MAX    1024
#define IDLE_TICKS 20            /* tcp_poll ticks (x 1 s) before abort */

enum { ST_FREE, ST_HDR, ST_BODY, ST_WAIT, ST_SEND };   /* WAIT: for fwlib */
enum { ACT_NONE, ACT_RUN, ACT_REBOOT, ACT_SELFUPDATE,
       ACT_INSTALL, ACT_LOADER, ACT_CONFIRM, ACT_API, ACT_ROLLBACK
#ifdef RESTORE_NET
       , ACT_RESTORE, ACT_RESTORE_INTERNAL
#endif
};

typedef struct {
    struct tcp_pcb *pcb;
    uint8_t  state, action, idle;
    char     hdr[HDR_MAX + 1];
    uint32_t hdr_len, body_len, body_got;
    uint8_t  body_sha[32];
    sha256_t sha;
    char    *resp;               /* own, or borrowed until it is sent */
    uint32_t resp_cap, resp_len, resp_off;
    char     own[OWN_MAX];
    int      fl_dev;
    uint32_t fl_off, fl_left;
    const uint8_t *mem;          /* static data still to send */
    uint32_t mem_left;
#ifdef APP_IMAGE
    char     path[32], nonce[33];
    const uint8_t *key;
    char    *body;               /* from s_bodies, while a request has one */
    uint32_t held;               /* upload bytes not yet acknowledged to the sender */
    const char *why;             /* upload refused; the rest is read and dropped */
    tls_t   *tls;                /* on port 443: pcb is NULL */
    bool     keep;               /* another request may follow */
    int    (*gen)(uint32_t part, char *out, size_t max);   /* a reply made part by part */
    uint32_t gen_part;
    bool     chunked;            /* its parts go as HTTP/1.1 chunks; else it ends at the close */
#endif
} conn_t;

static CONN_MEM conn_t s_conn[MAX_CONN];
#ifdef APP_IMAGE
/* Only API posts, and on a build without an update key the unsigned first-password request, have a
 * body worth keeping (the rest are refused before it); they come one at a time. */
#define BODIES 2
static CONN_MEM char s_bodies[BODIES][BODY_MAX];
static conn_t *s_body_of[BODIES];

static char *body_get(conn_t *c)
{
    for (int i = 0; i < BODIES; i++)
        if (!s_body_of[i]) { s_body_of[i] = c; return s_bodies[i]; }
    return NULL;
}

static void body_put(conn_t *c)
{
    for (int i = 0; i < BODIES; i++) if (s_body_of[i] == c) s_body_of[i] = NULL;
    c->body = NULL;
}

/* Long replies are few and leave at once, mostly, so they share. */
static CONN_MEM char s_replies[REPLIES][RESP_MAX];
static conn_t *s_reply_of[REPLIES];
/* Request handlers write their reply here, to be copied into one of the above. */
static union { char js[RESP_MAX - REPLY_HEADER]; char msg[CLI_OUT]; } s_scratch;
#endif

static void resp_own(conn_t *c)
{
#ifdef APP_IMAGE
    for (int i = 0; i < REPLIES; i++) if (s_reply_of[i] == c) s_reply_of[i] = NULL;
#endif
    c->resp = c->own;
    c->resp_cap = OWN_MAX;
}

/* Room for n bytes, borrowing if need be. False only if none is free. */
static bool resp_room(conn_t *c, size_t n)
{
    if (n <= c->resp_cap) return true;
#ifdef APP_IMAGE
    for (int i = 0; i < REPLIES; i++)
        if (!s_reply_of[i]) { s_reply_of[i] = c; c->resp = s_replies[i]; c->resp_cap = RESP_MAX; return true; }
#endif
    return false;
}
static conn_t  *s_stage_owner;   /* connection currently filling the stage */
static char     s_nonce[33];
#ifdef APP_IMAGE
static conn_t  *s_fw;            /* connection waiting on fwlib */
static const char *s_why = "web";  /* why the next restart, for the event log */
#elif defined(RESTORE_NET)
#define UPLOAD      ((uint8_t *)RESTORE_NET_BUF)   /* the program itself is at STAGE_ADDR */
static uint32_t s_rs_cmd, s_rs_dev, s_rs_addr, s_rs_crc;
#else
#define UPLOAD      ((uint8_t *)STAGE_ADDR)
#endif
static uint8_t  s_action;
static uint32_t s_action_at;
#ifndef APP_IMAGE
static uint32_t s_stage_size;
#endif
extern uint32_t g_reset_cause;
#ifdef APP_IMAGE
extern uint32_t g_last_crumb;
#endif
extern bool     g_clock_hse;

#ifdef APP_IMAGE
#define MODE "app"
#define RUNNING_SLOT ((int)bkp_get(BKP_SLOT))
#else
#define MODE "loader"
#define RUNNING_SLOT SLOT_NONE
#endif

/* ---- helpers ------------------------------------------------------------- */
static void hexify(const uint8_t *in, size_t n, char *out)
{
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[2*i] = d[in[i] >> 4]; out[2*i+1] = d[in[i] & 15]; }
    out[2*n] = 0;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool unhex32(const char *s, uint8_t out[32])
{
    for (int i = 0; i < 32; i++) {
        int a = hexval(s[2*i]);
        int b = a < 0 ? -1 : hexval(s[2*i+1]);
        if (b < 0) return false;
        out[i] = (uint8_t)(a << 4 | b);
    }
    return true;
}

/* Value of header `name`, or NULL. Headers are NUL-terminated in c->hdr. */
static const char *header(const conn_t *c, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = strstr(c->hdr, "\r\n"); p; p = strstr(p, "\r\n")) {
        p += 2;
        size_t i = 0;
        while (i < n && p[i] && (p[i] | 32) == (name[i] | 32)) i++;
        if (i == n && p[n] == ':') {
            p += n + 1;
            while (*p == ' ') p++;
            return p;
        }
    }
    return NULL;
}

static bool new_nonce(void)
{
    uint8_t r[16];
    if (!rng_fill(r, sizeof r)) { s_nonce[0] = 0; return false; }
    hexify(r, sizeof r, s_nonce);
    return true;
}

#ifdef APP_IMAGE
/* Slows online guessing of the web password. */
static uint32_t s_fails, s_fail_at;

static bool web_key_allowed(const char *path)
{
    return !strncmp(path, "/api/", 5) || !strcmp(path, "/reboot") ||
           !strcmp(path, "/install") || !strcmp(path, "/rollback") || !strcmp(path, "/confirm");
}
#endif

#if defined(NO_UPDATE_KEY) && defined(APP_IMAGE)
#ifndef FIRST_PW_WINDOW_S
#define FIRST_PW_WINDOW_S 600
#endif
static bool s_first_pw_over;
uint32_t http_first_pw_left(void)
{
    uint32_t s = HAL_GetTick() / 1000;
    if (s >= FIRST_PW_WINDOW_S || api_web_key()) s_first_pw_over = true;     /* once over, over: the tick wraps */
    return s_first_pw_over ? 0 : FIRST_PW_WINDOW_S - s;
}
#endif

static bool authorised(conn_t *c, const char *method, const char *path)
{
    const char *mac_h = header(c, "X-Auth"), *sha_h = header(c, "X-Body-SHA256");
    uint8_t got[32], want[32];
    char msg[256], shahex[65];
    if (!s_nonce[0] || !mac_h || !sha_h) return false;
    if (!unhex32(mac_h, got) || !unhex32(sha_h, c->body_sha)) return false;
    hexify(c->body_sha, 32, shahex);
    int n = snprintf(msg, sizeof msg, "%s\n%s %s\n%s", s_nonce, method, path, shahex);
    if (n <= 0 || n >= (int)sizeof msg) return false;
#ifdef NO_UPDATE_KEY        /* a public build: no update key exists, only the web password's key can authorise */
    const uint8_t *key = NULL;
    bool ok = false;
    (void)want; (void)key;
#else
    const uint8_t *key = SECRET_KEY;
    hmac_sha256(key, msg, (size_t)n, NULL, 0, want);
    bool ok = ct_equal(got, want, 32);
#endif
#ifdef APP_IMAGE
    if (HAL_GetTick() - s_fail_at > 5000) s_fails = 0;
    if (!ok && s_fails < 8 && web_key_allowed(path) && (key = api_web_key())) {
        hmac_sha256(key, msg, (size_t)n, NULL, 0, want);
        ok = ct_equal(got, want, 32);
    }
    if (!ok) {
        static uint32_t bad, told_at;           /* the log gets a count, at most once a minute */
        s_fails++; s_fail_at = HAL_GetTick();
        if (++bad && (!told_at || HAL_GetTick() - told_at > 60000)) { events_add(EV_AUTH_FAIL, 0, bad, NULL); bad = 0; told_at = HAL_GetTick() | 1; }
    }
    c->key = key;
    strcpy(c->nonce, s_nonce);
#endif
    if (!ok) return false;
    s_nonce[0] = 0;              /* single use */
    return true;
}

/* ---- connection lifecycle ------------------------------------------------ */
/* Plain connections close after each reply; those on 443 stay, as opening one is slow. */
static const char *conn_hdr(const conn_t *c)
{
#ifdef APP_IMAGE
    if (c->keep) return "keep-alive";
#else
    (void)c;
#endif
    return "close";
}

static uint32_t out_room(conn_t *c)
{
#ifdef APP_IMAGE
    if (c->tls) return tls_room(c->tls);
#endif
    return tcp_sndbuf(c->pcb);
}

static bool out_put(conn_t *c, const void *d, uint32_t n, uint8_t flags)
{
#ifdef APP_IMAGE
    if (c->tls) { tls_write(c->tls, d, n); return true; }
#endif
    return tcp_write(c->pcb, d, (u16_t)n, flags) == ERR_OK;
}

static void out_go(conn_t *c)
{
#ifdef APP_IMAGE
    if (c->tls) return;
#endif
    tcp_output(c->pcb);
}

static void conn_free(conn_t *c)
{
    if (s_stage_owner == c) s_stage_owner = NULL;
    resp_own(c);
#ifdef APP_IMAGE
    body_put(c);
    if (s_fw == c) {                         /* cut off mid-upload; a complete one carries on */
        s_fw = NULL;
        if (c->state == ST_BODY) fwlib_cancel();
    }
#endif
    c->state = ST_FREE;
    c->pcb = NULL;
#ifdef APP_IMAGE
    c->tls = NULL;
    c->gen = NULL;
#endif
}

/* Returns ERR_ABRT if the pcb had to be aborted; callbacks must propagate it. */
static err_t conn_close(conn_t *c)
{
    struct tcp_pcb *pcb = c->pcb;
    uint8_t act = c->action;
#ifdef APP_IMAGE
    if (c->tls) {
        tls_t *t = c->tls;
        if (c->keep && act == ACT_NONE) {        /* ready for the next one */
            c->state = ST_HDR;
            c->hdr_len = c->body_len = c->body_got = 0;
            c->resp_len = c->resp_off = c->fl_left = c->mem_left = 0;
            c->gen = NULL;
            resp_own(c);
            c->why = NULL;
            c->keep = false;
            body_put(c);
            return ERR_OK;
        }
        conn_free(c);
        if (act != ACT_NONE) { s_action = act; s_action_at = HAL_GetTick() + 300; }
        tls_close(t);
        return ERR_OK;
    }
#endif
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_sent(pcb, NULL);
    tcp_err(pcb, NULL);
    tcp_poll(pcb, NULL, 0);
    conn_free(c);
    if (act != ACT_NONE) { s_action = act; s_action_at = HAL_GetTick() + 300; }
    if (tcp_close(pcb) != ERR_OK) { tcp_abort(pcb); return ERR_ABRT; }
    return ERR_OK;
}

#ifdef APP_IMAGE
#define GEN_HEAD 8               /* room before a part for its chunk-size line */
_Static_assert(GEN_HEAD + 2 == PART_HEADER, "bufsizes.h: a part's framing, which the host tests count");
/* The next part into resp, as a chunk; the last chunk once there are no more. A part
 * that does not fit ends the reply unfinished (no last chunk): the client sees it failed. */
static void refill(conn_t *c)
{
    for (;;) {
        int n = c->gen(c->gen_part, c->resp + GEN_HEAD, c->resp_cap - GEN_HEAD - 2);
        c->resp_off = c->resp_len = 0;
        if (n < 0) {
            c->gen = NULL;
            if (n == -1 && c->chunked) { memcpy(c->resp, "0\r\n\r\n", 5); c->resp_len = 5; }
            if (n != -1) c->keep = false;
            return;
        }
        c->gen_part++;
        if (!n) continue;
        c->resp_off = GEN_HEAD;
        c->resp_len = GEN_HEAD + (uint32_t)n;
        if (!c->chunked) return;
        char h[GEN_HEAD + 1];
        int hl = snprintf(h, sizeof h, "%x\r\n", (unsigned)n);
        c->resp_off -= (uint32_t)hl;
        memcpy(c->resp + c->resp_off, h, (size_t)hl);
        memcpy(c->resp + c->resp_len, "\r\n", 2);
        c->resp_len += 2;
        return;
    }
}
#endif

static err_t pump(conn_t *c)
{
#ifdef APP_IMAGE
    bool made = false;                       /* one part a call: the next when this one is acknowledged */
#endif
    for (;;) {
        while (c->resp_off < c->resp_len) {
            uint32_t n = c->resp_len - c->resp_off, room = out_room(c);
            if (n > room) n = room;
            if (!n || !out_put(c, c->resp + c->resp_off, n, TCP_WRITE_FLAG_COPY)) goto out;
            c->resp_off += n;
        }
#ifdef APP_IMAGE
        if (c->gen && !made) { refill(c); made = true; continue; }   /* sent and copied: the buffer takes the next */
        if (c->gen) goto out;
#endif
        break;
    }
    if (c->resp != c->own) resp_own(c);      /* all with lwIP or TLS now */
    while (c->fl_left) {
        static uint8_t buf[TCP_MSS];
        uint32_t n = c->fl_left < sizeof buf ? c->fl_left : sizeof buf;
        if (out_room(c) < n || (c->pcb && tcp_sndqueuelen(c->pcb) >= TCP_SND_QUEUELEN - 4)) goto out;
        extflash_read(c->fl_dev, c->fl_off, buf, n);
#ifdef APP_IMAGE
        tls_mask(c->fl_dev, c->fl_off, buf, n);
        acme_mask(c->fl_dev, c->fl_off, buf, n);
#endif
        if (!out_put(c, buf, n, TCP_WRITE_FLAG_COPY)) goto out;
        c->fl_off += n;
        c->fl_left -= n;
    }
    while (c->mem_left) {
        uint32_t n = c->mem_left, room = out_room(c);
        if (n > TCP_MSS) n = TCP_MSS;
        if (n > room) n = room;
        if (!n || !out_put(c, c->mem, n, 0)) goto out;
        c->mem += n;
        c->mem_left -= n;
    }
    out_go(c);
    return conn_close(c);
out:
    out_go(c);
    return ERR_OK;
}

static err_t reply(conn_t *c, const char *status, const char *type, const char *body)
{
    if (s_stage_owner == c && c->action == ACT_NONE) s_stage_owner = NULL;
#ifdef APP_IMAGE
    if (c->body_got < c->body_len || c->action != ACT_NONE) c->keep = false;   /* the rest of a body nobody will read */
#endif
    c->state = ST_SEND;
    c->resp_off = 0;
    if (!resp_room(c, strlen(body) + 256)) {
        status = "503 Service Unavailable";
        type = "text/plain";
        body = "busy; try again\n";
    }
    c->resp_len = (uint32_t)snprintf(c->resp, c->resp_cap,
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
        "Cache-Control: no-store\r\nConnection: %s\r\n\r\n%s",
        status, type, (unsigned)strlen(body), conn_hdr(c), body);
    if (c->resp_len >= c->resp_cap) {        /* never send a truncated body */
        c->resp_len = (uint32_t)snprintf(c->resp, c->resp_cap,
            "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\nConnection: %s\r\n\r\n", conn_hdr(c));
    }
    return pump(c);
}

static err_t fail(conn_t *c, const char *status, const char *why)
{
    char b[96];
    snprintf(b, sizeof b, "%s\n", why);
    return reply(c, status, "text/plain", b);
}

/* ---- endpoints ----------------------------------------------------------- */
static err_t do_status(conn_t *c)
{
    char ip[16], b[1450];
    slot_info_t sl[SLOT_COUNT];
    for (int i = 0; i < SLOT_COUNT; i++) slots_get(i, &sl[i]);
    net_ip_str(ip);
    snprintf(b, sizeof b,
        "{\"mode\":\"" MODE "\",\"version\":\"%s\",\"link_addr\":\"0x%08lx\",\"host\":\"%s\","
        "\"mac\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"ip\":\"%s\",\"uptime_ms\":%lu,"
        "\"clock\":\"%s\",\"sysclk\":%lu,\"reset_cause\":\"0x%08lx\",\"phy_addr\":%lu,"
        "\"phy_id\":\"0x%08lx\",\"speed\":%d,\"full_duplex\":%s,"
        "\"rx\":%lu,\"tx\":%lu,\"rx_err\":%lu,\"tx_drop\":%lu,"
        "\"flash0\":\"0x%06lx\",\"flash1\":\"0x%06lx\",\"crashes\":%lu,\"boots\":%lu,"
        "\"reset_log\":[\"%lx\",\"%lx\",\"%lx\",\"%lx\",\"%lx\",\"%lx\"],\"running_slot\":%d,"
        "\"fault\":[\"%lx\",\"%lx\",\"%lx\",\"%lx\",\"%lx\"],\"crumb\":%lu,"
        "\"slots\":[{\"valid\":%s,\"seq\":%lu,\"version\":\"%s\",\"confirmed\":%s,\"tries\":%d},"
        "{\"valid\":%s,\"seq\":%lu,\"version\":\"%s\",\"confirmed\":%s,\"tries\":%d}]}\n",
        g_fw_id.version, g_fw_id.link_addr, g_hostname,
        g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5], ip,
        (unsigned long)HAL_GetTick(), g_clock_hse ? "HSE" : "HSI",
        (unsigned long)SystemCoreClock, (unsigned long)g_reset_cause,
        (unsigned long)g_eth.phy_addr, (unsigned long)g_eth.phy_id,
        g_eth.speed100 ? 100 : 10, g_eth.full_duplex ? "true" : "false",
        (unsigned long)g_eth.rx_frames, (unsigned long)g_eth.tx_frames,
        (unsigned long)g_eth.rx_errors, (unsigned long)g_eth.tx_drops,
        (unsigned long)extflash_id(0), (unsigned long)extflash_id(1),
        (unsigned long)bkp_get(BKP_CRASHES), (unsigned long)bkp_get(BKP_BOOTS),
        (unsigned long)bkp_get(BKP_RSTLOG), (unsigned long)bkp_get(BKP_RSTLOG + 1),
        (unsigned long)bkp_get(BKP_RSTLOG + 2), (unsigned long)bkp_get(BKP_RSTLOG + 3),
        (unsigned long)bkp_get(BKP_RSTLOG + 4), (unsigned long)bkp_get(BKP_RSTLOG + 5),
        RUNNING_SLOT,
        (unsigned long)bkp_get(BKP_FAULT), (unsigned long)bkp_get(BKP_FAULT + 1), (unsigned long)bkp_get(BKP_FAULT + 2),
        (unsigned long)bkp_get(BKP_FAULT + 3), (unsigned long)bkp_get(BKP_FAULT + 4),
#ifdef APP_IMAGE
        (unsigned long)g_last_crumb,
#else
        (unsigned long)bkp_get(BKP_CRUMB),
#endif
#define SLOT_ARGS(s) (s).valid ? "true" : "false", (s).valid ? (unsigned long)(s).hdr.seq : 0ul, \
        (s).valid ? (s).hdr.version : "", (s).confirmed ? "true" : "false", (s).tries_left
        SLOT_ARGS(sl[0]), SLOT_ARGS(sl[1]));
    return reply(c, "200 OK", "application/json", b);
}

static bool query_u32(const char *path, const char *key, uint32_t *out)
{
    const char *p = strstr(path, key);
    char *end;
    if (!p) return false;
    p += strlen(key);
    *out = strtoul(p, &end, 0);
    return end != p;
}

static err_t do_flash(conn_t *c, const char *path)
{
    uint32_t off, len;
    int dev = path[7] - '0';
    if (dev < 0 || dev >= EXTFLASH_COUNT || path[8] != '?' ||
        !query_u32(path, "off=", &off) || !query_u32(path, "len=", &len) ||
        off >= EXTFLASH_SIZE || len == 0 || len > EXTFLASH_SIZE - off)
        return fail(c, "400 Bad Request", "need /flash/<0|1>?off=&len=");
    c->state = ST_SEND;
    c->fl_dev = dev;
    c->fl_off = off;
    c->fl_left = len;
    c->resp_off = 0;
    c->resp_len = (uint32_t)snprintf(c->resp, c->resp_cap,
        "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
        "Content-Length: %lu\r\nConnection: %s\r\n\r\n", (unsigned long)len, conn_hdr(c));
    return pump(c);
}

#ifdef APP_IMAGE
/* A reply made part by part, as the connection has room: chunks for HTTP/1.1, else one
 * body that ends when the connection closes. */
static err_t do_parts(conn_t *c, bool http11, const char *type, int (*gen)(uint32_t, char *, size_t))
{
    if (!resp_room(c, RESP_MAX)) return fail(c, "503 Service Unavailable", "busy; try again");
    c->chunked = http11;
    if (!http11) c->keep = false;
    c->state = ST_SEND;
    c->resp_off = 0;
    c->resp_len = (uint32_t)snprintf(c->resp, c->resp_cap,
        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n%sCache-Control: no-store\r\nConnection: %s\r\n\r\n",
        type, http11 ? "Transfer-Encoding: chunked\r\n" : "", conn_hdr(c));
    c->gen = gen;
    c->gen_part = 0;
    return pump(c);
}

/* The page is asked for again on every visit (no-cache), so that a new firmware's page is
 * seen at once. A browser that already has this one says so, and is told to use it. */
static err_t do_page(conn_t *c)
{
    const char *tag = api_page_tag(), *has = header(c, "If-None-Match");
    size_t tl = strlen(tag);
    c->state = ST_SEND;
    c->resp_off = 0;
    if (has && !strncmp(has, tag, tl) && has[tl] == '\r') {
        c->resp_len = (uint32_t)snprintf(c->resp, c->resp_cap,
            "HTTP/1.1 304 Not Modified\r\nETag: %s\r\nCache-Control: no-cache\r\nConnection: %s\r\n\r\n", tag, conn_hdr(c));
        return pump(c);
    }
    c->mem = api_page(&c->mem_left);
    c->resp_len = (uint32_t)snprintf(c->resp, c->resp_cap,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Encoding: gzip\r\n"
        "Content-Length: %lu\r\nETag: %s\r\nCache-Control: no-cache\r\nX-Frame-Options: DENY\r\n"
        "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; "
        "script-src 'unsafe-inline'; connect-src 'self'; img-src data:; base-uri 'none'; form-action 'none'\r\n"
        "X-Content-Type-Options: nosniff\r\nConnection: %s\r\n\r\n", (unsigned long)c->mem_left, tag, conn_hdr(c));
    return pump(c);
}
#endif

#ifdef APP_IMAGE
static const char *fw_refused(void)
{
    return slots_is_confirmed(RUNNING_SLOT) ? NULL : "the running firmware is still on trial";
}
#endif

/* lwIP resets a connection that is closed with data unacknowledged. */
static void release(conn_t *c)
{
#ifdef APP_IMAGE
    if (c->held) tcp_recved(c->pcb, (u16_t)c->held);
    c->held = 0;
#else
    (void)c;
#endif
}

#ifdef APP_IMAGE
/* Asked for by the name on the certificate. Any other name or the address still gets
 * the page here, so a bad certificate cannot lock anyone out. */
static bool go_secure(conn_t *c)
{
    const char *name = tls_name(), *h = header(c, "Host");
    size_t n = name ? strlen(name) : 0;
    return !c->tls && n && h && !strncasecmp(h, name, n) && (h[n] == '\r' || h[n] == ':');
}

static err_t redirect(conn_t *c)
{
    c->state = ST_SEND;
    c->resp_off = 0;
    c->resp_len = (uint32_t)snprintf(c->resp, c->resp_cap,
        "HTTP/1.1 302 Found\r\nLocation: https://%s/\r\nContent-Length: 0\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", tls_name());
    return pump(c);
}
#endif

static err_t body_done(conn_t *c)
{
    uint8_t d[32];
    char ok[24] = "ok\n";
    const char *why;
    sha256_final(&c->sha, d);
    release(c);
    if (!ct_equal(d, c->body_sha, 32)) {
#ifdef APP_IMAGE
        if (c->action == ACT_INSTALL && !c->why) fwlib_cancel();
        if (s_fw == c) s_fw = NULL;
#endif
        c->action = ACT_NONE;
        return fail(c, "400 Bad Request", "body hash mismatch");
    }
#ifdef APP_IMAGE
    if (c->action == ACT_API) {
        char *msg = s_scratch.msg;
#ifdef NO_UPDATE_KEY
        /* The unsigned first-password request was let in when its headers came; a body that
         * took until after the window closed does not take effect. */
        if (!c->key && !http_first_pw_left()) {
            c->action = ACT_NONE;
            return fail(c, "401 Unauthorized", "the first-password window has closed");
        }
        api_req_t rq = { false, c->key, c->nonce, c->body, c->body_len };
#else
        api_req_t rq = { c->key == SECRET_KEY, c->key, c->nonce, c->body, c->body_len };
#endif
        c->action = ACT_NONE;
        c->body[c->body_len] = 0;
        const char *st = api_post(c->path, &rq, msg, sizeof s_scratch.msg);
        bool json = st[0] == '2' && strcmp(c->path, "/api/cli");
        return reply(c, st, json ? "application/json" : "text/plain", msg);
    }
#endif
#ifdef APP_IMAGE
    if (c->action == ACT_ROLLBACK) {
        uint8_t sha[32];
        c->body[c->body_len] = 0;
        why = strncmp(c->body, "sha=", 4) || c->body_len != 68 || !unhex32(c->body + 4, sha)
            ? "need sha=<64 hex>" : fw_refused();
        if (!why) why = fwlib_rollback(sha, RUNNING_SLOT, api_fw_need());
    } else {
        why = c->action == ACT_INSTALL ? c->why : NULL;
    }
    if (!why && (c->action == ACT_INSTALL || c->action == ACT_ROLLBACK)) {
        c->action = ACT_NONE;
        c->state = ST_WAIT;                  /* http_poll() replies */
        s_fw = c;
        return ERR_OK;
    }
    if (!why && c->action == ACT_CONFIRM) {
        why = slots_confirm(RUNNING_SLOT) ? NULL : "confirm failed";
        if (!why) { fwlib_mark_kept(RUNNING_SLOT); events_add(EV_FW_KEPT, 0, 0, g_fw_id.version); }
    }
#elif defined(RESTORE_NET)
    s_stage_size = c->body_len;
    if (c->action == ACT_RESTORE) {
        uint32_t diff = 0;
        uint32_t r = restore_cmd(&restore_hw_ops, s_rs_cmd, s_rs_dev, s_rs_addr, s_stage_size, s_rs_crc, UPLOAD, &diff);
        /* RC_INTERNAL checked out: written once this reply has gone (http_poll), which restarts */
        c->action = r == RS_OK && s_rs_cmd == RC_INTERNAL ? ACT_RESTORE_INTERNAL : ACT_NONE;
        s_stage_owner = c->action == ACT_NONE ? NULL : c;
        static char js[48];
        snprintf(js, sizeof js, "{\"result\":%lu,\"diff\":%lu}\n", (unsigned long)r, (unsigned long)diff);
        return reply(c, "200 OK", "application/json", js);
    }
    why = NULL;
#else
    s_stage_size = c->body_len;
    if (c->action == ACT_RUN) why = image_check_ram(UPLOAD, STAGE_ADDR, s_stage_size);
    else if (c->action == ACT_SELFUPDATE) why = image_check_loader((const uint8_t *)STAGE_ADDR, s_stage_size);
    else if (c->action == ACT_INSTALL) {
        int slot = SLOT_NONE;
        why = image_check_app(UPLOAD, s_stage_size);
        if (!why) why = slots_install(UPLOAD, s_stage_size, RUNNING_SLOT, &slot);
        if (!why) {
            bkp_set(BKP_CRASHES, 0);
            snprintf(ok, sizeof ok, "ok slot=%d\n", slot);
        }
    }
    else why = NULL;
#endif
    if (why) {
        c->action = ACT_NONE;
        return fail(c, "400 Bad Request", why);
    }
    if (c->action == ACT_INSTALL || c->action == ACT_CONFIRM) {
        c->action = ACT_NONE;        /* already done; nothing deferred */
        s_stage_owner = NULL;
    }
    return reply(c, "200 OK", "text/plain", ok);
}

static err_t on_request(conn_t *c)
{
    static char line[200];
    const char *eol = strstr(c->hdr, "\r\n");
    char *path, *end;
    if (!eol || eol - c->hdr >= (int)sizeof line) return fail(c, "400 Bad Request", "bad request line");
    memcpy(line, c->hdr, (size_t)(eol - c->hdr));
    line[eol - c->hdr] = 0;
    if (!(path = strchr(line, ' '))) return fail(c, "400 Bad Request", "bad request line");
    *path++ = 0;
    if ((end = strchr(path, ' '))) *end = 0;

    const char *cl = header(c, "Content-Length");
    c->body_len = cl ? strtoul(cl, NULL, 10) : 0;
#ifdef APP_IMAGE
    const char *ch = header(c, "Connection");
    c->keep = c->tls && end && !strncmp(end + 1, "HTTP/1.1", 8) && !(ch && (*ch | 32) == 'c');
#endif

    if (!strcmp(line, "GET")) {
#ifdef APP_IMAGE
        if (!strcmp(path, "/")) return go_secure(c) ? redirect(c) : do_page(c);
        if (!strcmp(path, "/metrics"))
            return do_parts(c, end && !strncmp(end + 1, "HTTP/1.1", 8), "text/plain; version=0.0.4; charset=utf-8", api_metrics);
        if (!strcmp(path, "/api/devices"))
            return do_parts(c, end && !strncmp(end + 1, "HTTP/1.1", 8), "application/json", api_devices);
        if (!strcmp(path, "/api/settings"))
            return do_parts(c, end && !strncmp(end + 1, "HTTP/1.1", 8), "application/json", api_settings);
        if (!strncmp(path, "/api/", 5)) {
            char *js = s_scratch.js;
            int n = api_get(path, js, sizeof s_scratch.js);
            if (n == 0) return fail(c, "500 Internal Server Error", "reply too large");
            if (n > 0) return reply(c, "200 OK", "application/json", js);
        }
#else
        if (!strcmp(path, "/")) return do_status(c);
#endif
#ifdef RESTORE_NET
        if (!strcmp(path, "/restore")) {        /* that this is the restore program, and its chips */
            char b[80];
            snprintf(b, sizeof b, "{\"restore\":true,\"id0\":%lu,\"id1\":%lu}\n",
                     (unsigned long)extflash_id(0), (unsigned long)extflash_id(1));
            return reply(c, "200 OK", "application/json", b);
        }
#endif
        if (!strcmp(path, "/status")) return do_status(c);
        if (!strcmp(path, "/nonce")) {
            char b[40];
            if (!s_nonce[0] && !new_nonce()) return fail(c, "503 Service Unavailable", "rng failure");
            snprintf(b, sizeof b, "%s\n", s_nonce);
            return reply(c, "200 OK", "text/plain", b);
        }
        if (!strncmp(path, "/flash/", 7))
            return authorised(c, line, path) ? do_flash(c, path)
                                             : fail(c, "401 Unauthorized", "bad auth");
        return fail(c, "404 Not Found", "no such endpoint");
    }
    if (strcmp(line, "POST")) return fail(c, "405 Method Not Allowed", "GET or POST only");

    static const struct { const char *path; uint8_t act; uint32_t max; } POSTS[] = {
        { "/reboot",     ACT_REBOOT,     0 },
#ifdef APP_IMAGE
        { "/loader",     ACT_LOADER,     0 },
        { "/confirm",    ACT_CONFIRM,    0 },
        { "/install",    ACT_INSTALL,    STAGE_SIZE },
        { "/rollback",   ACT_ROLLBACK,   80 },
#elif !defined(RESTORE_NET)          /* the restore program writes nothing else */
        { "/run",        ACT_RUN,        STAGE_SIZE },
        { "/install",    ACT_INSTALL,    STAGE_SIZE },
        { "/selfupdate", ACT_SELFUPDATE, 128u * 1024u },
#endif
    };
    uint8_t act = ACT_NONE;
    uint32_t max = 0;
    for (unsigned i = 0; i < sizeof POSTS / sizeof POSTS[0]; i++)
        if (!strcmp(path, POSTS[i].path)) { act = POSTS[i].act; max = POSTS[i].max; }
#ifdef RESTORE_NET
    uint32_t rs_cmd = 0, rs_dev = 0, rs_addr = 0, rs_crc = 0;   /* kept only once signed and owning the stage */
    if (!strncmp(path, "/restore/", 9)) {
        if (!restore_parse(path, &rs_cmd, &rs_dev, &rs_addr, &rs_crc))
            return fail(c, "400 Bad Request", "want /restore/<cmd>/<dev>/<addr hex>/<crc hex>");
        act = ACT_RESTORE;
        max = RESTORE_CHUNK;
    }
#endif
#ifdef APP_IMAGE
    if (api_is_post(path)) { act = ACT_API; max = BODY_MAX - 1; }
    if (fwlib_active() && act != ACT_NONE && act != ACT_API)
        return fail(c, "409 Conflict", "an update is in progress");
#endif
    if (act == ACT_NONE) return fail(c, "404 Not Found", "no such endpoint");
    if (c->body_len > max) return fail(c, "413 Payload Too Large", "too big");
    if (max && s_stage_owner) return fail(c, "409 Conflict", "upload in progress");
    if (s_action != ACT_NONE) return fail(c, "409 Conflict", "busy");
#if defined(NO_UPDATE_KEY) && defined(APP_IMAGE)
    /* The one request that needs no signature: the first web password, in the first minutes after
     * the unit starts, while none is set (a build without an update key has no other way to get one).
     * The hash of the body is still checked, and api.c refuses it unless no password is set.
     * X-Body-SHA256 must stay required here: a custom header forces a CORS preflight, which this
     * server refuses, and that is what stops other web sites from setting the first password
     * from a visitor's browser. */
    if (act == ACT_API && !strcmp(path, "/api/password") && http_first_pw_left()) {
        const char *sh = header(c, "X-Body-SHA256");
        if (!sh || !unhex32(sh, c->body_sha)) return fail(c, "401 Unauthorized", "bad auth");
        c->key = NULL;
        c->nonce[0] = 0;
    } else
#endif
    if (!authorised(c, line, path)) return fail(c, "401 Unauthorized", "bad auth");
#ifdef APP_IMAGE
    if ((act == ACT_API || act == ACT_ROLLBACK) && !(c->body = body_get(c)))
        return fail(c, "503 Service Unavailable", "busy; try again");
#endif

    c->action = act;
    c->body_got = 0;
    sha256_init(&c->sha);
#ifdef APP_IMAGE
    snprintf(c->path, sizeof c->path, "%s", path);
    if (act == ACT_INSTALL) {
        c->why = fw_refused();
        if (!c->why) c->why = fwlib_receive(c->body_len, c->body_sha, RUNNING_SLOT, api_fw_need());
        if (!c->why) s_fw = c;
    }
#else
    if (max) s_stage_owner = c;
#endif
#ifdef RESTORE_NET
    if (act == ACT_RESTORE) { s_rs_cmd = rs_cmd; s_rs_dev = rs_dev; s_rs_addr = rs_addr; s_rs_crc = rs_crc; }
#endif
    if (c->body_len == 0) return body_done(c);
    c->state = ST_BODY;
    return ERR_OK;
}

/* ---- lwIP callbacks ------------------------------------------------------ */
static err_t on_body(conn_t *c, const uint8_t *p, uint32_t n)
{
    uint32_t want = c->body_len - c->body_got;
    if (n > want) n = want;
#ifdef APP_IMAGE
    if (c->action != ACT_INSTALL) memcpy(c->body + c->body_got, p, n);
    else if (!c->why) fwlib_feed(p, n);
#else
    memcpy(UPLOAD + c->body_got, p, n);
#endif
    sha256_update(&c->sha, p, n);
    c->body_got += n;
    return c->body_got == c->body_len ? body_done(c) : ERR_OK;
}

static err_t cb_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    conn_t *c = arg;
    (void)err;
    if (!c) { if (p) { tcp_recved(pcb, p->tot_len); pbuf_free(p); } return ERR_OK; }
    if (!p) {
        if (c->state == ST_SEND || c->state == ST_WAIT) return ERR_OK;   /* half-close: finish the reply */
        c->action = ACT_NONE;
        return conn_close(c);
    }
    c->idle = 0;
    err_t r = ERR_OK;
#ifdef APP_IMAGE
    /* An upload is acknowledged as it reaches flash, which paces the sender. */
    if (c->state == ST_BODY && c->action == ACT_INSTALL && !c->why) c->held += p->tot_len;
    else
#endif
    tcp_recved(pcb, p->tot_len);

    for (struct pbuf *q = p; q && r == ERR_OK; q = q->next) {
        const uint8_t *d = q->payload;
        uint32_t n = q->len;
        if (c->state == ST_HDR) {
            uint32_t i = 0;
            char *e = NULL;
            while (i < n && c->hdr_len < HDR_MAX) {
                c->hdr[c->hdr_len++] = (char)d[i++];
                if (c->hdr_len >= 4 && !memcmp(c->hdr + c->hdr_len - 4, "\r\n\r\n", 4)) {
                    e = c->hdr + c->hdr_len;
                    break;
                }
            }
            c->hdr[c->hdr_len] = 0;
            if (e) r = on_request(c);
            else if (c->hdr_len >= HDR_MAX) r = fail(c, "431 Headers Too Large", "headers too large");
            d += i;
            n -= i;
        }
        if (r == ERR_OK && n && c->state == ST_BODY) r = on_body(c, d, n);
        if (c->state == ST_FREE) break;
    }
    pbuf_free(p);
    return r;
}

#ifdef APP_IMAGE
/* ---- the same, on 443 (tls.c) --------------------------------------------- */
void *http_tls_open(tls_t *t)
{
    for (int i = 0; i < MAX_CONN; i++) {
        conn_t *c = &s_conn[i];
        if (c->state != ST_FREE) continue;
        memset(c, 0, sizeof *c);
        resp_own(c);
        c->state = ST_HDR;
        c->tls = t;
        return c;
    }
    return NULL;
}

uint32_t http_tls_want(void *conn)
{
    conn_t *c = conn;
    uint32_t left = c->body_len - c->body_got;
    if (c->state == ST_HDR) return HDR_MAX - c->hdr_len;
    if (c->state != ST_BODY) return 0;
    if (c->action == ACT_INSTALL && !c->why && fwlib_room() < left) left = (uint32_t)fwlib_room();
    return left;
}

void http_tls_data(void *conn, const uint8_t *d, uint32_t n)
{
    conn_t *c = conn;
    tls_t *t = c->tls;
    while (n && c->tls == t) {              /* until closed, or the next request is cut short */
        if (c->state == ST_HDR) {
            c->hdr[c->hdr_len++] = (char)*d++;
            n--;
            c->hdr[c->hdr_len] = 0;
            if (c->hdr_len >= 4 && !memcmp(c->hdr + c->hdr_len - 4, "\r\n\r\n", 4)) on_request(c);
            else if (c->hdr_len >= HDR_MAX) fail(c, "431 Headers Too Large", "headers too large");
        } else if (c->state == ST_BODY) {
            uint32_t k = c->body_len - c->body_got;
            if (k > n) k = n;
            d += k;
            n -= k;
            on_body(c, d - k, k);
        } else {                            /* more came before the reply went: not supported */
            c->keep = false;
            return;
        }
    }
}

void http_tls_sent(void *conn)
{
    conn_t *c = conn;
    if (c->state == ST_SEND) pump(c);
}

void http_tls_gone(void *conn)
{
    conn_t *c = conn;
    c->action = ACT_NONE;
    conn_free(c);
}

bool http_tls_idle(void *conn)
{
    conn_t *c = conn;
    return c->state == ST_HDR && !c->hdr_len;
}
#endif

static err_t cb_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    conn_t *c = arg;
    (void)pcb; (void)len;
    if (!c || c->state != ST_SEND) return ERR_OK;
    c->idle = 0;
    return pump(c);
}

static err_t cb_poll(void *arg, struct tcp_pcb *pcb)
{
    conn_t *c = arg;
    if (!c) return ERR_OK;
    if (c->state == ST_WAIT) c->idle = 0;
    if (++c->idle > IDLE_TICKS) {
        tcp_err(pcb, NULL);
        conn_free(c);
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    return c->state == ST_SEND ? pump(c) : ERR_OK;
}

static void cb_err(void *arg, err_t err)
{
    (void)err;
    if (arg) conn_free(arg);      /* pcb is already gone */
}

static err_t cb_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    for (int i = 0; i < MAX_CONN; i++) {
        conn_t *c = &s_conn[i];
        if (c->state != ST_FREE) continue;
        memset(c, 0, sizeof *c);
        resp_own(c);
        c->state = ST_HDR;
        c->pcb = pcb;
        tcp_arg(pcb, c);
        tcp_recv(pcb, cb_recv);
        tcp_sent(pcb, cb_sent);
        tcp_err(pcb, cb_err);
        tcp_poll(pcb, cb_poll, 2);    /* 2 x 500 ms */
        tcp_nagle_disable(pcb);
        return ERR_OK;
    }
    tcp_abort(pcb);
    return ERR_ABRT;
}

void http_init(void)
{
    memset(s_conn, 0, sizeof s_conn);
    for (int i = 0; i < MAX_CONN; i++) resp_own(&s_conn[i]);
    struct tcp_pcb *l = tcp_new();
    if (!l || tcp_bind(l, IP_ADDR_ANY, 80) != ERR_OK) return;
    tcp_accept(tcp_listen_with_backlog(l, MAX_CONN), cb_accept);
}

#ifdef APP_IMAGE
static void fw_poll(void)
{
    uint32_t n;
    char ok[24];
    fw_result_t r = fwlib_poll(&n);
    conn_t *c = s_fw;
    if (c && n && c->held) {
        if (n > c->held) n = c->held;
        c->held -= n;
        c->idle = 0;
        tcp_recved(c->pcb, (u16_t)n);
    }
    if (r != FW_DONE && r != FW_FAILED) return;
    s_fw = NULL;
    if (r == FW_FAILED) {
        if (!c) return;
        release(c);
        if (c->state == ST_WAIT) fail(c, "400 Bad Request", fwlib_error());
        else c->why = fwlib_error();         /* said once the rest has arrived */
        return;
    }
    bkp_set(BKP_CRASHES, 0);
    s_why = "new firmware";
    snprintf(ok, sizeof ok, "ok slot=%d\n", fwlib_slot());
    if (c) {
        c->action = ACT_REBOOT;
        reply(c, "200 OK", "text/plain", ok);
    } else {
        s_action = ACT_REBOOT;
        s_action_at = HAL_GetTick() + 300;
    }
}
#endif

void http_poll(void)
{
#ifdef APP_IMAGE
    fw_poll();
#ifdef NO_UPDATE_KEY
    (void)http_first_pw_left();              /* latches the end of the window before the tick wraps */
#endif
#endif
    if (s_action == ACT_NONE || (int32_t)(HAL_GetTick() - s_action_at) < 0) return;
    switch (s_action) {
#ifdef RESTORE_NET
    case ACT_RESTORE_INTERNAL:
        restore_internal(UPLOAD);               /* never returns */
#endif
#ifndef APP_IMAGE
    case ACT_RUN:
        bkp_set(BKP_SLOT, (uint32_t)SLOT_NONE);
        jump_to_image(STAGE_ADDR);
    case ACT_SELFUPDATE:
        bkp_set(BKP_STAY, BKP_STAY_MAGIC);      /* come back up in the new loader */
        self_flash((const uint8_t *)STAGE_ADDR, s_stage_size);
#endif
    case ACT_LOADER:
        bkp_set(BKP_STAY, BKP_STAY_MAGIC);
        __attribute__((fallthrough));
    default:
#ifdef APP_IMAGE
        events_add(EV_RESTART, 0, 0, s_action == ACT_LOADER ? "loader" : s_why);
        s_action = ACT_NONE;                    /* api_restart() still polls the network */
        api_restart();
#endif
        bkp_set(BKP_CRASHES, 0);                /* deliberate, not a crash */
        NVIC_SystemReset();
    }
}
