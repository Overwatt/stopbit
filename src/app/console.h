/*
 * console.h — The command console on a board's serial console port (the N580's micro-USB).
 * The same commands as POST /api/cli (cli_run), with no login: whoever holds the cable has
 * the unit. Only boards that define BOARD_CONSOLE_UART have one; elsewhere these do nothing.
 */
#ifndef CONSOLE_H
#define CONSOLE_H

#include "board.h"

#ifdef BOARD_CONSOLE_UART
void console_init(void);   /* once, after api_init() */
void console_poll(void);   /* each pass of the main loop; never blocks on the line */
#else
#define console_init() ((void)0)
#define console_poll() ((void)0)
#endif

#endif
