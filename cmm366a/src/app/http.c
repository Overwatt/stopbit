/* http.c - tiny HTTP/1.1 request parser (one request per connection) and router that builds
 * the whole reply. Pure C, no allocation, no hardware. */
#include "http.h"
#include <stdio.h>
#include <string.h>

#define SCRATCH_LEN 1536

void http_req_init(http_req_t *r)
{
    memset(r, 0, sizeof *r);
    r->state = HTTP_MORE;
}

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool name_is(const uint8_t *s, size_t n, const char *lit)
{
    if (strlen(lit) != n) return false;
    for (size_t i = 0; i < n; i++) if (lower((char)s[i]) != lit[i]) return false;
    return true;
}

/* Parse "METHOD SP path SP HTTP/1.x" (no line terminator). */
static bool parse_request_line(http_req_t *r, const uint8_t *l, size_t n)
{
    size_t m = 0;
    while (m < n && l[m] != ' ') m++;
    if (m == 0 || m > 7 || m >= n) return false;
    size_t p = m + 1, e = p;
    while (e < n && l[e] != ' ') e++;
    if (e == p || e - p > 63 || e >= n || l[p] != '/') return false;
    const uint8_t *v = l + e + 1;
    if (n - (e + 1) != 8 || memcmp(v, "HTTP/1.", 7) != 0) return false;
    memcpy(r->method, l, m); r->method[m] = 0;
    size_t pl = 0;
    while (pl < e - p && l[p + pl] != '?') pl++;
    memcpy(r->path, l + p, pl); r->path[pl] = 0;
    return true;
}

/* Parse a Content-Length value: optional leading/trailing blanks, digits only. 1: at most max, in
 * *out; 0: not a number; -1: a number past max (however many digits). */
static int parse_length(const uint8_t *v, size_t n, uint32_t max, uint32_t *out)
{
    while (n && (*v == ' ' || *v == '\t')) { v++; n--; }
    while (n && (v[n - 1] == ' ' || v[n - 1] == '\t')) n--;
    if (n == 0) return 0;
    uint32_t val = 0;
    bool over = false;
    for (size_t i = 0; i < n; i++) {
        if (v[i] < '0' || v[i] > '9') return 0;
        if (!over) val = val * 10 + (uint32_t)(v[i] - '0');   /* val <= max before: no overflow */
        if (val > max) over = true;
    }
    if (over) return -1;
    *out = val;
    return 1;
}

/* Look at what has arrived so far and set r->state. */
static void parse(http_req_t *r)
{
    r->x_auth[0] = r->x_body[0] = 0;          /* parse runs again on every piece: start clean */
    size_t pos = 0;
    bool first = true, have_len = false;
    uint32_t len = 0;
    for (;;) {
        size_t e = pos;
        while (e < r->n && r->buf[e] != '\n') e++;
        if (e >= r->n) { r->state = HTTP_MORE; return; }          /* line not complete yet */
        size_t ll = e - pos;
        if (ll && r->buf[e - 1] == '\r') ll--;
        const uint8_t *l = r->buf + pos;
        pos = e + 1;
        if (first) {
            if (!parse_request_line(r, l, ll)) { r->state = HTTP_BAD; return; }
            first = false;
        } else if (ll == 0) {
            break;                                                  /* blank line: headers done */
        } else {
            size_t c = 0;
            while (c < ll && l[c] != ':') c++;
            if (c < ll && name_is(l, c, "content-length")) {
                bool stream = !strcmp(r->method, "POST") && !strcmp(r->path, HTTP_STREAM_PATH);
                uint32_t max = stream ? HTTP_STREAM_MAX : HTTP_REQ_MAX;
                int k = have_len ? 0 : parse_length(l + c + 1, ll - c - 1, max, &len);
                if (k < 0 && stream) { r->state = HTTP_TOO_BIG; return; }   /* past any slot: 413 */
                if (k <= 0) { r->state = HTTP_BAD; return; }
                have_len = true;
            } else if (c < ll && (name_is(l, c, "x-auth") || name_is(l, c, "x-body-sha256"))) {
                char *dst = name_is(l, c, "x-auth") ? r->x_auth : r->x_body;
                if (dst[0]) { r->state = HTTP_BAD; return; }               /* given twice */
                const uint8_t *v = l + c + 1;
                size_t vn = ll - c - 1;
                while (vn && (*v == ' ' || *v == '\t')) { v++; vn--; }
                while (vn && (v[vn - 1] == ' ' || v[vn - 1] == '\t')) vn--;
                if (vn == 0 || vn > 64) { dst[0] = '!'; dst[1] = 0; }       /* never a valid signature */
                else { memcpy(dst, v, vn); dst[vn] = 0; }
            }
        }
    }
    bool post = strcmp(r->method, "POST") == 0;
    if (post && !have_len) { r->state = HTTP_BAD; return; }
    r->body_off = (uint16_t)pos;
    if (post && !strcmp(r->path, HTTP_STREAM_PATH)) {
        r->body_len = 0;
        r->stream_len = len;
        r->state = HTTP_STREAM;
        return;
    }
    r->body_len = have_len ? (uint16_t)len : 0;
    r->state = (r->n >= (size_t)r->body_off + r->body_len) ? HTTP_READY : HTTP_MORE;
}

