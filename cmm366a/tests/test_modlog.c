/* Host test for the module trace and its scrubber (src/app/modlog.c): no secret ever enters the
 * ring, however the bytes are split; the scrubber finds the same payloads as at.c. */
#include "modlog.h"
#include "at.h"
#include "net.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const SECRETS[] = {"s3cretPW", "An0therPW", "Wh0leKey"};
#define NSECRETS (sizeof SECRETS / sizeof SECRETS[0])

static modlog_t m;
static void nop(void *ctx, const at_event_t *e) { (void)ctx; (void)e; }

/* The printed text, oldest first. */
static char text[MODLOG_SIZE + 1];
static size_t text_n;
static void out(void *ctx, const char *s, size_t n)
{
    (void)ctx;
    assert(text_n + n <= MODLOG_SIZE);
    memcpy(text + text_n, s, n);
    text_n += n;
}
static const char *printed(void)
{
    text_n = 0;
    modlog_print(&m, out, NULL);
    text[text_n] = 0;
    return text;
}

static bool mem_has(const void *hay, size_t hn, const char *needle)
{
    size_t k = strlen(needle);
    for (size_t i = 0; i + k <= hn; i++)
        if (!memcmp((const char *)hay + i, needle, k)) return true;
    return false;
}
/* No secret anywhere in the ring (all of it, recorded or not) or in the printed text. */
static void clean(void)
{
    printed();
    for (size_t s = 0; s < NSECRETS; s++) {
        assert(!mem_has(m.ring, sizeof m.ring, SECRETS[s]));
        assert(!strstr(text, SECRETS[s]));
    }
}

#define EXPECT_TEXT(want) do { if (strcmp(printed(), want)) { printf("line %d: got [%s]\n", __LINE__, text); abort(); } } while (0)
static void tx(const char *s) { modlog_tx(&m, (const uint8_t *)s, strlen(s)); }
static void rx(const char *s) { modlog_rx(&m, (const uint8_t *)s, strlen(s)); }
static void rx_split(const char *s, size_t n, const size_t *cuts, size_t ncuts)
{
    size_t at = 0;
    for (size_t i = 0; i <= ncuts; i++) {
        size_t end = i < ncuts ? cuts[i] : n;
        modlog_rx(&m, (const uint8_t *)s + at, end - at);
        at = end;
    }
}

static const char WJAP[] = "AT+WJAP=TestNet,s3cretPW\r";
static const char ECHO[] = "AT+WJAP=TestNet,s3cretPW\r\nOK\r\n";
static const char BODY[] = "POST /api/password HTTP/1.1\r\nContent-Length: 50\r\n\r\n"
                           "password=Wh0leKey&new=An0therPW&new2=An0therPW+x\r\n";
static char sock[512];      /* a SOCKET header, BODY as its payload, then a CLOSED line */
static size_t sock_n;

