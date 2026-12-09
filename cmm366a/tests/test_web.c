/* test_web.c — src/app/web.c's install requests, over a fake net and a fake flash (fwup.c and
 * slots.c run for real): the deferred begin reply, an image streamed in pieces, a client that
 * goes mid-upload, the stall, the relay, the restart and the refusals while it is pending.
 * Requests are signed as tools/stopbitlib.py signs them, with nonces from GET /nonce. The rest
 * of the unit (board, gateway, MQTT, Home Assistant) is stubbed. */
#include "web.h"
#include "board.h"
#include "gateway.h"
#include "rng.h"
#include "settings.h"
#include "sha256.h"
#include "uart.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RESTART_MS 1500                   /* web.c's: an install's reply has this long to go */

/* ---- the rest of the unit ---- */
static uint32_t T = 1000;                 /* the clock, moved by hand */
uint32_t board_ms(void) { return T; }
uint32_t board_bkp_read(int i) { return i == BKP_CRASHES ? 2 : 0; }
bool rng_bytes(uint8_t *d, size_t n) { static uint8_t k; for (size_t i = 0; i < n; i++) d[i] = (uint8_t)(k++ * 37 + 1); return true; }
settings_save_t settings_save(const cfg_t *c) { (void)c; return SETTINGS_SAVED; }
void gateway_stats(mb_stats_t *s, uint8_t *n) { memset(s, 0, sizeof *s); *n = 0; }
void gateway_counts(uint32_t *t, uint32_t *r, uint32_t *i) { *t = 3; *r = 2; *i = 4; }
bool gateway_client(int i, uint32_t *ip, bool *w) { (void)i; (void)ip; (void)w; return false; }
bool gateway_alarm(void) { return false; }
void gateway_link(uint32_t t, bool *known, bool *online) { (void)t; *known = *online = false; }
void mqtt_status(const mqtt_t *m, uint32_t t, mqtt_status_t *s) { (void)m; (void)t; memset(s, 0, sizeof *s); }
const char *mqtt_state_text(int s) { (void)s; return "off"; }
const char *mqtt_why_text(int w) { (void)w; return ""; }
void ha_progress(const ha_t *h, unsigned *sent, unsigned *total) { (void)h; *sent = *total = 0; }
const char *inputs_use_text(uint8_t u) { (void)u; return "off"; }
bool inputs_active(const inputs_t *s, int i) { (void)s; (void)i; return false; }
uint32_t mod_uart_errors(void) { return 0; }
uint32_t line_errors(void) { return 0; }

/* ---- net: what web.c queued for each client, and the room it finds ---- */
static struct { uint16_t rport; char out[2048]; size_t n; } cl[8];
static size_t room;
static int client(uint16_t rport)
{
    for (int i = 0; i < 8; i++) if (cl[i].rport == rport) return i;
    for (int i = 0; i < 8; i++) if (!cl[i].rport) { cl[i].rport = rport; return i; }
    assert(0);
    return -1;
}
void net_status(const net_t *n, net_status_t *s) { (void)n; memset(s, 0, sizeof *s); }
size_t net_room(const net_t *n) { (void)n; return room; }
bool net_send(net_t *n, uint16_t rport, const uint8_t *d, size_t len)
{
    (void)n;
    int c = client(rport);
    if (len > sizeof cl[c].out - 1 - cl[c].n) len = sizeof cl[c].out - 1 - cl[c].n;
    memcpy(cl[c].out + cl[c].n, d, len);
    cl[c].n += len;
    cl[c].out[cl[c].n] = 0;
    return true;
}
void net_close(net_t *n, uint16_t rport) { (void)n; (void)rport; }
void net_finish(net_t *n, uint16_t rport) { (void)n; (void)rport; }
static const char *reply(uint16_t rport) { return cl[client(rport)].out; }
static void gone(uint16_t rport)          /* the client closes; its record here is cleared */
{
    web_closed(rport);
    memset(&cl[client(rport)], 0, sizeof cl[0]);
}

/* ---- flash: programming only clears bits, as on the chip ---- */
static uint8_t fl[FLASH_SIZE];
static int fail_erase = -1;               /* erasing this sector fails */
static bool er(void *ctx, int s)
{
    (void)ctx;
    if (s == fail_erase) return false;
    memset(fl + (sector_addr(s) - FLASH_ADDR), 0xFF, sector_size(s));
    return true;
}
static bool pr(void *ctx, uint32_t addr, const void *d, size_t n)
{
    (void)ctx;
    const uint8_t *b = d;
    for (size_t i = 0; i < n; i++) fl[addr - FLASH_ADDR + i] &= b[i];
    return true;
}
static const flash_io_t io = {fl, er, pr, NULL};

