/* modlog.h — the debug build's trace of the bytes to and from the WiFi module (the console's
 * `modlog`), scrubbed as they are recorded, so the ring never holds a secret:
 *   - TX: a write starting AT+WJAP= (the WiFi password) is kept as "AT+WJAP=<hidden>\r"; a write
 *     that isn't one whole AT command line (a send's payload) as "<N bytes>".
 *   - RX: a "+CIPEVENT:SOCKET,<id>,<port>,<len>," header is kept and its <len> payload bytes
 *     become "<len bytes>" (web passwords travel in them); a line holding "WJAP=" (the module's
 *     echo) is kept up to "WJAP=", then "<hidden>" to the line end. Payloads are found exactly as
 *     at.c finds them, whatever pieces the bytes come in.
 * The ring holds printable text: each run starts "\r\nTX " or "\r\nRX ", and \r, \n and other
 * control bytes are kept as \r, \n and \xNN. Pure C, no allocation.
 *
 * modlog_hold stops the trace a little later, so what led up to a fault is still there when
 * someone asks (the ring would otherwise roll past it in seconds). */
#ifndef MODLOG_H
#define MODLOG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MODLOG_SIZE 4096
#define MODLOG_HDR  40              /* a SOCKET header is at most 35 characters */
#define MODLOG_GAP_MS 100           /* a pause this long is noted in the text */

typedef struct {
    char     ring[MODLOG_SIZE];
    uint32_t n;                     /* characters recorded (at a wrap, it goes on from MODLOG_SIZE) */
    uint32_t hold;                  /* stopping: characters still to record (0: not stopping) */
    bool     held;                  /* stopped: nothing more is recorded */
    bool     timed;                 /* modlog_at has been called: now and t_last mean something */
    uint32_t now, t_last;           /* the time now, and of the last recorded bytes */
    uint8_t  dir;                   /* the last run's direction: 0 none, 1 TX, 2 RX */
    /* RX: the scrubber */
    uint32_t skip;                  /* payload bytes still to come (at.c's want) */
    uint16_t ln;                    /* the line's length as at.c counts it (saturates) */
    char     hdr[MODLOG_HDR];       /* the line's start, to spot a SOCKET header */
    uint8_t  wj;                    /* characters of "WJAP=" matched */
    bool     hide;                  /* hiding to the line end */
} modlog_t;

void modlog_init(modlog_t *m);
/* The time, told before a modlog_tx or modlog_rx: a pause of MODLOG_GAP_MS or more since the
 * last recorded bytes then shows in the text as "\r\n[+N ms]". Never called: no marks. */
void modlog_at(modlog_t *m, uint32_t now_ms);
void modlog_tx(modlog_t *m, const uint8_t *d, size_t n);   /* one write to the module */
void modlog_rx(modlog_t *m, const uint8_t *d, size_t n);   /* bytes from the module, any pieces */
/* The module's parser was reset (the module switched off, or DATA that never came): so is the
 * scrubber's, so both keep finding the same payloads. Text being hidden stays hidden to the line
 * end. */
void modlog_rx_reset(modlog_t *m);
bool modlog_rx_in_data(const modlog_t *m);                  /* inside a payload */
/* Stop recording `after` more characters from now; no change if it is stopping or stopped. The
 * scrubber goes on following the stream, so a payload under way stays hidden after modlog_go. */
void modlog_hold(modlog_t *m, uint32_t after);
bool modlog_held(const modlog_t *m);                        /* stopped */
void modlog_go(modlog_t *m);                                /* record again, after a mark in the text */
/* The recorded text, oldest first, in at most two pieces. */
void modlog_print(const modlog_t *m, void (*out)(void *ctx, const char *s, size_t n), void *ctx);

#endif
