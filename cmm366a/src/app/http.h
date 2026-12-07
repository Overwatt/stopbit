/* http.h - a tiny HTTP/1.1 server core: request parsing and routing. Pure C.
 * One request per connection; the reply always says Connection: close. */
#ifndef HTTP_H
#define HTTP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define HTTP_REQ_MAX     4096
#define HTTP_STREAM_PATH "/install"          /* a POST here is handed over after its headers */
#define HTTP_STREAM_MAX  (256u * 1024u)      /* the longest body it may announce */
typedef struct {
    uint8_t  buf[HTTP_REQ_MAX];
    uint16_t n;
    uint8_t  state;              /* HTTP_MORE, HTTP_READY, HTTP_BAD, HTTP_TOO_BIG, HTTP_STREAM */
    char     method[8], path[64];
    char     x_auth[65], x_body[65];   /* X-Auth, X-Body-SHA256: "" absent; "!" longer than 64 */
    uint16_t body_off, body_len;
    uint32_t stream_len;         /* HTTP_STREAM: Content-Length; its first bytes are buf[body_off..n) */
} http_req_t;
enum { HTTP_MORE, HTTP_READY, HTTP_BAD, HTTP_TOO_BIG, HTTP_STREAM };
void http_req_init(http_req_t *r);
/* Returns the state. HTTP_STREAM: a POST to HTTP_STREAM_PATH whose headers are in; nothing more
 * is taken, and the caller hands the body on as it arrives. HTTP_TOO_BIG: more than fits, or
 * such a POST whose Content-Length is past HTTP_STREAM_MAX (http_respond answers 413). */
int  http_req_feed(http_req_t *r, const uint8_t *d, size_t n);
/* Form body field (application/x-www-form-urlencoded), %-decoded; false if absent. */
bool http_form_get(const http_req_t *r, const char *name, char *out, size_t outlen);
/* What the app supplies for routing. GET / is the page; any other GET goes to get (*text set:
 * a text/plain reply, else JSON), any POST to post (*text set: a text/plain reply too). Both return the HTTP status (200, 400,
 * 401, 403, 404, 405, 409, 413, 429, 500 or 503) with the body in out; an unknown path is
 * their 404. */
typedef struct {
    const uint8_t *page; size_t page_len;                            /* GET /: gzip'd index.html */
    int (*get)(void *ctx, const char *path, char *out, size_t outlen, bool *text);
    int (*post)(void *ctx, const http_req_t *r, char *out, size_t outlen, bool *text);
    void *ctx;
} http_app_t;
/* Build the whole reply into out (headers + body), except for GET / where only the headers go
 * into out and *body and *body_len point at the page (sent after). Returns the header+body length. */
size_t http_respond(const http_app_t *app, const http_req_t *r, char *out, size_t outlen,
                    const uint8_t **body, size_t *body_len);

/* One whole reply, headers and body, into out: code (an unknown one is sent as 500), the
 * content type, the body. Returns its length, or 0 if it doesn't fit. */
size_t http_reply(char *out, size_t outlen, int code, const char *ctype, const char *body);
#endif