static uint8_t img[SLOT_IMAGE_MAX];
static void make(int s, uint32_t size, const char *v, uint8_t seed)   /* img: an app for slot s */
{
    for (uint32_t i = 0; i < size; i++) img[i] = (uint8_t)(i * 31 + seed);
    fw_id_t id = {FW_ID_MAGIC_APP, slot_addr(s), {0}, slot_addr(s) + size};
    strncpy(id.version, v, sizeof id.version - 1);
    memcpy(img + FW_ID_OFFSET, &id, sizeof id);
}
static void sha_hex(const void *d, size_t n, char out[65])
{
    uint8_t h[32];
    sha256_t c;
    sha256_init(&c);
    sha256_update(&c, d, n);
    sha256_final(&c, h);
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", h[i]);
}
static void installed(int s, uint32_t size, uint32_t seq)   /* img's first size bytes, recorded and confirmed */
{
    memset(fl + (slot_rec_addr(s) - FLASH_ADDR), 0xFF, 16 * 1024);
    memcpy(fl + (slot_addr(s) - FLASH_ADDR), img, size);
    slot_rec_t rec = {SLOT_MAGIC, seq, size, {0}, {0}};
    sha256_t c;
    sha256_init(&c);
    sha256_update(&c, img, size);
    sha256_final(&c, rec.sha);
    memcpy(rec.version, ((const fw_id_t *)(img + FW_ID_OFFSET))->version, sizeof rec.version);
    memcpy(fl + (slot_rec_addr(s) - FLASH_ADDR), &rec, sizeof rec);
    memset(fl + (slot_rec_addr(s) + SLOT_CONFIRMED - FLASH_ADDR), 0, 4);
}

/* ---- the unit: running slot A, confirmed ---- */
static net_t net;
static cfg_t cfg;
static mqtt_t mq;
static poll_t pl;
static ha_t ha;
static relay_t rl;
static inputs_t inp;
static web_ident_t ident = {"cmm366a-1d7a95", "(mac)", 7, false, "ldr-1", "normal"};
static fwup_t fw;

static void start(void)
{
    memset(cl, 0, sizeof cl);
    room = NET_TXBUF;
    memset(&rl, 0, sizeof rl);
    memset(fl, 0xFF, sizeof fl);
    make(0, 5000, "old-1", 1);
    installed(0, 5000, 1);
    fwup_init(&fw, &io, 0);
    for (int i = 0; i < 32; i++) cfg.web_key[i] = (uint8_t)(i + 1);
    web_init(&net, &cfg, &mq, &pl, &ha, &rl, &inp, &ident, &fw, NULL, NULL);
}
static void pass(void) { web_poll(T); fwup_poll(&fw, true, T); }   /* main's order */

/* ---- requests ---- */
static void say(uint16_t rport, const void *d, size_t n) { web_data(rport, d, n, T); }
static void get_nonce(char n[33])         /* GET /nonce; web_poll only, so fwup doesn't move */
{
    say(60000, "GET /nonce HTTP/1.1\r\n\r\n", 23);
    web_poll(T);
    const char *b = strstr(reply(60000), "\r\n\r\n");
    assert(b && strstr(reply(60000), "200 OK"));
    memcpy(n, b + 4, 32);
    n[32] = 0;
    gone(60000);
}
/* X-Auth: HMAC(key, nonce "\n" "POST " path "\n" X-Body-SHA256), signed with nonce, or with a
 * fresh one if nonce is NULL. */
