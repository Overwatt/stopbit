/* at.c — splits the module's AT byte stream into events (see at.h). Data payloads are counted
 * by length and never scanned, so untrusted network bytes cannot make the parser lose sync. */
#include "at.h"
#include "ip4.h"
#include <string.h>

enum { M_LINE, M_DATA, M_SKIP };      /* SKIP: dropping the rest of an overlong line */

static const char SOCK[] = "+CIPEVENT:SOCKET,";
static const char CONN[] = "+CIPEVENT:CLIENT,CONNECTED,";
static const char CLOS[] = "+CIPEVENT:CLIENT,CLOSED,";
#define SOCK_LEN (sizeof SOCK - 1)

void at_rx_init(at_rx_t *r) { memset(r, 0, sizeof *r); }
void at_rx_client(at_rx_t *r, uint8_t id) { if (id < 8) r->client_ids |= (uint8_t)(1u << id); }

static void emit(const at_rx_t *r, at_cb_t cb, void *ctx, at_kind_t k)
{
    at_event_t e = { .kind = k, .id = r->id, .rport = r->rport, .data = r->buf, .len = r->n };
    cb(ctx, &e);
}

/* 1..5 decimal digits up to max, then the terminator t (or end of string if t is 0). */
static const char *num(const char *s, char t, uint32_t max, uint32_t *v)
{
    uint32_t x = 0; int d = 0;
    for (; *s >= '0' && *s <= '9'; s++, d++) x = x * 10 + (uint32_t)(*s - '0');
    if (d < 1 || d > 5 || x > max || *s != t) return 0;
    *v = x;
    return t ? s + 1 : s;
}

/* Does the line so far end a SOCKET header? If so, set id/rport/want. */
static int socket_header(at_rx_t *r)
{
    uint32_t id, rp = 0, len;
    const char *s;
    r->buf[r->n] = 0;
    if (r->n <= SOCK_LEN || r->buf[r->n - 1] != ',' || memcmp(r->buf, SOCK, SOCK_LEN)) return 0;
    s = num((const char *)r->buf + SOCK_LEN, ',', 255, &id);
    if (!s) return 0;
    if (!(id < 8 && (r->client_ids >> id & 1))) {
        s = num(s, ',', 65535, &rp);
        if (!s) return 0;
    }
    s = num(s, ',', 65535, &len);
    if (!s || *s || len < 1) return 0;
    r->id = (uint8_t)id; r->rport = (uint16_t)rp; r->want = (uint16_t)len;
    return 1;
}

static int port_ip(const char *s, uint32_t *ip, uint16_t *port)
{
    char a[16]; uint32_t p; size_t l = strcspn(s, ",");
    if (s[l] != ',' || l >= sizeof a) return 0;
    memcpy(a, s, l); a[l] = 0;
    if (!ip4_parse(a, ip) || !num(s + l + 1, 0, 65535, &p)) return 0;
    *port = (uint16_t)p;
    return 1;
}

/* "+CIPEVENT:<id>,SERVER,CONNECTED" (or DISCONNECTED, CLOSED): a tcp_client socket's link. */
static int link_event(const char *s, at_event_t *e)
{
    static const char EVT[] = "+CIPEVENT:";
    uint32_t id;
    if (strncmp(s, EVT, sizeof EVT - 1) || !(s = num(s + sizeof EVT - 1, ',', 7, &id))) return 0;
    if (!strcmp(s, "SERVER,CONNECTED")) e->kind = AT_LINK_UP;
    else if (!strcmp(s, "SERVER,DISCONNECTED") || !strcmp(s, "SERVER,CLOSED")) e->kind = AT_LINK_DOWN;
    else return 0;
    e->id = (uint8_t)id;
    return 1;
}

static void line_done(at_rx_t *r, at_cb_t cb, void *ctx)
{
    const char *s = (const char *)r->buf;
    at_event_t e = { .kind = AT_LINE, .data = r->buf, .len = r->n };
    uint32_t ip; uint16_t port;
    r->buf[r->n] = 0;
    if (strlen(s) != r->n) { cb(ctx, &e); return; }        /* embedded NUL: never an event line */
    if (!strcmp(s, "OK")) e.kind = AT_OK;
    else if (!strcmp(s, "ERROR")) e.kind = AT_ERROR;
    else if (!strcmp(s, "+WEVENT:STATION_UP")) e.kind = AT_STATION_UP;
    else if (!strcmp(s, "+WEVENT:STATION_DOWN")) e.kind = AT_STATION_DOWN;
    else if (!strncmp(s, CONN, sizeof CONN - 1) && port_ip(s + sizeof CONN - 1, &ip, &port)) {
        e.kind = AT_CONNECTED; e.ip = ip; e.rport = port;
    } else if (!strncmp(s, CLOS, sizeof CLOS - 1) && port_ip(s + sizeof CLOS - 1, &ip, &port)) {
        e.kind = AT_CLOSED; e.ip = ip; e.rport = port;
    } else link_event(s, &e);
    if (e.kind == AT_LINE) { cb(ctx, &e); return; }
    e.data = 0; e.len = 0;
    cb(ctx, &e);
}

void at_rx_feed(at_rx_t *r, const uint8_t *d, size_t n, at_cb_t cb, void *ctx)
{
    while (n) {
        if (r->mode == M_DATA) {
            size_t k = r->want;
            if (k > n) k = n;
            if (k > (size_t)(AT_DATA_MAX - r->n)) k = (size_t)(AT_DATA_MAX - r->n);
            memcpy(r->buf + r->n, d, k);
            r->n = (uint16_t)(r->n + k); r->want = (uint16_t)(r->want - k);
            d += k; n -= k;
            if (r->want == 0 || r->n == AT_DATA_MAX) {
                emit(r, cb, ctx, AT_DATA);
                r->n = 0;
                if (r->want == 0) r->mode = M_LINE;
            }
            continue;
        }
        uint8_t c = *d++; n--;
        if (c == '\r' || c == '\n') {
            if (r->mode == M_LINE && r->n) line_done(r, cb, ctx);
            r->n = 0; r->mode = M_LINE;
        } else if (r->mode == M_SKIP) {
            /* dropped */
        } else if (c == '>' && r->n == 0) {
            at_event_t e = { .kind = AT_PROMPT };
            cb(ctx, &e);
        } else if (r->n >= AT_LINE_MAX) {
            r->overflows++; r->n = 0; r->mode = M_SKIP;
            at_event_t e = { .kind = AT_OVERFLOW };
            cb(ctx, &e);
        } else {
            r->buf[r->n++] = c;
            if (c == ',' && socket_header(r)) { r->n = 0; r->mode = M_DATA; }
        }
    }
}
