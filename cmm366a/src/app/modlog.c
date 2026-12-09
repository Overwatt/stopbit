/* modlog.c — see modlog.h. Pure C; tests/test_modlog.c. */
#include "modlog.h"
#include "net.h"
#include <stdio.h>
#include <string.h>

enum { DIR_TX = 1, DIR_RX = 2 };

static const char SOCK[] = "+CIPEVENT:SOCKET,";    /* as at.c */
#define SOCK_LEN (sizeof SOCK - 1)
static const char MARK[] = "WJAP=";
#define MARK_LEN (sizeof MARK - 1)

void modlog_init(modlog_t *m) { memset(m, 0, sizeof *m); }

static void keep(modlog_t *m, char c)
{
    m->ring[m->n++ % MODLOG_SIZE] = c;
    if (!m->n) m->n = MODLOG_SIZE;              /* the count wrapped: the ring stays full */
}

/* Record text, counting down to a stop if one is set. */
static void rec(modlog_t *m, const char *s, size_t n)
{
    for (size_t i = 0; i < n && !m->held; i++) {
        keep(m, s[i]);
        if (m->hold && !--m->hold) m->held = true;
    }
}

static void put(modlog_t *m, uint8_t dir, const char *s, size_t n)
{
    if (!n || m->held) return;
    if (m->timed && m->now - m->t_last >= MODLOG_GAP_MS) {   /* a pause: noted, and the run starts again */
        char t[24];
        int k = snprintf(t, sizeof t, "\r\n[+%lu ms]", (unsigned long)(m->now - m->t_last));
        rec(m, t, (size_t)k);
        m->dir = 0;
    }
    m->t_last = m->now;
    if (dir != m->dir) {
        m->dir = dir;
        rec(m, dir == DIR_TX ? "\r\nTX " : "\r\nRX ", 5);
    }
    rec(m, s, n);
}
static void put_str(modlog_t *m, uint8_t dir, const char *s) { put(m, dir, s, strlen(s)); }

/* One byte as printable text. */
static void put_byte(modlog_t *m, uint8_t dir, uint8_t c)
{
    char t[5];
    if (c == '\r') put(m, dir, "\\r", 2);
    else if (c == '\n') put(m, dir, "\\n", 2);
    else if (c >= 0x20 && c < 0x7F) { t[0] = (char)c; put(m, dir, t, 1); }
    else { snprintf(t, sizeof t, "\\x%02x", c); put(m, dir, t, 4); }
}

static void put_count(modlog_t *m, uint8_t dir, uint32_t n)
{
    char t[24];
    snprintf(t, sizeof t, "<%lu bytes>", (unsigned long)n);
    put_str(m, dir, t);
}

/* ------------------------------------------------------------------- TX -- */

/* "AT", printable text, "\r": a command line (net writes each one whole). */
static bool command(const uint8_t *d, size_t n)
{
    if (n < 3 || d[0] != 'A' || d[1] != 'T' || d[n - 1] != '\r') return false;
    for (size_t i = 2; i + 1 < n; i++) if (d[i] < 0x20 || d[i] > 0x7E) return false;
    return true;
}

/* Does s (n bytes) end with "CIPSTART=<NET_BROKER_ID>,", the broker's connect command? Its
 * host and port are never logged (TX or the module's echo of it). */
static bool broker_start(const char *s, size_t n)
{
    static const char P[] = "CIPSTART=";
    size_t pl = sizeof P - 1;
    return n >= pl + 2 && !memcmp(s + n - pl - 2, P, pl) && s[n - 2] == '0' + NET_BROKER_ID && s[n - 1] == ',';
}

void modlog_tx(modlog_t *m, const uint8_t *d, size_t n)
{
    if (!n) return;
    if (n >= 8 && !memcmp(d, "AT+WJAP=", 8)) put_str(m, DIR_TX, "AT+WJAP=<hidden>\\r");
    else if (n >= 14 && !memcmp(d, "AT+", 3) && broker_start((const char *)d + 3, 11)) put_str(m, DIR_TX, "AT+CIPSTART=3,<hidden>\\r");   /* the broker */
    else if (command(d, n)) for (size_t i = 0; i < n; i++) put_byte(m, DIR_TX, d[i]);
    else put_count(m, DIR_TX, (uint32_t)n);
}

/* ------------------------------------------------------------------- RX -- */

