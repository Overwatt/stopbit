#ifndef HTTP_H
#define HTTP_H
#include <stdbool.h>
#include <stdint.h>
void http_init(void);
/* Runs deferred actions (run / reboot / self-update) once their reply is sent. */
void http_poll(void);
#ifdef NO_UPDATE_KEY
/* A build without an update key: seconds left of the window (after the unit starts, with no
 * web password set) in which the first web password may be set without a signature; 0 when closed. */
uint32_t http_first_pw_left(void);
#endif
#endif
