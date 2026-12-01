/* The console's line editor.  cc -Isrc/app tests/test_lineedit.c src/app/lineedit.c */
#include "lineedit.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static lineedit_t L;
static char E[4096];    /* all echo so far */
static char LINES[8][LE_MAX + 1];
static int nlines, ncancel, ntoolong;

static void feed(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char e[LE_ECHO];
        size_t ne = 0;
        le_event_t ev = lineedit_feed(&L, (uint8_t)s[i], e, &ne);
        assert(ne <= LE_ECHO);
        memcpy(E + strlen(E), e, ne);
        if (ev == LE_LINE) strcpy(LINES[nlines++], L.buf);
        else if (ev == LE_CANCEL) ncancel++;
        else if (ev == LE_TOOLONG) ntoolong++;
    }
}
static void fs(const char *s) { feed(s, strlen(s)); }
static void reset(void) { memset(&L, 0, sizeof L); memset(E, 0, sizeof E); nlines = ncancel = ntoolong = 0; }

int main(void)
{
    /* Printable characters echo; Enter finishes the line. */
    reset();
    fs("help");
    assert(!strcmp(E, "help") && nlines == 0);
    fs("\r");
    assert(nlines == 1 && !strcmp(LINES[0], "help") && !strcmp(E, "help\r\n"));

    /* CRLF counts once, LF alone and CR alone each count, and an empty line is a line. */
    reset();
    fs("a\r\nb\nc\r\r\n");
    assert(nlines == 4 && !strcmp(LINES[0], "a") && !strcmp(LINES[1], "b") && !strcmp(LINES[2], "c") && !strcmp(LINES[3], ""));
    reset();
    fs("\r\n\r\n");
    assert(nlines == 2 && !LINES[0][0] && !LINES[1][0]);
    reset();
    fs("x\n\r");          /* LF then CR: two enters */
    assert(nlines == 2);

    /* Backspace and DEL erase; at the start of a line they do nothing, not even echo. */
    reset();
    fs("\b\x7f");
    assert(E[0] == 0);
    fs("ab\b\x7f");
    assert(!strcmp(E, "ab\b \b\b \b") && L.n == 0);
    fs("\b");
    assert(strlen(E) == 8);
    fs("xy\bz\r");
    assert(!strcmp(LINES[0], "xz"));

    /* Ctrl-C drops the line. */
    reset();
    fs("abc\x03");
    assert(ncancel == 1 && nlines == 0 && !strcmp(E, "abc^C\r\n"));
    fs("ok\r");
    assert(nlines == 1 && !strcmp(LINES[0], "ok"));

    /* Other control bytes, high bytes and escape sequences (arrow keys) are ignored. */
    reset();
    fs("a\t\x01\x80\xff" "b\x1b[A\x1b[1;5C\x1bOP" "c\x1b" "d\r");
    assert(nlines == 1 && !strcmp(LINES[0], "abcd"));
    assert(!strcmp(E, "abcd\r\n"));

    /* A line of exactly LE_MAX is fine. */
    reset();
    for (int i = 0; i < LE_MAX; i++) fs("x");
    fs("\r");
    assert(nlines == 1 && strlen(LINES[0]) == LE_MAX && ntoolong == 0);

    /* One more is refused at Enter, with no echo past the limit; the next line works. */
    reset();
    for (int i = 0; i < LE_MAX + 5; i++) fs("x");
    assert(strlen(E) == LE_MAX && nlines == 0 && ntoolong == 0);
    fs("\b");                       /* erasing does nothing once over */
    assert(strlen(E) == LE_MAX);
    fs("\r");
    assert(ntoolong == 1 && nlines == 0 && !strcmp(E + LE_MAX, "\r\n"));
    fs("ok\r\n");
    assert(nlines == 1 && !strcmp(LINES[0], "ok"));
    reset();
    for (int i = 0; i < LE_MAX + 1; i++) fs("x");
    fs("\x03");                     /* Ctrl-C clears the over state too */
    assert(ncancel == 1);
    fs("ok\r");
    assert(nlines == 1 && !strcmp(LINES[0], "ok"));

    /* Every byte value, in any order, never overruns. */
    reset();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 256; c++) { char b = (char)((c * 7 + r) & 0xFF); feed(&b, 1); }
    printf("lineedit ok\n");
    return 0;
}
