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

static void status_json(void *c, char *o, size_t n) { (void)c; snprintf(o, n, "{\"s\":1}"); }
static void settings_json(void *c, char *o, size_t n) { (void)c; snprintf(o, n, "{\"t\":2}"); }
static int post_settings(void *c, const http_req_t *r, char *o, size_t n)
{
    (void)c; char v[32];
    if (!http_form_get(r, "x", v, sizeof v)) { snprintf(o, n, "{\"ok\":false}"); return 400; }
    snprintf(o, n, "{\"ok\":true,\"x\":\"%s\"}", v); return 200;
}
static int post_password(void *c, const http_req_t *r, char *o, size_t n) { (void)c; (void)r; snprintf(o, n, "{\"ok\":false}"); return 429; }
static int big_post(void *c, const http_req_t *r, char *o, size_t n) { (void)c; (void)r; (void)n; memset(o, 'a', 1500); o[1500] = 0; return 200; }

static int odd_post(void *c, const http_req_t *r, char *o, size_t n) { (void)c; (void)r; snprintf(o, n, "{}"); return 418; }
static int failed_post(void *c, const http_req_t *r, char *o, size_t n) { (void)c; (void)r; snprintf(o, n, "{\"ok\":false,\"error\":\"Saving failed.\"}"); return 500; }
static int full_post(void *c, const http_req_t *r, char *o, size_t n) { (void)c; (void)r; memset(o, 'a', n - 1); o[n - 1] = 0; return 200; }
static const uint8_t PAGE[5] = {0x1f, 0x8b, 8, 0, 9};
static const http_app_t APP = { status_json, settings_json, post_settings, post_password, PAGE, sizeof PAGE, 0 };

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
    assert(parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 2049\r\n\r\n") == HTTP_BAD);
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
    static char big[3001];
    memset(big, 'a', 3000); big[3000] = 0;
    http_req_init(&r);
    assert(http_req_feed(&r, (const uint8_t *)big, 3000) == HTTP_TOO_BIG);

    /* routes */
    size_t n = respond(&APP, "GET /nope HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 404 Not Found\r\n"); assert(n == strlen(out));
    respond(&APP, "DELETE / HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
    respond(&APP, "POST /api/status HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");
    respond(&APP, "GET /api/password HTTP/1.1\r\n\r\n", &body, &bl);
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
    respond(&APP, "GET /api/settings HTTP/1.1\r\n\r\n", &body, &bl);
    has("\r\n\r\n{\"t\":2}");

    respond(&APP, "POST /api/settings HTTP/1.1\r\nContent-Length: 3\r\n\r\nx=Q", &body, &bl);
    expect_prefix("HTTP/1.1 200 OK\r\n"); has("\r\n\r\n{\"ok\":true,\"x\":\"Q\"}");
    respond(&APP, "POST /api/password HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 429 Too Many Requests\r\n"); has("Connection: close\r\n");

    parse(&r, "POST /x HTTP/1.1\r\nContent-Length: 1x\r\n\r\n");
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 400 Bad Request\r\n"); has("Connection: close\r\n");
    http_req_init(&r); http_req_feed(&r, (const uint8_t *)big, 3000);
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 413 Payload Too Large\r\n"); has("Content-Length: ");

    /* a request still incomplete gets a 400 (documented behaviour) */
    parse(&r, "POST /api/settings HTTP/1.1\r\nContent-Length: 9\r\n\r\nx=1");
    assert(r.state == HTTP_MORE);
    http_respond(&APP, &r, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 400 Bad Request\r\n");

    /* callback codes outside the list become a plain 500, and a callback that filled the scratch
     * buffer to its last byte (possibly cut short) also gets a 500 */
    http_app_t app3 = APP; app3.post_settings = odd_post;
    http_req_t q; parse(&q, "POST /api/settings HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
    http_respond(&app3, &q, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n");
    app3.post_settings = failed_post;                   /* the app's own 500 keeps its message */
    http_respond(&app3, &q, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n"); has("Saving failed."); assert(!strstr(out, "internal error"));
    app3.post_settings = full_post;
    http_respond(&app3, &q, out, sizeof out, &body, &bl);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n"); assert(!strstr(out, "aaaa"));

    /* out too small for headers + body -> 500 with a short body, never truncated */
    http_app_t app2 = APP; app2.post_settings = big_post;
    http_req_t p; parse(&p, "POST /api/settings HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
    n = http_respond(&app2, &p, out, 400, &body, &bl);   /* the callback fills 1536 bytes */
    assert(n == strlen(out) && n <= 400);
    expect_prefix("HTTP/1.1 500 Internal Server Error\r\n");
    n = http_respond(&app2, &p, out, sizeof out, &body, &bl);   /* roomy out: whole body */
    expect_prefix("HTTP/1.1 200 OK\r\n"); assert(n > 1500);

    /* /api/relay: 404 without a handler (the struct's last member); with one, POST only.
     * The stub post_password (429) stands in for the handler. */
    respond(&APP, "POST /api/relay HTTP/1.1\r\nContent-Length: 3\r\n\r\nx=1", &body, &bl);
    expect_prefix("HTTP/1.1 404 Not Found\r\n");
    http_app_t app_relay = APP; app_relay.post_relay = post_password;
    respond(&app_relay, "POST /api/relay HTTP/1.1\r\nContent-Length: 3\r\n\r\nx=1", &body, &bl);
    expect_prefix("HTTP/1.1 429 Too Many Requests\r\n");
    respond(&app_relay, "GET /api/relay HTTP/1.1\r\n\r\n", &body, &bl);
    expect_prefix("HTTP/1.1 405 Method Not Allowed\r\n");

    puts("http: ok");
    return 0;
}