static void sign(const char *nonce, const char *path, const char *body_hex, char auth[65])
{
    char n[33], m[256];
    if (nonce) strcpy(n, nonce); else get_nonce(n);
    int k = snprintf(m, sizeof m, "%s\nPOST %s\n%s", n, path, body_hex);
    uint8_t h[32];
    hmac_sha256(cfg.web_key, m, (size_t)k, NULL, 0, h);
    for (int i = 0; i < 32; i++) snprintf(auth + 2 * i, 3, "%02x", h[i]);
}
static void post(uint16_t rport, const char *path, const char *body, const char *nonce)
{
    char bh[65], auth[65], r[512];
    sha_hex(body, strlen(body), bh);
    sign(nonce, path, bh, auth);
    int k = snprintf(r, sizeof r, "POST %s HTTP/1.1\r\nContent-Length: %zu\r\nX-Auth: %s\r\nX-Body-SHA256: %s\r\n\r\n%s",
                     path, strlen(body), auth, bh, body);
    say(rport, r, (size_t)k);
}
/* POST /install for img's first size bytes: the headers and the first `with` of them, in one piece. */
static void install(uint16_t rport, uint32_t size, size_t with, const char *nonce)
{
    static char r[512 + SLOT_IMAGE_MAX];
    char bh[65], auth[65];
    sha_hex(img, size, bh);
    sign(nonce, "/install", bh, auth);
    int k = snprintf(r, 512, "POST /install HTTP/1.1\r\nContent-Length: %u\r\nX-Auth: %s\r\nX-Body-SHA256: %s\r\n\r\n",
                     (unsigned)size, auth, bh);
    memcpy(r + k, img, with);
    say(rport, r, (size_t)k + with);
}
static void begin_ready(void)             /* /install/begin, answered: slot B erased */
{
    post(1, "/install/begin", "", NULL);
    for (int i = 0; i < 10 && !reply(1)[0]; i++) pass();
    assert(strstr(reply(1), "\r\n\r\nok slot=1\n") && fw.state == FWUP_READY);
    gone(1);
}
static bool says(uint16_t rport, const char *status, const char *text)
{
    const char *r = reply(rport);
    if (strstr(r, status) && strstr(r, text)) return true;
    printf("client %u: want %s, %s; got:\n%s\n", rport, status, text, r);
    return false;
}

/* ---- the deferred begin reply ---- */
static void t_begin(void)
{
    start();
    post(2, "/install/begin", "", NULL);
    web_poll(T);
    assert(fw.state == FWUP_ERASE && !reply(2)[0]);
    T += 15000;                                    /* past the 10 s a request may take to arrive */
    web_poll(T);
    assert(!reply(2)[0]);
    for (int i = 0; i < 2; i++) { fwup_poll(&fw, true, T); web_poll(T); assert(!reply(2)[0]); }   /* B's record, sector 6 */
    fwup_poll(&fw, true, T);                       /* sector 7, the last */
    web_poll(T);
    assert(fw.state == FWUP_READY && says(2, "200 OK", "\r\n\r\nok slot=1\n") && strstr(reply(2), "text/plain"));
    gone(2);

    start();                                       /* an erase fails: 500 */
    fail_erase = 6;
    post(3, "/install/begin", "", NULL);
    for (int i = 0; i < 10 && !reply(3)[0]; i++) pass();
    assert(says(3, "500 Internal", "Writing the flash failed.") && fw.state == FWUP_IDLE);
    fail_erase = -1;
    gone(3);

    start();                                       /* an install started before the answer: erased all the same */
    post(4, "/install/begin", "", NULL);
    web_poll(T);
    char n[33];
    get_nonce(n);
    for (int i = 0; i < 3; i++) fwup_poll(&fw, true, T);
    make(1, 9001, "new-2", 2);
    install(5, 9001, 100, n);
    assert(fw.state == FWUP_WRITE);
    web_poll(T);
    assert(says(4, "200 OK", "\r\n\r\nok slot=1\n"));
}

/* ---- the image as it arrives ---- */
static void t_stream(void)
{
    start();                                       /* 100 bytes with the headers, then 1000 at a time */
    begin_ready();
    make(1, 9001, "new-2", 2);
    install(6, 9001, 100, NULL);
    assert(fw.state == FWUP_WRITE && fw.got == 100);
    for (uint32_t at = 100; at < 9001; at += 1000) {
        web_poll(T);
        assert(!reply(6)[0]);
        say(6, img + at, 9001 - at < 1000 ? 9001 - at : 1000);
    }
    web_poll(T);
    assert(says(6, "200 OK", "\r\n\r\nok slot=1\n") && fw.info[1].intact && fw.info[1].rec.seq == 2);
    gone(6);

    start();                                       /* all in one piece, past the 4 KB request buffer */
    begin_ready();
    make(1, 9001, "one-piece", 3);
    install(7, 9001, 9001, NULL);
    web_poll(T);
    assert(says(7, "200 OK", "\r\n\r\nok slot=1\n") && !strcmp(fw.info[1].rec.version, "one-piece"));
}

/* ---- a client that goes; the stall; the relay ---- */
static void t_dropped(void)
{
    start();                                       /* gone mid-upload: dropped, no record */
    begin_ready();
    make(1, 9001, "new-2", 2);
    install(8, 9001, 50, NULL);
    assert(fw.state == FWUP_WRITE);
    gone(8);
    assert(fw.state == FWUP_IDLE && !fw.info[1].recorded);

    start();                                       /* the body stops: 400 after 30 s */
    begin_ready();
    install(9, 9001, 50, NULL);
    T += FWUP_STALL_MS - 1;
    pass();
    assert(!reply(9)[0] && fw.state == FWUP_WRITE);
    T += 1;
    pass();
    pass();
    assert(says(9, "400 Bad Request", "The image stopped arriving.") && fw.state == FWUP_IDLE);

    start();                                       /* the relay switched on after begin: 409, still ready */
    begin_ready();
    rl.on = true;
    install(10, 9001, 50, NULL);
    web_poll(T);
    assert(says(10, "409 Conflict", "The relay is on") && fw.state == FWUP_READY);
}

