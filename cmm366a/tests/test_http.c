/* Host test for the HTTP request parser and router (src/app/http.c). */
#include "http.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int parse(http_req_t *r, const char *s)
{
    http_req_init(r);
    return http_req_feed(r, (const uint8_t *)s, strlen(s));
}

static int get_cb(void *c, const char *path, char *o, size_t n, bool *text)
{
    (void)c;
    if (!strcmp(path, "/api/status")) { snprintf(o, n, "{\"s\":1}"); return 200; }
    if (!strcmp(path, "/nonce")) { snprintf(o, n, "abc\n"); *text = true; return 200; }
    if (!strcmp(path, "/api/relay")) { snprintf(o, n, "{\"ok\":false}"); return 405; }
    if (!strcmp(path, "/teapot")) { snprintf(o, n, "{}"); return 418; }
    snprintf(o, n, "{\"ok\":false,\"error\":\"not found\"}"); return 404;
}
static const http_req_t *seen;                  /* the request the POST callback got */
static int post_cb(void *c, const http_req_t *r, char *o, size_t n, bool *text)
{
    (void)c; seen = r;
    if (!strcmp(r->path, "/text")) { snprintf(o, n, "ok slot=1\n"); *text = true; return 200; }
    if (!strcmp(r->path, "/api/x")) { snprintf(o, n, "{\"ok\":true,\"len\":%u}", r->body_len); return 200; }
    if (!strcmp(r->path, "/locked")) { snprintf(o, n, "{\"ok\":false}"); return 429; }
    if (!strcmp(r->path, "/unauth")) { snprintf(o, n, "{\"ok\":false}"); return 401; }
    if (!strcmp(r->path, "/failed")) { snprintf(o, n, "{\"ok\":false,\"error\":\"Saving failed.\"}"); return 500; }
    if (!strcmp(r->path, "/full")) { memset(o, 'a', n - 1); o[n - 1] = 0; return 200; }
    if (!strcmp(r->path, "/big")) { memset(o, 'a', 1500); o[1500] = 0; return 200; }
    snprintf(o, n, "{\"ok\":false,\"error\":\"not found\"}"); return 404;
}
static const uint8_t PAGE[5] = {0x1f, 0x8b, 8, 0, 9};
static const http_app_t APP = { PAGE, sizeof PAGE, get_cb, post_cb, 0 };

static char out[4096];
static size_t respond(const http_app_t *app, const char *req, const uint8_t **body, size_t *bl)
{
    http_req_t r; parse(&r, req);
    return http_respond(app, &r, out, sizeof out, body, bl);
}
static void expect_prefix(const char *p) { assert(strncmp(out, p, strlen(p)) == 0); }
static void has(const char *s) { assert(strstr(out, s)); }

