/*
 * lineedit.h — The console's line editor: bytes in, echo bytes and finished lines out.
 * Pure: no I/O, so tests/test_lineedit.c runs it on the host.
 */
#ifndef LINEEDIT_H
#define LINEEDIT_H
#include <stddef.h>
#include <stdint.h>

#define LE_MAX  200     /* characters in a line */
#define LE_ECHO 8       /* most echo bytes one input byte makes */

typedef enum {
    LE_NONE,            /* nothing for the caller to do */
    LE_LINE,            /* a line is in buf (possibly empty) */
    LE_CANCEL,          /* Ctrl-C: the line was dropped */
    LE_TOOLONG,         /* Enter after more than LE_MAX characters: the line was dropped */
} le_event_t;

typedef struct {
    char buf[LE_MAX + 1];
    uint16_t n;
    uint8_t cr, esc, over;
} lineedit_t;

/* Feeds one byte. Echo bytes go to echo[LE_ECHO], their count to *ne. On LE_LINE, buf holds
 * the line as a string until the next call. */
le_event_t lineedit_feed(lineedit_t *l, uint8_t c, char *echo, size_t *ne);
#endif