/* ---- the restart, and the refusals while it is pending ---- */
static void t_restart(void)
{
    start();                                       /* the 1.5 s run from the reply's queuing */
    begin_ready();
    make(1, 9001, "new-2", 2);
    char n[33], m[33], sha[65], body[80];
    get_nonce(n);
    room = 0;                                      /* another client's page fills the queue */
    install(11, 9001, 9001, n);
    web_poll(T);
    assert(!reply(11)[0]);
    T += 5000;
    web_poll(T);
    assert(!reply(11)[0] && !web_restart_due(T));
    room = NET_TXBUF;
    web_poll(T);
    assert(says(11, "200 OK", "\r\n\r\nok slot=1\n"));
    assert(!web_restart_due(T + RESTART_MS - 1) && web_restart_due(T + RESTART_MS));
    /* once due, due until the restart: the relay may hold it past 24.8 days (2^31 ms) */
    assert(web_restart_due(T + RESTART_MS + 0x80000000u) && web_restart_due(T + RESTART_MS + 0xFFFFFFF0u));
    gone(11);

    get_nonce(n);                                  /* pending: refused before the gate, the nonce kept */
    post(12, "/install/begin", "", n);
    install(13, 9001, 50, n);
    sha_hex(img, 9001, sha);
    snprintf(body, sizeof body, "sha=%s", sha);
    post(14, "/rollback", body, n);
    web_poll(T);
    assert(says(12, "409 Conflict", "The unit is restarting.") && says(13, "409 Conflict", "The unit is restarting."));
    assert(says(14, "409 Conflict", "The unit is restarting.") && fw.state == FWUP_IDLE);
    gone(12);
    gone(13);
    gone(14);
    get_nonce(m);
    assert(!strcmp(n, m));
    rl.on = true;                                  /* the restart waits for the relay (main) */
    post(12, "/install/begin", "", n);
    web_poll(T);
    assert(says(12, "409 Conflict", "The unit restarts once the relay is off."));

    start();                                       /* the client goes before its reply: the outcome's time */
    begin_ready();
    make(1, 9001, "new-3", 5);
    get_nonce(n);
    room = 0;
    install(15, 9001, 9001, n);
    web_poll(T);
    gone(15);
    assert(!web_restart_due(T + RESTART_MS - 1) && web_restart_due(T + RESTART_MS));

    start();                                       /* rollback to a kept slot B */
    make(1, 7000, "kept-0", 4);
    installed(1, 7000, 3);
    fwup_init(&fw, &io, 0);
    sha_hex(img, 7000, sha);
    snprintf(body, sizeof body, "sha=%s\n", sha);
    post(16, "/rollback", body, NULL);
    web_poll(T);
    assert(says(16, "200 OK", "\r\n\r\nok slot=1\n") && fw.info[0].dropped);
    assert(!web_restart_due(T + RESTART_MS - 1) && web_restart_due(T + RESTART_MS));
}

/* ---- what the unit reports ---- */
static void t_status(void)
{
    start();
    say(17, "GET /status HTTP/1.1\r\n\r\n", 24);
    say(18, "GET /api/status HTTP/1.1\r\n\r\n", 28);
    say(19, "GET /api/library HTTP/1.1\r\n\r\n", 29);
    web_poll(T);
    assert(says(17, "200 OK", "\"running_slot\":0,\"slots\":[{\"valid\":true,\"seq\":1,\"version\":\"old-1\","));
    assert(says(17, "200 OK", "\"crashes\":2,\"start\":\"normal\",\"loader\":\"ldr-1\"}"));
    assert(says(18, "200 OK", "\"host\":\"cmm366a-1d7a95\",\"slot\":0,\"trial\":false,\"serial\":[0,0],"));
    assert(says(18, "200 OK", "\"busy\":0,\"refused\":0,\"turned_away\":3,\"replaced\":2,\"idle_closed\":4,\"last_ms\":0,"));
    assert(says(19, "200 OK", "{\"spaces\":2,\"job\":\"idle\",\"percent\":0,\"images\":[{\"version\":\"old-1\","));
}

int main(void)
{
    t_begin();
    t_stream();
    t_dropped();
    t_restart();
    t_status();
    puts("ok");
    return 0;
}
