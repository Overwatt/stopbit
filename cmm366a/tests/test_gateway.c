/* tests/test_gateway.c — gateway's client slots: a new client takes the slot of one that has been
 * quiet for GATEWAY_IDLE_MS (one from its own address first, then the quietest), never one with a
 * request queued or on the line, and is turned away when none can be taken; both are counted. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gateway.h"
#include "uart.h"

/* net: what gateway closes and sends, by remote port. */
static struct { int nclosed; uint16_t closed[32]; int nsent; uint16_t sent_to[32]; } N;
static net_t *the_net = (net_t *)&N;            /* gateway only passes it back to these */
bool net_send(net_t *n, uint16_t rport, const uint8_t *d, size_t len)
{
    (void)n; (void)d; (void)len;
    N.sent_to[N.nsent++ % 32] = rport;
    return true;
}
void net_close(net_t *n, uint16_t rport) { (void)n; N.closed[N.nclosed++ % 32] = rport; }

/* The controller's line: nothing ever answers; everything sent is taken. */
static int line_frames;
void     line_init(int port, uint32_t baud, int format) { (void)port; (void)baud; (void)format; }
size_t   line_read(uint8_t *d, size_t max) { (void)d; (void)max; return 0; }
size_t   line_write(const uint8_t *d, size_t n) { (void)d; line_frames++; return n; }
bool     line_tx_idle(void) { return true; }
uint32_t line_quiet_us(void) { return 1000000u; }

static cfg_t cfg;
static uint32_t now = 0xFFFF0000u;              /* wraps during the tests */

#define A 0xC0000201u                           /* 192.0.2.1 (TEST-NET-1) */
#define B 0xC0000202u
#define C 0xC0000203u
#define D 0xC0000204u
#define E 0xC0000205u

/* Two bytes of a Modbus TCP header: the client has a slot and nothing queued. */
static const uint8_t HALF[2] = {0x00, 0x01};
/* A whole read request (unit 1, FC03, 0x0007, 4 registers): queued, then on the line. */
static const uint8_t READ[12] = {0x00, 0x02, 0x00, 0x00, 0x00, 0x06, 0x01, 0x03, 0x00, 0x07, 0x00, 0x04};

static void start(void)
{
    memset(&N, 0, sizeof N);
    line_frames = 0;
    cfg_defaults(&cfg);
    gateway_init(the_net, &cfg);
}

static bool has_client(uint32_t ip)
{
    for (int i = 0; i < MB_CLIENTS; i++) {
        uint32_t a; bool w;
        if (gateway_client(i, &a, &w) && a == ip) return true;
    }
    return false;
}

static int clients(void)
{
    mb_stats_t s; uint8_t k;
    gateway_stats(&s, &k);
    return k;
}

static bool closed(uint16_t rport)
{
    for (int i = 0; i < N.nclosed; i++) if (N.closed[i] == rport) return true;
    return false;
}

static void counts(uint32_t want_turned, uint32_t want_replaced)
{
    uint32_t t, r, i;
    gateway_counts(&t, &r, &i);
    assert(t == want_turned && r == want_replaced);
}

static uint32_t idle_closed(void)
{
    uint32_t t, r, i;
    gateway_counts(&t, &r, &i);
    return i;
}

/* A full table and a 5th client while every slot has been heard from lately: turned away. */
static void test_full_recent(void)
{
    start();
    gateway_data(1001, A, HALF, 2, now);
    gateway_data(1002, B, HALF, 2, now);
    gateway_data(1003, C, HALF, 2, now);
    gateway_data(1004, D, HALF, 2, now);
    assert(clients() == 4 && N.nclosed == 0);
    gateway_data(1005, E, HALF, 2, now + GATEWAY_IDLE_MS - 1);
    assert(closed(1005) && N.nclosed == 1 && !has_client(E) && clients() == 4);
    counts(1, 0);
    /* turned away again on its next bytes: counted again */
    gateway_data(1005, E, HALF, 2, now + GATEWAY_IDLE_MS - 1);
    counts(2, 0);
}

/* The quietest slot goes to the new client once it has been quiet GATEWAY_IDLE_MS; its connection
 * is closed, and its later close changes nothing. */
static void test_takes_quietest(void)
{
    start();
    gateway_data(1001, A, HALF, 2, now);
    gateway_data(1002, B, HALF, 2, now + 1000);
    gateway_data(1003, C, HALF, 2, now + 2000);
    gateway_data(1004, D, HALF, 2, now + 3000);
    gateway_data(1005, E, HALF, 2, now + 3000 + GATEWAY_IDLE_MS);
    assert(closed(1001) && !closed(1005) && N.nclosed == 1);
    assert(has_client(E) && !has_client(A) && clients() == 4);
    counts(0, 1);
    gateway_closed(1001);                                      /* net's close of the old one */
    assert(has_client(E) && clients() == 4);
    gateway_data(1005, E, HALF, 2, now + 3001 + GATEWAY_IDLE_MS);   /* the new one goes on */
    assert(N.nclosed == 1);
    counts(0, 1);
}

