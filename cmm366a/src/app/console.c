/* console.c — see console.h. */
#include "console.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "tusb.h"
#include "board.h"
#include "wipe.h"

static const console_cmd_t *app_cmds;
static size_t app_n;

static char line[200];
static size_t len;
static bool ask_hidden;
static void (*ask_done)(const char *line);
static bool held;

void console_write(const char *s, size_t n) {
    uint32_t t0 = board_ms();
    while (n) {
        if (!tud_mounted()) return;               /* no USB host: drop */
        uint32_t room = tud_cdc_write_available();
        if (room == 0) {
            tud_cdc_write_flush();
            tud_task();
            board_watchdog_feed();
            if (board_ms() - t0 > 500) return;    /* the host stopped reading: drop */
            continue;
        }
        uint32_t k = n < room ? (uint32_t)n : room;
        tud_cdc_write(s, k);
        s += k;
        n -= k;
    }
    tud_cdc_write_flush();
}

void console_printf(const char *fmt, ...) {
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof buf) n = sizeof buf - 1;
    console_write(buf, (size_t)n);
    wipe(buf, (size_t)n + 1);                     /* it may have held a password (webpass new) */
}

void console_ask(const char *prompt, bool hidden, void (*done)(const char *line)) {
    ask_hidden = hidden;
    ask_done = done;
    console_printf("%s", prompt);
}

static void cmd_help(int argc, char **argv);
static const console_cmd_t builtin[] = {
    {"help", "                list the commands", cmd_help},
};

static void cmd_help(int argc, char **argv) {
    (void)argc; (void)argv;
    for (size_t i = 0; i < sizeof builtin / sizeof builtin[0]; i++)
        console_printf("%-10s %s\r\n", builtin[i].name, builtin[i].help);
    for (size_t i = 0; i < app_n; i++)
        console_printf("%-10s %s\r\n", app_cmds[i].name, app_cmds[i].help);
}

static void dispatch(char *s) {
    char *argv[12];
    int argc = 0;
    for (char *t = strtok(s, " \t"); t && argc < 12; t = strtok(NULL, " \t")) argv[argc++] = t;
    if (!argc) return;
    for (size_t i = 0; i < sizeof builtin / sizeof builtin[0]; i++)
        if (!strcmp(argv[0], builtin[i].name)) { builtin[i].run(argc, argv); return; }
    for (size_t i = 0; i < app_n; i++)
        if (!strcmp(argv[0], app_cmds[i].name)) { app_cmds[i].run(argc, argv); return; }
    console_printf("unknown command: %s (try help)\r\n", argv[0]);
}

void console_init(const console_cmd_t *cmds, size_t n) {
    app_cmds = cmds;
    app_n = n;
}

void console_hold(void) { held = true; }
void console_release(void) {
    if (!held) return;
    held = false;
    console_printf("> ");
}

void console_poll(void) {
    while (!held && tud_cdc_available()) {          /* held: input waits in the USB buffer */
        char ch;
        tud_cdc_read(&ch, 1);
        if (ch == 0x03 && ask_done) {                     /* Ctrl-C ends a prompt */
            void (*done)(const char *) = ask_done;
            ask_done = NULL;
            wipe(line, sizeof line);                      /* a half-typed password */
            len = 0;
            console_printf("^C\r\n");
            done(NULL);
            if (!ask_done && !held) console_printf("> ");
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            if (ch == '\n' && len == 0) continue;
            console_printf("\r\n");
            line[len] = 0;
            if (ask_done) {
                void (*done)(const char *) = ask_done;
                ask_done = NULL;
                done(line);
            } else {
                dispatch(line);
            }
            wipe(line, sizeof line);                  /* no password stays behind */
            len = 0;
            if (!ask_done && !held) console_printf("> ");
        } else if (ch == 0x7F || ch == 0x08) {
            if (len) { line[--len] = 0; console_printf("\b \b"); }
        } else if (len < sizeof line - 1 && ch >= 0x20) {
            line[len++] = ch;
            console_write(ask_done && ask_hidden ? "*" : &ch, 1);
        }
    }
}
