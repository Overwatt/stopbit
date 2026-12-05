/* console.h — the USB serial console (CDC): a line editor, a command table, and prompts whose
 * answer isn't echoed (for passwords). Physical access to USB means full trust. */
#ifndef CONSOLE_H
#define CONSOLE_H
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    const char *name;
    const char *help;                       /* "args  what it does", one line */
    void (*run)(int argc, char **argv);
} console_cmd_t;

void console_init(const console_cmd_t *cmds, size_t n);   /* the app's commands, after the built-ins */
void console_poll(void);                                  /* call from the main loop */
void console_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void console_write(const char *s, size_t n);
/* Ask for one line; `done` gets it (NULL if Ctrl-C). hidden: typed characters show as '*'.
 * The answer buffer is wiped after `done` returns. */
void console_ask(const char *prompt, bool hidden, void (*done)(const char *line));
/* From a command, or a prompt's done(): hold the prompt until console_release(), and read no
 * input meanwhile (it waits in the USB buffer). For work that finishes on later main-loop
 * passes, so that a script waiting for the prompt waits for the work. */
void console_hold(void);
void console_release(void);

#endif