int main(void)
{
    sock_n = (size_t)snprintf(sock, sizeof sock, "+CIPEVENT:SOCKET,0,49152,%zu,%s+CIPEVENT:CLIENT,CLOSED,192.0.2.7,49152\r\n",
                              strlen(BODY), BODY);

    /* TX: commands as they are, WJAP hidden, payloads as their length */
    modlog_init(&m);
    static const char REPLY[] = "HTTP/1.1 200 OK\r\n\r\n{\"ok\":true}", BIN[] = "AT\x01\x02 binary that starts like a command";
    char want[256];
    tx("AT+WEVENT=ON\r");
    tx(WJAP);
    tx(REPLY);
    tx(BIN);
    tx("AT+CIPSEND=1,49152,11\r");
    tx("");
    clean();
    snprintf(want, sizeof want, "\r\nTX AT+WEVENT=ON\\rAT+WJAP=<hidden>\\r<%zu bytes><%zu bytes>AT+CIPSEND=1,49152,11\\r",
             strlen(REPLY), strlen(BIN));
    assert(!strcmp(printed(), want));

    /* TX: a payload that happens to start with "AT" and is all text is still a payload */
    modlog_init(&m);
    tx("ATtached: password=s3cretPW&x=1");
    clean();
    assert(!strcmp(text, "\r\nTX <31 bytes>"));

    /* TX: a WJAP command split into two writes anywhere still shows nothing */
    for (size_t cut = 0; cut <= strlen(WJAP); cut++) {
        modlog_init(&m);
        modlog_tx(&m, (const uint8_t *)WJAP, cut);
        modlog_tx(&m, (const uint8_t *)WJAP + cut, strlen(WJAP) - cut);
        clean();
        assert(!strstr(text, "TestNet"));
    }

    /* RX: the echo, whole, then split at every byte position, then byte by byte */
    modlog_init(&m);
    rx(ECHO);
    clean();
    assert(!strcmp(printed(), "\r\nRX AT+WJAP=<hidden>\\r\\nOK\\r\\n"));
    for (size_t cut = 0; cut <= strlen(ECHO); cut++) {
        modlog_init(&m);
        rx_split(ECHO, strlen(ECHO), &cut, 1);
        clean();
        assert(!strcmp(text, "\r\nRX AT+WJAP=<hidden>\\r\\nOK\\r\\n"));
    }
    for (size_t a = 0; a <= strlen(ECHO); a++)
        for (size_t b = a; b <= strlen(ECHO); b++) {
            size_t cuts[2] = {a, b};
            modlog_init(&m);
            rx_split(ECHO, strlen(ECHO), cuts, 2);
            clean();
            assert(!strcmp(text, "\r\nRX AT+WJAP=<hidden>\\r\\nOK\\r\\n"));
        }
    modlog_init(&m);
    for (size_t i = 0; i < strlen(ECHO); i++) modlog_rx(&m, (const uint8_t *)ECHO + i, 1);
    clean();
    assert(!strcmp(text, "\r\nRX AT+WJAP=<hidden>\\r\\nOK\\r\\n"));
    /* the broker's echoed CIPSTART=3: host and port hidden, whole, split everywhere, byte by byte */
    {
        static const char E3[] = "AT+CIPSTART=3,tcp_client,192.0.2.50,18830\r\r\nOK\r\n";
        modlog_init(&m);
        rx(E3);
        clean();
        assert(strstr(text, "AT+CIPSTART=3,<hidden>") && !strstr(text, "192.0.2") && !strstr(text, "18830") && !strstr(text, "tcp_client"));
        assert(strstr(text, "OK"));
        char whole[MODLOG_SIZE + 1];
        snprintf(whole, sizeof whole, "%s", text);
        for (size_t cut = 0; cut <= strlen(E3); cut++) {
            modlog_init(&m);
            rx_split(E3, strlen(E3), &cut, 1);
            clean();
            assert(!strcmp(text, whole));
        }
        modlog_init(&m);
        for (size_t i = 0; i < strlen(E3); i++) modlog_rx(&m, (const uint8_t *)E3 + i, 1);
        clean();
        assert(!strcmp(text, whole));
        modlog_init(&m);
        rx("AT+CIPSTART=2,tcp_client,x\r\n");               /* another id isn't the broker's */
        clean();
        assert(strstr(text, "tcp_client"));
    }
    /* the marker anywhere in a line, and a near miss that isn't one */
    modlog_init(&m);
    rx("+ECHO:WWJAP=TestNet,s3cretPW\r\nWJAP TestNet\r\n");
    clean();
    assert(!strcmp(text, "\r\nRX +ECHO:WWJAP=<hidden>\\r\\nWJAP TestNet\\r\\n"));

    /* RX: socket data holding the web passwords, whole, split at every position (two and three
     * pieces), byte by byte: the header stays, the payload is its length */
    snprintf(want, sizeof want, "\r\nRX +CIPEVENT:SOCKET,0,49152,%zu,<%zu bytes>+CIPEVENT:CLIENT,CLOSED,192.0.2.7,49152\\r\\n",
             strlen(BODY), strlen(BODY));
    modlog_init(&m);
    rx_split(sock, sock_n, NULL, 0);
    clean();
    assert(!strcmp(text, want));
    for (size_t a = 0; a <= sock_n; a++) {
        modlog_init(&m);
        rx_split(sock, sock_n, &a, 1);
        clean();
        assert(!strcmp(text, want));
        for (size_t b = a; b <= sock_n; b += 7) {
            size_t cuts[2] = {a, b};
            modlog_init(&m);
            rx_split(sock, sock_n, cuts, 2);
            clean();
            assert(!strcmp(text, want));
        }
    }
    modlog_init(&m);
    for (size_t i = 0; i < sock_n; i++) modlog_rx(&m, (const uint8_t *)sock + i, 1);
    clean();
    assert(!strcmp(text, want));
    /* the header right after the send prompt, as at.c takes it */
    modlog_init(&m);
    rx(">");
    rx(sock);
    clean();
    assert(!strncmp(text, "\r\nRX >+CIPEVENT:SOCKET,0,49152,", 31));
    /* not headers: not at a line start, a zero length, a 6-digit field; the line is kept */
    modlog_init(&m);
    rx("x+CIPEVENT:SOCKET,0,49152,5,abcde\r\n+CIPEVENT:SOCKET,0,49152,0,abc\r\n+CIPEVENT:SOCKET,000000,1,5,abcde\r\n");
    printed();
    assert(strstr(text, "x+CIPEVENT:SOCKET,0,49152,5,abcde\\r\\n") && strstr(text, ",0,abc\\r\\n") &&
           strstr(text, ",000000,1,5,abcde\\r\\n") && !modlog_rx_in_data(&m));

    /* TX and RX interleaved: each keeps its own state */
    modlog_init(&m);
    rx("AT+WJAP=TestNet,s3c");
    tx("AT+WJAPS\r");
    rx("retPW\r\n+CIPEVENT:SOCKET,1,49153,20,password=s3cretPW");
    tx("AT\r");
    rx("&x=\r\nOK\r\n");
    clean();
    assert(!strcmp(text, "\r\nRX AT+WJAP=<hidden>\r\nTX AT+WJAPS\\r\r\nRX \\r\\n+CIPEVENT:SOCKET,1,49153,20,<20 bytes>"
                         "\r\nTX AT\\r\r\nRX \\r\\nOK\\r\\n"));

    /* controls show escaped */
    modlog_init(&m);
    rx("a\x01\xff" "b");
    assert(!strcmp(printed(), "\r\nRX a\\x01\\xffb"));

    /* a reset (the module off, or at.c giving up on DATA) ends a payload; what follows is a line.
     * Text being hidden stays hidden to the line end. */
    modlog_init(&m);
    rx("+CIPEVENT:SOCKET,0,49152,100,password=Wh0leKey");
    assert(modlog_rx_in_data(&m));
    modlog_rx_reset(&m);
    assert(!modlog_rx_in_data(&m));
    rx("OK\r\n");
    rx("AT+WJAP=TestNet,s3c");
    modlog_rx_reset(&m);
    rx("retPW\r\nOK\r\n");
    clean();
    assert(!strcmp(text, "\r\nRX +CIPEVENT:SOCKET,0,49152,100,<100 bytes>OK\\r\\nAT+WJAP=<hidden>\\r\\nOK\\r\\n"));

    /* the broker's socket (id 3): its client-form header, its payload as a count; its host hidden */
    modlog_init(&m);
    static const char connack[] = "+CIPEVENT:SOCKET,3,4, \x02\x00\x00\r\nOK\r\n";
    modlog_rx(&m, (const uint8_t *)connack, sizeof connack - 1);
    tx("AT+CIPSTART=3,tcp_client,broker.example,1883\r");
    tx("AT+CIPSEND=3,74\r");
    static const char conn[] = "\x10\x48\x00\x04MQTT\x04\xE6\x00\x3C\x00\x0E" "cmm366a_abcdef";
    modlog_tx(&m, (const uint8_t *)conn, sizeof conn - 1);
    clean();
    assert(!strcmp(text, "\r\nRX +CIPEVENT:SOCKET,3,4,<4 bytes>\\r\\nOK\\r\\n"
                         "\r\nTX AT+CIPSTART=3,<hidden>\\rAT+CIPSEND=3,74\\r<28 bytes>"));
    assert(!strstr(text, "broker.example"));

    /* 4 KB wraps, many times over and at every offset: the ring only ever holds scrubbed text */
    modlog_init(&m);
    srand(1);
    for (int round = 0; round < 3000; round++) {
        switch (rand() % 5) {
        case 0: tx(WJAP); break;
        case 1: modlog_rx(&m, (const uint8_t *)ECHO, (size_t)(rand() % (int)sizeof ECHO)); rx("\r\n"); break;
        case 2: { size_t a = (size_t)rand() % (sock_n + 1); rx_split(sock, sock_n, &a, 1); break; }
        case 3: tx("AT+WJAPS\r"); rx("+WJAPS:STATION_UP\r\nOK\r\n"); break;
        default: { char junk[64]; int k = rand() % 60; for (int i = 0; i < k; i++) junk[i] = (char)(' ' + rand() % 90);
                   junk[k] = 0; rx(junk); rx("\r\n"); }
        }
        clean();
    }
    assert(m.n > 10 * MODLOG_SIZE);
    assert(text_n == MODLOG_SIZE);

    /* the scrubber and at.c agree on every payload: random streams of headers, prompts, lines,
     * payloads holding line ends and fake headers, malformed and overlong lines, in random pieces */
    static uint8_t s[200000];
    for (int trial = 0; trial < 300; trial++) {
        size_t n = 0;
        while (n < sizeof s - 2000) {
            int k = rand() % 8;
            if (k == 0) n += (size_t)snprintf((char *)s + n, sizeof s - n, ">");
            else if (k == 1 || k == 2) {                 /* 1: a client's (server form); 2: the broker's */
                unsigned len = 1 + (unsigned)(rand() % 300);
                if (k == 1) n += (size_t)snprintf((char *)s + n, sizeof s - n, "+CIPEVENT:SOCKET,%u,%u,%u,", (unsigned)(rand() % 3), 40000u + (unsigned)(rand() % 9000), len);
                else n += (size_t)snprintf((char *)s + n, sizeof s - n, "+CIPEVENT:SOCKET,%u,%u,", NET_BROKER_ID, len);
                for (unsigned i = 0; i < len; i++) {
                    int r = rand() % 20;
                    s[n++] = r == 0 ? '\r' : r == 1 ? '\n' : r == 2 ? ',' : (uint8_t)rand();
                }
            } else if (k == 3) n += (size_t)snprintf((char *)s + n, sizeof s - n, "+CIPEVENT:SOCKET,%d,%d,%d,", rand() % 300, rand() % 70000, rand() % 3);
            else if (k == 4) { for (int i = 0; i < 300; i++) s[n++] = 'a'; }
            else if (k == 5) n += (size_t)snprintf((char *)s + n, sizeof s - n, "\r\n");
            else if (k == 6) n += (size_t)snprintf((char *)s + n, sizeof s - n, "+CIPEVENT:SOCKET,%05d,%d,", rand() % 400, rand() % 99999);
            else n += (size_t)snprintf((char *)s + n, sizeof s - n, "OK\r\n");
        }
        at_rx_t r;
        at_rx_init(&r);
        at_rx_client(&r, NET_BROKER_ID);              /* as net.c */
        modlog_init(&m);
        for (size_t at = 0; at < n; ) {
            size_t k = 1 + (size_t)rand() % (trial % 2 ? 3 : 700);
            if (k > n - at) k = n - at;
            at_rx_feed(&r, s + at, k, nop, NULL);
            modlog_rx(&m, s + at, k);
            assert((r.want != 0) == modlog_rx_in_data(&m));
            assert(r.want == m.skip);
            at += k;
        }
    }

    /* Hold: the trace stops so many characters later and keeps what led there; `go` records
     * again. While it is stopped the scrubber still follows the stream, so nothing of a payload
     * that was under way shows afterwards. */
    modlog_init(&m);
    tx("AT\r");
    rx("\r\nOK\r\n");
    size_t had = strlen(printed());
    modlog_hold(&m, 10);
    assert(!modlog_held(&m));
    tx("AT+CIPSEND=1,49152,3\r");                       /* "\r\nTX " and the line: more than 10 */
    assert(modlog_held(&m));
    assert(strlen(printed()) == had + 10);
    modlog_hold(&m, 500);                                /* stopped already: stays stopped */
    assert(modlog_held(&m));
    rx(ECHO);
    tx(WJAP);
    assert(strlen(printed()) == had + 10);               /* nothing more is recorded */
    clean();
    modlog_go(&m);
    assert(!modlog_held(&m));
    tx("AT\r");
    assert(strstr(printed(), "-- stopped here; recording again --\r\nTX AT\\r"));
    clean();
    modlog_init(&m);                                     /* stopped in the middle of a payload */
    modlog_hold(&m, 1);
    size_t cut = (size_t)(strstr(sock, "Wh0le") - sock);
    modlog_rx(&m, (const uint8_t *)sock, cut);
    assert(modlog_held(&m));
    modlog_go(&m);
    modlog_rx(&m, (const uint8_t *)sock + cut, sock_n - cut);
    clean();
    assert(strstr(printed(), "+CIPEVENT:CLIENT,CLOSED,192.0.2.7,49152"));
    assert(!strstr(printed(), "password=") && !strstr(printed(), "KeyWh0le"));
    modlog_init(&m);                                     /* a second call while counting down changes nothing */
    modlog_hold(&m, 8);
    tx("AT\r");                                         /* 5 + 4 characters: stops at 8 */
    assert(modlog_held(&m) && strlen(printed()) == 8);

    /* Time: told the time before each write, the trace notes a pause of 100 ms or more. */
    modlog_init(&m);
    modlog_at(&m, 5000);
    tx("AT\r");
    modlog_at(&m, 5040);
    rx("\r\nOK\r\n");
    modlog_at(&m, 7540);
    tx("AT\r");
    modlog_at(&m, 7541);
    rx("\r\nOK\r\n");
    EXPECT_TEXT("\r\nTX AT\\r\r\nRX \\r\\nOK\\r\\n\r\n[+2500 ms]\r\nTX AT\\r\r\nRX \\r\\nOK\\r\\n");
    modlog_init(&m);                                     /* a pause inside one direction's run */
    modlog_at(&m, 100);
    rx("\r\nOK\r\n");
    modlog_at(&m, 400);
    rx("\r\nOK\r\n");
    EXPECT_TEXT("\r\nRX \\r\\nOK\\r\\n\r\n[+300 ms]\r\nRX \\r\\nOK\\r\\n");

    puts("modlog: ok");
    return 0;
}