/* 1..5 digits up to max, then ',' (as at.c's num). */
static bool field(const char **p, const char *end, uint32_t max, uint32_t *v)
{
    const char *s = *p;
    uint32_t x = 0;
    int d = 0;
    for (; s < end && *s >= '0' && *s <= '9'; s++, d++) x = x * 10 + (uint32_t)(*s - '0');
    if (d < 1 || d > 5 || x > max || s == end || *s != ',') return false;
    *p = s + 1;
    *v = x;
    return true;
}

/* Does the line so far (ending in ',') make a SOCKET header? As at.c's socket_header: the
 * broker's socket (net.h's NET_BROKER_ID) is a tcp_client, SOCKET,<id>,<len>, ; the rest are
 * the server form SOCKET,<id>,<rport>,<len>, . */
static bool header(const modlog_t *m, uint32_t *len)
{
    if (m->ln <= SOCK_LEN || m->ln > MODLOG_HDR || memcmp(m->hdr, SOCK, SOCK_LEN)) return false;
    const char *s = m->hdr + SOCK_LEN, *end = m->hdr + m->ln;
    uint32_t id, rport, n;
    if (!field(&s, end, 255, &id)) return false;
    if (id != NET_BROKER_ID && !field(&s, end, 65535, &rport)) return false;
    if (!field(&s, end, 65535, &n)) return false;
    if (s != end || n < 1) return false;
    *len = n;
    return true;
}

static void line_start(modlog_t *m) { m->ln = 0; m->wj = 0; }

static void rx_byte(modlog_t *m, uint8_t c)
{
    if (c == '\r' || c == '\n') {
        put_byte(m, DIR_RX, c);
        line_start(m);
        m->hide = false;
        return;
    }
    if (c == '>' && m->ln == 0) {               /* the send prompt: not part of the line */
        if (!m->hide) put_byte(m, DIR_RX, c);
        return;
    }
    if (!m->hide) put_byte(m, DIR_RX, c);
    if (m->ln < MODLOG_HDR) m->hdr[m->ln] = (char)c;
    if (m->ln < UINT16_MAX) m->ln++;
    uint32_t len;
    if (c == ',' && header(m, &len)) {          /* the payload follows */
        put_count(m, DIR_RX, len);
        m->skip = len;
        m->hide = false;
        line_start(m);
        return;
    }
    if (m->hide) return;
    if (c == ',' && m->ln <= MODLOG_HDR && broker_start(m->hdr, m->ln)) {   /* the echoed broker connect */
        put_str(m, DIR_RX, "<hidden>");
        m->hide = true;
        m->wj = 0;
        return;
    }
    if (c == (uint8_t)MARK[m->wj]) m->wj++;
    else m->wj = c == (uint8_t)MARK[0] ? 1 : 0;   /* "WJAP=" doesn't overlap itself */
    if (m->wj == MARK_LEN) {
        put_str(m, DIR_RX, "<hidden>");
        m->hide = true;
        m->wj = 0;
    }
}

void modlog_rx(modlog_t *m, const uint8_t *d, size_t n)
{
    while (n) {
        if (m->skip) {                          /* payload: counted, never recorded */
            size_t k = n < m->skip ? n : m->skip;
            m->skip -= (uint32_t)k;
            d += k;
            n -= k;
            if (!m->skip) line_start(m);
            continue;
        }
        rx_byte(m, *d++);
        n--;
    }
}

void modlog_rx_reset(modlog_t *m)
{
    m->skip = 0;
    line_start(m);
}

bool modlog_rx_in_data(const modlog_t *m) { return m->skip != 0; }

void modlog_at(modlog_t *m, uint32_t now_ms)
{
    if (!m->timed) { m->timed = true; m->t_last = now_ms; }
    m->now = now_ms;
}

void modlog_hold(modlog_t *m, uint32_t after)
{
    if (m->held || m->hold) return;
    if (after) m->hold = after; else m->held = true;
}

bool modlog_held(const modlog_t *m) { return m->held; }

void modlog_go(modlog_t *m)
{
    static const char mark[] = "\r\n-- stopped here; recording again --";
    m->held = false;
    m->hold = 0;
    m->dir = 0;                                 /* the next run starts with its TX or RX */
    for (size_t i = 0; i < sizeof mark - 1; i++) keep(m, mark[i]);
}

void modlog_print(const modlog_t *m, void (*out)(void *ctx, const char *s, size_t n), void *ctx)
{
    uint32_t start = m->n >= MODLOG_SIZE ? m->n - MODLOG_SIZE : 0;
    size_t at = start % MODLOG_SIZE, len = m->n - start;
    size_t first = len < MODLOG_SIZE - at ? len : MODLOG_SIZE - at;
    if (first) out(ctx, m->ring + at, first);
    if (len > first) out(ctx, m->ring, len - first);
}