int http_req_feed(http_req_t *r, const uint8_t *d, size_t n)
{
    if (r->state != HTTP_MORE) return r->state;
    size_t room = HTTP_REQ_MAX - r->n;
    size_t take = n < room ? n : room;
    memcpy(r->buf + r->n, d, take);
    r->n = (uint16_t)(r->n + take);
    parse(r);
    if (r->state == HTTP_MORE && take < n) r->state = HTTP_TOO_BIG;
    else if (r->state == HTTP_MORE && r->n == HTTP_REQ_MAX) r->state = HTTP_TOO_BIG;
    return r->state;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool http_form_get(const http_req_t *r, const char *name, char *out, size_t outlen)
{
    if (outlen == 0) return false;
    out[0] = 0;
    size_t nl = strlen(name);
    const uint8_t *p = r->buf + r->body_off, *end = p + r->body_len;
    for (;;) {
        const uint8_t *q = p;
        while (q < end && *q != '&') q++;
        const uint8_t *eq = p;
        while (eq < q && *eq != '=') eq++;
        if ((size_t)(eq - p) == nl && memcmp(p, name, nl) == 0 && eq < q) {
            size_t o = 0;
            for (const uint8_t *s = eq + 1; s < q; s++) {
                int c = *s;
                if (c == '+') c = ' ';
                else if (c == '%') {
                    int h, l;
                    if (q - s < 3 || (h = hexval(s[1])) < 0 || (l = hexval(s[2])) < 0) { out[0] = 0; return false; }
                    c = h * 16 + l; s += 2;
                }
                if (c == 0 || o + 1 >= outlen) { out[0] = 0; return false; }
                out[o++] = (char)c;
            }
            out[o] = 0;
            return true;
        }
        if (q >= end) break;
        p = q + 1;
    }
    return false;
}

static const char *reason(int code)
{
    switch (code) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 429: return "Too Many Requests";
    case 503: return "Service Unavailable";
    default:  return "Internal Server Error";
    }
}

static bool known_code(int code)
{
    return code == 200 || code == 400 || code == 401 || code == 403 || code == 404 || code == 405 || code == 409 ||
           code == 413 || code == 429 || code == 500 || code == 503;
}

/* Headers plus (when body_copy) the body, into out. Returns 0 if it does not fit. */
static size_t emit(char *out, size_t outlen, int code, const char *ctype, const char *extra,
                   const void *body, size_t blen, bool body_copy, size_t clen)
{
    int h = snprintf(out, outlen,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n%sContent-Length: %u\r\nConnection: close\r\n"
                     "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n\r\n",
                     code, reason(code), ctype, extra, (unsigned)clen);
    if (h < 0 || (size_t)h >= outlen) return 0;
    if (!body_copy) return (size_t)h;
    if (blen > outlen - 1 - (size_t)h) return 0;
    memcpy(out + h, body, blen);
    out[(size_t)h + blen] = 0;
    return (size_t)h + blen;
}

static size_t json_reply(char *out, size_t outlen, int code, const char *json)
{
    size_t n = emit(out, outlen, code, "application/json", "", json, strlen(json), true, strlen(json));
    if (n) return n;
    static const char err[] = "{\"ok\":false,\"error\":\"reply too large\"}";
    return emit(out, outlen, 500, "application/json", "", err, sizeof err - 1, true, sizeof err - 1);
}

size_t http_reply(char *out, size_t outlen, int code, const char *ctype, const char *body)
{
    if (!known_code(code)) code = 500;
    size_t n = strlen(body);
    return emit(out, outlen, code, ctype, "", body, n, true, n);
}

size_t http_respond(const http_app_t *app, const http_req_t *r, char *out, size_t outlen,
                    const uint8_t **body, size_t *body_len)
{
    char scratch[SCRATCH_LEN];
    *body = NULL; *body_len = 0;
    if (outlen == 0) return 0;
    if (r->state == HTTP_TOO_BIG) return json_reply(out, outlen, 413, "{\"ok\":false,\"error\":\"too big\"}");
    if (r->state != HTTP_READY)   return json_reply(out, outlen, 400, "{\"ok\":false,\"error\":\"bad request\"}");

    bool get = strcmp(r->method, "GET") == 0, post = strcmp(r->method, "POST") == 0, text = false;
    if (strcmp(r->path, "/") == 0) {
        if (!get) return json_reply(out, outlen, 405, "{\"ok\":false,\"error\":\"method not allowed\"}");
        size_t n = emit(out, outlen, 200, "text/html; charset=utf-8", "Content-Encoding: gzip\r\n",
                        NULL, 0, false, app->page_len);
        if (!n) return json_reply(out, outlen, 500, "{\"ok\":false,\"error\":\"reply too large\"}");
        *body = app->page; *body_len = app->page_len;
        return n;
    }
    scratch[0] = 0;
    int code;
    if (get) code = app->get(app->ctx, r->path, scratch, sizeof scratch, &text);
    else if (post) code = app->post(app->ctx, r, scratch, sizeof scratch, &text);
    else return json_reply(out, outlen, 405, "{\"ok\":false,\"error\":\"method not allowed\"}");
    scratch[sizeof scratch - 1] = 0;
    if (!known_code(code) || strlen(scratch) == sizeof scratch - 1)   /* odd code, or a reply that may be cut */
        return json_reply(out, outlen, 500, "{\"ok\":false,\"error\":\"internal error\"}");
    if (text) {
        size_t n = emit(out, outlen, code, "text/plain; charset=utf-8", "", scratch, strlen(scratch), true, strlen(scratch));
        return n ? n : json_reply(out, outlen, 500, "{\"ok\":false,\"error\":\"reply too large\"}");
    }
    return json_reply(out, outlen, code, scratch);
}