int main(void)
{
    http_req_t r;
    const uint8_t *body; size_t bl;

    /* GET byte by byte */
    http_req_init(&r);
    const char *g = "GET /api/status?x=1 HTTP/1.1\r\nHost: a\r\n\r\n";
    for (size_t i = 0; i < strlen(g); i++) {
        int st = http_req_feed(&r, (const uint8_t *)g + i, 1);
        assert(st == (i + 1 == strlen(g) ? HTTP_READY : HTTP_MORE));
    }
    assert(!strcmp(r.method, "GET") && !strcmp(r.path, "/api/status") && r.body_len == 0);
    assert(http_req_feed(&r, (const uint8_t *)"junk", 4) == HTTP_READY);   /* extra bytes ignored */
    assert(parse(&r, "GET / HTTP/1.0\n\n") == HTTP_READY);                 /* bare LF */

    /* POST with a body arriving later */
    const char *head = "POST /api/settings HTTP/1.1\r\ncontent-length:   27\r\n\r\n";
    const char *bod = "x=a%2Cb+c&y=1&zz=2222222222";   /* 27 bytes */
    assert(strlen(bod) == 27);
    http_req_init(&r);
    assert(http_req_feed(&r, (const uint8_t *)head, strlen(head)) == HTTP_MORE);
    for (int i = 0; i < 26; i++) assert(http_req_feed(&r, (const uint8_t *)bod + i, 1) == HTTP_MORE);
    assert(http_req_feed(&r, (const uint8_t *)bod + 26, 1) == HTTP_READY);
    assert(r.body_len == 27);
    char v[16];
    assert(http_form_get(&r, "x", v, sizeof v) && !strcmp(v, "a,b c"));
    assert(http_form_get(&r, "y", v, sizeof v) && !strcmp(v, "1"));
    assert(http_form_get(&r, "zz", v, sizeof v) && !strcmp(v, "2222222222"));
    assert(!http_form_get(&r, "z", v, sizeof v));        /* exact name match */
    assert(!http_form_get(&r, "q", v, sizeof v));
    assert(!http_form_get(&r, "zz", v, 10));             /* 10 chars + NUL do not fit in 10 */
    assert(http_form_get(&r, "zz", v, 11));
    assert(!http_form_get(&r, "x", v, 5) && v[0] == 0);  /* "a,b c" needs 6; still terminated */
    assert(http_form_get(&r, "x", v, 6) && !strcmp(v, "a,b c"));

    /* invalid percent, and never reading past the body */
    assert(parse(&r, "POST /api/settings HTTP/1.1\r\nContent-Length: 4\r\n\r\nx=%4") == HTTP_READY);
    assert(!http_form_get(&r, "x", v, sizeof v));
    assert(parse(&r, "POST /api/settings HTTP/1.1\r\nContent-Length: 3\r\n\r\nx=%41") == HTTP_READY);
    assert(!http_form_get(&r, "x", v, sizeof v));
    assert(parse(&r, "POST /api/settings HTTP/1.1\r\nContent-Length: 5\r\n\r\nx=%41") == HTTP_READY);
    assert(http_form_get(&r, "x", v, sizeof v) && !strcmp(v, "A"));

    /* %00 would end the string early: refused */
    assert(parse(&r, "POST /api/settings HTTP/1.1\r\nContent-Length: 6\r\n\r\nx=a%00") == HTTP_READY);
    assert(!http_form_get(&r, "x", v, sizeof v));

    /* a GET with a Content-Length has its body honoured */
    assert(parse(&r, "GET /api/status HTTP/1.1\r\nContent-Length: 3\r\n\r\nx=") == HTTP_MORE);
    assert(http_req_feed(&r, (const uint8_t *)"7", 1) == HTTP_READY);
    assert(r.body_len == 3 && http_form_get(&r, "x", v, sizeof v) && !strcmp(v, "7"));

    /* bad requests */
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\na") == HTTP_BAD);   /* duplicate */
    assert(parse(&r, "POST /api/settings HTTP/1.1\r\nHost: a\r\n\r\nx=1") == HTTP_BAD);   /* no Content-Length */
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 1x\r\n\r\n") == HTTP_BAD);
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 4097\r\n\r\n") == HTTP_BAD);
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 4096\r\n\r\n") == HTTP_MORE);   /* the most */
    /* the signature headers: any case, blanks trimmed, at most 64 characters, once each */
    assert(parse(&r, "POST /x HTTP/1.1\r\nx-auth:  ab12 \r\nX-Body-SHA256:\tcd34\r\nContent-Length: 0\r\n\r\n") == HTTP_READY);
    assert(!strcmp(r.x_auth, "ab12") && !strcmp(r.x_body, "cd34"));
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 0\r\n\r\n") == HTTP_READY && !r.x_auth[0] && !r.x_body[0]);
    char hdr[200];
    snprintf(hdr, sizeof hdr, "POST /x HTTP/1.1\r\nX-Auth: %065d\r\nContent-Length: 0\r\n\r\n", 0);   /* 65 digits */
    assert(parse(&r, hdr) == HTTP_READY && !strcmp(r.x_auth, "!"));
    snprintf(hdr, sizeof hdr, "POST /x HTTP/1.1\r\nX-Auth: %064d\r\nContent-Length: 0\r\n\r\n", 0);   /* 64 digits */
    assert(parse(&r, hdr) == HTTP_READY && strlen(r.x_auth) == 64);
    assert(parse(&r, "POST /x HTTP/1.1\r\nX-Auth: a\r\nX-Auth: a\r\nContent-Length: 0\r\n\r\n") == HTTP_BAD);
    /* headers arriving in pieces: parsed once, never taken for a second copy */
    http_req_init(&r);
    const char *pc = "POST /x HTTP/1.1\r\nX-Auth: ab\r\nContent-Length: 2\r\n\r\nhi";
    for (size_t i = 0; i < strlen(pc); i++) http_req_feed(&r, (const uint8_t *)pc + i, 1);
    assert(r.state == HTTP_READY && !strcmp(r.x_auth, "ab"));
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: \r\n\r\n") == HTTP_BAD);
    assert(parse(&r, "GET /x\r\n\r\n") == HTTP_BAD);
    assert(parse(&r, "GET /x HTTP/2.0\r\n\r\n") == HTTP_BAD);
    assert(parse(&r, "GETGETGET /x HTTP/1.1\r\n\r\n") == HTTP_BAD);                        /* method 9 chars */
    assert(parse(&r, "GETTING /x HTTP/1.1\r\n\r\n") == HTTP_READY);                        /* 7 chars ok */
    char longp[100]; strcpy(longp, "GET /"); memset(longp + 5, 'a', 63); strcpy(longp + 68, " HTTP/1.1\r\n\r\n");
    assert(parse(&r, longp) == HTTP_BAD);                                                  /* 64 char path */
    strcpy(longp, "GET /"); memset(longp + 5, 'a', 62); strcpy(longp + 67, " HTTP/1.1\r\n\r\n");
    assert(parse(&r, longp) == HTTP_READY && strlen(r.path) == 63);

    /* the path limit applies to the raw token, query included: a 64-char token with ?query is BAD, 63 is fine */
    strcpy(longp, "GET /"); memset(longp + 5, 'a', 56); strcpy(longp + 61, "?q=1234 HTTP/1.1\r\n\r\n");
    assert(parse(&r, longp) == HTTP_BAD);
    strcpy(longp, "GET /"); memset(longp + 5, 'a', 56); strcpy(longp + 61, "?q=123 HTTP/1.1\r\n\r\n");
    assert(parse(&r, longp) == HTTP_READY && strlen(r.path) == 57);

    /* too big */
    static char big[5001];
    memset(big, 'a', 5000); big[5000] = 0;
    http_req_init(&r);
    assert(http_req_feed(&r, (const uint8_t *)big, 5000) == HTTP_TOO_BIG);

    /* routes: / is the page (GET only); any other path goes to the app's GET or POST callback */
    size_t n = respond(&APP, "GET /nope HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 404 Not Found\r\n"); has("not found"); assert(n == strlen(out));
    respond(&APP, "DELETE / HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
    respond(&APP, "DELETE /api/x HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
    respond(&APP, "POST / HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
    respond(&APP, "GET /api/relay HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");

    n = respond(&APP, "GET / HTTP/1.1\r\n\r\n", &body, &bl);
    assert(n == strlen(out));
    expect_prefix("HTTP/1.1 200 OK\r\n");
    has("Content-Type: text/html; charset=utf-8\r\n");
    has("Content-Encoding: gzip\r\n");
    has("Content-Length: 5\r\n");
    has("Connection: close\r\n");
    has("X-Content-Type-Options: nosniff\r\n");
    has("Cache-Control: no-store\r\n");
    assert(strcmp(out + n - 4, "\r\n\r\n") == 0);
    assert(body == PAGE && bl == sizeof PAGE);

    n = respond(&APP, "GET /api/status HTTP/1.1\r\n\r\n", &body, &bl);
    assert(!strcmp(out, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 7\r\n"
                        "Connection: close\r\nX-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n\r\n{\"s\":1}"));
    assert(n == strlen(out) && bl == 0);
    respond(&APP, "GET /nonce HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 200 OK\r\n"); has("Content-Type: text/plain; charset=utf-8\r\n"); has("\r\n\r\nabc\n");

    /* POST: the callback sees the path, the headers and the body */
    respond(&APP, "POST /api/x HTTP/1.1\r\nX-Auth: 01\r\nX-Body-SHA256: 02\r\nContent-Length: 3\r\n\r\nx=Q", &body, &bl);
    expect_prefix("HTTP/1.1 200 OK\r\n"); has("\r\n\r\n{\"ok\":true,\"len\":3}");
    respond(&APP, "POST /locked HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 429 Too Many Requests\r\n"); has("Connection: close\r\n");
    respond(&APP, "POST /unauth HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 401 Unauthorized\r\n");

    parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 1x\r\n\r\n");
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 400 Bad Request\r\n"); has("Connection: close\r\n");
    http_req_init(&r); http_req_feed(&r, (const uint8_t *)big, 5000);
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 413 Payload Too Large\r\n"); has("Content-Length: ");

    /* a request still incomplete gets a 400 (documented behaviour) */
    parse(&r, "POST /api/x HTTP/1.1\r\nContent-Length: 9\r\n\r\nx=1");
    assert(r.state == HTTP_MORE);
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 400 Bad Request\r\n");

    /* an odd status becomes a plain 500; the app's own 500 keeps its message; a reply that
     * filled the scratch buffer to its last byte (possibly cut short) is a 500 */
    respond(&APP, "GET /teapot HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n"); has("internal error");
    respond(&APP, "POST /failed HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n"); has("Saving failed."); assert(!strstr(out, "internal error"));
    respond(&APP, "POST /full HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n"); assert(!strstr(out, "aaaa"));

    /* out too small for headers + body: a 500 with a short body, never cut */
    http_req_t p; parse(&p, "POST /big HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
    n = http_respond(&APP, &p, out, 400, &body, &bl);
    assert(n == strlen(out) && n <= 400);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n");
    n = http_respond(&APP, &p, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 200 OK\r\n"); assert(n > 1500);
    (void)seen;

    /* a POST may answer in plain text (POST /install/begin's "ok slot=N") */
    respond(&APP, "POST /text HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n");
    has("\r\n\r\nok slot=1\n");

    /* POST /install: handed over once its headers are in; its body may be up to 256 KB */
    assert(parse(&r, "POST /install HTTP/1.1\r\nX-Auth: ab\r\nContent-Length: 200000\r\n\r\n") == HTTP_STREAM);
    assert(r.stream_len == 200000 && r.body_len == 0 && r.body_off == r.n && !strcmp(r.x_auth, "ab"));
    uint16_t had = r.n;
    assert(http_req_feed(&r, (const uint8_t *)"abc", 3) == HTTP_STREAM && r.n == had);   /* nothing more taken */
    assert(parse(&r, "POST /install HTTP/1.1\r\nContent-Length: 5\r\n\r\nabc") == HTTP_STREAM);
    assert(r.n - r.body_off == 3 && !memcmp(r.buf + r.body_off, "abc", 3));            /* its first bytes */
    assert(parse(&r, "POST /install HTTP/1.1\r\nContent-Length: 262144\r\n\r\n") == HTTP_STREAM);
    /* a length past 256 KB is too big (413), however long the number; one that isn't a number is bad */
    assert(parse(&r, "POST /install HTTP/1.1\r\nContent-Length: 262145\r\n\r\n") == HTTP_TOO_BIG);
    respond(&APP, "POST /install HTTP/1.1\r\nContent-Length: 262145\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 413 Payload Too Large\r\n");
    assert(parse(&r, "POST /install HTTP/1.1\r\nContent-Length: 99999999999999999999999\r\n\r\n") == HTTP_TOO_BIG);
    assert(parse(&r, "POST /install HTTP/1.1\r\nContent-Length: 4294967296\r\n\r\n") == HTTP_TOO_BIG);   /* 2^32 */
    assert(parse(&r, "POST /install HTTP/1.1\r\nContent-Length: 262145x\r\n\r\n") == HTTP_BAD);
    assert(parse(&r, "POST /install HTTP/1.1\r\nContent-Length: 9999999999x\r\n\r\n") == HTTP_BAD);
    assert(parse(&r, "POST /install HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 300000\r\n\r\n") == HTTP_BAD);
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 262145\r\n\r\n") == HTTP_BAD);   /* not streamed: as before */
    assert(parse(&r, "POST /install HTTP/1.1\r\nHost: a\r\n\r\n") == HTTP_BAD);         /* no length */
    assert(parse(&r, "GET /install HTTP/1.1\r\nContent-Length: 5000\r\n\r\n") == HTTP_BAD);   /* only a POST */
    assert(parse(&r, "POST /install/begin HTTP/1.1\r\nContent-Length: 0\r\n\r\n") == HTTP_READY);
    assert(parse(&r, "POST /installx HTTP/1.1\r\nContent-Length: 5000\r\n\r\n") == HTTP_BAD);
    /* the headers and a long first piece in one feed: the buffer keeps what fits */
    static char first[5000];
    int hn = snprintf(first, sizeof first, "POST /install HTTP/1.1\r\nContent-Length: 100000\r\n\r\n");
    memset(first + hn, 'z', sizeof first - (size_t)hn);
    http_req_init(&r);
    assert(http_req_feed(&r, (const uint8_t *)first, sizeof first) == HTTP_STREAM && r.n == HTTP_REQ_MAX);
    /* a streamed request reaching http_respond is a bad request */
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 400 Bad Request\r\n");

    /* http_reply: one whole reply */
    char rep[200];
    size_t rn = http_reply(rep, sizeof rep, 200, "text/plain; charset=utf-8", "ok slot=0\n");
    assert(rn == strlen(rep) && !strncmp(rep, "HTTP/1.1 200 OK\r\n", 17));
    assert(strstr(rep, "Content-Length: 10\r\n") && strstr(rep, "\r\n\r\nok slot=0\n"));
    assert(http_reply(rep, sizeof rep, 418, "application/json", "{}") && !strncmp(rep, "HTTP/1.1 500 ", 13));
    assert(http_reply(rep, 20, 200, "text/plain", "x") == 0);

    puts("http: ok");
    return 0;
}