/* A client's bytes keep its slot: the quiet one goes, not the oldest to have connected. */
static void test_bytes_keep_slot(void)
{
    start();
    gateway_data(1001, A, HALF, 2, now);
    gateway_data(1002, B, HALF, 2, now);
    gateway_data(1003, C, HALF, 2, now);
    gateway_data(1004, D, HALF, 2, now);
    gateway_data(1001, A, HALF, 2, now + 5000);                /* A spoke again */
    gateway_data(1005, E, HALF, 2, now + GATEWAY_IDLE_MS + 100);
    assert(has_client(A) && has_client(E) && !has_client(B) && closed(1002));
    counts(0, 1);
}

/* A new client from an address that already has a quiet slot takes that one, though another
 * address's slot is quieter. */
static void test_same_address_first(void)
{
    start();
    gateway_data(1001, B, HALF, 2, now);                       /* quietest, other address */
    gateway_data(1002, A, HALF, 2, now + 1000);                /* A's quiet one */
    gateway_data(1003, A, HALF, 2, now + 40000);               /* A's live one: not quiet enough */
    gateway_data(1004, C, HALF, 2, now + 40000);
    gateway_data(1005, A, HALF, 2, now + 40000 + 1);
    assert(closed(1002) && !closed(1001) && N.nclosed == 1);
    assert(has_client(B) && clients() == 4);
    counts(0, 1);
}

/* A slot whose request is queued or on the line is never taken, however quiet; with none to
 * take, the new client is turned away. */
static void test_busy_kept(void)
{
    start();
    gateway_data(1001, A, READ, sizeof READ, now);             /* on the line */
    gateway_data(1002, B, READ, sizeof READ, now);             /* queued behind it */
    gateway_data(1003, C, HALF, 2, now + 30000);
    gateway_data(1004, D, HALF, 2, now + 30000);
    gateway_poll(now);                                         /* A's request goes out */
    assert(line_frames == 1);
    gateway_data(1005, E, HALF, 2, now + 30000 + 1);           /* A and B busy, C and D recent */
    assert(closed(1005) && !has_client(E) && clients() == 4);
    counts(1, 0);
    gateway_data(1006, E, HALF, 2, now + 30000 + GATEWAY_IDLE_MS);   /* C quietest of the idle */
    assert(has_client(E) && !has_client(C) && closed(1003) && has_client(A) && has_client(B));
    counts(1, 1);
}

/* The new client's write permission is its own, not the slot's last owner's. */
static void test_write_permission_own(void)
{
    start();
    assert(acl_parse(&cfg.writers, "192.0.2.1 write"));
    gateway_settings(&cfg);
    gateway_data(1001, A, HALF, 2, now);
    gateway_data(1002, B, HALF, 2, now);
    gateway_data(1003, C, HALF, 2, now);
    gateway_data(1004, D, HALF, 2, now);
    gateway_data(1005, E, HALF, 2, now + GATEWAY_IDLE_MS);    /* takes A's slot (the first quietest) */
    for (int i = 0; i < MB_CLIENTS; i++) {
        uint32_t ip; bool w;
        if (gateway_client(i, &ip, &w)) assert(w == (ip == A));
    }
    assert(!has_client(A) && has_client(E));
}

/* A client silent for GATEWAY_TIMEOUT_MS is closed and its slot freed; one that spoke since isn't. */
static void test_idle_closed(void)
{
    start();
    gateway_data(1001, A, HALF, 2, now);
    gateway_data(1002, B, HALF, 2, now);
    gateway_data(1002, B, HALF, 2, now + 200000);              /* B spoke again */
    gateway_poll(now + GATEWAY_TIMEOUT_MS - 1);
    assert(N.nclosed == 0 && clients() == 2 && idle_closed() == 0);
    gateway_poll(now + GATEWAY_TIMEOUT_MS);
    assert(closed(1001) && N.nclosed == 1 && !has_client(A) && has_client(B) && clients() == 1);
    assert(idle_closed() == 1);
    counts(0, 0);
    gateway_closed(1001);                                      /* net's close of it: nothing more */
    assert(clients() == 1 && has_client(B));
    gateway_data(1003, C, HALF, 2, now + GATEWAY_TIMEOUT_MS + 1);   /* the freed slot, no replacing */
    assert(has_client(C) && clients() == 2);
    counts(0, 0);
    gateway_poll(now + 200000 + GATEWAY_TIMEOUT_MS);
    assert(closed(1002) && !has_client(B) && idle_closed() == 2);
}

/* Silent too long but with a request queued or on the line: kept until it has been answered. */
static void test_idle_busy_kept(void)
{
    start();
    gateway_data(1001, A, READ, sizeof READ, now);
    gateway_data(1002, B, READ, sizeof READ, now);
    gateway_poll(now + GATEWAY_TIMEOUT_MS);                    /* A's goes on the line; B's waits */
    assert(N.nclosed == 0 && clients() == 2);
    uint32_t t = now + GATEWAY_TIMEOUT_MS;
    for (int k = 0; k < 100 && clients() > 0; k++) gateway_poll(t += 100);   /* both time out */
    assert(clients() == 0 && closed(1001) && closed(1002) && idle_closed() == 2);
    assert(N.closed[0] == 1001 && N.closed[1] == 1002);       /* A first: its request ended first */
}

int main(void)
{
    test_full_recent();
    test_takes_quietest();
    test_bytes_keep_slot();
    test_same_address_first();
    test_busy_kept();
    test_write_permission_own();
    test_idle_closed();
    test_idle_busy_kept();
    puts("gateway: ok");
    return 0;
}
