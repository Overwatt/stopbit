#include "lineedit.h"

/* Escape sequences (arrow keys and the like) are swallowed: esc 1 after ESC, 2 inside "ESC [",
 * 3 after "ESC O" (one byte more). */
le_event_t lineedit_feed(lineedit_t *l, uint8_t c, char *echo, size_t *ne)
{
    *ne = 0;
    if (l->esc == 1) {
        if (c == '[') { l->esc = 2; return LE_NONE; }
        if (c == 'O') { l->esc = 3; return LE_NONE; }
        l->esc = 0;                          /* a lone ESC: the byte is ordinary */
    } else if (l->esc == 2) {
        if (c >= 0x40 && c <= 0x7E) l->esc = 0;   /* the final byte ends it */
        return LE_NONE;
    } else if (l->esc == 3) {
        l->esc = 0;
        return LE_NONE;
    }

    if (c == '\n' && l->cr) { l->cr = 0; return LE_NONE; }   /* the LF of a CRLF */
    l->cr = (c == '\r');

    if (c == '\r' || c == '\n') {
        le_event_t ev = l->over ? LE_TOOLONG : LE_LINE;
        l->buf[l->over ? 0 : l->n] = 0;
        l->n = 0;
        l->over = 0;
        echo[(*ne)++] = '\r';
        echo[(*ne)++] = '\n';
        return ev;
    }
    if (c == 0x03) {
        l->n = 0;
        l->over = 0;
        echo[(*ne)++] = '^'; echo[(*ne)++] = 'C'; echo[(*ne)++] = '\r'; echo[(*ne)++] = '\n';
        return LE_CANCEL;
    }
    if (c == 0x1B) { l->esc = 1; return LE_NONE; }
    if (c == 0x08 || c == 0x7F) {
        if (l->n && !l->over) {
            l->n--;
            echo[(*ne)++] = '\b'; echo[(*ne)++] = ' '; echo[(*ne)++] = '\b';
        }
        return LE_NONE;
    }
    if (c < 0x20 || c > 0x7E) return LE_NONE;
    if (l->over) return LE_NONE;
    if (l->n >= LE_MAX) { l->over = 1; return LE_NONE; }
    l->buf[l->n++] = (char)c;
    echo[(*ne)++] = (char)c;
    return LE_NONE;
}
